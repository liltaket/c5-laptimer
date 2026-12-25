"""Gzips a web page into a C++ header: a byte array in flash to serve as is,
with a hash of it as the ETag. Comments and indentation are left out and names
shortened (page_short.py), and zopfli packs it some percent tighter than gzip
does. The same page always gives the same image; the header is only rewritten
when it changes. Used by webui_header.py here and by the base station's build
(basestation/), which also puts the page's other files in one (page_files.py)."""
import hashlib
import os

import zopfli.gzip   # requirements-build.txt; it writes no time into the file

from page_files import page_files
from page_join import join
from page_short import short, short_script


def as_written():
    return bool(os.environ.get("PAGE_AS_WRITTEN"))   # to look for an error on a device (firmware/README.md); a release never has it (ota_publish.py)


def gzipped(text):
    return zopfli.gzip.compress(text.encode(), numiterations=5)


def array(name, data):
    return [f"static const uint8_t {name}[] = {{",
            *("    " + ", ".join(str(b) for b in data[i:i + 20]) + "," for i in range(0, len(data), 20)), "};"]


def write(target, lines, what):
    text = "\n".join([*lines, ""])
    old = open(target).read() if os.path.exists(target) else None
    if old != text:
        with open(target, "w") as f:
            f.write(text)
        print(what)


def write_header(source, target, name):
    """source: the page's frame (page_join.py). name: the symbol prefix, e.g. kWebuiPage (also <name>Size, <name>Etag)."""
    page = join(source)
    if as_written():
        print(f"{os.path.basename(source)} goes in as it is written, with its comments and names")
    else:
        page = short(page)
    data = gzipped(page)
    etag = hashlib.sha1(data).hexdigest()[:16]
    write(target, [f"// Generated from {os.path.basename(source)} by gzip_header.py. Do not edit.",
                   "#pragma once", "#include <cstddef>", "#include <cstdint>", *array(name, data),
                   f"static const size_t {name}Size = sizeof({name});",
                   f'static const char {name}Etag[] = "\\"{etag}\\"";'],
          f"{os.path.basename(source)}: {len(data)} bytes gzipped")


def write_files(target):
    """kPageFiles: what the page loads when it needs it, each to be served at its path, for good."""
    lines, rows, size = [], [], 0
    for i, (path, kind, data) in enumerate(page_files()):
        script = kind == "text/javascript"
        if script:
            text = data.decode()
            data = gzipped(text if as_written() else short_script(text))
        lines += array(f"kPageFile{i}", data)
        rows.append(f'    {{"{path}", "{kind}", {"true" if script else "false"}, kPageFile{i}, sizeof(kPageFile{i})}},')
        size += len(data)
    write(target, ["// Generated from web/timer/ by gzip_header.py. Do not edit.",
                   "#pragma once", "#include <cstddef>", "#include <cstdint>", *lines,
                   "struct PageFile {", "    const char* path;", "    const char* type;", "    bool gzipped;",
                   "    const uint8_t* data;", "    size_t size;", "};", "static const PageFile kPageFiles[] = {", *rows, "};"],
          f"web/timer: {size} bytes")
