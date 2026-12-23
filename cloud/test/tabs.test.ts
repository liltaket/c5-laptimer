// What the pilot does in one tab, or while a batch is on its way, against the real server.
import { env } from "cloudflare:workers";
import { runInDurableObject } from "cloudflare:test";
import { beforeEach, describe, expect, it, vi } from "vitest";
import { BATCHES_MAX, LAPS_MAX } from "../worker/limits";
import { Friend, keeper, newCaller, Page, post, view } from "./tools";

beforeEach(() => { vi.spyOn(console, "warn").mockImplementation(() => {}); vi.spyOn(console, "error").mockImplementation(() => {}); });
/** Another tab of the same browser. */
const tab = (a: Page) => { const b = new Page(); b.kind = a.kind; b.store = a.store; b.ip = newCaller(); b.time = a.time; b.load(); return b; };
const flying = async () => { const a = new Page(), id = await a.open(); a.share.sync(view(a, [1])); await a.pass(2000); return { a, id, b: tab(a) }; };
/** Both tabs open, and the timer's page of each calls sync() as it does. */
const both = async (a: Page, b: Page, ms: number, laps = [1]) => { for (let t = 0; t < ms; t += 1000) for (const p of [a, b]) { p.share.sync(view(p, laps)); await p.pass(1000); } };
const kept = (p: Page) => JSON.parse(p.store.get("c5share") ?? "{}");
const head = (id: string, change: (h: any) => void) => runInDurableObject(env.LINKS.getByName(id), (_, s) => { const h = s.storage.kv.get("head") as any; change(h); s.storage.kv.put("head", h); });
/** The next request is on its way, and not answered yet. */
const underWay = (p: Page) => { const due = p.timers.sort((x, y) => x.at - y.at)[0]!; p.timers = []; p.time = Math.max(p.time, due.at); due.fn(); };

describe("two tabs", () => {
  it("End in the second ends it for both", async () => {
    const { a, b, id } = await flying(), f = await Friend.at(id);
    b.share.end(); await both(a, b, 20_000);
    expect(f.closed).toBe(4410); expect([a.state.step, b.state.step]).toEqual(["ended", "ended"]);
  });
  it("Delete in the second deletes it for both", async () => {
    const { a, b, id } = await flying();
    b.share.erase(); await both(a, b, 20_000);
    expect((await Friend.at(id)).closed).toBe(4404); expect([a.state.step, b.state.step]).toEqual(["off", "off"]); expect(a.store.has("c5share")).toBe(false);
  });
  it("Delete holds when the first has not noticed yet and writes over it", async () => {
    const { a, b, id } = await flying(), before = [...a.store];
    b.share.erase(); for (const [k, t] of before) a.store.set(k, t);   // storage reaches another process a little later
    await both(a, b, 20_000);
    expect((await Friend.at(id)).closed).toBe(4404); expect(kept(a)).toEqual({});
  });
  it("Delete without coverage is done later, whichever tab is left", async () => {
    const { a, b, id } = await flying(); a.net = b.net = "off";
    b.share.erase(); await both(a, b, 10_000); expect(a.state.step).toBe("erasing");
    a.net = "on"; a.time += 60_000; await a.pass(60_000);   // the second was closed
    expect((await Friend.at(id)).closed).toBe(4404); expect(a.state.step).toBe("off");
  });
  it("one that slept goes on with the newer link, and loses neither key", async () => {
    const { a, b, id } = await flying(); b.time = a.time + 60_000;
    b.share.end(); await b.pass(3000); expect(b.state.step).toBe("ended");
    b.share.start(); await b.pass(2000); const second = kept(b).id; expect(second).not.toBe(id);
    a.time = b.time + 60_000; a.share.sync(view(a, [1, 2])); await a.pass(3000);
    expect(kept(a)).toMatchObject({ id: second, step: "live" }); expect((await Friend.at(second)).laps.size).toBe(2);
    a.share.erase(id); await a.pass(2000); expect((await Friend.at(id)).closed).toBe(4404); expect((await Friend.at(second)).closed).toBeNull();
  });
  it("one that the browser holds back shows what the other has done, as soon as it moves", async () => {
    for (const first of ["sync", "timer"]) {
      const { a, b } = await flying(), step = async (what: () => void, is: object) => { const held = a.time; b.time = held; what(); await b.pass(5000); a.time += 3_600_000; if (first === "sync") { a.share.sync(view(a, [1])); expect(a.state).toMatchObject(is); } await a.pass(6000); expect(a.state).toMatchObject(is); };
      await step(() => b.share.end(), { step: "ended" }); await step(() => b.share.start(), { step: "live", url: expect.stringContaining("#") }); expect(a.state.url).toBe(b.state.url); await step(() => b.share.erase(), { step: "off" });
    }
  });
  it("one that does not send writes nothing", async () => {
    const { a, b } = await flying(), set = b.store.set.bind(b.store), wrote: string[] = []; b.time = a.time; const mine = b.store; b.store = Object.assign(Object.create(mine), { get: mine.get.bind(mine), delete: (k: string) => { wrote.push(k); return mine.delete(k); }, set: (k: string, t: string) => { wrote.push(k); return set(k, t); } });
    b.load(); for (let i = 0; i < 12; i++) { a.share.sync(view(a, [1])); await a.pass(1000); b.share.sync(view(b, [1, 2, 3])); b.share.tell(); b.share.retry(); await b.pass(1000); } expect(wrote).toEqual([]); expect(b.sent).toEqual([]);
    b.share.end(); await b.pass(1000); expect(wrote.length).toBeGreaterThan(0);
  });
  it("whatever is done in either, both say in the end what is so, and no link is live that is said to be ended", async () => {
    let seed = 7; const dice = (n: number) => (seed = seed * 48271 % 2147483647) % n;
    await Promise.all(Array.from({ length: 60 }, async () => {
      const a = new Page(), first = await a.open(); a.share.sync(view(a, [1])); await a.pass(2000); const tabs = [a, tab(a)], links = new Set([first]), did: string[] = []; let laps = 1;
      for (let i = 0; i < 12; i++) {
        const w = dice(2), p = tabs[w]!, what = ["lap", "lap", "end", "start", "erase", "out", "deaf", "reload", "sleep", "pass"][dice(10)]!; did.push(`${w}:${what}`);
        if (what === "lap") p.share.sync(view(p, Array.from({ length: ++laps }, (_, i) => i + 1))); else if (what === "end") p.share.end(); else if (what === "start") p.share.start(); else if (what === "erase") p.share.erase(); else if (what === "out") p.net = "off"; else if (what === "deaf") p.net = "deaf"; else if (what === "reload") p.load(); else if (what === "sleep") p.time += 3_600_000;
        if (what !== "sleep") await p.pass(dice(4) * 1500); if (kept(a).id) links.add(kept(a).id); if (dice(3) === 0) p.net = "on";
      }
      for (const p of tabs) { p.net = "on"; p.time = Math.max(tabs[0]!.time, tabs[1]!.time); } for (let t = 0; t < 90; t += 6) for (const p of tabs) await p.pass(6000);
      const is = kept(a), step = is.step ?? "off", say = did.join(); expect([say, ...tabs.map(p => p.states.length ? p.state.step : step)]).toEqual([say, step, step]); expect(["off", "live", "ended"], say).toContain(step); if (is.id) links.add(is.id);
      for (const id of links) { const f = await Friend.at(id); if (f.closed === null) expect([say, id, step]).toEqual([say, is.id, "live"]); else f.ws.close(); }
    }));
  }, 30_000);
  it("Share in the second shows the link there is", async () => {
    const { a, b, id } = await flying(); b.share.start(); await b.pass(1000);
    expect(b.state).toMatchObject({ step: "live", url: a.state.url }); expect(kept(b).id).toBe(id);
  });
  it("a history's key is gone from a borrowed computer, and its recovery link once it is saved", async () => {
    const a = keeper(); a.share.start(); await a.pass(100); a.share.sync(view(a, [1])); await a.pass(2000);
    const b = tab(a), text = () => a.store.get("c5history") ?? "", secret = a.state.url.split(".").pop()!, { key } = a.share.keys();
    expect(text()).toContain(secret); b.share.saved(); await both(a, b, 10_000); expect(text()).not.toContain(secret); expect(text()).toContain(key);
    a.share.forget(); await both(a, b, 10_000); expect(text()).toBe(""); expect(b.share.keys()).toEqual({ id: "", key: "" });
  });
  it("a history's new key is used by both", async () => {
    const a = keeper(); a.share.start(); await a.pass(100); a.share.sync(view(a, [1])); await a.pass(2000);
    const b = tab(a), { id, key } = a.share.keys(), r = await (await post(`/api/history/${id}/renew`, { key, what: "dongle" })).json() as { key: string };
    b.share.use(id, r.key); expect((await post(`/api/history/${id}/look`, { key: r.key })).status).toBe(200);
    await both(a, b, 90_000, [1, 2]); expect(a.share.keys().key).toBe(r.key); expect([a.state.step, b.state.step]).toEqual(["live", "live"]);
    expect(((await (await post(`/api/history/${id}/look`, { key: r.key })).json()) as any).sessions[0].pilots[0].runs.flat().length).toBe(2);
  });
});

describe("while a batch is on its way", () => {
  for (const [why, change] of [["ended", (h: any) => { h.ended = Date.now(); }], ["full", (h: any) => { h.laps = LAPS_MAX; }], ["another number", (h: any) => { h.n = 7; h.tag = "x"; }], ["not understood", () => {}]] as const)
    it(`Delete is done, though the batch is refused: ${why}`, async () => {
      const { a, id } = await flying(); await head(id, change);
      a.share.sync(view(a, [1, 2], why === "not understood" ? { laps: [{ id: "no such id", p: "ada", ms: 1, at: 1 }] } : {})); underWay(a); a.share.erase(); expect(a.state.step).toBe("erasing");
      await a.pass(10_000); expect((await Friend.at(id)).closed).toBe(4404); expect(a.state.step).toBe("off");
    });
  it("End is done, though there is no room for the last laps", async () => {
    const { a, id } = await flying(), f = await Friend.at(id); await head(id, h => { h.laps = LAPS_MAX; });
    a.share.sync(view(a, [1, 2])); underWay(a); a.share.end(); await a.pass(10_000);
    expect(f.closed).toBe(4410); expect(a.state).toMatchObject({ step: "ended", why: "full", lost: 1, left: 0 });
  });
  it("End is done, though the request on its way is one too many", async () => {
    const { a, id } = await flying(), f = await Friend.at(id); await head(id, h => { h.n = BATCHES_MAX; h.tag = "x"; }); const k = kept(a); a.store.set("c5share", JSON.stringify({ ...k, n: BATCHES_MAX })); a.load();
    a.time += 61_000; underWay(a); a.share.end(); await a.pass(10_000);
    expect(a.sent.at(-2)).toMatchObject({ n: BATCHES_MAX + 1, end: false }); expect(f.closed).toBe(4410); expect(a.state).toMatchObject({ step: "ended", lost: 0 });
  });
  it("a full link ends, friends are told, and the laps start over on a new one", async () => {
    const { a, id } = await flying(), f = await Friend.at(id); await head(id, h => { h.laps = LAPS_MAX; });
    a.share.sync(view(a, [1, 2, 3])); await a.pass(5000); expect(f.closed).toBe(4410); expect(a.state).toMatchObject({ step: "ended", why: "full", lost: 2 });
    a.share.start(); await a.pass(1000); expect(a.state).toMatchObject({ step: "live", why: "", lost: 0 }); a.share.sync(view(a, [1, 2, 3])); await a.pass(3000); expect((await Friend.at(kept(a).id)).laps.size).toBe(3);
  });
  it("Delete is not said to be done when the server would not", async () => {
    const { a } = await flying(), k = kept(a); a.store.set("c5share", JSON.stringify({ ...k, key: "A".repeat(43) })); a.load();
    a.share.erase(); await a.pass(5000); expect(a.state).toMatchObject({ step: "stopped", why: "key" }); expect(a.state.old.length).toBe(1);
  });
});

describe("the clock", () => {
  for (const [what, by] of [["back", -3_600_000], ["on", 3_600_000]] as const) it(`set ${what} an hour, laps go on at once`, async () => {
    const { a, id } = await flying(); a.skew = by;
    for (let n = 2; n <= 6; n++) { a.share.sync(view(a, Array.from({ length: n }, (_, i) => i + 1))); await a.pass(2000); expect((await Friend.at(id)).laps.size).toBe(n); }
    expect(a.sent.length).toBeLessThan(9);
  });
});

describe("an answer that comes after another tab is done", () => {
  const late = async (act: (b: Page) => void) => {
    const { a, b, id } = await flying(); let let_go = () => {}; a.held = new Promise(ok => { let_go = ok; });
    a.share.sync(view(a, [1, 2])); underWay(a); b.time = a.time; act(b); await b.pass(20_000); const was = a.store.get("c5share") ?? null, step = b.state.step;
    let_go(); await a.pass(500); expect(a.store.get("c5share") ?? null).toBe(was); expect([a.state.step, b.state.step]).toEqual([step, step]); return { a, b, id, step };
  };
  it("does not bring back a deleted link", async () => { const { a, id, step } = await late(b => b.share.erase()); expect(step).toBe("off"); expect(a.store.get("c5share")).toBeUndefined(); expect((await Friend.at(id)).closed).toBe(4404); });
  it("does not write over it, though something waits to be done here too", async () => {
    const { a, b, id } = await flying(); let let_go = () => {}; a.held = new Promise(ok => { let_go = ok; });
    a.share.sync(view(a, [1, 2])); underWay(a); a.share.end(); b.time = a.time; b.share.erase();   // and the other tab is closed at once
    let_go(); for (let i = 0; i < 20; i++) await scheduler.wait(2); expect(kept(a).old).toMatchObject([{ id, erase: true }]); await a.pass(10_000); expect((await Friend.at(id)).closed).toBe(4404); expect(a.state.step).toBe("off");
  });
  it("does not open an ended one again", async () => { const { step } = await late(b => b.share.end()); expect(step).toBe("ended"); });
});

describe("an earlier link", () => {
  it("can be deleted after a new one is shared, also from a link that stopped", async () => {
    const { a, id } = await flying(); a.share.end(); await a.pass(2000);
    a.share.start(); await a.pass(1000); const second = kept(a).id;
    expect(a.state.old).toEqual([{ id, gone: expect.any(Number), erasing: false }]); expect(a.state.old[0]!.gone).toBeGreaterThan(Date.now() + 7 * 86_400_000);
    a.load(); await a.pass(1000);   // also after a reload
    a.net = "off"; a.share.erase(id); await a.pass(3000); expect(a.state).toMatchObject({ step: "live", old: [{ id, erasing: true }] });
    a.net = "on"; await a.pass(40_000); expect(a.state.old).toEqual([]);
    expect((await Friend.at(id)).closed).toBe(4404); expect((await Friend.at(second)).closed).toBeNull();
  });
  it("does not keep laps from the live one when the server fails with it", async () => {
    const { a, id } = await flying(); a.share.end(); await a.pass(2000); a.share.start(); await a.pass(1000);
    a.failing = `/api/links/${id}/erase`; a.share.erase(id); a.share.sync(view(a, [1, 2])); await a.pass(20_000);
    expect((await Friend.at(kept(a).id)).laps.size).toBe(2); expect(a.state.old[0]).toMatchObject({ erasing: true });
  });
  it("is forgotten when the server has deleted it", async () => {
    const { a } = await flying(); a.share.end(); await a.pass(2000); a.share.forget(); expect(a.state.old.length).toBe(1);
    a.time = Math.max(a.time, Date.now()) + 9 * 86_400_000; a.load(); a.share.tell(); expect(a.state.old).toEqual([]);
  });
});
