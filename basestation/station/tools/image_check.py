"""What must hold for the base station's image, or the build fails:

- the parts src/unused_parts.cpp and src/unused_lwip.cpp leave out are still
  out, by the link map;
- nothing that a library calls went out with them: a weak reference to a
  function that is not there does not fail the link, and the call goes to
  address 0;
- the ready-made libraries are the ones that file was read against. With
  others: read the functions it stands in for in the new ESP-IDF
  (components/wpa_supplicant, esp_netif, lwip) and TinyUSB, change it where
  they differ, try lap times to goggles and USB, then change LIBS;
- there is room left in the slot, before the page or a library fills it.
"""
import json
import os
import re
import subprocess

LIBS = "5.5.0+sha.9bb7aa84fe"   # framework-arduinoespressif32-libs
ROOM = 64 * 1024

# library: its object files that are not to be there (None: any)
LEFT_OUT = {
    "wpa_supplicant": {"sae", "sae_pk", "dragonfly", "comeback_token", "esp_wpa3", "esp_owe", "crypto_mbedtls-ec",
                       "crypto_mbedtls-bignum", "esp_hostap", "wpa_auth", "wpa_auth_ie", "ap_config"},
    "mbedcrypto": {"ecp", "ecp_curves", "ecdh", "ecdsa", "rsa", "bignum", "pk", "aria", "camellia"},
    "arduino_tinyusb": {"usbh", "hub", "hcd_dwc2", "hid_host", "msc_host", "cdc_host", "msc_device", "midi_device",
                        "video_device", "vendor_device", "dfu_device", "dfu_rt_device"},
    "esp_netif": {"esp_netif_lwip_ppp"},
    "lwip": {"ip4_napt", "ppp", "pppos", "lcp", "ipcp", "dhcp", "dhcp6", "ethip6", "icmp6", "ip6",
             "ip6_addr", "ip6_frag", "mld6", "nd6"},
    "smartconfig": None,
    "protocomm": None,
    "espressif__network_provisioning": None,
    "esp_common": {"esp_err_to_name"},
    "c": {"libc_a-vfprintf", "libc_a-vfiprintf"},
    "FrameworkArduino": {"chip-debug-report"},
}


# Weak references to what a library has, but no image of ours: a table's entry
# for functions without a body, and a hook the heap asks for before the call.
NEVER_CALLED = {"__cxa_pure_virtual", "tlsf_check_hook"}


def holes(map_text, defined, symbols):
    """Functions that an object file in the image refers to weakly, that a
    library has, and that the image has not. defined: the names in the image.
    symbols(archive): (object file, type, name) of all in it, as nm says."""
    used = set(re.findall(r"^(\S+\.a)\(([^)\s]+)\)$", map_text.split("Discarded input sections", 1)[0], re.M))
    wanted, has = {}, set()
    for archive in sorted({a for a, _ in used}):
        for obj, kind, name in symbols(archive):
            if kind == "w" and (archive, obj) in used:
                wanted.setdefault(name, obj)
            elif kind in "TWDVBR":
                has.add(name)
    return {name: obj for name, obj in wanted.items() if name in has and name not in defined and name not in NEVER_CALLED}


def linked(map_text):
    """The (library, object file) pairs with bytes in the image."""
    placed = map_text.split("Linker script and memory map", 1)[1]
    # " .text.name  0x42000000  0x1c /path/libname.a(object.c.obj)", the name
    # on a line of its own when it is long
    found = re.findall(r"^ [^\n]*?\s0x([0-9a-f]+)\s+0x([0-9a-f]+) [^\n]*?lib([^/\n]+)\.a\(([^)\n]+)\)$", placed, re.M)
    return {(lib, re.sub(r"(\.(c|cpp|S))?\.(obj|o)$", "", obj)) for at, size, lib, obj in found
            if int(at, 16) and int(size, 16)}


def problems(map_text, libs, size, slot, gone):
    parts = linked(map_text)
    if not any(lib == "net80211" for lib, _ in parts):
        return ["the link map could not be read: the Wi-Fi library is not in it"]
    out = [f"{obj} of lib{lib} is back in the image" for lib, obj in sorted(parts)
           if lib in LEFT_OUT and (LEFT_OUT[lib] is None or obj in LEFT_OUT[lib])]
    out += [f"{obj} calls {name}(), which was left out: give it a stand-in" for name, obj in sorted(gone.items())]
    if libs != LIBS:
        out.append(f"the libraries are {libs}, unused_parts.cpp was read against {LIBS}")
    if slot - size < ROOM:
        out.append(f"the image is {size} bytes: {slot - size} left of the slot, at least {ROOM} wanted")
    return out


def names(nm, path, *options):
    """nm's lines of a file, as (object file, type, name)."""
    said = subprocess.run([nm, "-A", *options, path], capture_output=True, text=True, check=True).stdout
    return re.findall(r"^\S*?([^:\s]+):\s*(?:[0-9a-f]+)?\s+(\S) (\S+)$", said, re.M)


def check(env, image_size):
    with open(env.subst("$BUILD_DIR/${PROGNAME}.map"), errors="replace") as f:
        map_text = f.read()
    package = env.PioPlatform().get_package_dir("framework-arduinoespressif32-libs")
    with open(os.path.join(package, "package.json")) as f:
        libs = json.load(f)["version"]
    slot = int(env.BoardConfig().get("upload.maximum_size"))
    nm = os.path.join(env.PioPlatform().get_package_dir("toolchain-xtensa-esp-elf"), "bin", "xtensa-esp32s3-elf-nm")
    defined = {name for _, _, name in names(nm, env.subst("$BUILD_DIR/${PROGNAME}.elf"), "--defined-only")}
    gone = holes(map_text, defined, lambda archive: names(nm, os.path.join(env.subst("$PROJECT_DIR"), archive)))
    found = problems(map_text, libs, image_size, slot, gone)
    if found:
        raise RuntimeError("tools/image_check.py: " + "; ".join(found))
    print(f"image: {image_size} bytes, {slot - image_size} left of the slot")
