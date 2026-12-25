"""What the page loads only when it needs it: the files of web/timer/, the
picture of the timer where one is paired. They are served under a name made
from what is in them, so a browser can keep them for good:

    /timer/<name>/<file>    Cache-Control: max-age=31536000, immutable

    python3 firmware/tools/page_files.py    the name now, and the sizes

The page holds that name. When a file changes, so does the
name, and what reads them here stops until the page has the new one: else a
browser would go on with the old file, or find none."""
import hashlib
import os
import sys

from page_join import join

WEB = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "web")
KINDS = {".js": "text/javascript", ".avif": "image/avif"}


class Error(Exception):
    pass


def page_files(web=WEB):
    """[(path, content type, bytes)], as they are written."""
    folder, sha, found = os.path.join(web, "timer"), hashlib.sha256(), []
    for name in sorted(os.listdir(folder)):
        with open(os.path.join(folder, name), "rb") as f:
            data = f.read()
        sha.update(b"%s %d\n" % (name.encode(), len(data)) + data)
        found.append((name, KINDS[os.path.splitext(name)[1]], data))
    folder = f"/timer/{sha.hexdigest()[:8]}/"
    if f'"{folder}' not in join(os.path.join(web, "index.html")):
        raise Error(f'web/timer/ has changed: the page must load it from "{folder}…"')
    return [(folder + name, kind, data) for name, kind, data in found]


if __name__ == "__main__":
    try:
        for path, kind, data in page_files():
            print(f"{path}  {len(data)} bytes")
    except Error as e:
        sys.exit(f"{e}")
