// tools/pages.mjs against a made-up GitHub: a bare repository, a `gh` that knows Pages on and off, and an address that serves the branch.
//   node --test test/publish.mjs
import assert from "node:assert/strict";
import { execFileSync, spawnSync } from "node:child_process";
import { cpSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { after, test } from "node:test";
import { PAGES } from "../tools/pages-files.mjs";

const top = mkdtempSync(join(tmpdir(), "publish-")), cloud = new URL("..", import.meta.url).pathname, work = join(top, "work"), hub = join(top, "hub.git"), bin = join(top, "bin"), state = join(top, "pages");
after(() => rmSync(top, {recursive: true, force: true}));
const env = {...process.env, PATH: `${bin}:${process.env.PATH}`, HUB: hub, NODE_OPTIONS: `--import=${join(top, "net.mjs")}`, GIT_CONFIG_GLOBAL: join(top, "config"), GIT_CONFIG_NOSYSTEM: "1"};
const git = (dir, ...a) => execFileSync("git", ["-C", dir, ...a], {encoding: "utf8", env}).trim();
mkdirSync(bin); for (const d of ["return", "pack", "site", "tools"]) cpSync(join(cloud, d), join(work, "cloud", d), {recursive: true});
const front = join(work, "cloud/return/site/index.html"), named = readFileSync(front, "utf8").replaceAll("[NAME]", "Somebody").replaceAll("[ADDRESS]", "somebody@example.com"); writeFileSync(front, named);
writeFileSync(env.GIT_CONFIG_GLOBAL, `[user]\nname = Somebody\nemail = somebody@example.com\n[url "${hub}"]\ninsteadOf = https://github.com/liltaket/c5-laptimer\n`);
writeFileSync(join(bin, "node"), "#!/bin/sh\nexit ${TEST_FAILS:-0}\n", {mode: 0o755});   // the browser test, which has its own turn
writeFileSync(join(bin, "gh"), `#!/bin/sh
case "$*" in
  "api repos/liltaket/c5-laptimer/pages") [ -f ${state} ] && cat ${state} || { echo "gh: Not Found (HTTP 404)" >&2; exit 1; } ;;
  *"--method POST repos/liltaket/c5-laptimer/pages -f build_type=legacy -f source[branch]=gh-pages -f source[path]=/") echo '{"build_type":"legacy","source":{"branch":"gh-pages","path":"/"},"https_enforced":true}' > ${state} ;;
  *"--method DELETE repos/liltaket/c5-laptimer/pages") rm ${state} ;;
  *) echo "gh does not know: $*" >&2; exit 1 ;;
esac
`, {mode: 0o755});
writeFileSync(join(top, "net.mjs"), `import { spawnSync } from "node:child_process"; import { existsSync } from "node:fs";
globalThis.fetch = async url => { const path = String(url).replace("https://liltaket.github.io/c5-laptimer/", "").replace(/\\/$/, "/index.html"), r = spawnSync("git", ["-C", process.env.HUB, "cat-file", "blob", "gh-pages:" + path]); return new Response(r.stdout, {status: existsSync(${JSON.stringify(state)}) && r.status === 0 ? 200 : 404}); };
`);
execFileSync("git", ["init", "-q", "--bare", hub], {env}); git(work, "init", "-q"); git(work, "add", "-A"); git(work, "commit", "-qm", "One");

const use = (page, args, more = {}) => { const r = spawnSync(process.execPath, ["tools/pages.mjs", ...page, ...args], {cwd: join(work, "cloud"), encoding: "utf8", env: {...env, ...more}}); return {...r, all: r.stdout + r.stderr}; }, tool = (args, more) => use(["return"], args, more), pack = (args, more) => use(["pack"], args, more);
const branch = () => spawnSync("git", ["-C", hub, "rev-parse", "-q", "--verify", "refs/heads/gh-pages"], {encoding: "utf8"}).stdout.trim(), on = () => tool(["--remove", "--dry-run"]).stdout.includes("on, from gh-pages/");
const files = () => git(hub, "ls-tree", "-r", "--name-only", "gh-pages").split("\n"), OURS = [".nojekyll", "return/index.html", "return/return.css", "return/return.js"];

test("nothing happens without a word, with --dry-run, with a failed test or with work that is not committed", () => {
  for (const page of [[], ["site"], ["constructor"], ["return", "pack"]]) assert.equal(use(page, ["--publish"]).status, 1); assert.equal(tool([]).status, 1); assert.equal(tool(["--publish", "--remove"]).status, 1); assert.match(tool(["--remove"]).all, /nothing to remove/);
  const r = tool(["--publish", "--dry-run"]); assert.equal(r.status, 0, r.all); assert.match(r.stdout, /not done/);
  assert.equal(tool(["--publish"], {TEST_FAILS: "1"}).status, 1);
  writeFileSync(join(work, "cloud/more.txt"), "x"); assert.match(tool(["--publish"]).all, /Commit first/); rmSync(join(work, "cloud/more.txt"));
  assert.equal(branch(), ""); assert.ok(!on());
});
test("a page that does not say who runs it, or where to write to them, is not put out", () => {
  for (const [is, left] of [["Somebody", "[NAME]"], ["somebody@example.com", "[ADDRESS]"]]) {
    assert.ok(named.includes(is)); writeFileSync(front, named.replace(is, left)); git(work, "commit", "-qam", "Left");   // one of its places is enough
    for (const a of [["--publish"], ["--publish", "--dry-run"]]) { const r = tool(a); assert.equal(r.status, 1); assert.ok(r.all.includes(`still says ${left}`), r.all); }
    git(work, "reset", "-q", "--hard", "HEAD^");
  }
  assert.equal(branch(), ""); assert.ok(!on());
});
test("the first time: only the served files, in a history of their own, and Pages is turned on", () => {
  const r = tool(["--publish"]); assert.equal(r.status, 0, r.all); assert.deepEqual(files(), OURS); assert.ok(on()); assert.equal(git(hub, "rev-list", "--count", "--all"), "1");
  assert.equal(git(hub, "rev-parse", "gh-pages:return"), git(work, "rev-parse", "HEAD:cloud/return/site")); const at = branch(); assert.equal(tool(["--publish"]).status, 0); assert.equal(branch(), at);   // the same files again: no new commit
});
test("a front page beside it is left alone, by a new version and by --remove", () => {
  const other = join(top, "other"); execFileSync("git", ["clone", "-q", "-b", "gh-pages", hub, other], {env}); writeFileSync(join(other, "index.html"), "Front"); git(other, "add", "-A"); git(other, "commit", "-qm", "Front"); git(other, "push", "-q", "origin", "gh-pages");
  writeFileSync(join(work, "cloud/return/site/return.css"), "body{}"); git(work, "commit", "-qam", "Two");
  let r = tool(["--publish"]); assert.equal(r.status, 0, r.all); assert.deepEqual(files(), [".nojekyll", "index.html", ...OURS.slice(1)]); assert.equal(git(hub, "show", "gh-pages:return/return.css"), "body{}");
  r = tool(["--remove"]); assert.equal(r.status, 0, r.all); assert.deepEqual(files(), [".nojekyll", "index.html"]); assert.ok(on());
  git(other, "pull", "-q"); git(other, "rm", "-q", "index.html"); git(other, "commit", "-qm", "None"); git(other, "push", "-q", "origin", "gh-pages");
});
test("the pack report comes and goes beside the way back, which stays as it is to the byte", () => {
  let r = tool(["--publish"]); assert.equal(r.status, 0, r.all); const was = git(hub, "rev-parse", "gh-pages:return"), at = branch();
  r = pack(["--publish"], {TEST_FAILS: "1"}); assert.equal(r.status, 1); assert.equal(branch(), at);
  r = pack(["--publish"]); assert.equal(r.status, 0, r.all); assert.equal(git(hub, "rev-parse", "gh-pages^"), at); assert.equal(git(hub, "rev-parse", "gh-pages:return"), was);
  assert.deepEqual(files(), [".nojekyll", "pack/dom.js", "pack/fonts/LICENSE.txt", "pack/fonts/geist.woff2", "pack/index.html", "pack/pack.js", "pack/report.js", "pack/style.css", ...OURS.slice(1)]);
  for (const [name, file] of Object.entries(PAGES.pack.files)) assert.equal(git(hub, "rev-parse", `gh-pages:pack/${name}`), git(work, "rev-parse", `HEAD:cloud/${file}`), name);
  const all = branch(); assert.equal(pack(["--publish"]).status, 0); assert.equal(branch(), all);   // the same files again: no new commit
  r = pack(["--remove"]); assert.equal(r.status, 0, r.all); assert.deepEqual(files(), OURS); assert.equal(git(hub, "rev-parse", "gh-pages:return"), was); assert.ok(on()); assert.match(pack(["--remove"]).all, /nothing to remove/);
});
test("with nothing else there, --remove takes the branch too and turns Pages off", () => {
  let r = tool(["--publish"]); assert.equal(r.status, 0, r.all); assert.deepEqual(files(), OURS);
  r = tool(["--remove"]); assert.equal(r.status, 0, r.all); assert.equal(branch(), ""); assert.ok(!on());
});
test("Pages from anywhere else is not touched", () => {
  writeFileSync(state, JSON.stringify({build_type: "workflow", source: {branch: "main", path: "/"}, https_enforced: true}));
  for (const a of ["--publish", "--remove"]) { const r = tool([a]); assert.equal(r.status, 1); assert.match(r.all, /does not come from gh-pages/); } assert.equal(branch(), ""); rmSync(state);
});
