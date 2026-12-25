// tools/deploy.mjs over a stand-in for Cloudflare's API, which writes down what it is asked. Nothing leaves this computer.
import assert from "node:assert/strict";
import { execFileSync, spawn } from "node:child_process";
import { existsSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, rmSync, statSync, writeFileSync } from "node:fs";
import http from "node:http";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { after, describe, test } from "node:test";

const OURS = "a".repeat(32), THEIRS = "b".repeat(32), PLAIN = "c5-laptimer-cloud", ADDRESS = `${PLAIN}.laps.workers.dev`, cwd = new URL("..", import.meta.url).pathname;

const git = (...a) => execFileSync("git", ["-C", cwd, ...a], {encoding: "utf8"}).trim(), HEAD = git("rev-parse", "--short=12", "HEAD");
// A commit before this one, for Git to find: made up, since a clone may hold only one, and kept outside the repository.
const objects = mkdtempSync(join(tmpdir(), "objects-")); after(() => rmSync(objects, {recursive: true, force: true}));
process.env.GIT_ALTERNATE_OBJECT_DIRECTORIES = git("rev-parse", "--path-format=absolute", "--git-path", "objects"); process.env.GIT_OBJECT_DIRECTORY = objects;
const OLD = git("-c", "user.name=test", "-c", "user.email=test@example.com", "commit-tree", "HEAD^{tree}", "-m", "Before").slice(0, 12);
const quote = x => `'${x.replaceAll("'", `'\\''`)}'`;

/** Runs the command with this in the local file (none: no file) and says how it ended, all it wrote, and what Cloudflare was asked.
 * `runs`: what has been deployed there, the latest last. `live`: what the address answers, given that; else as Cloudflare would.
 * `tty`: a person at a terminal, who types this at each question, or these in turn. `piped`: what it writes goes through a pipe.
 * `vars`: more for the environment. `taken`: the domain is another server's. `by`: what the server was last changed with. `fails`: what Cloudflare answers with a fault.
 * `kill`: the signal that comes while the new version is on its way. `made`: how many times a secret was sent. `lies`: the secrets left in
 * the temporary folder, when the signal came and at the end. `kept`: the line with the code that is on this computer already; it comes
 * back as it is afterwards, with who may read it (mode). `codes`: what the server was told of it. `on`: whether the address is there.
 * `late`: how many times the front page is not there yet, and `looked`: how many times it was asked for. */
async function deploy(local, args, {runs = [], live, tty, piped, vars, taken, by = "wrangler", fails, kill, kept, late = 0} = {}) {
  const WORKER = local?.address?.endsWith(".workers.dev") ? local.address.split(".")[0] : PLAIN, codes = []; let on = runs.length > 0, looked = 0;
  const home = mkdtempSync(join(tmpdir(), "home-")), tmp = join(home, "tmp"), lies = [], secrets = () => readdirSync(tmp, {recursive: true}).filter(f => f.endsWith("secrets.json")).length; let made = 0, child; mkdirSync(tmp);
  const asked = [], accounts = [{id: OURS, name: "Laps"}, {id: THEIRS, name: "Somebody else"}], A = `/accounts/${OURS}`, up = runs.map(r => ({secret: true, ...r}));
  const version = (r, i) => ({id: `v${i}`, number: i + 1, metadata: {created_on: `2026-12-0${i + 1}T10:00:00Z`, author_email: "n@example.com"}, annotations: {}, resources: {bindings: [{name: "COMMIT", type: "plain_text", text: r.commit}, {name: "CLOSED", type: "plain_text", text: r.closed ? "1" : ""}], script: {etag: "e"}, script_runtime: {}}});
  const api = http.createServer((req, res) => {
    const path = new URL(req.url, "http://x").pathname, parts = []; req.on("data", d => parts.push(d)); req.on("end", () => void answer().catch(e => { console.error(e); res.destroy(); }));
    const answer = async () => {
      const send = (status, body) => { res.writeHead(status, {"Content-Type": "application/json"}); res.end(JSON.stringify(body)); }, last = up.at(-1);
      if (path.startsWith("/live/") && !on) { res.writeHead(404, {"Content-Type": "text/plain"}); return res.end("error code: 1042"); }
      if (path === "/live/") { const there = !!last && ++looked > late; res.writeHead(there ? 200 : 404, {"Content-Type": "text/html"}); return res.end(""); }
      if (path.startsWith("/live/")) { if (path !== "/live/api/state") return send(404, {}); const [status, body] = live?.(last) ?? (last ? [200, {state: last.closed ? "closed" : last.secret ? "open" : "no secret", commit: last.commit}] : [404, {}]); return send(status, body); }
      asked.push(`${req.method} ${path}`); if (fails?.test(path)) return send(500, {success: false, result: null, errors: [{code: 10013, message: "An unknown error has occurred."}], messages: []}); let result = {"/user": {email: "nobody@example.com"}, "/accounts": accounts, "/memberships": accounts.map(account => ({account})), "/user/tokens/verify": {status: "active"}}[path];
      const script = path.includes(`/workers/scripts/${WORKER}`) || path.includes(`/workers/services/${WORKER}`) || path.includes(`/workers/workers/${WORKER}`);
      const domain = {id: "d1", hostname: local?.address, service: "another", zone_id: "z", modified: true};
      if (path === `${A}/workers/domains/records/d1`) result = domain;
      else if (path === `${A}/workers/subdomain`) result = {subdomain: "laps"};
      else if (path.startsWith(A) && req.method === "PUT" && path.endsWith(`/scripts/${WORKER}`) || req.method === "POST" && path.endsWith(`/scripts/${WORKER}/versions`)) {
        const form = await new Response(Buffer.concat(parts), {headers: {"Content-Type": req.headers["content-type"]}}).formData(), {bindings} = JSON.parse(form.get("metadata")), of = n => bindings.find(b => b.name === n);
        if (of("CODES")?.text) made++; if (of("OPENING")?.text) codes.push(of("OPENING").text); if (kill) { lies.push(secrets()); child.kill(kill); return; }   // and no answer
        up.push({inherits: bindings.filter(b => b.type === "inherit").map(b => b.name).sort().join(), commit: of("COMMIT").text, closed: (of("CLOSED")?.text ?? "") !== "", secret: of("CODES")?.text ? of("CODES").text.length >= 32 : !!last?.secret}); result = {...version(up.at(-1), up.length - 1), deployment_id: "d", startup_time_ms: 5, tag: "t"};
      }
      else if (path.endsWith("/assets-upload-session")) result = {jwt: "x", buckets: []};
      else if (path.endsWith("/schedules")) result = {schedules: []}; else if (path.endsWith("/bindings")) result = [{name: "EXTRA", type: "plain_text", text: "x"}];
      else if (path.endsWith("/scripts") || path.endsWith("/domains/records") || path.endsWith("/zones") || path.endsWith("/namespaces") || path.includes("/by-consumer/")) result = [];
      else if (script && last) {
        if (req.method === "DELETE") up.length = 0;
        result = path.endsWith("/references") ? {services: {incoming: []}} : path.endsWith("/deployments") ? {deployments: up.map((_, i) => ({id: `d${i}`, created_on: `2026-12-0${i + 1}T10:00:00Z`, source: "wrangler", strategy: "percentage", author_email: "n@example.com", annotations: {}, versions: [{version_id: `v${i}`, percentage: 100}]})).reverse()}
          : /\/versions\/v\d$/.test(path) ? version(up[+path.at(-1)], +path.at(-1)) : path.endsWith("/versions") ? {items: up.map(version)} : /\/(secrets|routes|queues)$/.test(path) ? [] : path.endsWith("/subdomain") ? {enabled: true, previews_enabled: false}
          : path.endsWith("/domains/changeset") ? {added: [], removed: [], updated: taken ? [domain] : [], conflicting: []} : {id: "x", name: WORKER, subdomain: {enabled: true, previews_enabled: false}, references: {domains: []}, default_environment: {script: {tag: "t", tags: [], migration_tag: "v2", last_deployed_from: by}}};
      } else if (script && path.endsWith("/subdomain") && req.method === "POST") result = {enabled: true, previews_enabled: false};
      if (script && path.endsWith("/subdomain") && req.method === "POST") { on = JSON.parse(Buffer.concat(parts)).enabled; result = {enabled: on, previews_enabled: false}; } else if (script && path.endsWith("/subdomain")) result = {enabled: on, previews_enabled: false};
      send(result ? 200 : 404, {success: !!result, result: result ?? null, errors: result ? [] : [{code: 10007, message: "This Worker does not exist on your account."}], messages: [], result_info: {page: 1, per_page: 50, count: 1, total_count: 1, total_pages: 1}});
    };
  });
  await new Promise(r => api.listen(0, "127.0.0.1", r));
  try {
    const url = `http://127.0.0.1:${api.address().port}`, bin = join(home, "bin"); mkdirSync(bin); writeFileSync(join(bin, "npm"), "#!/bin/sh\necho checked\n", {mode: 0o755});   // npm run check would run this file again
    if (local) { mkdirSync(join(home, ".config/c5-laptimer"), {recursive: true}); writeFileSync(join(home, ".config/c5-laptimer/cloud.json"), JSON.stringify(local)); if (kept) writeFileSync(join(home, ".config/c5-laptimer/opening-code"), kept); }
    const away = `data:text/javascript,${encodeURIComponent(`const f = fetch; globalThis.fetch = (u, o) => f(String(u).replace(${JSON.stringify(`https://${local?.address}`)}, ${JSON.stringify(`${url}/live`)}), o);`)}`;
    const {CLOUDFLARE_ACCOUNT_ID: _, ...rest} = process.env, env = {...rest, PATH: `${bin}:${rest.PATH}`, HOME: home, TMPDIR: tmp, XDG_CONFIG_HOME: join(home, ".config"), CLOUDFLARE_API_BASE_URL: url, CLOUDFLARE_API_TOKEN: "none", WRANGLER_SEND_METRICS: "false", NODE_OPTIONS: `--import=${away}`, ...vars};
    child = tty === undefined ? spawn("node", ["tools/deploy.mjs", ...args], {cwd, env, stdio: ["ignore", "pipe", "pipe"]}) : spawn("script", ["-qec", ["node", "tools/deploy.mjs", ...args].map(quote).join(" ") + (piped ? " | cat" : ""), "/dev/null"], {cwd, env, stdio: ["pipe", "pipe", "pipe"]});
    let text = "", read = 0; const says = [tty].flat(); for (const s of [child.stdout, child.stderr]) s.on("data", d => { text += d; if (tty !== undefined && says.length && /\(y\/n\)/i.test(text.slice(read))) { read = text.length; child.stdin.write(`${Array.isArray(tty) ? says.shift() : tty}\n`); } });
    const code = await new Promise(r => child.on("close", r)); lies.push(secrets()); const f = join(home, ".config/c5-laptimer/opening-code"), there = existsSync(f);
    return {code, text, asked, up: up.map(({inherits: _, ...u}) => u), inherits: up.at(-1)?.inherits, made, lies, codes, on, kept: there ? readFileSync(f, "utf8") : null, mode: there ? statSync(f).mode & 0o777 : 0, looked};
  } finally { api.close(); api.closeAllConnections(); rmSync(home, {recursive: true, force: true}); }
}
const ours = {account: OURS, name: "Laps", address: ADDRESS}, ACTS = [[], ["--off"], ["--close"], ["--back"], ["--remove"]], own = {...ours, address: "laps.example.com"};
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
  for (const address of ["other.laps.workers.dev", "laps.workers.dev", `${PLAIN}-.laps.workers.dev`, `${PLAIN}-abc.laps.workers.dev`, `${PLAIN}2.laps.workers.dev`, ""]) { const r = await deploy({...ours, address}, [OURS]); assert.equal(r.code, 1); assert.match(r.text, /cannot be this server's|lacks/); assert.deepEqual(r.asked, []); }
});
test("shows the account's name and the address; a dry run changes nothing", async () => {
  const runs = [{commit: HEAD, closed: false}], before = [{commit: OLD, closed: false}, ...runs];
  await Promise.all([[ours, "--close", runs, /--dry-run: exiting now/], [own, "--close", runs, /--domain laps\.example\.com/], [ours, "--off", runs, /--dry-run: exiting now/], [ours, "--remove", runs, /--dry-run: exiting now/]].map(async ([local, act, runs, what]) => {
    const r = await deploy(local, [OURS, act, "--dry-run"], {runs}); assert.equal(r.code, 0, r.text); assert.match(r.text, /Account: Laps \(a+\)/); assert.ok(r.text.includes(`Address: https://${local.address}`)); assert.match(r.text, what); assert.doesNotMatch(r.text, /nobody@/); assert.deepEqual(changed(r), []);
  }));
  const back = await deploy(ours, [OURS, "--back", "--dry-run"], {runs: before}); assert.match(back.text, new RegExp(`Back to commit ${before[0].commit}`)); assert.deepEqual(changed(back), []);
});
test("closing deploys the commit that runs, not this folder, and says so only when the address answers with it, closed", async () => {
  let n = 0;
  const r = await deploy(ours, [OURS, "--close"], {runs: [{commit: OLD, closed: false}], live: last => n++ < 3 ? [200, {state: "closed", commit: HEAD}] : n < 5 ? [500, {error: "fault"}] : [200, {state: "closed", commit: last.commit}]});
  assert.equal(r.code, 0, r.text); assert.deepEqual(r.up.at(-1), {commit: OLD, closed: true, secret: true}); assert.equal(n, 7); assert.match(r.text, new RegExp(`is closed, commit ${OLD}`)); assert.ok(r.asked.every(a => !a.includes(THEIRS)));
});
test("turned off, nobody is at the address any more, what is stored stays, and a deploy opens it again", async () => {
  const runs = [{commit: OLD, closed: false}], line = `https://${ADDRESS}/#aaaa-bbbb-cccc-dddd\n`, r = await deploy(ours, [OURS, "--off"], {runs, kept: line});
  assert.equal(r.code, 0, r.text); assert.deepEqual([r.on, r.up.at(-1), r.kept, r.codes, r.made], [false, {commit: OLD, closed: true, secret: true}, line, [], 0]); assert.match(r.text, /Nobody is at/); assert.ok(changed(r).every(a => !a.startsWith("DELETE")), changed(r).join());
  const no = await deploy(own, [OURS, "--off"], {runs, tty: "y"}); assert.equal(no.code, 1); assert.match(no.text, /for an address at workers\.dev/); assert.deepEqual(no.asked, []);
});
test("the code that opens a link is made up, told to the server, kept in one file for its owner, and never shown", async () => {
  if (git("status", "--porcelain", "--", ".")) return;   // while something is being changed
  const hidden = {...ours, address: `${PLAIN}-k3v9x2.laps.workers.dev`}, runs = [{commit: OLD, closed: false}], line = `https://${hidden.address}/#aaaa-bbbb-cccc-dddd\n`;
  const [first, again, later, renewed] = await Promise.all([deploy(hidden, [OURS]), deploy(hidden, [OURS]), deploy(hidden, [OURS], {runs, kept: line}), deploy(hidden, [OURS], {runs})]);
  for (const r of [first, again, renewed]) {
    assert.equal(r.codes.length, 1, r.text); assert.match(r.codes[0], /^([2-9a-hjkmnp-z]{4}-){3}[2-9a-hjkmnp-z]{4}$/); assert.deepEqual([r.kept, r.mode], [`https://${hidden.address}/#${r.codes[0]}\n`, 0o600]); assert.ok(!r.text.includes(r.codes[0])); assert.match(r.text, /The code that opens a link is new/); assert.ok(changed(r).every(a => a.includes(`${PLAIN}-k3v9x2`)), changed(r).join());
  }
  assert.notEqual(first.codes[0], again.codes[0]); assert.deepEqual([first.made, renewed.made, renewed.inherits], [1, 0, "CODES"]);   // a new code, and the other secret as it was
  assert.deepEqual([later.codes, later.kept, later.made, later.inherits], [[], line, 0, "CODES,OPENING"]);
});
test("is done only when the pages are there too, which may come later than the server's answers", async () => {
  const r = await deploy(ours, [OURS, "--close"], {runs: [{commit: HEAD, closed: false}], late: 2}); assert.equal(r.code, 0, r.text); assert.equal(r.looked, 5); assert.match(r.text, /is closed, commit/);
});
test("going back keeps a closed server closed, and asks first", async () => {
  const runs = [{commit: OLD, closed: false}, {commit: HEAD, closed: false}, {commit: HEAD, closed: true}];
  const no = await deploy(ours, [OURS, "--back"], {runs, tty: "n"}); assert.equal(no.code, 1, no.text); assert.deepEqual(changed(no), []);
  const r = await deploy(ours, [OURS, "--back"], {runs, tty: "y"}); assert.equal(r.code, 0, r.text); assert.deepEqual(r.up.at(-1), {commit: OLD, closed: true, secret: true});
});
test("the first deploy makes up the secret, which is not shown, and is open only when the server says so", async () => {
  const {code, text, up, made} = await deploy(ours, [OURS], {}); if (git("status", "--porcelain", "--", ".")) { assert.match(text, /Commit first/); return; }   // while something is being changed
  assert.deepEqual(up, [{commit: HEAD, closed: false, secret: true}]); assert.match(text, new RegExp(`is open, commit ${HEAD}`)); assert.doesNotMatch(text, /[\w-]{43}/); assert.equal(code, 1); assert.match(text, /Stopped: node tools\/live-check\.mjs failed/);   // there are no pages to look at here
  const later = await deploy(ours, [OURS], {runs: [{commit: OLD, closed: false}]}); assert.deepEqual([made, later.up.length, later.made], [1, 2, 0], later.text);   // a new one would make the day's codes new
});
test("the secret of the first deploy is gone from this computer, also when it is stopped halfway", async () => {
  if (git("status", "--porcelain", "--", ".")) return;   // while something is being changed
  await Promise.all(["SIGINT", "SIGTERM", "SIGHUP"].map(async kill => { const r = await deploy(ours, [OURS], {kill}); assert.deepEqual([r.code, r.made, r.lies, r.kept], [1, 1, [1, 0], null], r.text); assert.match(r.text, new RegExp(`Stopped by ${kill}`)); }));
});
test("a server that somebody has changed in the dashboard is not written over", async () => {
  const r = await deploy(ours, [OURS, "--close"], {runs: [{commit: HEAD, closed: false}], by: "dash"}); assert.equal(r.code, 1, r.text); assert.match(r.text, /EXTRA/); assert.match(r.text, /Aborting the upload operation because of conflicts/); assert.deepEqual(changed(r), []);
});
test("a question that Cloudflare could not answer is not an answer", async () => {
  for (const act of [[], ["--close"]]) { const r = await deploy(ours, [OURS, ...act], {runs: [{commit: HEAD, closed: false}], fails: /\/(deployments|versions)/}); assert.equal(r.code, 1, r.text); assert.match(r.text, /did not answer wrangler deployments/); assert.deepEqual([r.made, changed(r)], [0, []]); }
});
test("another address than the one in the file is noticed at once", async () => {
  const r = await deploy({...ours, address: `${PLAIN}.other.workers.dev`}, [OURS, "--close"], {runs: [{commit: HEAD, closed: false}]}); assert.equal(r.code, 1, r.text); assert.match(r.text, new RegExp(`The server is at .*${ADDRESS.replaceAll(".", "\\.")}, not at`));
});
test("histories are open only where the start page says how long they are kept", () => {
  const read = f => readFileSync(new URL(`../${f}`, import.meta.url), "utf8"), is = /"HISTORY": "([^"]*)"/.exec(read("wrangler.jsonc"))[1];
  assert.equal(/histor/i.test(read("site/index.html")), is === "open"); for (const page of ["l.html", "live.js", "r.html", "report.js"]) assert.doesNotMatch(read(`site/${page}`).replaceAll("history.replaceState", ""), /histor/i, page);
});
test("without a terminal nothing is done that wrangler would ask about", async () => {
  await Promise.all([[ours, "--remove"], [ours, "--back"], [own], [own, "--close"], [own, "--back"]].map(async ([local, ...act]) => { const r = await deploy(local, [OURS, ...act], {runs: [{commit: HEAD, closed: false}]}); assert.equal(r.code, 1, r.text); assert.match(r.text, /Only by hand/); assert.deepEqual(r.asked, []); }));
});
test("a commit that is not here, or no server, is said and nothing is done", async () => {
  const r = await deploy(ours, [OURS, "--close"], {runs: [{commit: "0123456789ab", closed: false}]}); assert.equal(r.code, 1); assert.match(r.text, /not in this repository/); assert.deepEqual(changed(r), []);
  const none = await deploy(ours, [OURS, "--close"]); assert.equal(none.code, 1); assert.match(none.text, /no server to close/); assert.deepEqual(changed(none), []);
});
test("nor with a terminal, when what is written goes somewhere else", async () => {
  await Promise.all([[ours, "--remove"], [own, "--close"]].map(async ([local, act]) => { const r = await deploy(local, [OURS, act], {runs: [{commit: HEAD, closed: false}], tty: "y", piped: true}); assert.match(r.text, /Only by hand/); assert.deepEqual(r.asked, []); }));
});
test("a domain that is another server's is not taken without a yes, also with CI set", async () => {
  await Promise.all([["n", {CI: "true", GITHUB_ACTIONS: "true"}], ["n", {CI: ""}], ["y", {CI: "true"}]].map(async ([tty, vars]) => {
    const r = await deploy(own, [OURS, "--close"], {runs: [{commit: HEAD, closed: false}], taken: true, tty, vars}); assert.match(r.text, /used as a domain for "another"/);
    assert.equal(r.code, tty === "y" ? 0 : 1, r.text); assert.equal(changed(r).some(a => /^PUT .*\/domains\/records$/.test(a)), tty === "y", changed(r).join());
  }));
});
test("removing asks here and in wrangler, and takes the server and nothing else", async () => {
  const runs = [{commit: HEAD, closed: false}];
  for (const vars of [{CI: "true", GITHUB_ACTIONS: "true"}, {CI: ""}]) for (const tty of ["n", "", ["y", "n"]]) { const no = await deploy(ours, [OURS, "--remove"], {runs, tty, vars}); assert.deepEqual(changed(no), [], no.text); assert.equal(/Are you sure/.test(no.text), Array.isArray(tty), no.text); }
  const r = await deploy(ours, [OURS, "--remove"], {runs, tty: "y", kept: "x"}); assert.equal(r.code, 0, r.text); assert.deepEqual([r.up, r.kept], [[], null]); assert.ok(changed(r).every(a => a.startsWith(`DELETE /accounts/${OURS}/`) && a.includes(PLAIN)), changed(r).join());
});
});
