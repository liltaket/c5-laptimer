// What one user, and all together, may use in a day.
import { env, runInDurableObject } from "cloudflare:test";
import { beforeEach, describe, expect, it, vi } from "vitest";
import { caller } from "../worker/index";
import { A_DAY, ROWS_CHUNK } from "../worker/limits";
import { at, batch, Friend, lap, newCaller, open, type Opened, Page, post, set, T0, view } from "./tools";

const count = env.COUNT.getByName("all");
const day = () => runInDurableObject(count, (_, s) => s.storage.kv.get("day") as any);
const change = (f: (d: any) => void) => runInDurableObject(count, (_, s) => { const d = s.storage.kv.get("day") as any; f(d); s.storage.kv.put("day", d); });
const why = async (r: Response) => [r.status, (await r.json() as any).error, r.headers.get("Retry-After")];
beforeEach(() => runInDurableObject(count, (_, s) => { s.storage.kv.delete("day"); }));
/** 64 pilots' laps, written anew each time. */
const wide = (l: Opened, n: number) => batch(l, n, { put: Array.from({ length: 64 }, (_, i) => lap(i, { p: `p${i}`, ms: 10_000 + n })) });

describe("in a day", () => {
  it("one address opens so many links, its network a few more, and others are not in the way", async () => {
    const [all, address, network] = A_DAY.link, from = (net: number, host: number) => [`10.${net}.0.${host}`, `10.${net}.0`] as const; let n = 0;
    const opens = async (f: readonly [string, string], max: number) => { let k = 0; while (k < max && await count.open("link", `o${n++}`, 9e15, f)) k++; return k; };
    expect(await opens(from(1, 1), all)).toBe(address); expect(await opens(from(1, 2), all)).toBe(address);
    let more = 2 * address; for (let h = 3; h < 9; h++) more += await opens(from(1, h), all); expect(more).toBe(network);
    for (let net = 2; net < 60; net++) for (let h = 1; h < 5; h++) more += await opens(from(net, h), all); expect(more).toBe(all);
  });
  it("an IPv6 user with a /48 does not get more by changing address", async () => {
    let n = 0; const ip = (net: string) => `2001:db8:${net}:${(++n).toString(16)}::1`, status = async (net: string) => (await post("/api/links", { v: 1 }, ip(net))).status;
    for (let i = 0; i < A_DAY.link[2]; i++) expect(await status("1")).toBe(201);
    expect(await why(await post("/api/links", { v: 1 }, ip("1")))).toEqual([503, "full today", "600"]); expect(await status("2")).toBe(201);
    for (let i = 0; i < A_DAY.history[2]; i++) expect((await post("/api/history", { v: 1 }, ip("3"))).status).toBe(201);
    expect((await post("/api/history", { v: 1 }, ip("3"))).status).toBe(503);
  });
  it("one network writes so many rows, and no more, while others go on", async () => {
    const l = await open(), max = A_DAY.rows[2], ips = [1, 2, 3].map(h => `10.200.0.${h}`); let n = 0, r: Response;
    do { r = await post(`/api/links/${l.id}`, wide(l, n + 1), ips[n % 3]); if (r.status === 200) n++; } while (r.status === 200 && n < 300);
    expect(await why(r)).toEqual([503, "full today", "600"]);
    expect(n * 65).toBeGreaterThan(max * .9); expect(n * 65).toBeLessThan(max + ROWS_CHUNK);   // 64 rows and the head, each time; reading them costs a little too
    const other = await open(); expect((await post(`/api/links/${other.id}`, batch(other, 1, { set: set(), put: [lap(1)] }))).status).toBe(200);
    expect((await post(`/api/links/${l.id}`, wide(l, n), ips[0])).status).toBe(200);   // the last one asked again: its answer was lost
  });
  it("nobody writes when all is used, but a link can be ended and deleted", async () => {
    const l = await open(), k = await open(), f = await Friend.at(l.id); await change(d => { d.all.rows = A_DAY.rows[0]; });
    let n = 0; while ((await post(`/api/links/${l.id}`, batch(l, n + 1, { put: [lap(n + 1)] }))).status === 200) n++;
    expect(n).toBeLessThan(ROWS_CHUNK); expect((await post("/api/links", { v: 1 })).status).toBe(503); expect((await post("/api/history", { v: 1 })).status).toBe(503);
    expect((await post(`/api/links/${l.id}`, batch(l, n + 1, { end: true }))).status).toBe(200); await vi.waitFor(() => expect(f.closed).toBe(4410));
    expect((await post(`/api/links/${k.id}/erase`, { key: k.key })).status).toBe(200);
  });
  it("laps wait in the browser until there is room again", async () => {
    const page = new Page(), id = await page.open(); vi.spyOn(console, "warn").mockImplementation(() => {});
    await runInDurableObject(env.LINKS.getByName(id), (_, s) => { const h = s.storage.kv.get("head") as any; h.left = 0; s.storage.kv.put("head", h); }); await change(d => { d.all.rows = A_DAY.rows[0]; });
    page.share.sync(view(page, [1, 2])); await page.pass(60_000); expect(page.state).toMatchObject({ step: "live", waiting: true, why: "busy", left: 2 }); const tried = page.sent.length; expect(tried).toBeLessThan(4);
    await change(d => { d.day = "2026-01-01"; }); await page.pass(600_000); expect(page.state).toMatchObject({ waiting: false, left: 0 }); expect((await Friend.at(id)).laps.size).toBe(2);
  });
  it("reading a long history costs too", async () => {
    const h = await (await post("/api/history", { v: 1 })).json() as Opened, ip = newCaller(); let n = 0;
    for (; n < 3; n++) expect((await post(`/api/history/${h.id}`, { ...batch(h, n + 1), put: Array.from({ length: 100 }, (_, i) => lap(i, { s: `s${n}.${i}` })) }, ip)).status).toBe(200);
    const was = (await day()).all.rows; for (let i = 0; i < 40; i++) expect((await post(`/api/history/${h.id}/look`, { key: h.key }, ip)).status).toBe(200);
    expect((await day()).all.rows - was).toBeGreaterThan(40 * 600 / 50 - ROWS_CHUNK);
  });
  it("knows addresses only by a code that many share, until midnight", async () => {
    await post("/api/links", { v: 1 }, "203.0.113.77"); const d = await day(), text = JSON.stringify(d);
    expect(Object.keys(d.by).map(k => k.replace(/[0-9a-f]{4}$/, "code"))).toEqual(["0 code", "1 code"]); expect(text).not.toContain("203.0"); expect(d.by[Object.keys(d.by)[0]!]).toEqual({ link: 1, rows: 20 });
    await change(x => { x.day = "2026-01-01"; }); await count.sweep(); const next = await day(); expect([next.by, next.all]).toEqual([{}, {}]); expect(next.salt).not.toBe(d.salt);
  });
  it("ROOM makes all of it wider", async () => {
    const room = (ROOM: string) => (runInDurableObject as any)(count, (o: any) => { o.env = { ...o.env, ROOM }; }); await room("3");
    let n = 0; while (await count.open("link", `r${n}`, 9e15, ["10.9.9.9", "10.9.9"])) n++; expect(n).toBe(3 * A_DAY.link[1]);
    await room("1");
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
