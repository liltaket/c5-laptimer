// Puts the server on its address, or closes it. Needs `wrangler login` (or CLOUDFLARE_API_TOKEN) and the account by name.
//   CLOUDFLARE_ACCOUNT_ID=… node tools/deploy.mjs laps.example.com          check, deploy, try the address
//   CLOUDFLARE_ACCOUNT_ID=… node tools/deploy.mjs laps.example.com --close   answers nothing more; everything stays stored
// --dry-run: all but the deploy itself.
import { execFileSync } from "node:child_process";

const args = process.argv.slice(2), domain = args.find(a => !a.startsWith("--")), close = args.includes("--close"), dry = args.includes("--dry-run");
const say = text => { console.error(text); process.exit(1); }, cwd = new URL("..", import.meta.url).pathname;
const run = (cmd, a) => { console.log(`\n$ ${cmd} ${a.join(" ")}`); execFileSync(cmd, a, {cwd, stdio: "inherit"}); };
if (!domain || !/^[a-z0-9-]+(\.[a-z0-9-]+)+$/.test(domain)) say("Which address? node tools/deploy.mjs laps.example.com");
if (!dry && !process.env.CLOUDFLARE_ACCOUNT_ID) say("Which account? Set CLOUDFLARE_ACCOUNT_ID.");
if (!close && execFileSync("git", ["status", "--porcelain", "--", "."], {cwd, encoding: "utf8"}).trim()) say("Commit first: what runs must be what a commit says.");
const commit = execFileSync("git", ["rev-parse", "--short", "HEAD"], {cwd, encoding: "utf8"}).trim();

if (!close) run("npm", ["run", "check"]);
run("node_modules/.bin/wrangler", ["deploy", "--strict", "--domain", domain, "--tag", commit, "--message", close ? "Closed" : `Commit ${commit}`, ...(close ? ["--var", "CLOSED:1"] : []), ...(dry ? ["--dry-run"] : [])]);
if (dry) process.exit(0);

// A new address takes a while to get its certificate, and a new version to reach every place.
const is = async () => { try { const r = await fetch(`https://${domain}/api/links/${"A".repeat(22)}`, {method: "POST", body: "{}", signal: AbortSignal.timeout(10000)}); return (await r.json()).error === "closed" ? "closed" : "open"; } catch { return ""; } };
const want = close ? "closed" : "open"; let left = 40;
while (await is() !== want) { if (!--left) say(`https://${domain} is not ${want} after ten minutes.`); await new Promise(r => setTimeout(r, 15000)); }
console.log(`\nhttps://${domain} is ${want}.`);
if (!close) run("node", ["tools/live-check.mjs", `https://${domain}`]);
