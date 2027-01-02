// Our pages on GitHub Pages: each in its own folder of the branch gh-pages, with the files that tools/pages-files.mjs names. That branch
// has a history of its own, and whatever else lies on it is left alone.
//   node tools/pages.mjs return|pack --publish    try it here, put this commit's files there, and compare what the address serves with them
//   node tools/pages.mjs return|pack --remove     the page goes. If nothing else is on the branch, the branch goes and Pages is turned off
// --dry-run: changes nothing on GitHub. Needs `gh auth login`.
import { execFileSync, spawnSync } from "node:child_process";
import { PAGES } from "./pages-files.mjs";

const REPO = "liltaket/c5-laptimer", BRANCH = "gh-pages", KEEP = ".nojekyll";
const say = text => { console.error(text); process.exit(1); }, here = new URL("..", import.meta.url).pathname, args = process.argv.slice(2);
const dry = args.includes("--dry-run"), [folder, what, more] = args.filter(a => a !== "--dry-run"), page = Object.hasOwn(PAGES, folder ?? "") ? PAGES[folder] : null;
if (!page || !["--publish", "--remove"].includes(what) || more) say(`node tools/pages.mjs ${Object.keys(PAGES).join("|")} --publish | --remove [--dry-run]`);
const SITE = `https://liltaket.github.io/c5-laptimer/${folder}/`, names = Object.keys(page.files);
const call = (cmd, a, input) => execFileSync(cmd, a, {cwd: here, encoding: "utf8", input, stdio: ["pipe", "pipe", "inherit"]}).trim(), git = (...a) => call("git", a);
const shown = (cmd, ...a) => { console.log(`\n$ ${cmd} ${a.join(" ")}`); if (dry) return console.log("(not done)"); const r = spawnSync(cmd, a, {cwd: here, stdio: ["ignore", "inherit", "inherit"]}); if (r.status !== 0) say(`\nStopped: ${cmd} ${a[0]} failed (${r.error?.message ?? r.status ?? r.signal}).`); };
/** What GitHub says of Pages here. null: it is off. */
function pages() {
  const r = spawnSync("gh", ["api", `repos/${REPO}/pages`], {encoding: "utf8"}); if (r.status === 0) return JSON.parse(r.stdout);
  return /HTTP 404/.test(r.stderr) ? null : say(`GitHub did not answer: ${r.stderr || r.error?.message}\nNothing was done.`);
}
const url = `https://github.com/${REPO}`, tip = git("ls-remote", url, `refs/heads/${BRANCH}`).split("\t")[0];
if (tip) git("fetch", "--quiet", "--no-tags", url, tip);
const now = pages(), has = tip ? git("ls-tree", "--full-tree", tip).split("\n") : [], others = has.filter(l => ![KEEP, folder].includes(l.split("\t")[1])), there = has.find(l => l.endsWith(`\t${folder}`));
console.log(`Address: ${SITE}\nBranch:  ${tip ? `${BRANCH} at ${tip.slice(0, 12)}, with ${has.map(l => l.split("\t")[1]).join(", ")}` : `no ${BRANCH} yet`}\nPages:   ${now ? `on, from ${now.source?.branch}${now.source?.path}` : "off"}`);
if (now && (now.build_type !== "legacy" || now.source.branch !== BRANCH || now.source.path !== "/")) say(`Pages does not come from ${BRANCH}/. Nothing was done.`);

const get = async path => fetch(new URL(path, SITE), {signal: AbortSignal.timeout(10000), cache: "no-store"});
/** GitHub's own copies live for ten minutes. */
const wait = async (text, right) => { for (let n = 0, until = Date.now() + 1200_000; n < 3;) { n = await right().catch(() => false) ? n + 1 : 0; if (Date.now() > until) say(`${SITE}: ${text} is not so after twenty minutes. Look at Settings, Pages on GitHub.`); if (n < 3) await new Promise(r => setTimeout(r, n ? 1000 : 5000)); } };
/** A commit on the branch with these lines in its top folder. The push takes it only if the branch is still where it was. */
const put = (lines, message) => { const c = git("commit-tree", tree(lines), ...(tip ? ["-p", tip] : []), "-m", message); shown("git", "push", `--force-with-lease=refs/heads/${BRANCH}:${tip}`, url, `${c}:refs/heads/${BRANCH}`); return c; };
const tree = lines => call("git", ["mktree"], lines.join("\n") + "\n");
/** The tree of a folder from its files' blobs, `{path: blob}`, with the folders in it. */
function folderOf(blobs) {
  const inner = {}, lines = [];
  for (const [path, blob] of Object.entries(blobs)) { const [dir, ...rest] = path.split("/"); if (rest.length) (inner[dir] ??= {})[rest.join("/")] = blob; else lines.push(`100644 blob ${blob}\t${path}`); }
  return tree([...lines, ...Object.entries(inner).map(([dir, b]) => `040000 tree ${folderOf(b)}\t${dir}`)]);
}

if (what === "--remove") {
  if (!there) say("There is nothing to remove.");
  if (others.length) put(has.filter(l => l !== there), `Remove ${page.what}`);
  else { if (now) shown("gh", "api", "--method", "DELETE", `repos/${REPO}/pages`); shown("git", "push", `--force-with-lease=refs/heads/${BRANCH}:${tip}`, url, `:refs/heads/${BRANCH}`); }
  if (!dry) { await wait("nobody there", async () => { for (const n of ["", ...names]) if ((await get(n)).status !== 404) return false; return true; }); console.log(`\nNobody is at ${SITE} any more.`); }
} else {
  if (git("status", "--porcelain", "--", ".")) say("Commit first: what is put out must be what a commit says.");
  const commit = git("rev-parse", "--short=12", "HEAD"), prefix = git("rev-parse", "--show-prefix"), blobs = Object.fromEntries(names.map(n => [n, git("rev-parse", "--verify", `${commit}:${prefix}${page.files[n]}`)])), ours = folderOf(blobs);
  for (const n of names) { const left = /\[(NAME|ADDRESS)\]/.exec(git("cat-file", "blob", blobs[n]))?.[0]; if (left) say(`Stopped: ${page.files[n]} still says ${left}. Nothing was done.`); }   // who runs the page, and where to write to them
  const test = spawnSync("node", [page.test], {cwd: here, stdio: ["ignore", "inherit", "inherit"]}); if (test.status !== 0) say("\nStopped: the test failed. Nothing was done.");
  if (there?.includes(ours)) console.log(`\nThe branch has the files of ${commit} already.`);
  else { const c = put([`100644 blob ${call("git", ["hash-object", "-w", "--stdin"], "")}\t${KEEP}`, `040000 tree ${ours}\t${folder}`, ...others], `Put out ${page.what}`); console.log(`\nOn the branch, as ${c.slice(0, 12)}:\n${git("ls-tree", "--full-tree", "-r", c)}`); }
  if (!now) shown("gh", "api", "--silent", "--method", "POST", `repos/${REPO}/pages`, "-f", "build_type=legacy", "-f", `source[branch]=${BRANCH}`, "-f", "source[path]=/");
  if (!dry) {
    const as = names.map(n => [n === "index.html" ? "" : n, execFileSync("git", ["cat-file", "blob", blobs[n]], {cwd: here})]);
    await wait(`commit ${commit}`, async () => { for (const [path, bytes] of as) { const r = await get(path); if (!r.ok || !Buffer.from(await r.arrayBuffer()).equals(bytes)) return false; } return true; });
    if (!pages()?.https_enforced) say(`${SITE} serves commit ${commit}, but http is not sent on to https. Tick Enforce HTTPS under Settings, Pages.`);
    console.log(`\n${SITE} serves commit ${commit}.`);
  }
}
