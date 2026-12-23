// tools/deploy.mjs over a stand-in for Cloudflare's API, which writes down what it is asked. Nothing leaves this computer.
import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import { mkdirSync, mkdtempSync, rmSync, writeFileSync } from "node:fs";
import http from "node:http";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { describe, test } from "node:test";

const OURS = "a".repeat(32), THEIRS = "b".repeat(32), ADDRESS = "c5-laptimer-cloud.laps.workers.dev", cwd = new URL("..", import.meta.url).pathname;

/** Runs the command with this in the local file (none: no file) and says how it ended, all it wrote, and what Cloudflare was asked. */
async function deploy(local, ...args) {
  const home = mkdtempSync(join(tmpdir(), "home-")), asked = [], accounts = [{id: OURS, name: "Laps"}, {id: THEIRS, name: "Somebody else"}];
  const api = http.createServer((req, res) => {
    const path = new URL(req.url, "http://x").pathname; asked.push(`${req.method} ${path}`);
    const result = {"/user": {email: "nobody@example.com"}, "/accounts": accounts, "/memberships": accounts.map(account => ({account})), "/user/tokens/verify": {status: "active"}}[path];
    res.writeHead(result ? 200 : 404, {"Content-Type": "application/json"}); res.end(JSON.stringify({success: !!result, result: result ?? null, errors: result ? [] : [{code: 1, message: "not in the test"}], messages: []}));
  });
  await new Promise(r => api.listen(0, "127.0.0.1", r));
  try {
    if (local) { mkdirSync(join(home, ".config/c5-laptimer"), {recursive: true}); writeFileSync(join(home, ".config/c5-laptimer/cloud.json"), JSON.stringify(local)); }
    const {CLOUDFLARE_ACCOUNT_ID: _, ...env} = process.env;
    const child = spawn("node", ["tools/deploy.mjs", ...args], {cwd, stdio: ["ignore", "pipe", "pipe"], env: {...env, HOME: home, XDG_CONFIG_HOME: join(home, ".config"), CLOUDFLARE_API_BASE_URL: `http://127.0.0.1:${api.address().port}`, CLOUDFLARE_API_TOKEN: "none", WRANGLER_SEND_METRICS: "false"}});
    let text = ""; for (const s of [child.stdout, child.stderr]) s.on("data", d => { text += d; });
    return {code: await new Promise(r => child.on("close", r)), text, asked};
  } finally { api.close(); rmSync(home, {recursive: true, force: true}); }
}
const ours = {account: OURS, name: "Laps", address: ADDRESS}, ACTS = [[], ["--close"], ["--back"], ["--remove"]];

describe("deploy.mjs", {concurrency: 3}, () => {
test("every command stops at an account that is not the one in the local file, before Cloudflare is asked anything", async () => {
  for (const act of ACTS) {
    const r = await deploy(ours, THEIRS, ...act);
    assert.equal(r.code, 1, r.text); assert.match(r.text, /is not the one in/); assert.deepEqual(r.asked, []);
  }
});
test("every command stops without an account, without the local file, and at a word it does not know", async () => {
  for (const act of ACTS) {
    for (const [local, args, why] of [[ours, act, /Which account\?/], [null, [OURS, ...act], /must be in/], [ours, [OURS, ...act, "--clsoe"], /Not understood/]]) {
      const r = await deploy(local, ...args); assert.equal(r.code, 1, r.text); assert.match(r.text, why); assert.deepEqual(r.asked, []);
    }
  }
});
test("every command stops when the account has another name, or the login does not have it", async () => {
  await Promise.all(ACTS.map(async act => {
    for (const [local, why] of [[{...ours, account: THEIRS}, /is called "Somebody else", not "Laps"/], [{...ours, account: "c".repeat(32)}, /has no account/]]) {
      const r = await deploy(local, local.account, ...act);
      assert.equal(r.code, 1, r.text); assert.match(r.text, why); assert.ok(r.asked.length && r.asked.every(a => /^GET \/(user|accounts|memberships)/.test(a)), r.asked.join());
    }
  }));
});
test("an address at workers.dev that is another server's is refused", async () => {
  for (const address of ["other.laps.workers.dev", "laps.workers.dev", ""]) { const r = await deploy({...ours, address}, OURS); assert.equal(r.code, 1); assert.match(r.text, /cannot be this server's|lacks/); assert.deepEqual(r.asked, []); }
});
test("shows the account's name and the address; a dry run asks who it is and nothing more", async () => {
  const r = await deploy(ours, OURS, "--close", "--dry-run");
  assert.equal(r.code, 0, r.text); assert.match(r.text, /Account: Laps \(a+\)/); assert.ok(r.text.includes(`Address: https://${ADDRESS}`)); assert.match(r.text, /--dry-run: exiting now/); assert.doesNotMatch(r.text, /--domain|nobody@/);
  assert.ok(r.asked.every(a => /^GET \/(user|accounts|memberships)/.test(a)), r.asked.join());
  const own = await deploy({...ours, address: "laps.example.com"}, OURS, "--close", "--dry-run"); assert.equal(own.code, 0, own.text); assert.match(own.text, /--domain laps\.example\.com/);
  const back = await deploy(ours, OURS, "--back", "--dry-run"); assert.equal(back.code, 0, back.text); assert.match(back.text, /Would go back/);
});
test("removing takes a person at a terminal", async () => {
  const r = await deploy(ours, OURS, "--remove"); assert.equal(r.code, 1); assert.match(r.text, /Only by hand/); assert.ok(!r.asked.some(a => a.startsWith("DELETE")), r.asked.join());
});
});
