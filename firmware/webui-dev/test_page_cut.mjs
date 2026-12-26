// What tools/page_cut.py takes out of the page changes nothing in it: each script is read into the same program
// by a JavaScript parser (the one inside Node), the styles and the markup differ in spaces and comments only.
// What tools/page_short.py then does to the scripts' own names touches nothing that another file, the API, the browser's
// storage or the markup knows by name; that the page still works, test_callouts.mjs shows, which runs on what it makes.
//
//     node --expose-internals firmware/webui-dev/test_page_cut.mjs     (Node 22 or later, Python 3, requirements-build.txt)
import {execFileSync} from "node:child_process";
import {mkdtempSync, readFileSync, rmSync, writeFileSync} from "node:fs";
import {createRequire} from "node:module";
import {tmpdir} from "node:os";
import {join} from "node:path";

const {parse} = createRequire(import.meta.url)("internal/deps/acorn/acorn/dist/acorn");
const DIR = import.meta.dirname, tmp = mkdtempSync(join(tmpdir(), "pagecut-"));
process.on("exit", () => rmSync(tmp, {recursive: true}));
let failed = 0;
const ok = (what, good, more = "") => { console.log(good ? "ok   " : "FAIL ", what, good ? "" : more); if (!good) failed++; };
function cut(page, tool = "page_cut") {   // null: it refused
  writeFileSync(join(tmp, "in.html"), page);
  try { execFileSync("python3", [join(DIR, `../tools/${tool}.py`), join(tmp, "in.html"), join(tmp, "out.html")], {stdio: ["ignore", "ignore", "pipe"]}); } catch { return null; }
  return readFileSync(join(tmp, "out.html"), "utf8");
}
const program = js => JSON.stringify(parse(js, {ecmaVersion: "latest", sourceType: "script"}), (k, v) => k === "start" || k === "end" ? undefined : typeof v === "bigint" ? `${v}n` : v instanceof RegExp ? String(v) : v);
const parts = page => { const of = {script: [], style: []}; return {...of, markup: page.replace(/<(script|style)>([^]*?)<\/\1>/g, (_, kind, text) => { of[kind].push(text); return `<${kind}>`; })}; };
const plain = s => s.replace(/<!--[^]*?-->|\/\*[^]*?\*\//g, "").replace(/\s+/g, " ").trim();

execFileSync("python3", [join(DIR, "../tools/page_join.py"), join(tmp, "page.html")]);
const page = readFileSync(join(tmp, "page.html"), "utf8"), small = cut(page);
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

// What is known by name outside a script: its functions, what belongs to objects, and its texts (ids, stored keys, the API's fields).
function known(js) {
  const names = [], texts = [], functions = [], own = n => names.push(String(n.name ?? n.value));
  const go = (n, inside) => {   // inside a function: what is declared there is its own
    if (!n || typeof n !== "object") return;
    if (n.type === "MemberExpression" && !n.computed) own(n.property);
    if (/^(Property|PropertyDefinition|MethodDefinition)$/.test(n.type) && !n.computed) own(n.key);
    if (n.type === "Literal" && typeof n.value === "string") texts.push(n.value);
    if (n.type === "TemplateElement") texts.push(n.value.cooked);
    if (n.type === "FunctionDeclaration" && !inside) functions.push(n.id.name);
    Object.values(n).forEach(x => go(x, inside || /Function/.test(n.type)));
  };
  go(parse(js, {ecmaVersion: "latest"}).body, false); return JSON.stringify([names.sort(), texts.sort(), functions.sort()]);
}
const short = cut(page, "page_short"), c = short && parts(short);
ok("the names can be shortened", !!short);
if (short) {
  a.script.forEach((s, i) => ok(`script ${i + 1}: functions, properties and texts are as they were`, known(s) === known(c.script[i])));
  ok(`the names are shorter (${small.length} to ${short.length} characters)`, short.length < .9 * small.length);
  ok("the styles and the markup are only cut", c.markup === b.markup && c.style.join() === b.style.join());
  ok("the same bytes every time", cut(page, "page_short") === short);
}
const twice = cut("<script>{ const first = 1; function second(third) { return {first, third: third + 1}; } window.a = second(first); }</script>", "page_short");
ok("only names that the script alone knows", twice === "<script>{const e=1;function second(t){return{first:e,third:t+1}}window.a=second(e)}</script>", twice);
ok("a string that would end the script is refused", cut("<script>a = '<\\/script>';</script>", "page_short") === null);
// The live link's part stands in the page as cloud/page/ has it, where its own tests are.
const cloud = f => readFileSync(join(DIR, "../../cloud/page", f), "utf8"), view = cloud("view.js").match(/^function shareView\(\) \{\n[^]*?\n\}\n/m)[0];
ok("the live link's part is cloud/page/share.js and view.js", page.includes(cloud("share.js").replace(/^export /gm, "").trim()) && page.includes(view));
let named = ""; try { execFileSync("python3", [join(DIR, "../tools/page_files.py")], {stdio: "pipe"}); } catch (e) { named = String(e.stderr); }
ok("web/timer/ is loaded by the name of what is in it", !named, named);
// A word that a script puts on and takes off is on elements of many kinds. A rule for that word alone that also gives a shape,
// like .on{display:inline-flex} for something small, makes all the others small too. Such a thing needs a name of its own.
const text = a.script.join("\n"), states = new Set([...text.matchAll(/classList\.(?:toggle|add)\(([^)]*)/g)].flatMap(m => [...m[1].matchAll(/"([\w-]+)"/g)].map(x => x[1])));
for (const [, words] of [...text.matchAll(/class=[^>]*?>/g)].flatMap(m => [...m[0].matchAll(/[?:] "([\w -]+)"/g)])) words.split(" ").forEach(x => states.add(x));
for (const x of ["si", "ontv", "sure"]) states.delete(x);   // each a thing with this shape; the live link's button to erase is "sure" too, and is not shown yet
const SHAPE = /(^|[;\s])(display|(min-|max-)?(width|height)|position|padding|margin|white-space|overflow|opacity|visibility)\s*:/;
const shaped = [...a.style.join("\n").replace(/\/\*[^]*?\*\//g, "").matchAll(/([^{}]+)\{([^{}]*)\}/g)].flatMap(([, of, body]) => SHAPE.test(body) ? of.split(",").map(x => x.trim().match(/^\.([\w-]+)$/)?.[1]).filter(x => states.has(x)) : []);
ok("no word that is put on and taken off has a shape of its own in the styles", states.has("on") && states.has("open") && !shaped.length, shaped.join());
console.log(failed ? `${failed} failed` : "The page as the devices serve it is the same page");
process.exit(failed ? 1 : 0);
