"""PlatformIO pre-build script: gzip the web page (../web/index.html, shared
with the base station) into src/webui_page.h (kWebuiPage, which webui.cpp
serves at /). See gzip_header.py."""
import os
import sys

try:
    Import("env")  # noqa: F821 (SCons)
    project_dir = env.subst("$PROJECT_DIR")  # noqa: F821
except NameError:
    project_dir = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")

sys.path.insert(0, os.path.join(project_dir, "tools"))
from gzip_header import write_header  # noqa: E402

write_header(os.path.join(project_dir, "..", "web", "index.html"), os.path.join(project_dir, "src", "webui_page.h"),
             "kWebuiPage")
