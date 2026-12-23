"""The web page as the devices serve it: without comments and indentation
(page_cut.py), and with short names for what only its own script sees, which
takes a good tenth off its size in flash. web/index.html stays as it is written.

    python3 firmware/tools/page_short.py web/index.html short.html

tdewolff-minify (requirements-build.txt) writes the script anew. Functions of
the page, what belongs to an object, strings, and so element ids, stored keys
and the API's fields keep their names. The same page always gives the same
bytes. webui-dev/test_page_cut.mjs compares the two scripts, and the browser
tests (webui-dev/test_callouts.mjs) run on what this makes.

A Mac with Apple's own processor has no ready-made package of it. There the
script is only cut, and the image is some 16 kB larger: for trying things on
that Mac, not for a release (ota_publish.py refuses)."""
import platform
import re
import sys

from page_cut import cut, cut_script

NO_PACKAGE = sys.platform == "darwin" and platform.machine() == "arm64"   # as the marker in requirements-build.txt


class Error(Exception):
    pass


def minifier():
    """The module, or None where there is no package of it."""
    try:
        import minify
    except ImportError:
        if NO_PACKAGE:
            return None
        raise Error("tdewolff-minify missing: pip install -r firmware/requirements-build.txt") from None
    minify.config({"js-version": 2022})   # nothing newer than the page itself is written with
    return minify


def short_script(text):
    """A script that is a file of its own."""
    tool = minifier()
    return tool.string("text/javascript", text) if tool else cut_script(text)


def short(page):
    page, tool = cut(page), minifier()
    if not tool:
        print("The page's names are not shortened: this Mac has no package for it. The image gets about 16 kB larger, "
              "and is not for a release.", file=sys.stderr)
        return page

    def script(m):
        text = tool.string("text/javascript", m[2])
        if re.search(r"</script|<!--", text, re.I):   # written <\/script in a string, which it undoes: the page would end there
            raise Error("a script of the page cannot be shortened: it has </script or <!-- in a string")
        return m[1] + text + m[3]
    return re.sub(r"(<script>)(.*?)(</script>)", script, page, flags=re.S)


if __name__ == "__main__":
    with open(sys.argv[1], encoding="utf-8", newline="") as f:
        try:
            result = short(f.read())
        except Error as e:
            sys.exit(str(e))
    with open(sys.argv[2], "w", encoding="utf-8", newline="") as f:
        f.write(result)
