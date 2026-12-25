// Everything that touches the server at Cloudflare goes through here, so that it can only reach the one account it lives in.
//   node tools/deploy.mjs <account id>             check, deploy this commit, open, try the address
//   node tools/deploy.mjs <account id> --off       the address goes, so nothing asked there counts any more; everything stays stored
//   node tools/deploy.mjs <account id> --close     the commit that runs answers nothing more, but is still asked; everything stays stored
//   node tools/deploy.mjs <account id> --back      the commit that ran before; a closed server stays closed
//   node tools/deploy.mjs <account id> --remove    the server and everything stored, for good
// --dry-run: changes nothing. Needs `npx wrangler login` (or CLOUDFLARE_API_TOKEN), and which account and address are meant,
// in ~/.config/c5-laptimer/cloud.json, written by hand: {"account": "<id>", "name": "<the account's name>", "address": "<host name>"}
// The code that opens a link is made up here, and written to ~/.config/c5-laptimer/opening-code and nowhere else. Without that file a
// deploy makes a new one, and the old one opens nothing more.
import { execFileSync, spawn, spawnSync } from "node:child_process";
import { randomBytes, randomInt } from "node:crypto";
import { existsSync, mkdirSync, mkdtempSync, readFileSync, renameSync, rmSync, symlinkSync, writeFileSync } from "node:fs";
import { homedir, tmpdir } from "node:os";
import { join } from "node:path";
import { createInterface } from "node:readline/promises";

const say = text => { console.error(text); process.exit(1); }, here = new URL("..", import.meta.url).pathname, bin = join(here, "node_modules/.bin/wrangler");
const [account = "", ...options] = process.argv.slice(2), acts = options.filter(o => o !== "--dry-run"), dry = acts.length < options.length, act = acts[0] ?? "--deploy";
if (!/^[0-9a-f]{32}$/.test(account)) say("Which account? node tools/deploy.mjs <account id>");
if (acts.length > 1 || !["--deploy", "--off", "--close", "--back", "--remove"].includes(act)) say(`Not understood: ${acts.join(" ")}`);

const file = join(homedir(), ".config/c5-laptimer/cloud.json"), codeFile = join(homedir(), ".config/c5-laptimer/opening-code"); let home;
try { home = JSON.parse(readFileSync(file, "utf8")); } catch (e) { say(`Which account and address are meant must be in ${file} first: ${e.message}`); }
const {name, address} = home, plainName = /"name": "([^"]+)"/.exec(readFileSync(join(here, "wrangler.jsonc"), "utf8"))?.[1];
if (!name || !/^[a-z0-9-]+(\.[a-z0-9-]+)+$/.test(address)) say(`${file} lacks the account's name or the address.`);
if (account !== home.account) say(`Account ${account} is not the one in ${file} (${name}). Nothing was done.`);
// At workers.dev the server's name is the first word of its address. With an ending of its own nobody can guess it from what is public here.
const free = address.endsWith(".workers.dev"), worker = free ? address.split(".")[0] : plainName;
if (free && !(new RegExp(`^${plainName}(-[a-z0-9]{6,20})?$`).test(worker) && address.split(".").length === 4)) say(`${address} cannot be this server's: at workers.dev it is ${plainName}-<any 6 to 20 letters and digits>.<the account's subdomain>.workers.dev.`);
if (act === "--off" && !free) say("--off is for an address at workers.dev. One of your own is turned off at Cloudflare; --close works everywhere.");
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
const front = async () => { try { return (await fetch(`https://${address}/`, {signal: AbortSignal.timeout(10000)})).ok; } catch { return false; } };
/** Whether Cloudflare itself says that nobody is at the address. Not reaching it is not that. */
const nobody = async () => { try { const r = await fetch(`https://${address}/api/state`, {signal: AbortSignal.timeout(10000)}), text = await r.text(); return r.status === 404 && !text.startsWith("{"); } catch { return false; } };
/** The code, in a form that can be read out and typed: no letters that look like others. */
const newCode = () => Array.from({length: 4}, () => Array.from({length: 4}, () => "23456789abcdefghjkmnpqrstuvwxyz"[randomInt(31)]).join("")).join("-");

/** Deploys a commit as Git has it, whatever lies in this folder, and waits until the address answers with that very commit. */
async function ship(commit, {closed, off = false, first = false}) {
  try { git("cat-file", "-e", `${commit}^{commit}`); } catch { say(`Commit ${commit || "unknown"} runs there and is not in this repository. Fetch it first. Nothing was done.`); }
  const dir = join(out, "server"), pack = join(out, "server.tar"); mkdirSync(dir);
  execFileSync("git", ["-C", git("rev-parse", "--show-toplevel"), "archive", "--output", pack, `${commit}:${git("rev-parse", "--show-prefix").replace(/\/$/, "")}`]); execFileSync("tar", ["-xf", pack, "-C", dir]);
  const lock = d => readFileSync(join(d, "package-lock.json"), "utf8");
  if (existsSync(join(here, "node_modules")) && lock(dir) === lock(here)) symlinkSync(join(here, "node_modules"), join(dir, "node_modules")); else await run("npm", ["ci"], dir);
  // Without this file a bare `wrangler deploy` gives the server no address. The one at workers.dev stays when another is added:
  // links and recovery links to it are out there.
  const settings = readFileSync(join(dir, "wrangler.jsonc"), "utf8"), live = settings.replace(`"workers_dev": false`, `"workers_dev": true`); if (live === settings) say("wrangler.jsonc has no \"workers_dev\": false to turn on.");
  writeFileSync(join(dir, "wrangler.live.jsonc"), off ? settings : live);
  // CODES is made up here the first time, and never shown or kept: Cloudflare has the only copy. The code that opens a link is kept
  // in its file, once the server has it.
  const code = act === "--deploy" && (first || !existsSync(codeFile)) ? newCode() : "", made = first || !!code;
  if (made) writeFileSync(secrets, JSON.stringify({...(first ? {CODES: randomBytes(32).toString("base64url")} : {}), ...(code ? {OPENING: code} : {})}), {mode: 0o600});
  await run(bin, ["deploy", "--config", "wrangler.live.jsonc", "--name", worker, "--strict", "--tag", commit, "--message", `${off ? "Off, commit" : closed ? "Closed, commit" : "Commit"} ${commit}`, "--var", `COMMIT:${commit}`, ...(closed ? ["--var", "CLOSED:1"] : []), ...(made ? ["--secrets-file", secrets] : []), ...(free ? [] : ["--domain", address]), ...(dry ? ["--dry-run"] : [])], dir);
  away(); if (dry) return;
  if (code) { const next = `${codeFile}.new`; rmSync(next, {force: true}); writeFileSync(next, `https://${address}/#${code}\n`, {mode: 0o600, flag: "wx"}); renameSync(next, codeFile); console.log(`\nThe code that opens a link is new. It is in ${codeFile}, for its owner only.`); }
  if (off) {
    const until = Date.now() + 600_000; for (let right = 0; right < 3;) { right = await nobody() ? right + 1 : 0; if (Date.now() > until) say(`https://${address} still answers, or was not reached, after ten minutes. Look in Cloudflare's dashboard: Workers, ${worker}, Domains.`); if (right < 3) await new Promise(r => setTimeout(r, right ? 1000 : 3000)); }
    return console.log(`\nNobody is at https://${address} any more. Everything stays stored; deploy again to open.`);
  }
  const targets = readFileSync(wrote, "utf8").trim().split("\n").map(l => JSON.parse(l)).find(l => l.type === "deploy")?.targets ?? [];
  if (!targets.some(t => t.includes(address))) say(`The server is at ${targets.filter(t => !t.startsWith("schedule")).join(", ") || "no address"}, not at ${address}. Correct ${file}.`);
  // A new address takes a while to get its certificate, and a new version and its pages to reach every place: three right answers in a row.
  const want = `${closed ? "closed" : "open"}, commit ${commit}`, until = Date.now() + 600_000; let right = 0, is;
  while (right < 3) { is = await state(); const pages = await front(); right = is === want && pages ? right + 1 : 0; if (Date.now() > until) say(`https://${address} is ${is}${pages ? "" : ", without its pages,"} after ten minutes, not ${want}.`); if (right < 3) await new Promise(r => setTimeout(r, right ? 1000 : 3000)); }
  console.log(`\nhttps://${address} is ${is}.`);
  if (!closed) await run("node", ["tools/live-check.mjs", `https://${address}`, "--code-file", codeFile], dir);
}

const now = ran().next().value ?? null; console.log(now ? `Runs:    ${now.closed ? "closed" : "open"}, commit ${now.commit || "unknown"}` : "Runs:    nothing yet");
if (act === "--deploy") {
  if (git("status", "--porcelain", "--", ".")) say("Commit first: what runs must be what a commit says.");
  if (!dry) await run("npm", ["run", "check"], here);
  await ship(git("rev-parse", "--short=12", "HEAD"), {closed: false, first: !now});
} else if (!now) say(`There is no server to ${act.slice(2)}.`);
else if (act === "--off") await ship(now.commit, {closed: true, off: true});   // closed too, for an address that is not gone everywhere yet
else if (act === "--close") await ship(now.commit, {closed: true});
else if (act === "--back") {
  const before = [...ran()].find(v => v.commit && v.commit !== now.commit); if (!before) say("No other commit has run lately. Nothing was done.");
  console.log(`\nBack to commit ${before.commit}, ${now.closed ? "closed" : "open"} as now.`);
  if (!dry) await sure();
  await ship(before.commit, {closed: now.closed});
} else {
  // Asked here too: nothing brings this back, and Enter is a yes to wrangler.
  if (!dry) { console.log("\nThe server and everything stored go, for good."); await sure(); }
  await run(bin, ["delete", worker, ...(dry ? ["--dry-run"] : [])], out); if (!dry) rmSync(codeFile, {force: true});
}
