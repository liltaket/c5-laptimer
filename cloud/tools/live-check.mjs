// Checks a running server from outside, with invented laps that are deleted afterwards. Leaves nothing behind but one of today's links and histories.
//   node tools/live-check.mjs https://laps.example --code-file <where deploy.mjs wrote the code that opens a link> [--no-limits]
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";

const base = new URL(process.argv[2] ?? "").origin, limits = !process.argv.includes("--no-limits"), at = process.argv.indexOf("--code-file");
const code = at < 0 ? "" : readFileSync(process.argv[at + 1], "utf8").trim().split("#").pop(); assert.ok(code, "Which code opens a link? --code-file <file>");   // never written out
const post = async (path, body) => { const r = await fetch(base + path, {method: "POST", body: typeof body === "string" ? body : JSON.stringify(body), signal: AbortSignal.timeout(15000)}); return {status: r.status, body: await r.json(), headers: r.headers}; };
const ok = what => console.log("ok  ", what);
/** A friend: every message, and why it was closed. */
const friend = id => new Promise((done, no) => {
  const f = {news: [], closed: null, waiting: []}, ws = new WebSocket(`${base.replace(/^http/, "ws")}/api/links/${id}/live`), tell = () => { for (const w of f.waiting) w(); };
  f.until = async (what, is, ms = 10000) => { const t = Date.now(); while (!is(f)) { if (Date.now() - t > ms) assert.fail(`${what}: ${JSON.stringify(f.news).slice(0, 300)} ${f.closed}`); await new Promise(r => { f.waiting = [r]; setTimeout(r, 500); }); } };
  ws.onmessage = e => { f.news.push(JSON.parse(e.data)); tell(); done(f); }; ws.onclose = e => { f.closed = e.code; tell(); done(f); }; ws.onerror = () => { if (!f.news.length && f.closed === null) no(new Error("no connection for a friend")); }; f.leave = () => ws.close();
});

for (const [path, type] of [["/", "text/html"], ["/l", "text/html"], ["/r", "text/html"], ["/h", "text/html"], ["/live.js", "javascript"], ["/fonts/geist.woff2", "font"]]) {
  const r = await fetch(base + path); assert.equal(r.status, 200, path); assert.match(r.headers.get("content-type") ?? "", new RegExp(type), path);
  if (type === "text/html") { assert.match(r.headers.get("content-security-policy") ?? "", /default-src 'none'/, path); assert.equal(r.headers.get("referrer-policy"), "no-referrer", path); }
  await r.arrayBuffer();
}
assert.equal((await fetch(`${base}/nothing-here`)).status, 404); ok("the pages, with their headers");

assert.match((await fetch(`${base}/`)).headers.get("x-robots-tag") ?? "", /noindex/); const front = (await (await fetch(`${base}/`)).text()).replace(/<(style|script|title|svg)[^]*?<\/\1>|<[^>]*>/g, "").trim(); assert.equal(front, "Lap timer"); ok("nothing on the front page but the name");
for (const wrong of [undefined, "2345-6789-abcd-efgh"]) { const r = await post("/api/links", {v: 1, code: wrong}); assert.deepEqual([r.status, r.body], [403, {error: "code"}]); } ok("no link without the code");
const opened = await post("/api/links", {v: 1, code}); assert.equal(opened.status, 201, opened.body.error === "too many links" ? "As many links are live as there may be: end one, or try again later" : opened.body.error === "code" ? "The server has another code than the one in the file. Delete the file and deploy again: it makes a new one" : JSON.stringify(opened.body));
const {id, key, url} = opened.body; let there = true;
try {
  assert.equal(url, `${base}/l#${id}`); assert.equal(opened.headers.get("access-control-allow-origin"), "*"); ok("a link");
  const now = Date.now(), lap = n => ({id: `check:${n}`, s: "check", p: "a", ms: 12000 + n, at: now - 60000 + n * 13000, r: ""});
  const batch = (n, more) => ({v: 1, key, n, tag: `t${n}`, now, put: [], del: [], ...more});
  const set = {s: "check", kind: "practice", max: 60000, rounds: [], pilots: [{k: "a", name: "Check", ch: "R1", c: 0}]};
  const a = await friend(id), sent = Date.now();
  assert.equal((await post(`/api/links/${id}`, batch(1, {set, put: [lap(1), lap(2)]}))).status, 200);
  await a.until("the laps", f => f.news.some(m => m.laps?.length === 2)); ok(`laps reach a friend, ${Date.now() - sent} ms`);
  assert.equal((await post(`/api/links/${id}`, batch(1, {set, put: [lap(1), lap(2)]}))).status, 200); assert.equal((await post(`/api/links/${id}`, batch(2, {del: [{id: "check:1", s: "check", p: "a"}]}))).status, 200);
  const late = await friend(id); assert.deepEqual(late.news[0].laps.map(l => l.id), ["check:2"]); late.leave(); ok("a repeat counts once, a lap can be taken out, a late friend sees what is left");
  assert.equal((await post(`/api/links/${id}`, {...batch(3), key: "A".repeat(43)})).status, 403); assert.equal((await post(`/api/links/${id}`, "x".repeat(100000))).status, 413); ok("another key and a large request are refused");
  assert.equal((await post(`/api/links/${id}/erase`, {key})).status, 200); there = false;
  // It is told at once, but Node says so only when the connection is down too, or after ten seconds.
  await a.until("told that it is gone", f => f.closed === 4404, 30000); assert.equal((await friend(id)).closed, 4404); ok("deleted");
} finally { if (there) console.log("deleting the link after a failure:", (await post(`/api/links/${id}/erase`, {key})).status); }

/** A history, or that there is none to be had: what the server says, it must do. */
async function histories(open) {
  if (!open) {
    for (const path of ["", `/${"A".repeat(22)}`, ...["look", "change", "renew", "erase"].map(x => `/${"A".repeat(22)}/${x}`)]) { const r = await post(`/api/history${path}`, {v: 1}); assert.deepEqual([path, r.status, r.body], [path, 503, {error: "closed"}]); }
    return ok("histories are closed");
  }
  const kept = await post("/api/history", {v: 1}); assert.equal(kept.status, 201, JSON.stringify(kept.body));
  const h = `/api/history/${kept.body.id}`, own = {key: kept.body.key}; let there = true;
  try {
    assert.match(kept.body.url, new RegExp(`^${base}/h#`)); const now = Date.now(), set = {s: "check", kind: "practice", max: 60000, rounds: [], pilots: [{k: "a", name: "Check", ch: "R1", c: 0}], track: {k: "t", name: "Check", place: 1}};
    assert.equal((await post(h, {v: 1, ...own, n: 1, tag: "t", now, set, put: [{id: "check:1", s: "check", p: "a", ms: 12000, at: now, r: ""}], del: []})).status, 200);
    assert.deepEqual((await post(`${h}/look`, {key: kept.body.url.split(".").pop()})).body.sessions, [{s: "check", track: "t", place: 1, pilots: [{name: "Check", runs: [{at: now, laps: [12000]}]}]}]); assert.equal((await post(`${h}/look`, {key: "A".repeat(43)})).status, 403); assert.equal((await post(`${h}/renew`, {...own, what: "recovery"})).status, 403); ok("a history, read with its recovery link and with no other key; the dongle's key makes no recovery link");
    assert.equal((await post(`${h}/erase`, own)).status, 200); there = false; assert.equal((await post(`${h}/look`, own)).status, 404); ok("deleted");
  } finally { if (there) console.log("deleting the history after a failure:", (await post(`${h}/erase`, own)).status); }
}
const state = await (await fetch(`${base}/api/state`)).json(); assert.equal(state.state, "open"); await histories(state.history === "open");

if (limits) {   // asks for a link that does not exist, so nothing is stored
  const got = []; for (let i = 0; i < 12; i++) got.push(...await Promise.all(Array.from({length: 20}, () => post(`/api/links/${"A".repeat(22)}`, {}).then(r => r.status))));
  assert.ok(got.includes(429), `240 requests at once, and none was refused: ${[...new Set(got)]}`); ok(`the rate limit: ${got.filter(s => s === 429).length} of ${got.length} refused`);
}
