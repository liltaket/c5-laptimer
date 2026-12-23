// The uploader as the timer's page runs it, against the real server.
import { describe, expect, it, vi } from "vitest";
import { runInDurableObject } from "cloudflare:test";
import { env } from "cloudflare:workers";
import { Friend, newCaller, Page, post, view } from "./tools";

const MIN = 60_000;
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
});
