"""Gzips a web page into a C++ header: a byte array in flash to serve as is,
with a hash of it as the ETag. Comments and indentation are left out and names
shortened (page_short.py), and zopfli packs it some percent tighter than gzip
does. The same page always gives the same image; the header is only rewritten when it
changes. Used by webui_header.py here and by the base station's build
(basestation/)."""
import hashlib
import os

import zopfli.gzip   # requirements-build.txt; it writes no time into the file

from page_short import short


def write_header(source, target, name):
    """name: the symbol prefix, e.g. kWebuiPage (also <name>Size, <name>Etag)."""
    with open(source, encoding="utf-8", newline="") as f:
        page = f.read()
    if os.environ.get("PAGE_AS_WRITTEN"):   # to look for an error on a device (firmware/README.md); a release never has it (ota_publish.py)
        print(f"{os.path.basename(source)} goes in as it is written, with its comments and names")
    else:
        page = short(page)
    data = zopfli.gzip.compress(page.encode(), numiterations=5)

    lines = [f"// Generated from {os.path.basename(source)} by gzip_header.py. Do not edit.",
             "#pragma once", "#include <cstddef>", "#include <cstdint>",
             f"static const uint8_t {name}[] = {{"]
    for i in range(0, len(data), 20):
        lines.append("    " + ", ".join(str(b) for b in data[i:i + 20]) + ",")
    etag = hashlib.sha1(data).hexdigest()[:16]
    lines += ["};", f"static const size_t {name}Size = sizeof({name});",
              f'static const char {name}Etag[] = "\\"{etag}\\"";', ""]
    text = "\n".join(lines)

    old = open(target).read() if os.path.exists(target) else None
    if old != text:
        with open(target, "w") as f:
            f.write(text)
        print(f"{os.path.basename(source)}: {len(data)} bytes gzipped")
