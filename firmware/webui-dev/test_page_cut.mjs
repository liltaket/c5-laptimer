// What tools/page_cut.py takes out of the page changes nothing in it: each script is read into the same program
// by a JavaScript parser (the one inside Node), the styles and the markup differ in spaces and comments only.
//
//     node --expose-internals firmware/webui-dev/test_page_cut.mjs     (Node 22 or later, Python 3)
import {execFileSync} from "node:child_process";
import {mkdtempSync, readFileSync, rmSync, writeFileSync} from "node:fs";
import {createRequire} from "node:module";
import {tmpdir} from "node:os";
import {join} from "node:path";

const {parse} = createRequire(import.meta.url)("internal/deps/acorn/acorn/dist/acorn");
const DIR = import.meta.dirname, tmp = mkdtempSync(join(tmpdir(), "pagecut-"));
let failed = 0;
const ok = (what, good, more = "") => { console.log(good ? "ok   " : "FAIL ", what, good ? "" : more); if (!good) failed++; };
function cut(page) {   // null: it refused
  writeFileSync(join(tmp, "in.html"), page);
  try { execFileSync("python3", [join(DIR, "../tools/page_cut.py"), join(tmp, "in.html"), join(tmp, "out.html")], {stdio: ["ignore", "ignore", "pipe"]}); } catch { return null; }
  return readFileSync(join(tmp, "out.html"), "utf8");
}
const program = js => JSON.stringify(parse(js, {ecmaVersion: "latest", sourceType: "script"}), (k, v) => k === "start" || k === "end" ? undefined : typeof v === "bigint" ? `${v}n` : v instanceof RegExp ? String(v) : v);
const parts = page => { const of = {script: [], style: []}; return {...of, markup: page.replace(/<(script|style)>([^]*?)<\/\1>/g, (_, kind, text) => { of[kind].push(text); return `<${kind}>`; })}; };
const plain = s => s.replace(/<!--[^]*?-->|\/\*[^]*?\*\//g, "").replace(/\s+/g, " ").trim();

const page = readFileSync(join(DIR, "../../web/index.html"), "utf8"), small = cut(page);
if (!small) { console.log("FAIL  the page could not be cut"); process.exit(1); }
const a = parts(page), b = parts(small);
ok("as many scripts and styles", a.script.length === b.script.length && a.style.length === b.style.length && a.script.length > 1 && a.style.length > 0);
a.script.forEach((s, i) => ok(`script ${i + 1} is the same program`, program(s) === program(b.script[i])));
a.style.forEach((s, i) => ok(`style ${i + 1}`, plain(s) === plain(b.style[i])));
ok("markup", plain(a.markup) === plain(b.markup));
ok("cut again, it stays as it is", cut(small) === small);
ok(`no comment or indentation left in the styles and the markup (${page.length} to ${small.length} characters)`, !/^[ \t]|\/\*|<!--/m.test(b.style.join("") + b.markup));

const js = (what, source, want) => { const got = cut(`<script>${source}</script>`)?.slice(8, -9); ok(what, got === want && (want === undefined || program(got) === program(source)), JSON.stringify(got)); };
js("comments", "a = 1; // one\n\n  /* two\n */ b = 2 /* three */ + 3;", "a = 1;\nb = 2 + 3;");
js("a line that ends a statement", "x = y /* a\n b */ z()", "x = y\nz()");
js("what looks like a comment in a string", `a = "// no" + '/* no */' + "\\"//";`, `a = "// no" + '/* no */' + "\\"//";`);
js("a template keeps its spaces", "a = `  // no\n    ${b /* yes */ + `  /* no */ ${ {c: 1}.c }`}  \n  `;", "a = `  // no\n    ${b + `  /* no */ ${ {c: 1}.c }`}  \n  `;");
js("regular expressions", "a = b.replace(/[/'\"]\\/  \\/\\*/g, c) / 2 / d; if (/\\/\\/x/.test(e)) f = [1] / 2 // x", "a = b.replace(/[/'\"]\\/  \\/\\*/g, c) / 2 / d; if (/\\/\\/x/.test(e)) f = [1] / 2 ");
js("return and a regular expression", "f = () => { return /  \\/\\//.test(a.of / 2 / b); }", "f = () => { return /  \\/\\//.test(a.of / 2 / b); }");
ok("a string without an end is refused", cut("<script>a = 'x\n';</script>") === null);
ok("a <pre> in the markup is refused", cut("<pre>\n  x</pre>") === null);
ok("styles", cut(`<style>\n  a b/* x */ {c: "/* d */"} /* e */\n\n  f/**/g{}\n</style>`) === `<style>\na b {c: "/* d */"}\nf/**/g{}\n</style>`);
let named = ""; try { execFileSync("python3", [join(DIR, "../tools/page_files.py")], {stdio: "pipe"}); } catch (e) { named = String(e.stderr); }
ok("web/timer/ is loaded by the name of what is in it", !named, named);
rmSync(tmp, {recursive: true});
console.log(failed ? `${failed} failed` : "The cut page is the same page");
process.exit(failed ? 1 : 0);
