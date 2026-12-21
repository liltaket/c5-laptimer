"""PlatformIO pre-build script: gzip the web page (../../web/index.html,
shared with the timer) into src/page.h (kPage, served at /), and the
timer's update page (web/update.html) into src/update_page.h (kUpdatePage,
served at /update), with the timer firmware's gzip_header.py."""
import os
import sys

Import("env")  # noqa: F821 (SCons)
project_dir = env.subst("$PROJECT_DIR")  # noqa: F821
sys.path.insert(0, os.path.join(project_dir, "..", "..", "firmware", "tools"))
from gzip_header import write_header  # noqa: E402

write_header(os.path.join(project_dir, "..", "..", "web", "index.html"), os.path.join(project_dir, "src", "page.h"), "kPage")
write_header(os.path.join(project_dir, "web", "update.html"), os.path.join(project_dir, "src", "update_page.h"),
             "kUpdatePage")
