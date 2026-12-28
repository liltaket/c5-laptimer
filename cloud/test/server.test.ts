import { env } from "cloudflare:workers";
import { runInDurableObject } from "cloudflare:test";
import jsQR from "jsqr";
import { describe, expect, it, vi } from "vitest";
import { qrPath } from "../page/share.js";
import worker from "../worker/index";
import { BATCHES_MAX, BATCH_LAPS, LAPS_MAX, SESSIONS_MAX, VIEWERS_MAX, VIEWER_SILENT } from "../worker/limits";
import { cleanText } from "../worker/wire";
import { at, batch, call, CODE, Friend, inOneMinute, lap, open, post, set, T0 } from "./tools";

const push = async (l: Awaited<ReturnType<typeof open>>, n: number, more = {}) => { const r = await post(`/api/links/${l.id}`, batch(l, n, more)); return { status: r.status, body: await r.json() as Record<string, any> }; };

describe("a live link", () => {
  it("shows two friends the same laps as they come", async () => {
    const l = await open(), a = await Friend.at(l.id), b = await Friend.at(l.id);
    const r = await push(l, 1, { set: set(), put: [lap(1), lap(2)] });
    expect(r).toEqual({ status: 200, body: { n: 1, ends: l.ends, watching: 2 } });
    await push(l, 2, { put: [lap(3)] });
    for (const f of [a, b]) {
      await vi.waitFor(() => expect([...f.laps.keys()]).toEqual(["7.0:1", "7.0:2", "7.0:3"]));
      expect(f.name).toBe("Ada");
      expect(f.news.map(m => m.t)).toEqual(["all", "all", "news"]);   // the first laps make a session, which comes whole
    }
  });

  it("gives a friend who comes late everything there is", async () => {
    const l = await open();
    await push(l, 1, { set: set(), put: [lap(2), lap(1)] });
    const f = await Friend.at(l.id), all = f.news[0]!;
    expect(all).toMatchObject({ t: "all", ended: null, set: { s: "p7.0", pilots: [{ name: "Ada" }] } });
    expect(all.t === "all" && all.laps.map(x => x.id)).toEqual(["7.0:1", "7.0:2"]);
    expect(all.t === "all" && all.off + T0 + 1_000_000 - Date.now()).toBeLessThan(5);
  });

  it("takes a batch once, and answers its repeat as before", async () => {
    const l = await open(), f = await Friend.at(l.id);
    const first = batch(l, 1, { set: set(), put: [lap(1)] });
    await post(`/api/links/${l.id}`, first);
    expect((await post(`/api/links/${l.id}`, first)).status).toBe(200);
    await push(l, 2, { put: [lap(1)] });   // the same lap again in another batch takes its own place
    await vi.waitFor(() => expect(f.news.length).toBe(3));
    expect(f.laps.size).toBe(1);
    expect(await push(l, 2, { tag: "other", put: [lap(9)] })).toEqual({ status: 409, body: { error: "order", n: 2 } });
    expect((await push(l, 4, { put: [lap(9)] })).status).toBe(409);
    expect((await Friend.at(l.id)).laps.size).toBe(1);
  });

  it("gives a lap to another pilot, in any order it is told", async () => {
    const l = await open(), f = await Friend.at(l.id), mine = lap(1), other = { ...lap(1), p: "nils" };
    await push(l, 1, { set: set(), put: [mine] }); await push(l, 2, { put: [other] }); await push(l, 3, { del: [at(mine)] });
    await vi.waitFor(() => expect(f.news.length).toBe(4)); expect([...f.who]).toEqual([["7.0:1", "nils"]]); expect(f.laps.size).toBe(1); expect((await Friend.at(l.id)).news[0]).toMatchObject({ laps: [other] });
  });

  it("takes a lap out, and moves to a new session whole", async () => {
    const l = await open(), f = await Friend.at(l.id);
    await push(l, 1, { set: set(), put: [lap(1), lap(2)] });
    await push(l, 2, { del: [at(lap(1)), at(lap(77))] });
    await vi.waitFor(() => expect([...f.laps.keys()]).toEqual(["7.0:2"]));
    await push(l, 3, { set: set({ s: "p7.500" }), put: [lap(5, { s: "p7.500" })] });
    await vi.waitFor(() => expect([...f.laps.keys()]).toEqual(["7.0:5"]));
    await push(l, 4, { put: [lap(3)] });   // late, for the session before: kept, but not on the board
    expect([...(await Friend.at(l.id)).laps.keys()]).toEqual(["7.0:5"]);
  });

  it("keeps that the timer is not sure of a lap, and tells friends, until it is sent without", async () => {
    const l = await open(), f = await Friend.at(l.id), late = async () => ((await Friend.at(l.id)).news[0] as { laps: unknown[] }).laps;
    await push(l, 1, { set: set(), put: [lap(1), lap(2, { unsure: true }), lap(3, { unsure: true, r: "1" }), lap(4, { unsure: "yes", doubt: 1 })] });
    const has = [lap(1), lap(2, { unsure: true }), lap(3, { unsure: true, r: "1" }), lap(4)]; expect(await late()).toEqual(has);   // only what is named, and only when it is so
    await vi.waitFor(() => expect([...f.all.values()]).toEqual(has));
    await push(l, 2, { put: [lap(2)] }); expect(await late()).toEqual([lap(1), lap(2), ...has.slice(2)]);
  });

  it("reads the laps a server before this one stored", async () => {
    const l = await open(); await push(l, 1, { set: set(), put: [lap(1), lap(2, { r: "1" })] });
    const rows = await runInDurableObject(env.LINKS.getByName(l.id), (_, s) => JSON.parse(s.storage.sql.exec("SELECT laps FROM flown").one().laps as string));
    expect(rows).toEqual([[lap(1).id, lap(1).at, lap(1).ms], [lap(2).id, lap(2).at, lap(2).ms, "1"]]);   // it stored them so: a lap without doubt is stored no other way
  });

  it("keeps its viewers and answers their pings while it sleeps", async () => {
    const l = await open(), f = await Friend.at(l.id), pong = vi.fn();
    f.ws.addEventListener("message", e => { if (e.data === "pong") pong(); });
    f.ws.send("ping");
    await vi.waitFor(() => expect(pong).toHaveBeenCalled());
    expect(f.closed).toBeNull();
  });
});

describe("the timer", () => {
  it("was last read when the pilot's page says so, not when the page last called", async () => {
    const l = await open(), f = await Friend.at(l.id), from = Date.now(), seen = () => { const m = f.news.at(-1)!; return m.t === "end" ? 0 : m.seen - from; };
    await push(l, 1, { age: 0 }); await vi.waitFor(() => expect(f.news.length).toBe(2)); const read = seen(); expect(read).toBeGreaterThanOrEqual(0);
    await scheduler.wait(20); await push(l, 2, { age: 600_000 }); await push(l, 3, { age: undefined }); await vi.waitFor(() => expect(f.news.length).toBe(4)); expect(seen()).toBe(read);
    await push(l, 4, { age: 5 }); await vi.waitFor(() => expect(f.news.length).toBe(5)); expect(seen()).toBeGreaterThan(read);
    expect((await push(l, 5, { age: -1 })).status).toBe(400);
  });
  it("is on a clock that may jump: laps stay where they are in time", async () => {
    const l = await open(), f = await Friend.at(l.id), away = () => { const m = f.news.at(-1)!; return m.t === "end" ? NaN : m.off + T0 + 1_000_000 - Date.now(); }; let n = 0;
    const clock = vi.spyOn(Date, "now").mockReturnValue(Date.now()); try {   // stands still, so that a slow computer is no slow way here; waitFor() would move a fake timer's clock
      for (const [jump, off] of [[0, 0], [-40, 0], [-3_600_000, 3_600_000], [7_200_000, -7_200_000]] as const) { await push(l, ++n, { now: T0 + 1_000_000 + jump }); await vi.waitFor(() => expect(f.news.length).toBe(n + 1)); expect(away()).toBe(off); }   // the smallest way here is the truest, and a jump another clock
    } finally { clock.mockRestore(); }
  });
  it("counts only friends who are still there", async () => {
    const l = await open(); await Friend.at(l.id); await Friend.at(l.id); expect((await push(l, 1)).body.watching).toBe(2);
    await runInDurableObject(env.LINKS.getByName(l.id), (_, s) => { s.getWebSockets()[0]!.serializeAttachment({ at: Date.now() - VIEWER_SILENT - 1000 }); }); expect((await push(l, 2)).body.watching).toBe(1);
  });
});

describe("closed", () => {
  it("answers nothing, and keeps what there is", async () => {
    const l = await open(), ask = (closed: string) => worker.fetch!(new Request(`https://laps.example/api/links/${l.id}`, { method: "POST", body: JSON.stringify(batch(l, 1, { put: [lap(1)] })) }) as any, { ...env, CLOSED: closed } as any);
    const r = await ask("1"); expect([r.status, r.headers.get("Retry-After"), await r.json()]).toEqual([503, "900", { error: "closed" }]);
    const past = await (await post("/api/history", { v: 1 })).json() as { id: string; key: string }, body = JSON.stringify({ v: 1, key: past.key, code: CODE }), to = (path: string, more: object) => worker.fetch!(new Request(`https://laps.example${path}`, { method: "POST", body }) as any, { ...env, ...more } as any);
    for (const more of [{ CLOSED: "1" }, { CODES: "" }, { CODES: undefined }, { CODES: "short" }, { OPENING: "" }, { OPENING: undefined }, { OPENING: "short" }]) for (const path of ["/api/links", "/api/history", `/api/history/${past.id}`, `/api/history/${past.id}/look`, `/api/history/${past.id}/erase`]) { const r = await to(path, more); expect([path, r.status, await r.json()]).toEqual([path, 503, { error: "closed" }]); }
    const state = async (more: object) => (await to("/api/state", { COMMIT: "abc", ...more })).json(); expect([await state({}), await state({ CLOSED: "1" }), await state({ CODES: "" })]).toEqual(["open", "closed", "no secret"].map(state => ({ state, commit: "abc", history: state === "open" ? "open" : "closed" })));
    expect((await ask("")).status).toBe(200); expect((await post(`/api/history/${past.id}/look`, { key: past.key })).status).toBe(200);
  });
  it("for histories alone: every request for one, unless it is said that they are open, while links go on", async () => {
    const past = await (await post("/api/history", { v: 1 })).json() as { id: string; key: string }, one = `/api/history/${past.id}`;
    const to = (path: string, HISTORY: unknown, method = "POST") => worker.fetch!(new Request(`https://laps.example${path}`, { method, ...(method === "POST" ? { body: JSON.stringify({ v: 1, code: CODE, key: past.key, what: "dongle", n: 1, tag: "a", now: 1, forget: "Ada" }) } : {}) }) as any, { ...env, HISTORY } as any);
    for (const is of ["", undefined, "1", "closed", "Open"]) {
      for (const path of ["/api/history", one, ...["look", "change", "renew", "erase", "else", "look/more"].map(x => `${one}/${x}`), "/api/history/none"]) for (const how of ["POST", "GET"]) { const r = await to(path, is, how); expect([path, how, r.status, r.headers.get("Retry-After"), await r.json()]).toEqual([path, how, 503, "900", { error: "closed" }]); }
      expect(await (await to("/api/state", is, "GET")).json()).toMatchObject({ state: "open", history: "closed" }); expect((await to("/api/links", is)).status).toBe(201);
    }
    expect(await (await post(`${one}/look`, { key: past.key })).json()).toMatchObject({ you: "dongle" });   // nothing was done to it
  });
});

describe("rights", () => {
  it("reading gives no right to write, and the key is not told", async () => {
    const l = await open(), other = await open(), f = await Friend.at(l.id);
    expect((await push({ ...l, key: other.key }, 1, { put: [lap(1)] })).status).toBe(403);
    expect((await post(`/api/links/${l.id}/erase`, { key: other.key })).status).toBe(403);
    f.ws.send(JSON.stringify(batch(l, 1, { put: [lap(1)] })));   // even with the key, a viewer's socket only listens
    await vi.waitFor(() => expect(f.closed).toBe(4400));
    const late = await Friend.at(l.id);
    expect(late.laps.size).toBe(0);
    expect(JSON.stringify(late.news)).not.toContain(l.key);
    await runInDurableObject(env.LINKS.getByName(l.id), (_, s) => { expect(JSON.stringify([...s.storage.kv.list()])).not.toContain(l.key); });
  });

  it("a wrong link is gone, and asking for it stores nothing", async () => {
    const id = "A".repeat(22);
    expect((await Friend.at(id)).closed).toBe(4404);
    expect((await post(`/api/links/${id}`, batch({ ...await open(), id }, 1))).status).toBe(404);
    expect(await runInDurableObject(env.LINKS.getByName(id), async (_, s) => [[...s.storage.kv.list()].length, await s.storage.getAlarm()])).toEqual([0, null]);
    for (const x of ["short", "../x", "A".repeat(23)]) expect((await post(`/api/links/${x}`, {})).status).toBe(404);
  });

  it("an ended link can be read but not written", async () => {
    const l = await open(), f = await Friend.at(l.id);
    await push(l, 1, { set: set(), put: [lap(1)] });
    const last = batch(l, 2, { put: [lap(2)], end: true });
    expect((await post(`/api/links/${l.id}`, last)).status).toBe(200);
    await vi.waitFor(() => expect(f.closed).toBe(4410));
    expect(f.ended).toBeGreaterThan(0); expect(f.laps.size).toBe(2);
    expect((await post(`/api/links/${l.id}`, last)).status).toBe(200);   // its answer was lost: asked again
    expect((await push(l, 3, { put: [lap(3)] })).body.error).toBe("ended");
    const late = await Friend.at(l.id);
    await vi.waitFor(() => expect(late.closed).toBe(4410));
    expect(late.laps.size).toBe(2); expect(late.ended).toBe(f.ended);
  });

  it("a deleted link leaves nothing behind", async () => {
    const l = await open(), f = await Friend.at(l.id);
    await push(l, 1, { set: set(), put: [lap(1)] });
    expect((await post(`/api/links/${l.id}/erase`, { key: l.key })).status).toBe(200);
    await vi.waitFor(() => expect(f.closed).toBe(4404));
    expect((await post(`/api/links/${l.id}/erase`, { key: l.key })).status).toBe(404);
    expect((await push(l, 2, { put: [lap(2)] })).status).toBe(404);
    await runInDurableObject(env.LINKS.getByName(l.id), async (_, s) => {
      expect([...s.storage.kv.list()]).toEqual([]);
      expect(s.storage.sql.exec("SELECT name FROM sqlite_master WHERE name IN ('flown', 'session')").toArray()).toEqual([]);
      expect(await s.storage.getAlarm()).toBeNull();
    });
  });

});

describe("limits", () => {
  it("too large, too many or malformed is refused whole", async () => {
    const l = await open();
    expect((await post(`/api/links/${l.id}`, "x".repeat(100_000))).status).toBe(413);
    const drip = new ReadableStream({ start(c) { for (let i = 0; i < 100; i++) c.enqueue(new Uint8Array(1000)); c.close(); } });   // without saying how long it is
    expect((await call(`/api/links/${l.id}`, { method: "POST", body: drip })).status).toBe(413);
    expect((await push(l, 1, { put: Array.from({ length: BATCH_LAPS + 1 }, (_, i) => lap(i + 1)) })).status).toBe(400);
    for (const wrong of [{ v: 2 }, { n: 0 }, { now: 5.5 }, { now: 5e12 }, { put: [lap(1, { ms: -1 })] }, { put: [lap(1, { id: "a b" })] }, { put: [lap(1, { at: "x" })] }, { put: {} }, { set: set({ kind: "x" }) }, { set: set({ pilots: [{ k: "a", name: 5, ch: "", c: 0 }] }) }, { put: [null] }])
      expect((await push(l, 1, wrong)).status, JSON.stringify(wrong)).toBe(400);
    expect((await post(`/api/links/${l.id}`, "{")).status).toBe(400);
    expect((await post(`/api/links/${l.id}`, "null")).status).toBe(400);
    expect((await Friend.at(l.id)).laps.size).toBe(0);
    expect((await push(l, 1, { put: [lap(1)] })).status).toBe(200);
  });

  it("a link holds so many laps, writes and sessions, and no more", async () => {
    const l = await open(), stub = env.LINKS.getByName(l.id), head = (change: (h: any) => void) => runInDurableObject(stub, (_, s) => { const h = s.storage.kv.get("head") as any; change(h); s.storage.kv.put("head", h); });
    await push(l, 1, { set: set(), put: [lap(1)] });
    await head(h => { h.laps = LAPS_MAX - 1; });
    expect((await push(l, 2, { put: [lap(2), lap(3)] })).body).toEqual({ error: "full" });
    expect((await Friend.at(l.id)).laps.size).toBe(1);   // none of the batch
    expect((await push(l, 2, { put: [lap(1), lap(2)] })).status).toBe(200);   // one is there already: it takes no room
    expect((await push(l, 3, { put: [lap(3)] })).status).toBe(413);
    expect((await push(l, 3, { put: [lap(3)], del: [at(lap(1))] })).status).toBe(200);
    await head(h => { h.laps = 2; h.sessions = SESSIONS_MAX; });
    expect((await push(l, 4, { set: set({ s: "p8.0" }) })).status).toBe(413);
    expect((await push(l, 4, { set: set() })).status).toBe(200);
    await head(h => { h.n = BATCHES_MAX; });
    expect((await push(l, BATCHES_MAX + 1)).status).toBe(413);
  });

  it("one address connects so many times a minute", async () => {
    const got = await inOneMinute(40, async ip => { const r = await call(`/api/links/${"A".repeat(22)}/live`, { headers: { Upgrade: "websocket" } }, ip); r.webSocket?.accept(); return r.status; });
    expect(got.filter(s => s === 101).length).toBe(20); expect(got.at(-1)).toBe(429); expect((await Friend.at("A".repeat(22))).closed).toBe(4404);   // another address
  });
  it("so many friends at once; one who left without a word gives up the place", async () => {
    const l = await open(), all = await Promise.all(Array.from({ length: VIEWERS_MAX }, () => Friend.at(l.id)));
    expect((await Friend.at(l.id)).closed).toBe(4429);
    await runInDurableObject(env.LINKS.getByName(l.id), (_, s) => { s.getWebSockets()[0]!.serializeAttachment({ at: Date.now() - 200_000 }); });
    const f = await Friend.at(l.id);
    expect(f.closed).toBeNull();
    await vi.waitFor(() => expect(all.filter(x => x.closed !== null).length).toBe(1));
  });

  it("one address opens a few links a minute", async () => {
    const got = await inOneMinute(8, ip => post("/api/links", { v: 1, code: CODE }, ip));
    expect(got.filter(r => r.status === 201).length).toBe(5);
    expect(got.at(-1)!.status).toBe(429); expect(got.at(-1)!.headers.get("Retry-After")).toBe("60");
  });
});

describe("what comes from outside", () => {
  it("keeps names as text, without what hides or turns them", async () => {
    expect(cleanText("  A\u202eda\u0000\n<b>  ", 24)).toBe("Ada<b>");
    expect(cleanText("👩‍🚀".repeat(30), 24).length).toBeLessThan(60);
    expect(cleanText("\ud800x", 24)).toBe("\ufffdx");
    const l = await open();
    await push(l, 1, { set: { ...set(), ssid: "home", pilots: [{ k: "ada", name: "<img onerror=x>".repeat(4), ch: "R1", c: 0, uid: "1,2,3" }] }, put: [{ ...lap(1), lat: 59.3 }] });
    const text = JSON.stringify((await Friend.at(l.id)).news);
    expect(text).toContain("<img onerror=x><img oner"); expect(text).not.toMatch(/ssid|uid|lat"/);   // only what is named in wire.ts is kept
  });

  it("opens a link only for whoever has the code, however it is typed, and asks no object before", async () => {
    const asked = async (code: unknown) => { let n = 0; const COUNT = { getByName: (x: string) => { n++; return env.COUNT.getByName(x); } }, r = await worker.fetch!(new Request("https://laps.example/api/links", { method: "POST", body: JSON.stringify({ v: 1, code }) }) as any, { ...env, OPEN_RATE: { limit: async () => ({ success: true }) }, COUNT } as any); return [r.status, (await r.json() as any).error, n]; };
    for (const code of [CODE, "ONLY for all the tests ", "onlyforallthetests"]) expect(await asked(code)).toEqual([201, undefined, 1]);
    for (const code of [undefined, null, "", "only-for-all-the-test", `${CODE}s`, 7, ["only-for-all-the-tests"], { a: 1 }, "x".repeat(1000)]) expect(await asked(code)).toEqual([403, "code", 0]);
  });

  it("answers any page, needs no question first, and never lets an answer be kept", async () => {
    const r = await post("/api/links", { v: 1, code: CODE });
    expect(r.headers.get("Access-Control-Allow-Origin")).toBe("*"); expect(r.headers.get("Cache-Control")).toBe("no-store");
    expect((await call("/api/links", { method: "OPTIONS" })).status).toBe(204);
    expect((await call("/api/links")).status).toBe(405);
    expect((await call("/api/else", { method: "POST" })).status).toBe(404);
  });

  it("the pages run nothing from elsewhere and tell nobody where they were opened", async () => {
    for (const [path, status] of [["/", 200], ["/l", 200], ["/r", 200], ["/h", 200], ["/live.js", 200], ["/nothing", 404]] as const) {
      const r = await call(path), h = (k: string) => r.headers.get(k); expect([path, r.status]).toEqual([path, status]); await r.arrayBuffer();
      expect(h("Referrer-Policy")).toBe("no-referrer"); expect(h("X-Content-Type-Options")).toBe("nosniff");
      const csp = Object.fromEntries((h("Content-Security-Policy") ?? "").split(";").map(x => { const [k, ...v] = x.trim().split(" "); return [k, v.join(" ")]; }));
      expect(csp).toMatchObject({ "default-src": "'none'", "script-src": "'self'", "connect-src": "'self'", "base-uri": "'none'", "form-action": "'none'", "frame-ancestors": "'none'" });
    }
  });

  it("draws a QR code that reads as the link", async () => {
    const l = await open(), { n } = l.qr, scale = 4, side = (n + 8) * scale, px = new Uint8ClampedArray(side * side * 4).fill(255);
    for (const [, x, y] of qrPath(l.qr).matchAll(/M(\d+) (\d+)h/g)) for (let i = 0; i < scale; i++) for (let j = 0; j < scale; j++) px.fill(0, (((+y! + 4) * scale + i) * side + (+x! + 4) * scale + j) * 4, (((+y! + 4) * scale + i) * side + (+x! + 4) * scale + j) * 4 + 3);
    expect(jsQR(px, side, side)?.data).toBe(l.url);
    expect(l.url).toBe(`https://laps.example/l#${l.id}`);
  });
});
