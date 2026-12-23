import { env } from "cloudflare:workers";
import { runInDurableObject } from "cloudflare:test";
import { describe, expect, it, vi } from "vitest";
import type { Past } from "../worker/wire";
import { daysOf } from "../site/laps.js";
import { DONGLES_MAX, HISTORIES_MAX, HISTORY_LAPS, HISTORY_SESSIONS, SESSION_LAPS, TRACKS_MAX } from "../worker/limits";
import { at, keeper, lap, newCaller, Page, post, set, T0, view } from "./tools";

const DAY = 86_400_000, home = { k: "home", name: "Backyard", place: 1 };
interface Kept { id: string; key: string; url: string }
const open = async (): Promise<Kept> => { const r = await post("/api/history", { v: 1 }); expect(r.status).toBe(201); return r.json(); };
const recovery = (h: Kept | string) => (typeof h === "string" ? h : h.url).split("#")[1]!.split(".")[1]!;
const ask = async (id: string, act: string, body: unknown) => { const r = await post(`/api/history/${id}${act && `/${act}`}`, body); return { status: r.status, body: await r.json() as any }; };
const look = async (h: Kept, key = h.key): Promise<Past> => { const r = await ask(h.id, "look", { key }); expect(r.status).toBe(200); return r.body; };
const push = (h: Kept, n: number, more = {}, key = h.key) => ask(h.id, "", { v: 1, key, n, tag: `t${n}`, now: T0, put: [], del: [], ...more });
/** A pilot's laps in a session, whenever. */
const whole = (s: string, name = "Ada") => ({ s, name, from: 0, to: 3e12 });
const flown = (p: { runs: { laps: number[] }[] }) => p.runs.flatMap(r => r.laps);
const stub = (h: Kept) => env.HISTORIES.getByName(h.id);

describe("a history", () => {
  it("keeps sessions with their track, runs apart, the latest first", async () => {
    const h = await open();
    const when = (n: number, extra = 0) => ({ at: T0 + 12_000 * n + extra, ms: 12_000 });
    await push(h, 1, { set: { ...set({ s: "a" }), track: home }, put: [lap(1, { s: "a", ...when(1) }), lap(2, { s: "a", ...when(2) }), lap(4, { s: "a", ...when(4, 60_000) })] });
    await push(h, 2, { set: { ...set({ s: "b" }), track: { ...home, place: 2 } }, put: [lap(9, { s: "b", at: T0 + 2 * DAY, ms: 11_000 })] });
    expect(await look(h)).toEqual({ you: "dongle", tracks: [home], sessions: [
      { s: "b", track: "home", place: 2, pilots: [{ name: "Ada", runs: [{ at: T0 + 2 * DAY, laps: [11_000] }] }] },
      { s: "a", track: "home", place: 1, pilots: [{ name: "Ada", runs: [{ at: T0 + 12_000, laps: [12_000, 12_000] }, { at: T0 + 108_000, laps: [12_000] }] }] }] });
  });
  it("takes a batch once, a lap out, and counts a round's laps once", async () => {
    const h = await open(), first = { set: set({ s: "p1" }), put: [lap(1, { s: "p1" }), lap(2, { s: "p1" })] };
    expect((await push(h, 1, first)).body).toEqual({ n: 1 }); expect((await push(h, 1, first)).body).toEqual({ n: 1 });
    expect(await push(h, 1, { tag: "x" })).toEqual({ status: 409, body: { error: "order", n: 1 } });
    await push(h, 2, { set: set({ s: "r1", kind: "race" }), put: [lap(2, { id: "7.1.0:2", s: "r1", r: "1" })] });   // the same pass, seen as a round
    expect((await look(h)).sessions.map(s => [s.s, s.pilots.flatMap(flown).length])).toEqual([["r1", 1], ["p1", 1]]);
    await push(h, 3, { del: [at(lap(1, { s: "p1" })), at(lap(77))] }); expect((await look(h)).sessions.map(s => s.s)).toEqual(["r1"]);
  });
  it("changes a track, a session's track, and forgets a session or a pilot", async () => {
    const h = await open(), two = [{ k: "ada", name: "Ada", ch: "R1", c: 0 }, { k: "nils", name: "Nils", ch: "R2", c: 1 }];
    await push(h, 1, { set: set({ s: "a", pilots: two }), put: [lap(1, { s: "a" }), lap(2, { s: "a", p: "nils" })] }); await push(h, 2, { set: set({ s: "b" }), put: [lap(3, { s: "b" })] });
    expect((await ask(h.id, "change", { key: h.key, track: { k: "home", name: "Home" }, move: [{ s: "a", track: "home", place: 1 }] })).status).toBe(200);
    await push(h, 3, { set: set({ s: "a", pilots: two }) });   // the timer's page still says no track
    expect((await look(h)).sessions.find(s => s.s === "a")).toMatchObject({ track: "home" });
    await ask(h.id, "change", { key: h.key, forget: "NILS", drop: [whole("b")] });
    const past = await look(h); expect(past.sessions.map(s => [s.s, s.pilots.map(p => p.name)])).toEqual([["a", ["Ada"]]]);
    expect(await runInDurableObject(stub(h), (_, s) => { const x = s.storage.kv.get("head") as any; return [x.laps, x.sessions, JSON.stringify(s.storage.sql.exec("SELECT * FROM session").toArray()).includes("Nils")]; })).toEqual([1, 1, false]);
  });
});

describe("what the pilot deletes in a history stays deleted", () => {
  const two = [{ k: "ada", name: "Ada", ch: "R1", c: 0 }, { k: "nils", name: "Nils", ch: "R2", c: 1 }], now = Date.now();
  const old = (n: number, more = {}) => lap(n, { at: now - 3_600_000 + n * 1000, ...more }), late = (n: number, more = {}) => lap(n, { at: now + 3_600_000 + n * 1000, ...more });
  const shown = async (h: Kept) => (await look(h)).sessions.map(s => [s.s, ...s.pilots.map(p => `${p.name} ${flown(p).length}`)]);
  const all = (h: Kept) => runInDurableObject(stub(h), (_, s) => JSON.stringify([[...s.storage.kv.list()].map(([, v]) => v), ...["flown", "session", "deleted"].map(t => s.storage.sql.exec(`SELECT * FROM ${t}`).toArray())]));

  it("a session, though another computer sends its laps again", async () => {
    const h = await open(), sent = { now, set: set({ s: "a" }), put: [old(1, { s: "a" }), old(2, { s: "a" })] }; await push(h, 1, sent); await push(h, 2, { now, set: set({ s: "b" }), put: [old(3, { s: "b" })] });
    await ask(h.id, "change", { key: h.key, drop: [whole("a")] }); expect((await push(h, 3, sent)).status).toBe(200); expect(await shown(h)).toEqual([["b", "Ada 1"]]);
    await push(h, 4, { ...sent, put: [...sent.put, late(9, { s: "a" })] }); expect(await shown(h)).toEqual([["a", "Ada 1"], ["b", "Ada 1"]]);   // still flying in it: what comes after is new
  });
  it("whatever the clock of the computer with the laps says", async () => {
    const h = await open(), slow = 7 * DAY, sent = { now: now - slow, set: set({ s: "a" }), put: [old(1, { s: "a" })] }; sent.put[0]!.at -= slow; await push(h, 1, sent); await ask(h.id, "change", { key: h.key, drop: [whole("a")] });
    await push(h, 2, { ...sent, put: [...sent.put, late(2, { s: "a", at: now - slow + 60_000 })] }); expect(await shown(h)).toEqual([["a", "Ada 1"]]);
  });
  it("a pilot, with the name", async () => {
    const h = await open(), sent = { now, set: set({ s: "a", pilots: two }), put: [old(1, { s: "a" }), old(2, { s: "a", p: "nils" })] }; await push(h, 1, sent);
    await ask(h.id, "change", { key: h.key, forget: "nils" }); await push(h, 2, sent); await push(h, 3, { now, set: set({ s: "c", pilots: two }), put: [old(1, { s: "c" }), old(5, { s: "c", p: "nils" })] });
    await push(h, 4, { now, put: [old(6, { s: "a", p: "nils" })] }); expect((await shown(h)).flat().join()).not.toContain("Nils"); expect(await all(h)).not.toMatch(/nils/i);
    await push(h, 5, { ...sent, put: [late(7, { s: "a", p: "nils" })] }); expect((await shown(h)).flat()).toContain("Nils 1");
  });
  it("laps that a round and the practice around it both have", async () => {
    const h = await open(); await push(h, 1, { now, set: set({ s: "p1" }), put: [old(1, { s: "p1" }), old(2, { s: "p1" })] });
    await push(h, 2, { now, set: set({ s: "r1", kind: "race" }), put: [old(1, { s: "r1", id: "x1" }), old(2, { s: "r1", id: "x2" })] }); expect(await shown(h)).toEqual([["r1", "Ada 2"]]);
    await ask(h.id, "change", { key: h.key, drop: [whole("r1")] }); expect(await shown(h)).toEqual([]); await push(h, 3, { now, set: set({ s: "p1" }), put: [old(1, { s: "p1" })] }); expect(await shown(h)).toEqual([]);
  });
  it("one pilot's day, and nobody else's and no other day", async () => {
    const h = await open(), day = Date.UTC(2026, 5, 2), at = (d: number, n: number) => day + d * DAY + 43_200_000 + n * 13_000, fly = (s: string, d: number, p: string, n: number) => lap(n, { s, p, id: `${p}${d}:${n}`, at: at(d, n) });
    await push(h, 1, { now, set: set({ s: "a", pilots: two }), put: [fly("a", 0, "ada", 1), fly("a", 0, "nils", 1), fly("a", 1, "ada", 1), fly("a", 1, "nils", 1)] });
    expect((await ask(h.id, "change", { key: h.key, drop: [{ s: "a", name: "ADA", from: day, to: day + DAY }] })).status).toBe(200);
    expect((await look(h)).sessions[0]!.pilots.map(p => [p.name, ...p.runs.map(r => r.at)])).toEqual([["Ada", at(1, 1)], ["Nils", at(0, 1), at(1, 1)]]);
    await push(h, 2, { now, set: set({ s: "a", pilots: two }), put: [fly("a", 0, "ada", 1), { ...fly("a", 1, "ada", 1), ms: 11_111 }, fly("a", 0, "nils", 2)] });   // sent again: the deleted one is refused, one that is there may be corrected, and another pilot's is new
    expect((await look(h)).sessions[0]!.pilots.map(p => [p.name, flown(p)])).toEqual([["Ada", [11_111]], ["Nils", [12_001, 12_002, 12_001]]]);
  });
  it("the laps of those without a name, alone", async () => {
    const h = await open(), sent = { now, set: set({ s: "a", pilots: [two[0], { k: "s3", name: "", ch: "R4", c: 3 }] }), put: [old(1, { s: "a" }), old(2, { s: "a", p: "s3" })] }; await push(h, 1, sent);
    expect((await ask(h.id, "change", { key: h.key, forget: "" })).status).toBe(200); expect(await shown(h)).toEqual([["a", "Ada 1"]]); await push(h, 2, sent); expect(await shown(h)).toEqual([["a", "Ada 1"]]);
  });
  it("also when the day's room is used up", async () => {
    const h = await open(); await push(h, 1, { now, set: set({ s: "a" }), put: [old(1, { s: "a" })] });
    await runInDurableObject(stub(h), (_, s) => { const x = s.storage.kv.get("head") as any; x.left = -5; s.storage.kv.put("head", x); });
    const day = (f: (d: any) => void) => runInDurableObject(env.COUNT.getByName("all"), (_, s) => { const d = s.storage.kv.get("day") as any; f(d); s.storage.kv.put("day", d); }); await day(d => { d.all.rows += 1e6; });
    expect((await push(h, 2)).status).toBe(503); expect((await ask(h.id, "change", { key: h.key, drop: [whole("a")] })).status).toBe(200); expect((await ask(h.id, "change", { key: h.key, forget: "Ada" })).status).toBe(200);
    await day(d => { d.all.rows -= 1e6; }); await runInDurableObject(stub(h), o => { (o as any).refused.clear(); });   // tomorrow
    expect(await shown(h)).toEqual([]);
  });
  it("the uploader of another computer brings nothing back, and goes on with what is flown after", async () => {
    const a = keeper(), b = keeper(); a.time = b.time = now; a.share.start(); await a.pass(100); const h = { ...a.share.keys(), url: "" } as Kept; b.share.use(h.id, h.key); await b.pass(100);
    const fly = (page: Page, ns: number[]) => ({ ...view(page, ns, { track: home, now: 5_000_000 + page.time - now }), laps: ns.map(n => ({ id: `7.0:${n}`, p: "ada", ms: 12_000 + n, at: 4_000_000 + n * 13_000 })) });
    a.share.sync(fly(a, [1, 2])); await a.pass(2000); await ask(h.id, "change", { key: h.key, drop: (await look(h)).sessions.map(s => whole(s.s)) });
    b.share.sync(fly(b, [1, 2, 3])); await b.pass(5000); expect(b.state.left).toBe(0); expect(await shown(h)).toEqual([]);
    b.time += 60_000; b.share.sync(fly(b, [1, 2, 3, 90])); await b.pass(5000); expect((await shown(h)).map(s => s[1])).toEqual(["Ada 1"]);
  });
  it("a lap given to another pilot is not kept for both", async () => {
    const page = keeper(); page.share.start(); await page.pass(100); const h = { ...page.share.keys(), url: "" } as Kept, v = view(page, [1, 2], { pilots: two }); page.share.sync(v); await page.pass(2000);
    page.share.sync({ ...v, laps: v.laps.map((l, i) => i ? { ...l, p: "nils" } : l) }); await page.pass(61_000); expect((await look(h)).sessions[0]!.pilots.map(p => `${p.name} ${flown(p).length}`).sort()).toEqual(["Ada 1", "Nils 1"]);
  });
});

describe("its keys", () => {
  it("the dongle's key is replaced only when the new one has arrived", async () => {
    const h = await open(), r = await ask(h.id, "renew", { key: h.key, what: "dongle" }); expect(r.status).toBe(200);
    await look(h); const again = await ask(h.id, "renew", { key: h.key, what: "dongle" });   // the first new one got lost on its way
    await look(h, again.body.key);
    expect((await ask(h.id, "look", { key: h.key })).status).toBe(403); expect((await ask(h.id, "look", { key: r.body.key })).status).toBe(403);
  });
  it("whoever has the dongle cannot shut its owner out, and a recovery link can shut out all others", async () => {
    const h = await open(), mine = recovery(h), renew = (key: string, what: string) => ask(h.id, "renew", { key, what });
    for (const what of ["all", "recovery"]) expect(await renew(h.key, what)).toEqual({ status: 403, body: { error: "recovery" } });
    const links = [await renew(mine, "recovery"), await renew(mine, "recovery")].map(r => { expect(r.status).toBe(200); expect(r.body.key).toBeUndefined(); return recovery(r.body.url); });
    expect((await renew(mine, "recovery")).status).toBe(413);   // no more, and none of them took the place of another
    for (const key of [mine, ...links]) expect((await look(h, key)).you).toBe("recovery");
    const dongles: string[] = []; for (let i = 1; i < DONGLES_MAX; i++) { const r = await renew(mine, "dongle"); expect(r.status).toBe(200); dongles.push(r.body.key); } expect((await renew(mine, "dongle")).status).toBe(413);
    for (const key of [h.key, ...dongles]) expect((await look(h, key)).you).toBe("dongle"); expect((await renew(dongles[0]!, "dongle")).status).toBe(200);   // in its own place there is room
    const all = await renew(links[0]!, "all");
    for (const key of [h.key, mine, ...links, ...dongles]) expect((await ask(h.id, "look", { key })).status).toBe(403);
    await look(h, all.body.key); await look(h, recovery(all.body.url));
  });
  it("stores no key, and answers a wrong address or key without storing", async () => {
    const h = await open(), wrong = "A".repeat(43);
    const kept = await runInDurableObject(stub(h), (_, s) => JSON.stringify([...s.storage.kv.list()])); expect(kept).not.toContain(h.key); expect(kept).not.toContain(recovery(h));
    for (const act of ["", "look", "change", "renew", "erase"]) {
      const body = { v: 1, key: wrong, n: 1, tag: "t", now: T0, what: "all" };
      expect([act, (await ask(h.id, act, body)).status, (await ask("A".repeat(22), act, body)).status]).toEqual([act, 403, 404]);
    }
    expect((await ask(h.id, "nothing", { key: h.key })).status).toBe(404);
  });
});

describe("its bounds", () => {
  it("is deleted at once", async () => {
    const h = await open(); expect((await ask(h.id, "erase", { key: h.key })).status).toBe(200); expect((await ask(h.id, "look", { key: h.key })).status).toBe(404);
  });
  it("takes no more than it has room for, and nothing of a batch that is too much", async () => {
    const h = await open(), put = Array.from({ length: 100 }, (_, i) => lap(i));
    const head = (f: (x: any) => void) => runInDurableObject(stub(h), (_, s) => { const x = s.storage.kv.get("head") as any; f(x); s.storage.kv.put("head", x); });
    await head(x => { x.laps = HISTORY_LAPS - 50; }); expect((await push(h, 1, { set: { ...set(), track: home }, put })).body.error).toBe("full"); expect((await look(h)).tracks).toEqual([]);
    await head(x => { x.laps = 0; }); expect((await push(h, 1, { put })).status).toBe(200);
    for (let n = 2; n <= SESSION_LAPS / 100; n++) await push(h, n, { put: put.map((_, i) => lap(n * 100 + i)) });
    expect((await push(h, SESSION_LAPS / 100 + 1, { put: [lap(99_999)] })).body.error).toBe("full");
  });
  it("has so many tracks and sessions, and keeps the name a track got on its page", async () => {
    const h = await open(), track = (n: number, name = `T${n}`) => ask(h.id, "change", { key: h.key, track: { k: `t${n}`, name } }); for (let n = 0; n < TRACKS_MAX; n++) expect((await track(n)).status).toBe(200);
    expect((await track(TRACKS_MAX)).body.error).toBe("full"); expect((await track(3, "Garden")).status).toBe(200); expect((await push(h, 1, { set: { ...set(), track: { k: "new", name: "New", place: 1 } }, put: [lap(1)] })).status).toBe(413);
    await push(h, 1, { set: { ...set(), track: { k: "t3", name: "T3", place: 1 } }, put: [lap(1)] }); expect((await look(h)).tracks.find(t => t.k === "t3")!.name).toBe("Garden");
    await runInDurableObject(stub(h), (_, s) => { const x = s.storage.kv.get("head") as any; x.sessions = HISTORY_SESSIONS; s.storage.kv.put("head", x); });
    expect((await push(h, 2, { set: set({ s: "one-more" }), put: [lap(2, { s: "one-more" })] })).body.error).toBe("full"); expect((await push(h, 2, { set: set(), put: [lap(2)] })).status).toBe(200);
  });
  it("one address asks so many times a minute", async () => {
    const h = await open(), wrong = { v: 1, key: "A".repeat(43), n: 1, tag: "t", now: T0 }, codes = async (path: string, body: object, n: number) => { const ip = newCaller(), got: number[] = []; for (let i = 0; i < n; i++) got.push((await post(`/api/history${path}`, body, ip)).status); return [got.filter(x => x !== 429).length, got.at(-1)]; };
    const [opened, a] = await codes("", { v: 2 }, 12), [looked, b] = await codes(`/${h.id}/look`, wrong, 90), [pushed, c] = await codes(`/${h.id}`, wrong, 130); expect([a, b, c]).toEqual([429, 429, 429]);
    expect(opened).toBeLessThanOrEqual(6); expect(looked).toBeLessThanOrEqual(61); expect(pushed).toBeLessThanOrEqual(91); expect(pushed).toBeGreaterThan(61);
  });
  it("there are only so many", async () => {
    const fill = (f: string) => runInDurableObject(env.COUNT.getByName("all"), (_, s) => { s.storage.sql.exec(f); });
    await fill(`WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < ${HISTORIES_MAX} - 1 - (SELECT count(*) FROM there WHERE sort = 'history')) INSERT INTO there SELECT 'x' || i, 'history', 9e15 FROM n`);
    const h = await open(); expect((await post("/api/history", { v: 1 })).status).toBe(503);
    await ask(h.id, "erase", { key: h.key }); await open(); await fill(`DELETE FROM there WHERE o LIKE 'x%'`);
  });
  it("a year of flying takes little room", async () => {
    const h = await open(); let n = 0; 
    for (let d = 0; d < 48; d++) { for (let b = 0; b < 2; b++) await push(h, ++n, { set: { ...set({ s: `p7.0.${d}` }), track: home }, put: Array.from({ length: 100 }, (_, i) => lap(i, { id: `31234.3:${d * 1e6 + b * 1e5 + i * 997 + 1e6}`, s: `p7.0.${d}`, at: T0 + d * DAY + (b * 100 + i) * 13_000, ms: i % 12 ? 13_000 : 9_000 })) }); }
    const [size, laps] = await runInDurableObject(stub(h), (_, s) => [s.storage.sql.databaseSize, (s.storage.kv.get("head") as any).laps]);
    console.log(`${laps} laps in ${Math.round(size / 1024)} KiB`); expect(laps).toBe(9600); expect(size).toBeLessThan(1_000_000);
    expect(JSON.stringify(await look(h)).length).toBeLessThan(100_000);
  });
});

describe("the uploader, for a history", () => {
  const begin = async () => { const page = keeper(); page.share.start(); await page.pass(100); expect(page.state.step).toBe("live"); return { page, h: { ...page.share.keys(), url: page.state.url } as Kept }; };
  const noted = (page: Page, laps: number[], more = {}) => view(page, laps, { track: home, ...more });
  const count = async (h: Kept) => (await look(h)).sessions.map(s => s.pilots.flatMap(flown).length);

  it("sends once a minute at most, and nothing when nothing is new", async () => {
    const { page, h } = await begin();
    for (let n = 1; n <= 20; n++) { page.share.sync(noted(page, Array.from({ length: n }, (_, i) => i + 1))); await page.pass(13_000); }
    await page.pass(60_000); expect(await count(h)).toEqual([20]);
    const sent = page.sent.length; expect(sent).toBeLessThan(9); await page.pass(3_600_000); expect(page.sent.length).toBe(sent);
  });
  it("goes on from another computer, and one that was away", async () => {
    const { page: a, h } = await begin(), b = keeper(); b.share.use(h.id, h.key);
    a.share.sync(noted(a, [1, 2])); await a.pass(2000);
    b.share.sync(noted(b, [1, 2, 3])); await b.pass(5000); expect(await count(h)).toEqual([3]);
    a.time += 90_000; a.share.sync(noted(a, [1, 2, 3, 4])); await a.pass(5000); expect(await count(h)).toEqual([4]);
  });
  it("counts a pass once, whichever computers tell of it and whatever their clocks say", async () => {
    for (const skew of [1500, -1500, 20 * 60_000, -400 * DAY]) {
      const { page: a, h } = await begin(), b = keeper(); b.skew = skew; b.share.use(h.id, h.key);
      a.share.sync(noted(a, [1, 2, 3])); await a.pass(2000); b.share.sync(noted(b, [1, 2, 3, 4], { s: "p7.0.1", track: null })); await b.pass(2000);   // the other one has not been told of the track, and has begun anew
      const race = noted(b, [2, 3], { s: "r7.1", kind: "race" }); race.laps = race.laps.map(l => ({ ...l, id: `7.1.0:${l.at}` })); b.share.sync(race); await b.pass(61_000);
      const past = await look(h); expect(past.sessions.flatMap(s => s.pilots).flatMap(flown).sort()).toEqual([12_001, 12_002, 12_003, 12_004]); expect(daysOf(past, "Ada").find(d => d.track === "home")!.laps.length).toBeGreaterThanOrEqual(3);
      expect((await runInDurableObject(stub(h), (_, s) => s.storage.sql.exec("SELECT * FROM start").toArray())).length).toBe(1);
    }
  });
  it("two starts with the same number are two, a day apart", async () => {
    const h = await open(), put = (n: number, start: number) => push(h, n, { now: Date.now(), set: { ...set({ s: `d${n}` }), start: { k: "7", at: start } }, put: [lap(n, { s: `d${n}`, at: start + 60_000 })] });
    const now = Date.now(); await put(1, now - 3 * DAY); await put(2, now - DAY); expect((await look(h)).sessions.map(s => Math.round((s.pilots[0]!.runs[0]!.at - now) / DAY))).toEqual([-1, -3]);
  });
  it("gives laps the right day, though the computer's clock is years wrong", async () => {
    const { page, h } = await begin(); page.skew = Date.UTC(1999, 0, 1) - page.time; page.share.sync(noted(page, [1, 2])); await page.pass(2000); expect(page.state).toMatchObject({ step: "live", left: 0 });
    const run = (await look(h)).sessions[0]!.pilots[0]!.runs[0]!; expect(Math.abs(run.at - (Date.now() - 1_000_000 + 1_000_000 + 13_000))).toBeLessThan(10_000);
  });
  it("puts a timer that was left on overnight on two days, with each lap's own", async () => {
    const { page, h } = await begin(), clock = () => { vi.useFakeTimers({ toFake: ["Date"], now: page.time }); }; clock(); const night = (ns: number[]) => noted(page, [], { laps: ns.map(n => ({ id: `7.0:${n}`, p: "ada", ms: 12_000, at: 1_000_000 + n * 13_000 + (n > 10 ? DAY : 0) })) });
    page.share.sync(night([1, 2])); await page.pass(2000); page.time += DAY; clock(); page.share.sync(night([1, 2, 11, 12, 13])); await page.pass(200_000); expect(page.state.left).toBe(0);
    const past = await look(h), days = daysOf(past, "Ada"); expect(days.map(d => d.laps.length)).toEqual([3, 2]); expect(past.sessions.length).toBe(2); expect(past.sessions.every(s => s.pilots[0]!.name === "Ada" && s.track === "home")).toBe(true);
    await ask(h.id, "change", { key: h.key, move: days[0]!.s.map(s => ({ s, track: "", place: 1 })) }); expect(daysOf(await look(h), "Ada").map(d => d.track)).toEqual(["", "home"]);
    page.share.sync(night([1, 11, 12, 13])); await page.pass(61_000); expect(daysOf(await look(h), "Ada").map(d => d.laps.length)).toEqual([3, 1]); vi.useRealTimers();   // taken out on the timer's page, on the first day
  });
  it("keeps in the browser only what the page shows now", async () => {
    const { page } = await begin(); for (let n = 0; n < 5; n++) { page.share.sync(noted(page, [1, 2, 3].map(x => n * 10 + x), { s: `p7.${n}` })); await page.pass(61_000); }
    expect(Object.keys(JSON.parse(page.store.get("c5history")!).known).length).toBe(3);
  });
  it("lets go of laps for a history that is deleted, and starts a new one", async () => {
    const { page, h } = await begin(); vi.spyOn(console, "error").mockImplementation(() => {}); page.share.sync(noted(page, [1])); await page.pass(2000); await ask(h.id, "erase", { key: h.key });
    page.share.sync(noted(page, [1, 2, 3])); await page.pass(61_000); expect(page.state).toMatchObject({ step: "stopped", why: "gone", left: 0, lost: 2 });
    page.share.forget(); page.share.start(); await page.pass(1000); expect(page.state).toMatchObject({ step: "live", lost: 0 }); expect(page.share.keys().id).not.toBe(h.id);
    page.share.sync(noted(page, [1, 2, 3])); await page.pass(2000); expect(await count({ ...page.share.keys(), url: "" })).toEqual([3]);
  });
  it("tells the same timer number on another day apart", async () => {
    const { page, h } = await begin(); page.share.sync(noted(page, [1])); await page.pass(2000);
    page.time += 40 * DAY; page.share.sync(noted(page, [1], { boot: 9, now: 1_000_000 })); await page.pass(2000);
    page.share.sync(noted(page, [1], { now: 1_000_000 })); await page.pass(61_000); expect((await look(h)).sessions.length).toBe(2);
  });
  it("a pilot no longer kept loses nothing kept before", async () => {
    const { page, h } = await begin(); page.share.sync(noted(page, [1, 2])); await page.pass(2000);
    page.share.sync(noted(page, [], { pilots: [] })); await page.pass(61_000); expect(await count(h)).toEqual([2]);
  });
  it("stops when the key is no longer good, and goes on with a new one", async () => {
    const { page, h } = await begin(); vi.spyOn(console, "error").mockImplementation(() => {});
    const all = await ask(h.id, "renew", { key: recovery(h), what: "all" });
    page.share.sync(noted(page, [1])); await page.pass(2000); expect(page.state).toMatchObject({ step: "stopped", why: "key" });
    page.share.use(h.id, all.body.key); page.share.sync(noted(page, [1, 2])); await page.pass(61_000); expect(await count({ ...h, key: all.body.key })).toEqual([2]);
    expect(page.store.get("c5history")).toBeTruthy(); page.share.saved(); expect(page.state.url).toBe("");
  });
  it("is apart from a live link in the same browser", async () => {
    const { page, h } = await begin(), live = new Page(); live.store = page.store; live.ip = newCaller(); live.load(); await live.open();
    live.share.sync(view(live, [1])); page.share.sync(noted(page, [1])); await live.pass(2000); await page.pass(2000);
    expect(await count(h)).toEqual([1]); expect(live.sent.at(-1).set.track).toBeUndefined(); expect(live.state.left).toBe(0);
  });
});
