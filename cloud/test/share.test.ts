// The uploader as the timer's page runs it, against the real server.
import { describe, expect, it, vi } from "vitest";
import { runInDurableObject } from "cloudflare:test";
import { env } from "cloudflare:workers";
import type { View } from "../page/share.js";
import { BASE, CODE, Friend, newCaller, Page, post, T0, view } from "./tools";

const MIN = 60_000, HOUR = 60 * MIN;
const ids = (f: Friend) => [...f.laps.keys()].map(id => +id.split(":")[1]!);

describe("the uploader", () => {
  it("sends what is new, once", async () => {
    const page = new Page(), id = await page.open(), f = await Friend.at(id);
    page.share.sync(view(page, [1, 2])); await page.pass(2000);
    page.share.sync(view(page, [1, 2])); page.share.sync(view(page, [1, 2, 3])); await page.pass(2000);
    await vi.waitFor(() => expect(ids(f)).toEqual([1, 2, 3]));
    expect(page.sent.flatMap(b => b.put ?? []).map(l => l.id)).toEqual(["7.0:1", "7.0:2", "7.0:3"]);
    expect(page.state).toMatchObject({ step: "live", waiting: false, left: 0, watching: 1 });
  });

  it("tells how long ago the timer was read", async () => {
    const page = new Page(), id = await page.open(), f = await Friend.at(id), last = () => page.sent.at(-1).age; page.share.sync(view(page, [1])); await page.pass(2000); expect(last()).toBeLessThan(2000);
    const seen = (f.news.at(-1) as any).seen; await page.pass(10 * MIN); expect(last()).toBeGreaterThan(8 * MIN);   // the page still calls, but has nothing from the timer
    page.share.sync(view(page, [1], { age: 5 * MIN })); await page.pass(MIN); expect(last()).toBeGreaterThanOrEqual(5 * MIN); expect(last()).toBeLessThan(7 * MIN);   // the base station answers, the timer does not
    page.time += 30 * MIN; page.share.sync(view(page, [1])); page.skew = 2 * 3_600_000; await page.pass(MIN); expect(last()).toBeGreaterThan(110 * MIN);   // the computer slept, and the clock that ticks slept too
    expect((f.news.at(-1) as any).seen - seen).toBeLessThan(5000);
  });

  it("goes on past the 100th round, with the latest", async () => {
    const page = new Page(), id = await page.open(), f = await Friend.at(id), rounds = (n: number) => Array.from({ length: n }, (_, i) => ({ k: `${i + 1}`, n: i + 1, final: false, by: "laps" as const, laps: 3, mins: 9, heat: "", start: 1_000_000 + i, end: null, who: ["ada"] }));
    for (const n of [100, 101, 140]) { page.share.sync(view(page, [n], { kind: "race", rounds: rounds(n) })); await page.pass(2000); expect(page.state).toMatchObject({ step: "live", left: 0, waiting: false }); }
    const set = (f.news.at(-1) as any).set; expect([set.rounds.length, set.rounds[0].n, set.rounds.at(-1).n]).toEqual([100, 41, 140]);
  });

  it("keeps laps through ten minutes without coverage, then sends each once and in order", async () => {
    const page = new Page(), id = await page.open(), f = await Friend.at(id);
    page.share.sync(view(page, [1])); await page.pass(2000);
    page.net = "off";
    for (let n = 2; n <= 40; n++) { page.share.sync(view(page, Array.from({ length: n }, (_, i) => i + 1))); await page.pass(15_000); }
    expect(page.state).toMatchObject({ step: "live", waiting: true, left: 39 }); expect(page.state.since).toBeGreaterThan(0);
    expect(page.time - page.state.since).toBeGreaterThan(9 * MIN);
    expect(ids(f)).toEqual([1]);
    const before = page.sent.length;
    page.net = "on"; page.share.retry(); await page.pass(5000);
    await vi.waitFor(() => expect(ids(f)).toEqual(Array.from({ length: 40 }, (_, i) => i + 1)));
    const again = page.sent.slice(before).flatMap(b => b.put).map(l => +l.id.split(":")[1]);
    expect(again).toEqual(Array.from({ length: 39 }, (_, i) => i + 2));
    expect(page.state).toMatchObject({ waiting: false, left: 0, since: 0 });
  });

  it("four hours without coverage lose nothing", async () => {
    const page = new Page(), id = await page.open(); page.share.sync(view(page, [1])); await page.pass(2000); page.net = "off"; vi.spyOn(console, "warn").mockImplementation(() => {});
    try {
      vi.useFakeTimers({ toFake: ["Date"], now: Date.now() + 4 * 60 * MIN }); page.share.sync(view(page, Array.from({ length: 40 }, (_, i) => i + 1))); await page.pass(4 * 60 * MIN);
      page.net = "on"; await page.pass(31_000); expect(page.state).toMatchObject({ step: "live", left: 0, lost: 0, waiting: false }); expect((await Friend.at(id)).laps.size).toBe(40);
    } finally { vi.useRealTimers(); }
  });
  it("counts the laps that came too late, says why, and can still delete the link", async () => {
    const page = new Page(), id = await page.open(); page.share.sync(view(page, [1])); await page.pass(2000); page.net = "off"; vi.spyOn(console, "warn").mockImplementation(() => {});
    page.share.sync(view(page, [1, 2, 3])); await page.pass(3000); page.share.sync(view(page, [1, 2, 3, 4])); await page.pass(3000);
    await runInDurableObject(env.LINKS.getByName(id), (_, s) => { const h = s.storage.kv.get("head") as any; h.opened -= 12 * 60 * MIN; s.storage.kv.put("head", h); });
    page.net = "on"; await page.pass(31_000); expect(page.state).toMatchObject({ step: "ended", why: "time", lost: 3, left: 0, waiting: false }); expect(page.state.url).toContain(id);
    page.load(); page.share.tell(); expect(page.state).toMatchObject({ step: "ended", why: "time", lost: 3 });
    page.share.erase(); await page.pass(2000); expect(page.state.step).toBe("off"); expect((await Friend.at(id)).closed).toBe(4404);
  });

  it("does not ask more and more often while there is no coverage", async () => {
    const page = new Page(); await page.open(); let asked = 0;
    page.net = "off"; const say = vi.spyOn(console, "warn").mockImplementation(() => {});
    page.share.sync(view(page, [1])); page.states = [];
    await page.pass(10 * MIN); asked = page.states.length;
    expect(asked).toBeGreaterThan(15); expect(asked).toBeLessThan(30);
    expect(say).toHaveBeenCalledTimes(1);
  });

  it("sends the same batch again when only its answer was lost", async () => {
    const page = new Page(), id = await page.open(), f = await Friend.at(id);
    page.net = "deaf"; page.share.sync(view(page, [1])); await page.pass(3000);
    page.share.sync(view(page, [1, 2])); await page.pass(3000);
    page.net = "on"; await page.pass(20_000);
    await vi.waitFor(() => expect(ids(f)).toEqual([1, 2]));
    const tags = page.sent.filter(b => b.put?.some((l: any) => l.id === "7.0:1")).map(b => b.tag);
    expect(tags.length).toBeGreaterThan(1); expect(new Set(tags).size).toBe(1);
    expect(f.news.filter(m => m.t === "news" && m.put?.some(l => l.id === "7.0:1")).length).toBe(0);   // it came with the session, once
  });

  it("goes on after a reload with what was not sent", async () => {
    const page = new Page(), id = await page.open(), f = await Friend.at(id);
    page.net = "off"; page.share.sync(view(page, [1, 2])); await page.pass(3000);
    page.share.sync(view(page, [1, 2, 3])); page.load(); page.time += 20_000; page.net = "on"; await page.pass(2000);   // no sync(): the timer may be out of reach
    await vi.waitFor(() => expect(ids(f)).toEqual([1, 2, 3]));
    page.share.sync(view(page, [1, 2, 3])); await page.pass(2000);
    expect(page.sent.flatMap(b => b.put ?? []).length).toBe(3);
  });

  it("takes out a lap the pilot took out, and puts it back", async () => {
    const page = new Page(), id = await page.open(), f = await Friend.at(id);
    page.share.sync(view(page, [1, 2, 3])); await page.pass(2000);
    page.share.sync(view(page, [1, 3])); await page.pass(2000);
    await vi.waitFor(() => expect(ids(f)).toEqual([1, 3]));
    page.net = "off"; page.share.sync(view(page, [1, 2, 3])); page.share.sync(view(page, [1, 3])); page.share.sync(view(page, [1, 2, 3])); page.net = "on"; await page.pass(3000);
    await vi.waitFor(() => expect(ids(f).sort()).toEqual([1, 2, 3]));
  });

  /** What a friend's page has: each lap's time, and "?" where the timer is not sure of it. */
  const seen = async (id: string) => Object.fromEntries([...(await Friend.at(id)).all].map(([k, l]) => [k.split(":")[1], `${l.ms}${l.unsure ? "?" : ""}`]));
  const doubted = (v: View, ...which: number[]): View => ({ ...v, laps: v.laps.map((l, i) => which.includes(i) ? { ...l, unsure: true } : l) });

  it("tells which laps the timer is not sure of, and when somebody has kept them", async () => {
    const page = new Page(), id = await page.open(), f = await Friend.at(id), live = () => [...f.all.values()].map(l => !!l.unsure);
    page.share.sync(doubted(view(page, [1, 2, 3]), 1, 2)); await page.pass(2000);
    expect(await seen(id)).toEqual({ 1: "12001", 2: "12002?", 3: "12003?" }); await vi.waitFor(() => expect(live()).toEqual([false, true, true]));
    expect(page.sent.flatMap(b => b.put ?? []).map(l => "unsure" in l)).toEqual([false, true, true]);
    page.share.sync(doubted(view(page, [1, 2, 3]), 1, 2)); await page.pass(2000); expect(page.sent.flatMap(b => b.put ?? []).length).toBe(3);   // once
    page.load(); page.time += 20_000; page.share.sync(view(page, [1, 2, 3])); await page.pass(2000);
    expect(await seen(id)).toEqual({ 1: "12001", 2: "12002", 3: "12003" }); await vi.waitFor(() => expect(live()).toEqual([false, false, false]));
    expect(page.sent.flatMap(b => b.put ?? []).length).toBe(5); expect(page.sent.flatMap(b => b.del ?? [])).toEqual([]);
  });

  it("a pass taken out goes away and its time joins the next lap's, in a round too; put back, all is as it was", async () => {
    for (const r of ["", "1"]) {
      const page = new Page(), id = await page.open(), more: Partial<View> = r ? { s: "r7.0", kind: "race", rounds: [{ k: "1", n: 1, final: false, by: "laps", laps: 5, mins: 9, heat: "", start: 1_000_000, end: null, who: ["ada"] }] } : {};
      const at = (n: number) => 1_000_000 + n * 13_000, laps = (...l: [n: number, ms: number, unsure?: true][]) => l.map(([n, ms, unsure]) => ({ id: `7.0:${n}`, p: "ada", ms, at: at(n), r, ...(unsure ? { unsure } : {}) })), show = async (l: View["laps"]) => { page.share.sync(view(page, [], { ...more, laps: l })); await page.pass(2000); return seen(id); };
      const all = laps([1, 13_000], [2, 13_000, true], [3, 13_000, true], [4, 13_000]), was = { 1: "13000", 2: "13000?", 3: "13000?", 4: "13000" };
      expect(await show(all)).toEqual(was);
      expect(await show(laps([1, 13_000], [3, 26_000], [4, 13_000]))).toEqual({ 1: "13000", 3: "26000", 4: "13000" });
      expect(await show(all)).toEqual(was);
    }
  });

  it("an update of the page sends no lap again", async () => {
    const page = new Page(), id = await page.open(); page.share.sync(view(page, [1, 2])); await page.pass(2000);
    expect(Object.values(JSON.parse(page.store.get("c5share")!).known).map(k => (k as string[])[1])).toEqual(["ada 12001 ", "ada 12002 "]);   // as a page before this one has it, whatever it knew of doubts
    expect((await Friend.at(id)).laps.size).toBe(2);
  });

  it("a lap the page has lost sight of is not one the pilot took out", async () => {
    const page = new Page(), id = await page.open(), f = await Friend.at(id), at = (n: number) => 1_000_000 + n * 13_000;
    page.share.sync(view(page, [1, 2, 3, 4, 5])); await page.pass(2000);
    page.share.sync(view(page, [4, 5], { holes: [[0, at(3)]] })); await page.pass(2000);                       // the page came back, and the timer has only the latest passes
    page.share.sync(view(page, [1, 2, 3, 5], { holes: [[at(3) + 1, at(5) - 1]], laps: [1, 2, 3, 5].map(n => ({ id: `7.0:${n}`, p: "ada", ms: n === 5 ? 25_000 : 12_000 + n, at: at(n) })) })); await page.pass(2000);   // or misses one in between, so that two laps look like one
    expect(page.sent.flatMap(b => b.del ?? [])).toEqual([]); expect(ids(f)).toEqual([1, 2, 3, 4, 5]); expect(f.laps.get("7.0:5")).toBe(12_005);
    page.share.sync(view(page, [1, 2, 4, 5], { holes: [[0, at(1)]] })); await page.pass(2000);                 // seen, and gone: taken out
    await vi.waitFor(() => expect(ids(f)).toEqual([1, 2, 4, 5]));
  });

  it("a new session or a restarted timer takes nothing out", async () => {
    const page = new Page(), id = await page.open();
    page.share.sync(view(page, [1, 2])); await page.pass(2000);
    page.share.sync(view(page, [], { s: "p8.0", boot: 8, now: 5 })); await page.pass(2000);
    expect(page.sent.flatMap(b => b.del ?? [])).toEqual([]);
    expect((await Friend.at(id)).laps.size).toBe(0);   // the board starts empty, as the pilot's does
    page.share.sync(view(page, [1, 2])); await page.pass(2000);
    expect((await Friend.at(id)).laps.size).toBe(2);
  });

  // As the timer's page has them (startOf in web/index.html): the timer's id before its own number for the start.
  const A = 0x80EC27C7 * 65536 + 7, B = 0x5D5D5D5D * 65536 + 7;
  const of = (page: Page, boot: number, laps: number[], more: Partial<View> = {}) => { const v = view(page, laps, { s: `p${boot}.0`, boot, ...more }); return { ...v, laps: v.laps.map(l => ({ ...l, id: `${boot}.0:${l.at}` })) }; };
  /** When each lap ended, as a friend gets it. */
  const times = (f: Friend) => (f.news.findLast(m => m.t === "all") as { laps: { at: number }[] }).laps.map(l => l.at);

  it("two timers with the same number for their start keep their own laps, also when the pilot goes back to the first", async () => {
    const page = new Page(), id = await page.open(), at = (f: Friend) => [...f.laps.keys()];
    page.share.sync(of(page, A, [1, 2])); await page.pass(2000); const a = await Friend.at(id), first = times(a); expect(at(a)).toEqual([1, 2].map(n => `${A}.0:${1_000_000 + n * 13_000}`));
    page.share.sync(of(page, B, [2, 3])); await page.pass(2000);   // a pass at the same moment of its own clock
    expect(at(await Friend.at(id))).toEqual([2, 3].map(n => `${B}.0:${1_000_000 + n * 13_000}`));
    page.skew = 40 * MIN;   // somebody sets the computer's clock meanwhile
    page.share.sync(of(page, A, [1, 2, 3])); await page.pass(2000);
    const back = await Friend.at(id); expect(at(back)).toEqual([1, 2, 3].map(n => `${A}.0:${1_000_000 + n * 13_000}`));
    expect(times(back)).toEqual([...first, first[1]! + 13_000]);   // on the clock that the first two are on
    expect(page.sent.flatMap(b => b.del ?? [])).toEqual([]); expect(page.sent.flatMap(b => b.put ?? []).length).toBe(5);
  });

  it("laps that wait for coverage go to the timer they were flown at", async () => {
    const page = new Page(), id = await page.open(); vi.spyOn(console, "warn").mockImplementation(() => {});
    page.net = "off"; for (const [boot, laps] of [[A, [1, 2]], [B, [1]], [A, [1, 2, 3]], [B, [1, 2]]] as const) { page.share.sync(of(page, boot, [...laps])); await page.pass(3000); }
    page.load(); page.time += 20_000; page.net = "on"; await page.pass(31_000); expect(page.state).toMatchObject({ step: "live", left: 0, lost: 0 });
    expect((await Friend.at(id)).laps.size).toBe(2);
    page.share.sync(of(page, A, [1, 2, 3])); await page.pass(2000); expect((await Friend.at(id)).laps.size).toBe(3);
    expect(page.sent.flatMap(b => b.put ?? []).length).toBe(5); expect(page.sent.flatMap(b => b.del ?? [])).toEqual([]);
  });

  it("a timer that starts again in the middle begins anew, and the other one is as it was", async () => {
    const page = new Page(), id = await page.open(), again = A + 2, since = page.time;
    page.share.sync(of(page, A, [1, 2])); await page.pass(2000); const first = times(await Friend.at(id));
    page.share.sync(of(page, B, [1])); await page.pass(2000);
    page.share.sync({ ...of(page, again, [], { now: 5 }) }); await page.pass(2000); expect((await Friend.at(id)).laps.size).toBe(0);
    const flown = { id: `${again}.0:20000`, p: "ada", ms: 12_000, at: 20_000 };
    page.share.sync({ ...of(page, again, [], { now: 25_000 }), laps: [flown] }); await page.pass(2000);
    const now = times(await Friend.at(id)); expect(now.length).toBe(1); expect(now[0]! - since).toBeGreaterThan(20_000); expect(now[0]! - since).toBeLessThan(30_000);   // on a clock that began with this start
    page.share.sync(of(page, B, [1])); await page.pass(2000); expect(times(await Friend.at(id))).toEqual(first.slice(0, 1));
    expect(page.sent.flatMap(b => b.del ?? [])).toEqual([]);
  });

  it("a dongle that does not name its timer: by the start's number alone, and nothing is lost or shown twice when it does", async () => {
    const page = new Page(), id = await page.open();
    page.share.sync(of(page, 7, [1, 2])); await page.pass(2000); page.share.sync(of(page, 7, [1, 2, 3])); await page.pass(2000);
    expect((await Friend.at(id)).laps.size).toBe(3);
    page.load(); page.time += 20_000; page.share.sync(of(page, A, [1, 2, 3, 4])); await page.pass(2000);   // the dongle has been updated
    expect([...(await Friend.at(id)).laps.keys()]).toEqual([1, 2, 3, 4].map(n => `${A}.0:${1_000_000 + n * 13_000}`)); expect(page.sent.flatMap(b => b.del ?? [])).toEqual([]);
  });

  it("two tabs send one after the other, never both", async () => {
    const a = new Page(), id = await a.open(), b = new Page();
    b.store = a.store; b.ip = a.ip; b.load(); b.time = a.time;
    a.share.sync(view(a, [1])); b.share.sync(view(b, [1])); await a.pass(2000); await b.pass(2000);
    expect(b.sent).toEqual([]);
    b.time += 60_000; b.share.sync(view(b, [1, 2])); await b.pass(3000);   // the first tab was closed
    expect(b.sent.flatMap(x => x.put).map(l => l.id)).toEqual(["7.0:2"]);
    a.time = b.time + 60_000; a.share.sync(view(a, [1, 2, 3])); await a.pass(3000);   // or only slept
    expect([...(await Friend.at(id)).laps.keys()].length).toBe(3);
  });

  it("ends with the last laps, also when coverage comes later", async () => {
    const page = new Page(), id = await page.open(), f = await Friend.at(id);
    page.share.sync(view(page, [1])); await page.pass(2000);
    page.net = "off"; page.share.sync(view(page, Array.from({ length: 150 }, (_, i) => i + 1))); await page.pass(2000);
    page.share.end(); await page.pass(2000); expect(page.state).toMatchObject({ step: "ending", waiting: true });
    page.net = "on"; await page.pass(60_000);
    expect(page.state.step).toBe("ended");
    await vi.waitFor(() => expect(f.closed).toBe(4410));
    expect(f.laps.size).toBe(150);
    page.share.sync(view(page, [1, 2])); await page.pass(2000); expect(f.laps.size).toBe(150);
  });

  it("deletes, and forgets it here too", async () => {
    const page = new Page(), id = await page.open();
    page.share.sync(view(page, [1])); await page.pass(2000);
    page.net = "off"; page.share.erase(); await page.pass(2000); expect(page.state.step).toBe("erasing");
    page.net = "on"; await page.pass(40_000);
    expect(page.state.step).toBe("off"); expect(page.store.has("c5share")).toBe(false);
    expect((await Friend.at(id)).closed).toBe(4404);
  });

  it("says so when the server will not have it, and stops asking", async () => {
    const page = new Page(), error = vi.spyOn(console, "error").mockImplementation(() => {}); await page.open();
    page.share.sync(view(page, [1], { laps: [{ id: "not allowed", p: "ada", ms: 1, at: 1 }] })); await page.pass(3000);
    expect(page.state).toMatchObject({ step: "stopped", why: "bad" }); expect(error).toHaveBeenCalled();
    const n = page.sent.length; await page.pass(5 * MIN); expect(page.sent.length).toBe(n);
    page.share.start(); await page.pass(100); expect(page.state.step).toBe("live");   // a new link still works
  });

  it("tells a server that will not answer now from no coverage", async () => {
    const page = new Page(); await page.open(); vi.spyOn(console, "warn").mockImplementation(() => {});
    for (let i = 0; i < 120; i++) await post(`/api/links/${"A".repeat(22)}`, {}, page.ip);   // the page's address has asked too much
    page.share.sync(view(page, [1])); await page.pass(3000);
    expect(page.state).toMatchObject({ step: "live", waiting: true, why: "busy", left: 1 });
    page.net = "off"; await page.pass(61_000); expect(page.state.why).toBe("");
    page.net = "on"; page.ip = newCaller(); await page.pass(31_000); expect(page.state).toMatchObject({ waiting: false, why: "", left: 0 });
  });

  it("lets friends know it is there while nobody flies", async () => {
    const page = new Page(), id = await page.open(), f = await Friend.at(id);
    page.share.sync(view(page, [1])); await page.pass(5 * MIN);
    await vi.waitFor(() => expect(f.news.filter(m => m.t === "news").length).toBeGreaterThanOrEqual(4));
    expect(page.sent.length).toBeLessThan(10);
  });

  it("opens a link with the code this browser keeps, forgets a wrong one, and gives it to no other server", async () => {
    const page = new Page(), error = vi.spyOn(console, "error").mockImplementation(() => {}); page.share.tell(); expect(page.state.code).toBe(false);
    page.share.start(); await page.pass(100); expect(page.state).toMatchObject({ step: "stopped", why: "code", code: false }); expect(page.sent).toEqual([]);   // nothing to ask with
    page.share.start("not-the-right-one"); await page.pass(100); expect(page.state).toMatchObject({ step: "stopped", why: "code", code: false }); expect([...page.store.values()].join()).not.toContain("not-the"); expect(page.sent.length).toBe(1); await page.pass(HOUR); expect(page.sent.length).toBe(1); expect(error).toHaveBeenCalled();
    await page.open(); page.share.end(); await page.pass(3000); page.load(); page.share.start(); await page.pass(100); expect(page.state).toMatchObject({ step: "live", code: true });
    expect(page.states.every(s => !JSON.stringify(s).includes(CODE))).toBe(true);
  });
  it("leaves an open link with its server when the address changes, and the code goes to no other", async () => {
    vi.spyOn(console, "error").mockImplementation(() => {}); const page = new Page(), here = new URL(BASE).host, id = await page.open(), url = page.state.url;
    page.base = "https://another.example"; page.load(); page.hosts = []; page.sent = []; await page.pass(20_000); expect(page.state).toMatchObject({ step: "live", url, code: false });
    page.share.sync(view(page, [1, 2])); await page.pass(3000); expect((await Friend.at(id)).laps.size).toBe(2);
    page.share.end(); await page.pass(3000); expect(page.state.step).toBe("ended"); page.share.start(); await page.pass(3000); expect(page.state).toMatchObject({ step: "stopped", why: "code" });
    expect(new Set(page.hosts)).toEqual(new Set([here])); expect(JSON.stringify(page.sent)).not.toContain(CODE);
    page.hosts = []; page.share.start("the-other-server-s-code"); await page.pass(100); expect(page.hosts).toEqual(["another.example"]);   // only the new one's own code
    page.hosts = []; page.share.erase(id); await page.pass(3000); expect(page.hosts).toEqual([here]); expect(await post(`/api/links/${id}/erase`, { key: "A".repeat(43) }).then(r => r.status)).toBe(404);
  });
  it("is told why no link is opened, and does not ask again by itself", async () => {
    vi.spyOn(console, "error").mockImplementation(() => {});
    for (const [error, why] of [["full today", "today"], ["too many links", "links"], ["closed", "closed"]] as const) {
      const page = new Page(); page.answer = () => new Response(JSON.stringify({ error }), { status: 503, headers: { "Retry-After": "600" } }); page.share.start(CODE); await page.pass(12 * HOUR); page.share.retry(); await page.pass(HOUR);
      expect(page.state).toMatchObject({ step: "stopped", why, code: true, waiting: false }); expect(page.asked).toBe(1); page.answer = null; page.share.start(); await page.pass(100); expect(page.state.step).toBe("live");
    }
  });
  it("asks a server that is closed four times an hour, in all tabs and over reloads, and ends or deletes when the pilot says so", async () => {
    vi.spyOn(console, "warn").mockImplementation(() => {}); const page = new Page(); await page.open(); page.answer = () => new Response('{"error":"closed"}', { status: 503, headers: { "Retry-After": "900" } }); page.asked = 0;
    for (let i = 0; i < 60; i++) { page.share.sync(view(page, [1, 2 + i])); await page.pass(MIN); if (i % 7 === 0) page.load(); if (i % 5 === 0) page.share.retry(); } expect(page.asked).toBeLessThan(7); expect(page.state).toMatchObject({ step: "live", waiting: true, why: "busy" }); expect(page.state.since).toBeGreaterThan(T0);
    page.asked = 0; page.answer = null; page.share.erase(); await page.pass(1000); expect(page.state).toMatchObject({ step: "off", old: [] }); expect(page.asked).toBe(1);
  });
  it("asks no more than so many times a day, whatever the server answers", async () => {
    for (const mad of [() => new Response('{"error":"order","n":4}', { status: 409 }), () => new Response('{"error":"fault"}', { status: 500 })]) {
      vi.spyOn(console, "warn").mockImplementation(() => {}); const page = new Page(), id = await page.open(), f = await Friend.at(id); page.answer = mad; page.asked = 0; page.store.set("c5share-day", JSON.stringify({ day: new Date(T0).toISOString().slice(0, 10), n: 1600 })); page.share.sync(view(page, [1]));
      for (let i = 0; i < 4; i++) { await page.pass(HOUR); page.load(); } expect(page.asked).toBe(200); expect(page.state.waiting).toBe(true); f.ws.close();
    }
  }, 60_000);
  it("counts its requests from midnight, UTC", async () => {
    vi.spyOn(console, "warn").mockImplementation(() => {}); const page = new Page(); await page.open(); page.time = Date.UTC(2026, 11, 26, 20); page.load(); page.answer = () => new Response('{"error":"order","n":4}', { status: 409 }); page.share.sync(view(page, [1])); page.asked = 0; page.store.set("c5share-day", '{"day":"2026-12-26","n":1700}');
    await page.pass(3 * HOUR); expect(page.asked).toBe(100); expect(page.state).toMatchObject({ step: "live", waiting: true, why: "today", left: 1 }); await page.pass(HOUR - 1000); expect(page.asked).toBe(100);
    page.store.set("c5share-day", '{"day":"2026-12-27","n":1790}'); await page.pass(MIN); expect(page.asked).toBe(110); page.asked = 0; page.answer = () => new Response('{"n":9,"ends":1,"watching":0}'); page.share.end(); await page.pass(5000); expect(page.state).toMatchObject({ step: "ended", why: "room", lost: 1 }); expect(page.asked).toBe(1);   // without the lap, but friends are told
  }, 60_000);
});
