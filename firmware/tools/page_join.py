"""The web page put together: web/index.html is the frame, and each line of it that is "@@ <file>" stands for that file of
web/. The parts are in the page in the order the frame names them, and share one scope: the frame opens the block they are in.

    python3 firmware/tools/page_join.py [web/index.html] page.html    or - for standard output"""
import os
import re
import sys

WEB = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "web")
PART = re.compile(r"^@@ (\S+)\n", re.M)


def read(path):
    with open(path, encoding="utf-8", newline="") as f:
        return f.read()


def parts(frame=os.path.join(WEB, "index.html")):
    """The files the page is made of, the frame first."""
    return [frame] + [os.path.join(os.path.dirname(frame), p) for p in PART.findall(read(frame))]


def join(frame=os.path.join(WEB, "index.html")):
    return PART.sub(lambda m: read(os.path.join(os.path.dirname(frame), m[1])), read(frame))


if __name__ == "__main__":
    page = join(*sys.argv[1:-1]).encode()
    if sys.argv[-1] == "-":
        sys.stdout.buffer.write(page)
    else:
        with open(sys.argv[-1], "wb") as f:
            f.write(page)
