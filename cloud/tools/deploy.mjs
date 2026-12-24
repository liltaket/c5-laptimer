// Everything that touches the server at Cloudflare goes through here, so that it can only reach the one account it lives in.
//   node tools/deploy.mjs <account id>             check, deploy this commit, open, try the address
//   node tools/deploy.mjs <account id> --close     the commit that runs answers nothing more; everything stays stored
//   node tools/deploy.mjs <account id> --back      the commit that ran before; a closed server stays closed
//   node tools/deploy.mjs <account id> --remove    the server and everything stored, for good
// --dry-run: changes nothing. Needs `npx wrangler login` (or CLOUDFLARE_API_TOKEN), and which account and address are meant,
// in ~/.config/c5-laptimer/cloud.json, written by hand: {"account": "<id>", "name": "<the account's name>", "address": "<host name>"}
import { execFileSync, spawn, spawnSync } from "node:child_process";
import { randomBytes } from "node:crypto";
import { existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, symlinkSync, writeFileSync } from "node:fs";
import { homedir, tmpdir } from "node:os";
import { join } from "node:path";
import { createInterface } from "node:readline/promises";

const say = text => { console.error(text); process.exit(1); }, here = new URL("..", import.meta.url).pathname, bin = join(here, "node_modules/.bin/wrangler");
const [account = "", ...options] = process.argv.slice(2), acts = options.filter(o => o !== "--dry-run"), dry = acts.length < options.length, act = acts[0] ?? "--deploy";
if (!/^[0-9a-f]{32}$/.test(account)) say("Which account? node tools/deploy.mjs <account id>");
if (acts.length > 1 || !["--deploy", "--close", "--back", "--remove"].includes(act)) say(`Not understood: ${acts.join(" ")}`);

const file = join(homedir(), ".config/c5-laptimer/cloud.json"); let home;
try { home = JSON.parse(readFileSync(file, "utf8")); } catch (e) { say(`Which account and address are meant must be in ${file} first: ${e.message}`); }
const {name, address} = home, worker = /"name": "([^"]+)"/.exec(readFileSync(join(here, "wrangler.jsonc"), "utf8"))?.[1];
if (!name || !/^[a-z0-9-]+(\.[a-z0-9-]+)+$/.test(address)) say(`${file} lacks the account's name or the address.`);
if (account !== home.account) say(`Account ${account} is not the one in ${file} (${name}). Nothing was done.`);
const free = address.endsWith(".workers.dev");
if (free && !(address.startsWith(`${worker}.`) && address.split(".").length === 4)) say(`${address} cannot be this server's: at workers.dev it is ${worker}.<the account's subdomain>.workers.dev.`);
// Where wrangler thinks that nobody is there, it answers its own questions with yes: whether everything stored may go, or a domain be
// taken from another server. That is when either end is not a terminal (`| tee` is enough), or CI is set: see `env`.
if (!(process.stdin.isTTY && process.stdout.isTTY) && !dry && (!free || act === "--back" || act === "--remove")) say(`Only by hand, in a terminal and with the output shown there: ${act === "--remove" || act === "--back" ? act : `a deploy to ${address}`} asks first. Nothing was done.`);

const out = mkdtempSync(join(tmpdir(), "deploy-")), wrote = join(out, "wrangler.ndjson");
// Whatever ends this, nothing is left in there, and first of all not the secret of a first deploy, which lies there while wrangler
// reads it. Wrangler writes there too, so it has to stop before the folder goes; it passes SIGTERM on to the process that does the work.
const secrets = join(out, "secrets.json"), away = () => rmSync(secrets, {force: true}); let kid, stopped;
process.on("exit", () => { away(); rmSync(out, {recursive: true, force: true, maxRetries: 5}); });
const halted = () => say(`\nStopped by ${stopped}. What runs there now: look before you go on.`);
for (const s of ["SIGINT", "SIGTERM", "SIGHUP"]) process.on(s, () => { away(); if (!kid || stopped) { stopped ??= s; halted(); } stopped = s; kid.kill(); });   // a second one does not wait
const env = {...process.env, CI: "false", CLOUDFLARE_ACCOUNT_ID: account, WRANGLER_OUTPUT_FILE_PATH: wrote};
const run = async (cmd, a, cwd) => {
  console.log(`\n$ ${cmd === bin ? "wrangler" : cmd} ${a.join(" ")}`); kid = spawn(cmd, a, {cwd, env, stdio: "inherit"});
  const how = await new Promise(ok => { kid.on("error", e => ok(e.message)); kid.on("exit", (code, signal) => ok(code ?? signal)); }); kid = undefined; if (stopped) halted(); if (how !== 0) say(`\nStopped: ${cmd} ${a[0]} failed (${how}).`);
};
const git = (...a) => execFileSync("git", ["-C", here, ...a], {encoding: "utf8"}).trim();
/** What Cloudflare says. null: there is no such server. */
function ask(...a) {
  const r = spawnSync(bin, a, {cwd: out, env, encoding: "utf8"}); if (r.status === 0) return JSON.parse(r.stdout);
  if (/code: (10007|10090)/.test(r.stdout + r.stderr)) return null;
  return say(`Cloudflare did not answer wrangler ${a.join(" ")}:\n${r.stderr || r.stdout}\nLog in with npx wrangler login. Nothing was done.`);
}

// The id says nothing to a person, so Cloudflare is asked for its name too.
const seen = ask("whoami", "--json").accounts?.find(a => a.id === account);
if (!seen) say(`This login has no account ${account}. Nothing was done.`);
if (seen.name !== name) say(`Account ${account} is called "${seen.name}", not "${name}" as in ${file}. Nothing was done.`);
console.log(`Account: ${seen.name} (${account})\nAddress: https://${address}\nServer:  ${worker}\n${dry ? "Dry run: nothing is changed." : `Now:     ${act.slice(2)}`}`);

const sure = async () => { const line = createInterface({input: process.stdin, output: process.stdout}), yes = await line.question("Go on? (y/N) "); line.close(); if (!/^y(es)?$/i.test(yes.trim())) say("Nothing was done."); };

/** Which commits have run, the one that runs first, each with whether it was closed: as Cloudflare has them, for the server itself may be silent. */
function* ran() {
  for (const d of (ask("deployments", "list", "--json", "--name", worker) ?? []).reverse()) {
    const all = ask("versions", "view", d.versions[0].version_id, "--json", "--name", worker)?.resources?.bindings ?? [], is = what => all.find(b => b.name === what)?.text ?? "";
    yield {commit: is("COMMIT"), closed: is("CLOSED") !== ""};
  }
}
const state = async () => { try { const r = await fetch(`https://${address}/api/state`, {signal: AbortSignal.timeout(10000)}), d = await r.json(); return r.ok && typeof d.state === "string" ? `${d.state}, commit ${d.commit || "unknown"}` : `answering ${r.status}`; } catch { return "not answering"; } };

/** Deploys a commit as Git has it, whatever lies in this folder, and waits until the address answers with that very commit. */
async function ship(commit, {closed, first = false}) {
  try { git("cat-file", "-e", `${commit}^{commit}`); } catch { say(`Commit ${commit || "unknown"} runs there and is not in this repository. Fetch it first. Nothing was done.`); }
  const dir = join(out, "server"), pack = join(out, "server.tar"); mkdirSync(dir);
  execFileSync("git", ["-C", git("rev-parse", "--show-toplevel"), "archive", "--output", pack, `${commit}:${git("rev-parse", "--show-prefix").replace(/\/$/, "")}`]); execFileSync("tar", ["-xf", pack, "-C", dir]);
  const lock = d => readFileSync(join(d, "package-lock.json"), "utf8");
  if (existsSync(join(here, "node_modules")) && lock(dir) === lock(here)) symlinkSync(join(here, "node_modules"), join(dir, "node_modules")); else await run("npm", ["ci"], dir);
  // Without this file a bare `wrangler deploy` gives the server no address. The one at workers.dev stays when another is added:
  // links and recovery links to it are out there.
  const settings = readFileSync(join(dir, "wrangler.jsonc"), "utf8"), live = settings.replace(`"workers_dev": false`, `"workers_dev": true`); if (live === settings) say("wrangler.jsonc has no \"workers_dev\": false to turn on.");
  writeFileSync(join(dir, "wrangler.live.jsonc"), live);
  // Made up here the first time, and never shown or kept: Cloudflare has the only copy.
  if (first) writeFileSync(secrets, JSON.stringify({CODES: randomBytes(32).toString("base64url")}), {mode: 0o600});
  await run(bin, ["deploy", "--config", "wrangler.live.jsonc", "--strict", "--tag", commit, "--message", `${closed ? "Closed, commit" : "Commit"} ${commit}`, "--var", `COMMIT:${commit}`, ...(closed ? ["--var", "CLOSED:1"] : []), ...(first ? ["--secrets-file", secrets] : []), ...(free ? [] : ["--domain", address]), ...(dry ? ["--dry-run"] : [])], dir);
  away(); if (dry) return;
  const targets = readFileSync(wrote, "utf8").trim().split("\n").map(l => JSON.parse(l)).find(l => l.type === "deploy")?.targets ?? [];
  if (!targets.some(t => t.includes(address))) say(`The server is at ${targets.filter(t => !t.startsWith("schedule")).join(", ") || "no address"}, not at ${address}. Correct ${file}.`);
  // A new address takes a while to get its certificate, and a new version to reach every place: three right answers in a row.
  const want = `${closed ? "closed" : "open"}, commit ${commit}`, until = Date.now() + 600_000; let right = 0, is;
  while (right < 3) { is = await state(); right = is === want ? right + 1 : 0; if (Date.now() > until) say(`https://${address} is ${is} after ten minutes, not ${want}.`); if (right < 3) await new Promise(r => setTimeout(r, right ? 1000 : 3000)); }
  console.log(`\nhttps://${address} is ${is}.`);
  if (!closed) await run("node", ["tools/live-check.mjs", `https://${address}`], dir);
}

const now = ran().next().value ?? null; console.log(now ? `Runs:    ${now.closed ? "closed" : "open"}, commit ${now.commit || "unknown"}` : "Runs:    nothing yet");
if (act === "--deploy") {
  if (git("status", "--porcelain", "--", ".")) say("Commit first: what runs must be what a commit says.");
  if (!dry) await run("npm", ["run", "check"], here);
  await ship(git("rev-parse", "--short=12", "HEAD"), {closed: false, first: !now});
} else if (!now) say(`There is no server to ${act.slice(2)}.`);
else if (act === "--close") await ship(now.commit, {closed: true});
else if (act === "--back") {
  const before = [...ran()].find(v => v.commit && v.commit !== now.commit); if (!before) say("No other commit has run lately. Nothing was done.");
  console.log(`\nBack to commit ${before.commit}, ${now.closed ? "closed" : "open"} as now.`);
  if (!dry) await sure();
  await ship(before.commit, {closed: now.closed});
} else {
  // Asked here too: nothing brings this back, and Enter is a yes to wrangler.
  if (!dry) { console.log("\nThe server and everything stored go, for good."); await sure(); }
  await run(bin, ["delete", worker, ...(dry ? ["--dry-run"] : [])], out);
}
