// The way back from Spotify (return/site/) on GitHub Pages, in the folder return/ of the branch gh-pages. That branch has a history of
// its own, and whatever else lies on it is left alone.
//   node tools/return.mjs --publish    try it here, put this commit's files there, and compare what the address serves with them
//   node tools/return.mjs --remove     the page goes. If nothing else is on the branch, the branch goes and Pages is turned off
// --dry-run: changes nothing on GitHub. Needs `gh auth login`.
import { execFileSync, spawnSync } from "node:child_process";

const REPO = "liltaket/c5-laptimer", BRANCH = "gh-pages", SITE = "https://liltaket.github.io/c5-laptimer/return/", KEEP = ".nojekyll";
const say = text => { console.error(text); process.exit(1); }, here = new URL("..", import.meta.url).pathname, args = process.argv.slice(2);
const dry = args.includes("--dry-run"), what = args.filter(a => a !== "--dry-run").join(" ");
if (!["--publish", "--remove"].includes(what)) say("node tools/return.mjs --publish | --remove [--dry-run]");
const call = (cmd, a, input) => execFileSync(cmd, a, {cwd: here, encoding: "utf8", input, stdio: ["pipe", "pipe", "inherit"]}).trim(), git = (...a) => call("git", a);
const shown = (cmd, ...a) => { console.log(`\n$ ${cmd} ${a.join(" ")}`); if (dry) return console.log("(not done)"); const r = spawnSync(cmd, a, {cwd: here, stdio: ["ignore", "inherit", "inherit"]}); if (r.status !== 0) say(`\nStopped: ${cmd} ${a[0]} failed (${r.error?.message ?? r.status ?? r.signal}).`); };
/** What GitHub says of Pages here. null: it is off. */
function pages() {
  const r = spawnSync("gh", ["api", `repos/${REPO}/pages`], {encoding: "utf8"}); if (r.status === 0) return JSON.parse(r.stdout);
  return /HTTP 404/.test(r.stderr) ? null : say(`GitHub did not answer: ${r.stderr || r.error?.message}\nNothing was done.`);
}
const url = `https://github.com/${REPO}`, tip = git("ls-remote", url, `refs/heads/${BRANCH}`).split("\t")[0];
if (tip) git("fetch", "--quiet", "--no-tags", url, tip);
const now = pages(), has = tip ? git("ls-tree", "--full-tree", tip).split("\n") : [], others = has.filter(l => ![KEEP, "return"].includes(l.split("\t")[1])), there = has.find(l => l.endsWith("\treturn"));
console.log(`Address: ${SITE}\nBranch:  ${tip ? `${BRANCH} at ${tip.slice(0, 12)}, with ${has.map(l => l.split("\t")[1]).join(", ")}` : `no ${BRANCH} yet`}\nPages:   ${now ? `on, from ${now.source?.branch}${now.source?.path}` : "off"}`);
if (now && (now.build_type !== "legacy" || now.source.branch !== BRANCH || now.source.path !== "/")) say(`Pages does not come from ${BRANCH}/. Nothing was done.`);

const get = async path => fetch(new URL(path, SITE), {signal: AbortSignal.timeout(10000), cache: "no-store"});
/** GitHub's own copies live for ten minutes. */
const wait = async (text, right) => { for (let n = 0, until = Date.now() + 1200_000; n < 3;) { n = await right().catch(() => false) ? n + 1 : 0; if (Date.now() > until) say(`${SITE}: ${text} is not so after twenty minutes. Look at Settings, Pages on GitHub.`); if (n < 3) await new Promise(r => setTimeout(r, n ? 1000 : 5000)); } };
/** A commit on the branch with these lines in its top folder. The push takes it only if the branch is still where it was. */
const put = (lines, message) => { const c = git("commit-tree", call("git", ["mktree"], lines.join("\n") + "\n"), ...(tip ? ["-p", tip] : []), "-m", message); shown("git", "push", `--force-with-lease=refs/heads/${BRANCH}:${tip}`, url, `${c}:refs/heads/${BRANCH}`); return c; };

if (what === "--remove") {
  if (!there) say("There is nothing to remove.");
  if (others.length) put(has.filter(l => l !== there), "Remove the page that brings people back from Spotify");
  else { if (now) shown("gh", "api", "--method", "DELETE", `repos/${REPO}/pages`); shown("git", "push", `--force-with-lease=refs/heads/${BRANCH}:${tip}`, url, `:refs/heads/${BRANCH}`); }
  if (!dry) { await wait("nobody there", async () => (await get("return.js")).status === 404 && (await get("")).status === 404); console.log(`\nNobody is at ${SITE} any more.`); }
} else {
  if (git("status", "--porcelain", "--", ".")) say("Commit first: what is put out must be what a commit says.");
  const commit = git("rev-parse", "--short=12", "HEAD"), tree = git("rev-parse", `${commit}:${git("rev-parse", "--show-prefix")}return/site`), files = git("ls-tree", "--full-tree", "--name-only", tree).split("\n");
  const test = spawnSync("node", ["test/return.mjs"], {cwd: here, stdio: ["ignore", "inherit", "inherit"]}); if (test.status !== 0) say("\nStopped: the test failed. Nothing was done.");
  if (there?.includes(tree)) console.log(`\nThe branch has the files of ${commit} already.`);
  else { const c = put([`100644 blob ${call("git", ["hash-object", "-w", "--stdin"], "")}\t${KEEP}`, `040000 tree ${tree}\treturn`, ...others], "Put out the page that brings people back from Spotify"); console.log(`\nOn the branch, as ${c.slice(0, 12)}:\n${git("ls-tree", "--full-tree", "-r", c)}`); }
  if (!now) shown("gh", "api", "--silent", "--method", "POST", `repos/${REPO}/pages`, "-f", "build_type=legacy", "-f", `source[branch]=${BRANCH}`, "-f", "source[path]=/");
  if (!dry) {
    const as = files.map(f => [f === "index.html" ? "" : f, execFileSync("git", ["cat-file", "blob", `${tree}:${f}`], {cwd: here})]);
    await wait(`commit ${commit}`, async () => { for (const [path, bytes] of as) { const r = await get(path); if (!r.ok || !Buffer.from(await r.arrayBuffer()).equals(bytes)) return false; } return true; });
    if (!pages()?.https_enforced) say(`${SITE} serves commit ${commit}, but http is not sent on to https. Tick Enforce HTTPS under Settings, Pages.`);
    console.log(`\n${SITE} serves commit ${commit}.`);
  }
}
