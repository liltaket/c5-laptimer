"""The web page without what only its readers need: comments, indentation and
empty lines. The devices serve this with shorter names (page_short.py);
web/index.html stays as it is written.

    python3 firmware/tools/page_cut.py web/index.html cut.html

Nothing else is touched. Lines stay lines, so a statement still ends where it
ended, and strings, templates (what is outside their ${}) and regular
expressions stay byte for byte. What this cannot follow stops the build.
webui-dev/test_page_cut.mjs checks that the script is the same program."""
import re
import sys

# A / after one of these starts a regular expression; after any other word, a
# number, a string, ) ] or } it divides.
BEFORE_REGEX = {"return", "typeof", "case", "in", "of", "delete", "void", "throw", "new", "else", "do", "await", "yield", "instanceof"}
WORD = re.compile(r"[\w$\u0080-\uffff]+")
STRING = re.compile(r""""(?:[^"\\\n]|\\.)*"|'(?:[^'\\\n]|\\.)*'""", re.S)
REGEX = re.compile(r"/(?:[^/\\\[\n]|\\.|\[(?:[^\]\\\n]|\\.)*\])+/[a-z]*")
COMMENT = re.compile(r"/\*.*?\*/", re.S)


class Error(Exception):
    pass


class Script:
    """One script, from start to end of text."""

    def __init__(self, text):
        self.text, self.at, self.out = text, 0, []
        self.divides = False   # what a / would mean here

    def fail(self, what):
        raise Error(f"{what}: {self.text[self.at:self.at + 60]!r}")

    def take(self, pattern, what):
        m = pattern.match(self.text, self.at)
        if not m:
            self.fail(what)
        self.at = m.end()
        return m[0]

    def code(self, inside=False):
        """Until the end, or the } that ends a template's ${."""
        text, depth = self.text, 0
        while self.at < len(text):
            c = text[self.at]
            if c in " \t\r\n":
                end = self.at
                while end < len(text) and text[end] in " \t\r\n":
                    end += 1
                self.space(text[self.at:end])
                self.at = end
            elif text.startswith("//", self.at):
                end = text.find("\n", self.at)
                self.at = len(text) if end < 0 else end
            elif text.startswith("/*", self.at):
                self.space("\n" if "\n" in self.take(COMMENT, "a comment without an end") else " ")
            elif c in "\"'":
                self.put(self.take(STRING, "a string without an end"), True)
            elif c == "`":
                self.template()
            elif c == "/" and not self.divides:
                self.put(self.take(REGEX, "a regular expression without an end"), True)
            elif m := WORD.match(text, self.at):
                self.at = m.end()
                self.put(m[0], m[0] not in BEFORE_REGEX or self.out[-1:] == ["."])
            else:
                if inside and c == "}" and depth == 0:
                    return
                depth += (c == "{") - (c == "}")
                self.at += 1
                self.put(c, c in ")]}")
        if inside:
            self.fail("a template without an end")

    def put(self, what, divides):
        self.out.append(what)
        self.divides = divides

    def space(self, s):
        """At most one space or line end between two things."""
        s = "\n" if "\n" in s else " "
        if self.out and self.out[-1] == " ":
            self.out.pop()
        if not (self.out and self.out[-1] == "\n"):
            self.out.append(s)

    def template(self):
        start = self.at
        self.at += 1
        text = self.text
        while self.at < len(text):
            if text[self.at] == "\\":
                self.at += 2
            elif text[self.at] == "`":
                self.at += 1
                return self.put(text[start:self.at], True)
            elif text.startswith("${", self.at):
                self.at += 2
                self.put(text[start:self.at], False)
                self.code(inside=True)
                start = self.at
                self.at += 1
            else:
                self.at += 1
        self.fail("a template without an end")


def cut_script(text):
    s = Script(text)
    s.code()
    return "".join(s.out)


def lines(text):
    """Without indentation and empty lines."""
    first, *rest = text.split("\n")
    if not rest:
        return text
    *middle, last = rest
    return "\n".join([first.rstrip(" \t"), *filter(None, (line.strip(" \t") for line in middle)), last.lstrip(" \t")])


def cut_style(text):
    # A comment that is all there is between two things stays: a space there can mean something else.
    return lines(re.sub(r"""("(?:[^"\\]|\\.)*"|'(?:[^'\\]|\\.)*'|url\([^)"']*\))|(?<=[\s{};])/\*.*?\*/|/\*.*?\*/(?=\s)""",
                        lambda m: m[1] or "", text, flags=re.S))


def cut_markup(text):
    if found := re.search(r"<(pre|textarea|script|style)\b.*", text):
        raise Error(f"cannot cut {found[0][:60]!r}")
    return lines(re.sub(r"<!--.*?-->", "", text, flags=re.S))


def cut(page):
    out, at = [], 0
    for m in re.finditer(r"(<(script|style)>)(.*?)(</\2>)", page, flags=re.S):
        out += [cut_markup(page[at:m.start()]), m[1], (cut_script if m[2] == "script" else cut_style)(m[3]), m[4]]
        at = m.end()
    return "".join(out) + cut_markup(page[at:])


if __name__ == "__main__":
    with open(sys.argv[1], encoding="utf-8", newline="") as f:
        result = cut(f.read())
    with open(sys.argv[2], "w", encoding="utf-8", newline="") as f:
        f.write(result)
