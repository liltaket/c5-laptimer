"""PlatformIO pre-build script: gzip src/webui.html into src/webui_page.h
(a byte array that webui.cpp serves at /). Fixed mtime, so the same page
always gives the same image; the header is only rewritten when it changes."""
import gzip
import os

try:
    Import("env")  # noqa: F821 (SCons)
    project_dir = env.subst("$PROJECT_DIR")  # noqa: F821
except NameError:
    project_dir = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")

source = os.path.join(project_dir, "src", "webui.html")
target = os.path.join(project_dir, "src", "webui_page.h")

with open(source, "rb") as f:
    data = gzip.compress(f.read(), compresslevel=9, mtime=0)

lines = ["// Generated from webui.html by tools/webui_header.py. Do not edit.",
         "#pragma once", "#include <cstddef>", "#include <cstdint>",
         "static const uint8_t kWebuiPage[] = {"]
for i in range(0, len(data), 20):
    lines.append("    " + ", ".join(str(b) for b in data[i:i + 20]) + ",")
lines += ["};", "static const size_t kWebuiPageSize = sizeof(kWebuiPage);", ""]
text = "\n".join(lines)

old = open(target).read() if os.path.exists(target) else None
if old != text:
    with open(target, "w") as f:
        f.write(text)
    print(f"webui: {len(data)} bytes gzipped")
