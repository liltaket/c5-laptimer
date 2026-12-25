// What one user, and all together, may use in a day.
import { env, runInDurableObject } from "cloudflare:test";
import { afterAll, beforeAll, beforeEach, describe, expect, it, vi } from "vitest";
import { caller } from "../worker/index";
import { A_DAY, DEBT, LINKS_LIVE, ROWS_CHUNK } from "../worker/limits";
import { at, batch, CODE, Friend, lap, newCaller, open, type Opened, Page, post, set, T0, view } from "./tools";

const MIN = 60_000, count = env.COUNT.getByName("all");
const day = () => runInDurableObject(count, (_, s) => s.storage.kv.get("day") as any);
const change = (f: (d: any) => void) => runInDurableObject(count, (_, s) => { const d = s.storage.kv.get("day") as any; f(d); s.storage.kv.put("day", d); });
const why = async (r: Response) => [r.status, (await r.json() as any).error, r.headers.get("Retry-After")];
const room = (ROOM: string) => (runInDurableObject as any)(count, (o: any) => { o.env = { ...o.env, ROOM }; });
/** Nothing is used yet today, and no link is live. */
beforeEach(async () => { await room("1"); await runInDurableObject(count, (_, s) => { s.storage.kv.delete("day"); s.storage.sql.exec("UPDATE there SET live = 0"); }); });
const seconds = (r: Response) => Number(r.headers.get("Retry-After")), midnight = () => (86_400_000 - Date.now() % 86_400_000) / 1000;
/** 64 pilots' laps, written anew each time. */
const wide = (l: Opened, n: number) => batch(l, n, { put: Array.from({ length: 64 }, (_, i) => lap(i, { p: `p${i}`, ms: 10_000 + n })) });

/** An evening: 8 pilots and 768 laps in three hours, 10 friends, the page's beats and all, through the real page. */
describe("the prototype", () => {
  it("has three links live, and a fourth when one of them has ended or is deleted", async () => {
    const l = [await open(), await open(), await open()], more = async () => { const r = await post("/api/links", { v: 1, code: CODE }); return [r.status, (await r.json() as any).error, r.headers.get("Retry-After")]; }; expect(l.length).toBe(LINKS_LIVE);
    expect(await more()).toEqual([503, "too many links", "600"]); expect((await day()).all.link).toBe(3);
    expect((await post(`/api/links/${l[0]!.id}`, batch(l[0]!, 1, { end: true }))).status).toBe(200); expect((await more())[0]).toBe(201); expect((await more())[0]).toBe(503);
    expect((await post(`/api/links/${l[1]!.id}/erase`, { key: l[1]!.key })).status).toBe(200); expect((await more())[0]).toBe(201); expect((await more())[0]).toBe(503);
    vi.useFakeTimers({ toFake: ["Date"], now: Date.now() + 43_201_000 }); try { expect((await more())[0]).toBe(201); } finally { vi.useRealTimers(); }   // twelve hours later, whether they said that they ended or not
  });
  it("takes a small part of the free plan's day, and tells when there is more", async () => {
    expect(A_DAY.link).toEqual([8, 8, 8]); expect(A_DAY.rows).toEqual([6000, 6000, 6000]);
    let n = 0; while (await count.open("link", `p${n}`, 0, 9e15, ["10.8.8.8", "10.8.8"]) === "ok") n++; expect(n).toBe(8);
    const r = await post("/api/links", { v: 1, code: CODE }); expect([r.status, (await r.json() as any).error]).toEqual([503, "full today"]); expect(Math.abs(seconds(r) - midnight() - 60)).toBeLessThan(5);
  });
  it("has room for a whole evening", async () => {
    const page = new Page(), id = await page.open(), who = Array.from({ length: 8 }, (_, i) => ({ k: `p${i}`, name: `Pilot ${i}`, ch: "R1", c: i })), laps: { id: string; p: string; ms: number; at: number }[] = [];
    const sees = await Promise.all(Array.from({ length: 10 }, () => Friend.at(id)));
    for (let pack = 0; pack < 8; pack++) {   // each: 12 laps of 14 s with everybody in the air, then a pause: 22.5 minutes
      for (let i = 0; i < 12; i++) for (const p of who) { await page.pass(1750); page.ip = newCaller(); const at = 1_000_000 + page.time - 1_790_000_000_000; laps.push({ id: `7.${p.c}:${at}`, p: p.k, ms: 14_000, at }); page.share.sync(view(page, [], { pilots: who, laps })); }
      for (let i = 0; i < 6; i++) { await page.pass(197_000); page.share.sync(view(page, [], { pilots: who, laps })); }
    }
    page.share.end(); await page.pass(5000); expect(page.state).toMatchObject({ step: "ended", lost: 0, why: "" }); await vi.waitFor(() => expect(sees.every(f => f.laps.size === 768 && f.closed === 4410)).toBe(true));
    const rows = (await day()).all.rows; expect(page.sent.length).toBeLessThan(1100); expect(rows).toBeLessThan(3000);
  }, 120_000);
});

/** What is counted for one address, a network and everybody, with room for many groups. */
describe("in a day", () => {
  const was = { link: A_DAY.link, rows: A_DAY.rows }; beforeAll(() => { Object.assign(A_DAY, { link: [500, 20, 60], rows: [72_000, 24_000, 48_000] }); }); afterAll(() => { Object.assign(A_DAY, was); });
  it("one address opens so many links, its network a few more, and others are not in the way", async () => {
    const [all, address, network] = A_DAY.link, from = (net: number, host: number) => [`10.${net}.0.${host}`, `10.${net}.0`] as const; let n = 0;
    const opens = async (f: readonly [string, string], max: number) => { let k = 0; while (k < max && await count.open("link", `o${n++}`, 0, 9e15, f) === "ok") k++; return k; };
    expect(await opens(from(1, 1), all)).toBe(address); expect(await opens(from(1, 2), all)).toBe(address);
    let more = 2 * address; for (let h = 3; h < 9; h++) more += await opens(from(1, h), all); expect(more).toBe(network);
    for (let net = 2; net < 60; net++) for (let h = 1; h < 5; h++) more += await opens(from(net, h), all); expect(more).toBe(all);
  });
  it("an IPv6 user with a /48 does not get more by changing address", async () => {
    let n = 0; const opens = (sort: "link" | "history", net: string) => count.open(sort, `v${n++}`, 0, 9e15, caller(`2001:db8:${net}:${n.toString(16)}::1`));
    for (const [sort, a, b] of [["link", "1", "2"], ["history", "3", "4"]] as const) { for (let i = 0; i < A_DAY[sort][2]; i++) expect(await opens(sort, a)).toBe("ok"); expect(await opens(sort, a)).toBe("full today"); expect(await opens(sort, b)).toBe("ok"); }
  });
  it("one network writes so many rows, and no more, while others go on", async () => {
    const l = await open(), max = A_DAY.rows[2], ips = [1, 2, 3].map(h => `10.200.0.${h}`); let n = 0, r: Response;
    await post("/api/links", { v: 1, code: CODE }, ips[0]); await change(d => { d.by[Object.keys(d.by).findLast(k => k.startsWith("1 "))!].rows += max - 10_000; });   // most of it is used already
    do { r = await post(`/api/links/${l.id}`, wide(l, n + 1), ips[n % 3]); if (r.status === 200) n++; } while (r.status === 200 && n < 300);
    expect(await why(r)).toEqual([503, "full today", expect.stringMatching(/^\d+$/)]);
    expect(n * 65).toBeGreaterThan(9000); expect(n * 65).toBeLessThan(10_000 + ROWS_CHUNK);   // 64 rows and the head, each time; reading them costs a little too
    const other = await open(); expect((await post(`/api/links/${other.id}`, batch(other, 1, { set: set(), put: [lap(1)] }))).status).toBe(200);
    expect((await post(`/api/links/${l.id}`, wide(l, n), ips[0])).status).toBe(200);   // the last one asked again: its answer was lost
  });
  it("nobody writes when all is used, but a link can be ended and deleted", async () => {
    const l = await open(), k = await open(), f = await Friend.at(l.id); await change(d => { d.all.rows = A_DAY.rows[0]; });
    let n = 0; while (n < 2 * ROWS_CHUNK && (await post(`/api/links/${l.id}`, batch(l, n + 1, { put: [lap(n + 1)] }))).status === 200) n++;
    expect(n).toBeLessThan(ROWS_CHUNK); expect((await post("/api/links", { v: 1, code: CODE })).status).toBe(503); expect((await post("/api/history", { v: 1 })).status).toBe(503);
    expect((await post(`/api/links/${l.id}`, batch(l, n + 1, { end: true }))).status).toBe(200); await vi.waitFor(() => expect(f.closed).toBe(4410));
    expect((await post(`/api/links/${k.id}/erase`, { key: k.key })).status).toBe(200);
  });
  it("laps wait in the browser until there is room again", async () => {
    const page = new Page(), id = await page.open(); vi.spyOn(console, "warn").mockImplementation(() => {});
    await runInDurableObject(env.LINKS.getByName(id), (_, s) => { const h = s.storage.kv.get("head") as any; h.left = 0; s.storage.kv.put("head", h); }); await change(d => { d.all.rows = A_DAY.rows[0]; });
    page.share.sync(view(page, [1, 2])); await page.pass(60_000); expect(page.state).toMatchObject({ step: "live", waiting: true, why: "today", left: 2 }); const tried = page.sent.length; expect(tried).toBeLessThan(4);
    page.load(); page.share.retry(); await page.pass(MIN); page.share.sync(view(page, [1, 2, 3])); const some = Math.min(60 * MIN, midnight() * 500); await page.pass(some); expect(page.state).toMatchObject({ waiting: true, why: "today", left: 3 }); expect(page.sent.length).toBe(tried);   // not even after a reload, or when the coverage is back
    await change(d => { d.day = "2026-01-01"; }); await runInDurableObject(env.LINKS.getByName(id), o => { (o as any).refused.clear(); }); await page.pass(midnight() * 1000 - some + 2 * MIN); expect(page.state).toMatchObject({ step: "live", waiting: false, left: 0 }); expect((await Friend.at(id)).laps.size).toBe(3);
  });
  it("reading a long history costs too", async () => {
    const h = await (await post("/api/history", { v: 1 })).json() as Opened, ip = newCaller(); let n = 0;
    for (; n < 3; n++) expect((await post(`/api/history/${h.id}`, { ...batch(h, n + 1), put: Array.from({ length: 100 }, (_, i) => lap(i, { s: `s${n}.${i}` })) }, ip)).status).toBe(200);
    const was = (await day()).all.rows; for (let i = 0; i < 40; i++) expect((await post(`/api/history/${h.id}/look`, { key: h.key })).status).toBe(200);
    expect((await day()).all.rows - was).toBeGreaterThan(40 * 600 / 50 - ROWS_CHUNK);
  });
  it("knows addresses only by codes that say nothing without the secret, which is not stored, until midnight", async () => {
    const ip = "203.0.113.77", all = () => runInDurableObject(count, (_, s) => JSON.stringify([[...s.storage.kv.list()], s.storage.sql.exec("SELECT * FROM there").toArray()]));
    await post("/api/links", { v: 1, code: CODE }, ip); const d = await day(), codes = Object.keys(d.by); expect(codes.map(k => k.replace(/[0-9a-f]{4}$/, "code"))).toEqual(["0 code", "1 code"]); expect(d.by[codes[0]!]).toEqual({ link: 1, rows: 20 }); expect(Object.keys(d).sort()).toEqual(["all", "by", "day"]);
    const text = await all(); expect(text).not.toContain("203.0"); expect(text).not.toContain(env.CODES); expect(env.CODES.length).toBeGreaterThan(31);
    const secret = (CODES: string) => (runInDurableObject as any)(count, (o: any) => { o.env = { ...o.env, CODES }; }), was = env.CODES; await secret("another secret, another secret, another"); await post("/api/links", { v: 1, code: CODE }, ip); expect(Object.keys((await day()).by).filter(c => !codes.includes(c)).length).toBeGreaterThan(0);
    await secret(""); await expect(runInDurableObject(count, o => (o as any).rows(1, [ip, "203.0.113"]))).rejects.toThrow(); await secret(was);   // never a code without one
    await change(x => { x.day = "2026-01-01"; }); await count.sweep(); const next = await day(); expect([next.by, next.all]).toEqual([{}, {}]);
    vi.useFakeTimers({ toFake: ["Date"], now: Date.now() + 86_400_000 }); try { await post("/api/links", { v: 1, code: CODE }, ip); const later = Object.keys((await day()).by); expect(later.length).toBe(2); expect(later.filter(c => codes.includes(c))).toEqual([]); } finally { vi.useRealTimers(); }   // nobody is followed from day to day
  });
  it("whoever goes on asking when there is no more costs one object's work, until midnight", async () => {
    const l = await open(), h = await (await post("/api/history", { v: 1 })).json() as Opened, ip = newCaller(); let asked = 0; const spent = (_: unknown, s: DurableObjectState) => { const x = s.storage.kv.get("head") as any; x.left = 0; s.storage.kv.put("head", x); };
    await runInDurableObject(env.LINKS.getByName(l.id), spent); await runInDurableObject(env.HISTORIES.getByName(h.id), spent);
    await runInDurableObject(count, o => { const f = (o as any).use.bind(o); (o as any).use = (want: { link?: number }, ...a: unknown[]) => { if (!want.link) asked++; return f(want, ...a); }; });
    const lapTo = (from = ip) => post(`/api/links/${l.id}`, batch(l, 1, { put: [lap(1)] }), from), look = () => post(`/api/history/${h.id}/look`, { key: h.key }, ip);
    await change(d => { for (const c of Object.values(d.by) as any[]) c.rows = 1e6; d.all.rows = 100; }); await post("/api/links", { v: 1, code: CODE }, ip); await change(d => { for (const c of Object.values(d.by) as any[]) c.rows = 1e6; d.all.rows = 100; });
    for (let i = 0; i < 10; i++) { expect((await lapTo()).status).toBe(503); expect((await look()).status).toBe(503); } expect(asked).toBe(2);
    expect((await lapTo(newCaller())).status).toBe(200); expect(asked).toBe(3);   // from another network the same link goes on
    await runInDurableObject(env.LINKS.getByName(l.id), spent); await change(d => { d.all.rows = 1e6; }); const next = (from: string) => post(`/api/links/${l.id}`, batch(l, 2, { put: [lap(2)] }), from);
    for (let i = 0; i < 10; i++) expect((await next(newCaller())).status).toBe(503); expect(asked).toBe(4);   // nobody gets more
    vi.useFakeTimers({ toFake: ["Date"], now: Date.now() + 86_400_000 }); try { await runInDurableObject(env.LINKS.getByName(l.id), (_, s) => { const x = s.storage.kv.get("head") as any; x.opened = Date.now(); s.storage.kv.put("head", x); }); expect((await next(ip)).status).toBe(200); } finally { vi.useRealTimers(); }
  });
  it("deleting goes on beyond the day's room, but not for ever, and is paid back", async () => {
    const h = await (await post("/api/history", { v: 1 })).json() as Opened, ip = newCaller(), at = env.HISTORIES.getByName(h.id), left = (n?: number) => runInDurableObject(at, (_, s) => { const x = s.storage.kv.get("head") as any; if (n !== undefined) { x.left = n; s.storage.kv.put("head", x); } return x.left as number; });
    const drop = async () => (await post(`/api/history/${h.id}/change`, { key: h.key, forget: "Ada" }, ip)).status, rows = async () => (await day()).all.rows as number, clear = () => runInDurableObject(at, o => { (o as any).refused.clear(); });
    await change(d => { d.all.rows = 1e6; }); await left(-DEBT + 50); expect(await drop()).toBe(200); await left(-DEBT); expect(await drop()).toBe(503);
    await change(d => { d.all.rows = 0; }); await clear(); expect(await drop()).toBe(200); expect(await rows()).toBeGreaterThanOrEqual(DEBT + ROWS_CHUNK); expect(await left()).toBeGreaterThan(0);
  });
  it("End is done at once when the day is used up, and says how many laps were left", async () => {
    const page = new Page(), id = await page.open(), f = await Friend.at(id); vi.spyOn(console, "warn").mockImplementation(() => {}); vi.spyOn(console, "error").mockImplementation(() => {});
    await runInDurableObject(env.LINKS.getByName(id), (_, s) => { const h = s.storage.kv.get("head") as any; h.left = 0; s.storage.kv.put("head", h); }); await change(d => { d.all.rows = 1e6; });
    page.share.sync(view(page, [1, 2])); await page.pass(3000); expect(page.state).toMatchObject({ waiting: true, left: 2 });
    page.share.end(); await page.pass(3000); expect(f.closed).toBe(4410); expect(page.state).toMatchObject({ step: "ended", why: "room", lost: 2, left: 0, waiting: false });
  });
  it("ROOM makes all of it wider", async () => {
    await room("3");
    let n = 0; while (await count.open("link", `r${n}`, 0, 9e15, ["10.9.9.9", "10.9.9"]) === "ok") n++; expect(n).toBe(3 * A_DAY.link[1]);
    await room("2"); n = 0; while (await count.open("link", `q${n}`, 9e15, 9e15, ["10.9.8.9", "10.9.8"]) === "ok") n++; expect(n).toBe(2 * LINKS_LIVE);
  });
  it("counts an address and its network", () => {
    expect(caller("2001:db8:1:2:3:4:5:6")).toEqual(["2001:db8:1:2", "2001:db8:1"]); expect(caller("2001:db8::6")).toEqual(["2001:db8:0:0", "2001:db8:0"]);
    expect(caller("::1")).toEqual(["0:0:0:0", "0:0:0"]); expect(caller("192.0.2.7")).toEqual(["192.0.2.7", "192.0.2"]);
  });
});

describe("a request", () => {
  it("has room for all a page can send at once", async () => {
    const l = await open(), who = Array.from({ length: 64 }, (_, i) => `profile-${"x".repeat(24)}-${i}`), rounds = Array.from({ length: 100 }, (_, i) => ({ k: `${i}`, n: i, final: false, by: "laps", laps: 10, mins: 3, heat: "A", start: T0 + i, end: T0 + i + 1, who: who.slice(0, 8) }));
    const pilots = who.map((k, i) => ({ k, name: "👩‍🚀".repeat(8), ch: "R1", c: i % 8 }));
    expect((await post(`/api/links/${l.id}`, batch(l, 1, { set: set({ kind: "race", rounds, pilots }), put: Array.from({ length: 100 }, (_, i) => lap(i, { p: who[i % 64], id: `1234567.99.7:${1e9 + i}`, r: "99" })) }))).status).toBe(200);
  });
  it("a session holds 64 pilots, and a name from the language itself is only a name", async () => {
    const l = await open(); expect((await post(`/api/links/${l.id}`, wide(l, 1))).status).toBe(200); expect((await post(`/api/links/${l.id}`, batch(l, 2, { put: [lap(1, { p: "one-more" })] }))).status).toBe(413);
    const h = await (await post("/api/history", { v: 1 })).json() as Opened, odd = ["constructor", "__proto__"];
    expect((await post(`/api/history/${h.id}`, { ...batch(h, 1), put: odd.map((p, i) => lap(i + 1, { p, id: p })), set: set({ pilots: [{ k: "__proto__", name: "Nils", ch: "R1", c: 0 }] }) })).status).toBe(200);
    expect(((await (await post(`/api/history/${h.id}/look`, { key: h.key })).json()) as any).sessions[0].pilots.map((p: any) => p.name).sort()).toEqual(["", "Nils"]);
    expect((await post(`/api/history/${h.id}`, { ...batch(h, 2), del: odd.map((p, i) => at(lap(i + 1, { p, id: p }))) })).status).toBe(200);
  });
});
