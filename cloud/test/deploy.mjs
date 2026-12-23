// tools/deploy.mjs over a stand-in for Cloudflare's API, which writes down what it is asked. Nothing leaves this computer.
import assert from "node:assert/strict";
import { execFileSync, spawn } from "node:child_process";
import { mkdirSync, mkdtempSync, rmSync, writeFileSync } from "node:fs";
import http from "node:http";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { describe, test } from "node:test";

const OURS = "a".repeat(32), THEIRS = "b".repeat(32), WORKER = "c5-laptimer-cloud", ADDRESS = `${WORKER}.laps.workers.dev`, cwd = new URL("..", import.meta.url).pathname;

const git = (...a) => execFileSync("git", ["-C", cwd, ...a], {encoding: "utf8"}).trim(), HEAD = git("rev-parse", "--short=12", "HEAD");
const quote = x => `'${x.replaceAll("'", `'\\''`)}'`;

/** Runs the command with this in the local file (none: no file) and says how it ended, all it wrote, and what Cloudflare was asked.
 * `runs`: what has been deployed there, the latest last. `live`: what the address answers, given that; else as Cloudflare would.
 * `tty`: a person at a terminal, who types this. */
async function deploy(local, args, {runs = [], live, tty} = {}) {
  const home = mkdtempSync(join(tmpdir(), "home-")), asked = [], accounts = [{id: OURS, name: "Laps"}, {id: THEIRS, name: "Somebody else"}], A = `/accounts/${OURS}`, up = runs.map(r => ({secret: true, ...r}));
  const version = (r, i) => ({id: `v${i}`, number: i + 1, metadata: {created_on: `2026-12-0${i + 1}T10:00:00Z`, author_email: "n@example.com"}, annotations: {}, resources: {bindings: [{name: "COMMIT", type: "plain_text", text: r.commit}, {name: "CLOSED", type: "plain_text", text: r.closed ? "1" : ""}], script: {etag: "e"}, script_runtime: {}}});
  const api = http.createServer((req, res) => {
    const path = new URL(req.url, "http://x").pathname, parts = []; req.on("data", d => parts.push(d)); req.on("end", () => void answer().catch(e => { console.error(e); res.destroy(); }));
    const answer = async () => {
      const send = (status, body) => { res.writeHead(status, {"Content-Type": "application/json"}); res.end(JSON.stringify(body)); }, last = up.at(-1);
      if (path.startsWith("/live/")) { if (path !== "/live/api/state") return send(404, {}); const [status, body] = live?.(last) ?? (last ? [200, {state: last.closed ? "closed" : last.secret ? "open" : "no secret", commit: last.commit}] : [404, {}]); return send(status, body); }
      asked.push(`${req.method} ${path}`); let result = {"/user": {email: "nobody@example.com"}, "/accounts": accounts, "/memberships": accounts.map(account => ({account})), "/user/tokens/verify": {status: "active"}}[path];
      const script = path.includes(`/workers/scripts/${WORKER}`) || path.includes(`/workers/services/${WORKER}`) || path.includes(`/workers/workers/${WORKER}`);
      if (path === `${A}/workers/subdomain`) result = {subdomain: "laps"};
      else if (path.startsWith(A) && req.method === "PUT" && path.endsWith(`/scripts/${WORKER}`) || req.method === "POST" && path.endsWith(`/scripts/${WORKER}/versions`)) {
        const form = await new Response(Buffer.concat(parts), {headers: {"Content-Type": req.headers["content-type"]}}).formData(), {bindings} = JSON.parse(form.get("metadata")), of = n => bindings.find(b => b.name === n);
        up.push({commit: of("COMMIT").text, closed: (of("CLOSED")?.text ?? "") !== "", secret: of("CODES")?.text ? of("CODES").text.length >= 32 : !!last?.secret}); result = {...version(up.at(-1), up.length - 1), deployment_id: "d", startup_time_ms: 5, tag: "t"};
      }
      else if (path.endsWith("/assets-upload-session")) result = {jwt: "x", buckets: []};
      else if (path.endsWith("/scripts") || path.endsWith("/domains/records") || path.endsWith("/zones") || path.endsWith("/namespaces") || path.includes("/by-consumer/")) result = [];
      else if (script && last) {
        if (req.method === "DELETE") up.length = 0;
        result = path.endsWith("/references") ? {services: {incoming: []}} : path.endsWith("/deployments") ? {deployments: up.map((_, i) => ({id: `d${i}`, created_on: `2026-12-0${i + 1}T10:00:00Z`, source: "wrangler", strategy: "percentage", author_email: "n@example.com", annotations: {}, versions: [{version_id: `v${i}`, percentage: 100}]})).reverse()}
          : /\/versions\/v\d$/.test(path) ? version(up[+path.at(-1)], +path.at(-1)) : path.endsWith("/versions") ? {items: up.map(version)} : /\/(secrets|routes|schedules|queues)$/.test(path) ? [] : path.endsWith("/subdomain") ? {enabled: true, previews_enabled: false}
          : path.endsWith("/domains/changeset") ? {added: [], removed: [], updated: [], conflicting: []} : {id: "x", name: WORKER, subdomain: {enabled: true, previews_enabled: false}, references: {domains: []}, default_environment: {script: {tag: "t", tags: [], migration_tag: "v2", last_deployed_from: "wrangler"}}};
      } else if (script && path.endsWith("/subdomain") && req.method === "POST") result = {enabled: true, previews_enabled: false};
      send(result ? 200 : 404, {success: !!result, result: result ?? null, errors: result ? [] : [{code: 10007, message: "This Worker does not exist on your account."}], messages: [], result_info: {page: 1, per_page: 50, count: 1, total_count: 1, total_pages: 1}});
    };
  });
  await new Promise(r => api.listen(0, "127.0.0.1", r));
  try {
    const url = `http://127.0.0.1:${api.address().port}`, bin = join(home, "bin"); mkdirSync(bin); writeFileSync(join(bin, "npm"), "#!/bin/sh\necho checked\n", {mode: 0o755});   // npm run check would run this file again
    if (local) { mkdirSync(join(home, ".config/c5-laptimer"), {recursive: true}); writeFileSync(join(home, ".config/c5-laptimer/cloud.json"), JSON.stringify(local)); }
    const away = `data:text/javascript,${encodeURIComponent(`const f = fetch; globalThis.fetch = (u, o) => f(String(u).replace(${JSON.stringify(`https://${local?.address}`)}, ${JSON.stringify(`${url}/live`)}), o);`)}`;
    const {CLOUDFLARE_ACCOUNT_ID: _, ...rest} = process.env, env = {...rest, PATH: `${bin}:${rest.PATH}`, HOME: home, XDG_CONFIG_HOME: join(home, ".config"), CLOUDFLARE_API_BASE_URL: url, CLOUDFLARE_API_TOKEN: "none", WRANGLER_SEND_METRICS: "false", NODE_OPTIONS: `--import=${away}`};
    const child = tty === undefined ? spawn("node", ["tools/deploy.mjs", ...args], {cwd, env, stdio: ["ignore", "pipe", "pipe"]}) : spawn("script", ["-qec", ["node", "tools/deploy.mjs", ...args].map(quote).join(" "), "/dev/null"], {cwd, env, stdio: ["pipe", "pipe", "pipe"]});
    let text = "", typed = false; for (const s of [child.stdout, child.stderr]) s.on("data", d => { text += d; if (tty !== undefined && !typed && /\(y\/n\)/i.test(text)) { typed = true; child.stdin.write(`${tty}\n`); } });
    return {code: await new Promise(r => child.on("close", r)), text, asked, up};
  } finally { api.close(); api.closeAllConnections(); rmSync(home, {recursive: true, force: true}); }
}
const ours = {account: OURS, name: "Laps", address: ADDRESS}, ACTS = [[], ["--close"], ["--back"], ["--remove"]], own = {...ours, address: "laps.example.com"};
const changed = r => r.asked.filter(a => !a.startsWith("GET"));

describe("deploy.mjs", {concurrency: 4}, () => {
test("every command stops at an account that is not the one in the local file, before Cloudflare is asked anything", async () => {
  for (const act of ACTS) {
    const r = await deploy(ours, [THEIRS, ...act], {tty: "y"});
    assert.equal(r.code, 1, r.text); assert.match(r.text, /is not the one in/); assert.deepEqual(r.asked, []);
  }
});
test("every command stops without an account, without the local file, and at a word it does not know", async () => {
  for (const act of ACTS) {
    for (const [local, args, why] of [[ours, act, /Which account\?/], [null, [OURS, ...act], /must be in/], [ours, [OURS, ...act, "--clsoe"], /Not understood/]]) {
      const r = await deploy(local, args, {tty: "y"}); assert.equal(r.code, 1, r.text); assert.match(r.text, why); assert.deepEqual(r.asked, []);
    }
  }
});
test("every command stops when the account has another name, or the login does not have it", async () => {
  await Promise.all(ACTS.map(async act => {
    for (const [local, why] of [[{...ours, account: THEIRS}, /is called "Somebody else", not "Laps"/], [{...ours, account: "c".repeat(32)}, /has no account/]]) {
      const r = await deploy(local, [local.account, ...act], {tty: "y"});
      assert.equal(r.code, 1, r.text); assert.match(r.text, why); assert.ok(r.asked.length && r.asked.every(a => /^GET \/(user|accounts|memberships)/.test(a)), r.asked.join());
    }
  }));
});
test("an address at workers.dev that is another server's is refused", async () => {
  for (const address of ["other.laps.workers.dev", "laps.workers.dev", ""]) { const r = await deploy({...ours, address}, [OURS]); assert.equal(r.code, 1); assert.match(r.text, /cannot be this server's|lacks/); assert.deepEqual(r.asked, []); }
});
test("shows the account's name and the address; a dry run changes nothing", async () => {
  const runs = [{commit: HEAD, closed: false}], before = [{commit: git("rev-parse", "--short=12", "HEAD~1"), closed: false}, ...runs];
  await Promise.all([[ours, "--close", runs, /--dry-run: exiting now/], [own, "--close", runs, /--domain laps\.example\.com/], [ours, "--remove", runs, /--dry-run: exiting now/]].map(async ([local, act, runs, what]) => {
    const r = await deploy(local, [OURS, act, "--dry-run"], {runs}); assert.equal(r.code, 0, r.text); assert.match(r.text, /Account: Laps \(a+\)/); assert.ok(r.text.includes(`Address: https://${local.address}`)); assert.match(r.text, what); assert.doesNotMatch(r.text, /nobody@/); assert.deepEqual(changed(r), []);
  }));
  const back = await deploy(ours, [OURS, "--back", "--dry-run"], {runs: before}); assert.match(back.text, new RegExp(`Back to commit ${before[0].commit}`)); assert.deepEqual(changed(back), []);
});
test("closing deploys the commit that runs, not this folder, and says so only when the address answers with it, closed", async () => {
  const old = git("rev-parse", "--short=12", "HEAD~1"); let n = 0;
  const r = await deploy(ours, [OURS, "--close"], {runs: [{commit: old, closed: false}], live: last => n++ < 1 ? [200, {state: "closed", commit: HEAD}] : n < 3 ? [500, {error: "fault"}] : [200, {state: "closed", commit: last.commit}]});
  assert.equal(r.code, 0, r.text); assert.deepEqual(r.up.at(-1), {commit: old, closed: true, secret: true}); assert.equal(n, 5); assert.match(r.text, new RegExp(`is closed, commit ${old}`)); assert.ok(r.asked.every(a => !a.includes(THEIRS)));
});
test("going back keeps a closed server closed, and asks first", async () => {
  const old = git("rev-parse", "--short=12", "HEAD~1"), runs = [{commit: old, closed: false}, {commit: HEAD, closed: false}, {commit: HEAD, closed: true}];
  const no = await deploy(ours, [OURS, "--back"], {runs, tty: "n"}); assert.equal(no.code, 1, no.text); assert.deepEqual(changed(no), []);
  const r = await deploy(ours, [OURS, "--back"], {runs, tty: "y"}); assert.equal(r.code, 0, r.text); assert.deepEqual(r.up.at(-1), {commit: old, closed: true, secret: true});
});
test("the first deploy makes up the secret, which is not shown, and is open only when the server says so", async () => {
  const {code, text, up} = await deploy(ours, [OURS], {}); if (git("status", "--porcelain", "--", ".")) { assert.match(text, /Commit first/); return; }   // while something is being changed
  assert.deepEqual(up, [{commit: HEAD, closed: false, secret: true}]); assert.match(text, new RegExp(`is open, commit ${HEAD}`)); assert.doesNotMatch(text, /[\w-]{43}/); assert.equal(code, 1); assert.match(text, /Stopped: node tools\/live-check\.mjs failed/);   // there are no pages to look at here
});
test("without a terminal nothing is done that wrangler would ask about", async () => {
  await Promise.all([[ours, "--remove"], [ours, "--back"], [own], [own, "--close"], [own, "--back"]].map(async ([local, ...act]) => { const r = await deploy(local, [OURS, ...act], {runs: [{commit: HEAD, closed: false}]}); assert.equal(r.code, 1, r.text); assert.match(r.text, /Only by hand/); assert.deepEqual(r.asked, []); }));
});
test("a commit that is not here, or no server, is said and nothing is done", async () => {
  const r = await deploy(ours, [OURS, "--close"], {runs: [{commit: "0123456789ab", closed: false}]}); assert.equal(r.code, 1); assert.match(r.text, /not in this repository/); assert.deepEqual(changed(r), []);
  const none = await deploy(ours, [OURS, "--close"]); assert.equal(none.code, 1); assert.match(none.text, /no server to close/); assert.deepEqual(changed(none), []);
});
test("removing asks once more, and takes the server and nothing else", async () => {
  const runs = [{commit: HEAD, closed: false}], no = await deploy(ours, [OURS, "--remove"], {runs, tty: "n"}); assert.deepEqual(changed(no), [], no.text);
  const r = await deploy(ours, [OURS, "--remove"], {runs, tty: "y"}); assert.equal(r.code, 0, r.text); assert.deepEqual(r.up, []); assert.ok(changed(r).every(a => a.startsWith(`DELETE /accounts/${OURS}/`) && a.includes(WORKER)), changed(r).join());
});
});
