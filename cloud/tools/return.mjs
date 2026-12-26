// The way back from Spotify (return/): a Worker of its own with files only, in the account of ~/.config/c5-laptimer/cloud.json. It
// touches no other server there, and the address is c5-laptimer-return.<the account's subdomain>.workers.dev.
//   node tools/return.mjs <account id>             try it here, deploy this commit, and compare what the address serves with it
//   node tools/return.mjs <account id> --remove    the Worker and its address go. Nothing is stored there, so nothing is lost
// --dry-run: changes nothing. Needs `npx wrangler login`.
import { execFileSync, spawnSync } from "node:child_process";
import { mkdtempSync, readFileSync, rmSync } from "node:fs";
import { homedir, tmpdir } from "node:os";
import { join } from "node:path";

const say = text => { console.error(text); process.exit(1); }, here = new URL("..", import.meta.url).pathname, bin = join(here, "node_modules/.bin/wrangler");
const [account = "", ...options] = process.argv.slice(2), dry = options.includes("--dry-run"), remove = options.includes("--remove");
if (!/^[0-9a-f]{32}$/.test(account) || options.some(o => !["--dry-run", "--remove"].includes(o))) say("node tools/return.mjs <account id> [--remove] [--dry-run]");
const file = join(homedir(), ".config/c5-laptimer/cloud.json"); let home;
try { home = JSON.parse(readFileSync(file, "utf8")); } catch (e) { say(`Which account is meant must be in ${file} first: ${e.message}`); }
if (account !== home.account) say(`Account ${account} is not the one in ${file} (${home.name}). Nothing was done.`);
const under = /^[a-z0-9-]+\.([a-z0-9-]+\.workers\.dev)$/.exec(home.address)?.[1]; if (!under) say(`The address in ${file} is not at workers.dev. Nothing was done.`);
const worker = "c5-laptimer-return", site = `https://${worker}.${under}`, OURS = "The way back, commit ";

const out = mkdtempSync(join(tmpdir(), "return-")); process.on("exit", () => rmSync(out, {recursive: true, force: true}));
const env = {...process.env, CI: "false", CLOUDFLARE_ACCOUNT_ID: account}, git = (...a) => execFileSync("git", ["-C", here, ...a], {encoding: "utf8"}).trim();
const run = (cmd, a, cwd = out) => { console.log(`\n$ ${cmd === bin ? "wrangler" : cmd} ${a.join(" ")}`); const r = spawnSync(cmd, a, {cwd, env, stdio: ["ignore", "inherit", "inherit"]}); if (r.status !== 0) say(`\nStopped: ${cmd} ${a[0]} failed (${r.error?.message ?? r.status ?? r.signal}).`); };
/** What Cloudflare says. null: there is no such server. */
function ask(...a) {
  const r = spawnSync(bin, a, {cwd: out, env, encoding: "utf8"}); if (r.status === 0) return JSON.parse(r.stdout);
  if (/code: (10007|10090)/.test(r.stdout + r.stderr)) return null;
  return say(`Cloudflare did not answer wrangler ${a.join(" ")}:\n${r.stderr || r.stdout}\nNothing was done.`);
}
const seen = ask("whoami", "--json").accounts?.find(a => a.id === account);
if (seen?.name !== home.name) say(`Account ${account} is called "${seen?.name}", not "${home.name}" as in ${file}. Nothing was done.`);
const now = ask("deployments", "list", "--json", "--name", worker)?.at(-1), message = now?.annotations?.["workers/message"] ?? "";
console.log(`Account: ${seen.name} (${account})\nServer:  ${worker}\nRuns:    ${now ? message || "something without a name" : "nothing yet"}`);
if (now && !message.startsWith(OURS)) say(`The ${worker} there was not put there by this command. Nothing was done.`);

const wait = async (what, right) => { for (let n = 0, until = Date.now() + 600_000; n < 3;) { n = await right().catch(() => false) ? n + 1 : 0; if (Date.now() > until) say(`${site}: ${what} is not so after ten minutes. Look in Cloudflare's dashboard.`); if (n < 3) await new Promise(r => setTimeout(r, n ? 1000 : 3000)); } };
const get = path => fetch(site + path, {signal: AbortSignal.timeout(10000), cache: "no-store"});
if (remove) {
  if (!now) say("There is nothing to remove.");
  run(bin, ["delete", worker, ...(dry ? ["--dry-run"] : [])]);
  if (!dry) { await wait("nobody there", async () => (await get("/return.js")).status === 404); console.log(`\nNobody is at ${site} any more.`); }
} else {
  if (git("status", "--porcelain", "--", ".")) say("Commit first: what runs must be what a commit says.");
  const commit = git("rev-parse", "--short=12", "HEAD"); run("node", ["test/return.mjs"], here);
  execFileSync("git", ["-C", git("rev-parse", "--show-toplevel"), "archive", "--output", join(out, "return.tar"), `${commit}:${git("rev-parse", "--show-prefix")}return`]); execFileSync("tar", ["-xf", "return.tar"], {cwd: out});
  run(bin, ["deploy", "--config", "wrangler.jsonc", "--strict", "--tag", commit, "--message", OURS + commit, ...(dry ? ["--dry-run"] : [])]);
  if (!dry) {
    const files = [["/", "index.html"], ["/return.js", "return.js"], ["/return.css", "return.css"]].map(([path, name]) => [path, readFileSync(join(out, "site", name), "utf8")]);
    const policy = /Content-Security-Policy: (.+)/.exec(readFileSync(join(out, "site/_headers"), "utf8"))[1];
    await wait(`commit ${commit}`, async () => { for (const [path, text] of files) { const r = await get(path); if (!r.ok || r.headers.get("content-security-policy") !== policy || await r.text() !== text) return false; } return true; });
    console.log(`\n${site}/ serves commit ${commit}.`);
  }
}
