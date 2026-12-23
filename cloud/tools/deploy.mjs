// Everything that touches the server at Cloudflare goes through here, so that it can only reach the one account it lives in.
//   node tools/deploy.mjs <account id>             check, deploy, try the address
//   node tools/deploy.mjs <account id> --close     answers nothing more; everything stays stored
//   node tools/deploy.mjs <account id> --back      the version before
//   node tools/deploy.mjs <account id> --remove    the server and everything stored, for good
// --dry-run: changes nothing. Needs `npx wrangler login` (or CLOUDFLARE_API_TOKEN), and which account and address are meant,
// in ~/.config/c5-laptimer/cloud.json, written by hand: {"account": "<id>", "name": "<the account's name>", "address": "<host name>"}
import { execFileSync } from "node:child_process";
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { homedir, tmpdir } from "node:os";
import { join } from "node:path";

const say = text => { console.error(text); process.exit(1); }, cwd = new URL("..", import.meta.url).pathname;
const [account = "", ...options] = process.argv.slice(2), acts = options.filter(o => o !== "--dry-run"), dry = acts.length < options.length, act = acts[0] ?? "--deploy";
if (!/^[0-9a-f]{32}$/.test(account)) say("Which account? node tools/deploy.mjs <account id>");
if (acts.length > 1 || !["--deploy", "--close", "--back", "--remove"].includes(act)) say(`Not understood: ${acts.join(" ")}`);

const file = join(homedir(), ".config/c5-laptimer/cloud.json"); let home;
try { home = JSON.parse(readFileSync(file, "utf8")); } catch (e) { say(`Which account and address are meant must be in ${file} first: ${e.message}`); }
const {name, address} = home, config = "wrangler.live.jsonc", settings = readFileSync(join(cwd, "wrangler.jsonc"), "utf8"), worker = /"name": "([^"]+)"/.exec(settings)?.[1];
if (!name || !/^[a-z0-9-]+(\.[a-z0-9-]+)+$/.test(address)) say(`${file} lacks the account's name or the address.`);
if (account !== home.account) say(`Account ${account} is not the one in ${file} (${name}). Nothing was done.`);
const free = address.endsWith(".workers.dev");
if (free && !(address.startsWith(`${worker}.`) && address.split(".").length === 4)) say(`${address} cannot be this server's: at workers.dev it is ${worker}.<the account's subdomain>.workers.dev.`);

const out = mkdtempSync(join(tmpdir(), "deploy-")), wrote = join(out, "wrangler.ndjson"); process.on("exit", () => rmSync(out, {recursive: true, force: true}));
const env = {...process.env, CLOUDFLARE_ACCOUNT_ID: account, WRANGLER_OUTPUT_FILE_PATH: wrote};
const run = (cmd, a) => { console.log(`\n$ ${cmd} ${a.join(" ")}`); try { execFileSync(cmd, a, {cwd, env, stdio: "inherit"}); } catch (e) { say(`\nStopped: ${cmd} ${a[0]} failed (${e.status ?? e.message}).`); } };
const wrangler = (...a) => run("node_modules/.bin/wrangler", [...a, "--config", config]);

// The id says nothing to a person, so Cloudflare is asked for its name too.
let seen; try { seen = JSON.parse(execFileSync("node_modules/.bin/wrangler", ["whoami", "--json"], {cwd, env, encoding: "utf8", stdio: ["ignore", "pipe", "inherit"]})).accounts.find(a => a.id === account); } catch (e) { say(`Cloudflare did not say which accounts this login has (${e.status ?? e.message}). Log in with npx wrangler login. Nothing was done.`); }
if (!seen) say(`This login has no account ${account}. Nothing was done.`);
if (seen.name !== name) say(`Account ${account} is called "${seen.name}", not "${name}" as in ${file}. Nothing was done.`);
console.log(`Account: ${seen.name} (${account})\nAddress: https://${address}\nServer:  ${worker}\n${dry ? "Dry run: nothing is changed." : `Now:     ${act.slice(2)}`}`);

// Without this file a bare `wrangler deploy` gives the server no address. The one at workers.dev stays when another is added:
// links and recovery links to it are out there.
const live = settings.replace(`"workers_dev": false`, `"workers_dev": true`); if (live === settings) say("wrangler.jsonc has no \"workers_dev\": false to turn on.");
writeFileSync(join(cwd, config), live);

const state = async () => { try { const r = await fetch(`https://${address}/api/links/${"A".repeat(22)}`, {method: "POST", body: "{}", signal: AbortSignal.timeout(10000)}); return (await r.json()).error === "closed" ? "closed" : "open"; } catch { return "not answering"; } };
if (act === "--remove") {
  if (!process.stdin.isTTY) say("Only by hand, in a terminal: wrangler asks once more, and without a terminal it answers yes itself.");
  wrangler("delete", ...(dry ? ["--dry-run"] : []));
} else if (act === "--back") {
  if (dry) console.log("Would go back to the version before."); else { wrangler("rollback", "--message", "Back"); console.log(`\nhttps://${address} is ${await state()}. It can take a minute to reach every place.`); }
} else {
  const close = act === "--close", git = (...a) => execFileSync("git", a, {cwd, encoding: "utf8"}).trim();
  if (!close && git("status", "--porcelain", "--", ".")) say("Commit first: what runs must be what a commit says.");
  const commit = git("rev-parse", "--short", "HEAD");
  if (!close) run("npm", ["run", "check"]);
  wrangler("deploy", "--strict", "--tag", commit, "--message", close ? "Closed" : `Commit ${commit}`, ...(free ? [] : ["--domain", address]), ...(close ? ["--var", "CLOSED:1"] : []), ...(dry ? ["--dry-run"] : []));
  if (!dry) {
    const targets = readFileSync(wrote, "utf8").trim().split("\n").map(l => JSON.parse(l)).find(l => l.type === "deploy")?.targets ?? [];
    if (!targets.some(t => t.includes(address))) say(`The server is at ${targets.filter(t => !t.startsWith("schedule")).join(", ") || "no address"}, not at ${address}. Correct ${file}.`);
    // A new address takes a while to get its certificate, and a new version to reach every place.
    const want = close ? "closed" : "open"; let left = 40, now;
    while ((now = await state()) !== want) { if (!--left) say(`https://${address} is ${now} after ten minutes, not ${want}.`); await new Promise(r => setTimeout(r, 15000)); }
    console.log(`\nhttps://${address} is ${want}.`);
    if (!close) run("node", ["tools/live-check.mjs", `https://${address}`]);
  }
}
