"""What must hold for the base station's image, or the build fails:

- the parts src/unused_parts.cpp leaves out are still out, by the link map;
- the ready-made libraries are the ones that file was read against. With
  others: read the functions it stands in for in the new ESP-IDF
  (components/wpa_supplicant, esp_netif, lwip) and TinyUSB, change it where
  they differ, try lap times to goggles and USB, then change LIBS;
- there is room left in the slot, before the page or a library fills it.
"""
import json
import os
import re

LIBS = "5.5.0+sha.9bb7aa84fe"   # framework-arduinoespressif32-libs
ROOM = 64 * 1024

# library: its object files that are not to be there (None: any)
LEFT_OUT = {
    "wpa_supplicant": {"sae", "sae_pk", "dragonfly", "comeback_token", "esp_wpa3", "esp_owe", "crypto_mbedtls-ec",
                       "crypto_mbedtls-bignum", "esp_hostap", "wpa_auth", "wpa_auth_ie", "ap_config"},
    "net80211": {"ieee80211_ftm"},
    "mbedcrypto": {"ecp", "ecp_curves", "ecdh", "ecdsa", "rsa", "bignum", "pk", "aria", "camellia"},
    "arduino_tinyusb": {"usbh", "hub", "hcd_dwc2", "hid_host", "msc_host", "cdc_host", "msc_device", "midi_device",
                        "video_device", "vendor_device", "dfu_device", "dfu_rt_device"},
    "esp_netif": {"esp_netif_lwip_ppp"},
    "lwip": {"ip4_napt", "ppp", "pppos", "lcp", "ipcp"},
    "smartconfig": None,
    "protocomm": None,
    "espressif__network_provisioning": None,
    "esp_common": {"esp_err_to_name"},
    "c": {"libc_a-vfprintf", "libc_a-vfiprintf"},
    "FrameworkArduino": {"chip-debug-report"},
}


def linked(map_text):
    """The (library, object file) pairs with bytes in the image."""
    placed = map_text.split("Linker script and memory map", 1)[1]
    # " .text.name  0x42000000  0x1c /path/libname.a(object.c.obj)", the name
    # on a line of its own when it is long
    found = re.findall(r"^ [^\n]*?\s0x([0-9a-f]+)\s+0x([0-9a-f]+) [^\n]*?lib([^/\n]+)\.a\(([^)\n]+)\)$", placed, re.M)
    return {(lib, re.sub(r"(\.(c|cpp|S))?\.(obj|o)$", "", obj)) for at, size, lib, obj in found
            if int(at, 16) and int(size, 16)}


def problems(map_text, libs, size, slot):
    parts = linked(map_text)
    if not any(lib == "net80211" for lib, _ in parts):
        return ["the link map could not be read: the Wi-Fi library is not in it"]
    out = [f"{obj} of lib{lib} is back in the image" for lib, obj in sorted(parts)
           if lib in LEFT_OUT and (LEFT_OUT[lib] is None or obj in LEFT_OUT[lib])]
    if libs != LIBS:
        out.append(f"the libraries are {libs}, unused_parts.cpp was read against {LIBS}")
    if slot - size < ROOM:
        out.append(f"the image is {size} bytes: {slot - size} left of the slot, at least {ROOM} wanted")
    return out


def check(env, image_size):
    with open(env.subst("$BUILD_DIR/${PROGNAME}.map"), errors="replace") as f:
        map_text = f.read()
    package = env.PioPlatform().get_package_dir("framework-arduinoespressif32-libs")
    with open(os.path.join(package, "package.json")) as f:
        libs = json.load(f)["version"]
    slot = int(env.BoardConfig().get("upload.maximum_size"))
    found = problems(map_text, libs, image_size, slot)
    if found:
        raise RuntimeError("tools/image_check.py: " + "; ".join(found))
    print(f"image: {image_size} bytes, {slot - image_size} left of the slot")
