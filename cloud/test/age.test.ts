// What ends and is deleted by itself. Only the clock is moved: the alarms are those the server has set.
// (vi.waitFor moves this clock too, by 50 ms a look.)
import { createScheduledController, env, runDurableObjectAlarm, runInDurableObject } from "cloudflare:test";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import worker from "../worker/index";
import { ALARM_AGAIN, DAY, DORMANT, IDLE_MAX, KEEP, LIVE_MAX, UNUSED } from "../worker/limits";
import { batch, Friend, lap, open, type Opened, post, set, T0 } from "./tools";

const START = Date.now(); let quiet: ReturnType<typeof vi.spyOn>;
beforeEach(() => { vi.useFakeTimers({ toFake: ["Date"], now: START }); quiet = vi.spyOn(console, "error").mockImplementation(() => {}); });
afterEach(() => { vi.useRealTimers(); quiet.mockRestore(); });
const pass = (ms: number) => { vi.setSystemTime(Date.now() + ms); };
const link = (id: string) => env.LINKS.getByName(id), past = (id: string) => env.HISTORIES.getByName(id);
type Stub = ReturnType<typeof link> | ReturnType<typeof past>;
const alarm = (o: Stub) => runInDurableObject(o as ReturnType<typeof link>, (_, s) => s.storage.getAlarm());
const empty = async (o: Stub) => await runInDurableObject(o as ReturnType<typeof link>, async (_, s) => [...s.storage.kv.list()].length === 0 && s.storage.sql.exec("SELECT name FROM sqlite_master WHERE name IN ('lap', 'flown', 'session', 'track')").toArray().length === 0 && await s.storage.getAlarm() === null);
/** Waits for the object's own alarm and lets it ring. */
const ring = async (o: Stub) => { const at = await alarm(o); expect(at).not.toBeNull(); vi.setSystemTime(Math.max(Date.now(), at!)); expect(await runDurableObjectAlarm(o)).toBe(true); return at!; };
const lose = (o: Stub) => runInDurableObject(o as ReturnType<typeof link>, (_, s) => s.storage.deleteAlarm());
const push = async (l: Opened, n: number, more = {}) => (await post(`/api/links/${l.id}`, batch(l, n, more))).status;
const history = async () => { const h = await (await post("/api/history", { v: 1 })).json() as { id: string; key: string }; return { ...h, push: (n: number) => post(`/api/history/${h.id}`, { v: 1, key: h.key, n, tag: `t${n}`, now: T0, set: set(), put: [lap(n)], del: [] }), look: async () => (await post(`/api/history/${h.id}/look`, { key: h.key })).status }; };
const midnight = () => worker.scheduled(createScheduledController(), env);
const listed = () => runInDurableObject(env.COUNT.getByName("all"), (_, s) => s.storage.sql.exec("SELECT o FROM there").toArray().map(r => r.o as string));

describe("a link", () => {
  it("ends three hours after the timer was last read, and is deleted a week later", async () => {
    const l = await open(); pass(IDLE_MAX / 2); const heard = Date.now(); expect(await push(l, 1, { set: set(), put: [lap(1)] })).toBe(200); const f = await Friend.at(l.id);
    expect(await ring(link(l.id))).toBe(START + IDLE_MAX); expect(f.closed).toBeNull();   // heard since: it goes on, and rings again
    expect(await ring(link(l.id))).toBe(heard + IDLE_MAX); await vi.waitFor(() => expect(f.closed).toBe(4410));
    expect((await Friend.at(l.id)).laps.size).toBe(1); expect(await push(l, 2)).toBe(410);
    expect(await ring(link(l.id))).toBe(heard + IDLE_MAX + KEEP); expect(await empty(link(l.id))).toBe(true); expect(await listed()).not.toContain(link(l.id).id.toString());
  });
  it("ends though the pilot's page goes on calling, when it no longer reads the timer", async () => {
    const l = await open(); let n = 0; while (Date.now() < START + IDLE_MAX) { expect(await push(l, ++n, { age: Date.now() - START })).toBe(200); pass(20 * 60_000); } expect(await push(l, ++n, { age: Date.now() - START })).toBe(410);
  });
  it("ends twelve hours after it was opened, however much it is used", async () => {
    const l = await open(); let n = 0; while (Date.now() < START + LIVE_MAX - 3_600_000) { pass(3_600_000); expect(await push(l, ++n)).toBe(200); }
    let f = await Friend.at(l.id); while (f.ended === null) { await ring(link(l.id)); f = await Friend.at(l.id); }
    expect(f.ended).toBe(START + LIVE_MAX); expect(await push(l, ++n)).toBe(410);
  });
  it("the pilot ended is deleted a week later", async () => {
    const l = await open(); await push(l, 1, { put: [lap(1)], end: true }); while (!await empty(link(l.id))) await ring(link(l.id)); expect(Date.now()).toBe(START + KEEP);
  });
  it("whose alarm was lost takes no laps and shows none", async () => {
    const l = await open(); await push(l, 1, { set: set(), put: [lap(1)] }); await lose(link(l.id));
    pass(LIVE_MAX); expect(await push(l, 2, { put: [lap(2)] })).toBe(410);
    const f = await Friend.at(l.id); expect([f.closed, f.laps.size, f.ended]).toEqual([4410, 1, START + IDLE_MAX]);
    await lose(link(l.id)); pass(KEEP); const late = await Friend.at(l.id); expect([late.closed, late.laps.size, late.news]).toEqual([4404, 0, []]); expect(await empty(link(l.id))).toBe(true);
  });
  it("whose alarm was lost, and that nobody visits, is found", async () => {
    const lost = await open(), live = await open(); await push(lost, 1, { set: set(), put: [lap(1)] }); await lose(link(lost.id));
    await midnight(); expect(await empty(link(lost.id))).toBe(false);
    pass(LIVE_MAX + KEEP + ALARM_AGAIN + 1); const young = await open();
    await runInDurableObject(link(live.id), (_, s) => { const h = s.storage.kv.get("head") as any; h.ended = Date.now(); s.storage.kv.put("head", h); });   // not due yet, whatever Count thought
    await midnight(); expect(await empty(link(lost.id))).toBe(true); expect(await empty(link(live.id))).toBe(false);
    expect((await listed()).sort()).toEqual([link(live.id), link(young.id)].map(o => o.id.toString()).sort());
    pass(KEEP + 2 * ALARM_AGAIN); await midnight(); expect(await empty(link(live.id))).toBe(true);
  });
  it("tries again when it could not be deleted", async () => {
    const l = await open(); await push(l, 1, { put: [lap(1)], end: true });
    await runInDurableObject(link(l.id), (_, s) => { const all = s.storage.deleteAll.bind(s.storage); let n = 0; s.storage.deleteAll = async () => { if (!n++) throw new Error("over the day's limit"); return all(); }; });
    await ring(link(l.id)); expect(await empty(link(l.id))).toBe(false); expect(quiet).toHaveBeenCalled();
    await ring(link(l.id)); expect(Date.now()).toBe(START + KEEP + ALARM_AGAIN); expect(await empty(link(l.id))).toBe(true);
  });
  it("one that cannot be deleted does not stop the others", async () => {
    const a = await open(), b = await open(); for (const l of [a, b]) await lose(link(l.id));
    await runInDurableObject(link(a.id), i => { (i as any).forget = async () => { throw new Error("no"); }; });
    pass(LIVE_MAX + KEEP + ALARM_AGAIN + 1); await midnight(); expect([await empty(link(a.id)), await empty(link(b.id))]).toEqual([false, true]); expect(await listed()).toContain(link(a.id).id.toString());
  });
});

describe("a history", () => {
  it("is deleted two years after it was last used", async () => {
    const h = await history(); expect((await h.push(1)).status).toBe(200); pass(UNUSED - DAY); expect((await h.push(2)).status).toBe(200); const used = Date.now();
    while (!await empty(past(h.id))) { expect(Date.now()).toBeLessThan(used + DORMANT + DAY); await ring(past(h.id)); }
    expect(Date.now()).toBe(used + DORMANT); expect(await h.look()).toBe(404); expect(await listed()).not.toContain(past(h.id).id.toString());
  });
  it("opened to be read counts as used", async () => {
    const h = await history(); await h.push(1); pass(DORMANT - DAY); expect(await h.look()).toBe(200); pass(2 * DAY); await runDurableObjectAlarm(past(h.id)); expect(await h.look()).toBe(200);
  });
  it("that never got a lap is deleted after a month", async () => {
    const h = await history(); expect(await ring(past(h.id))).toBe(START + UNUSED); expect(await empty(past(h.id))).toBe(true);
  });
  it("whose alarm was lost is gone all the same", async () => {
    const h = await history(), i = await history(); for (const x of [h, i]) await lose(past(x.id));
    pass(UNUSED); expect(await h.look()).toBe(404); pass(DAY); await midnight(); expect(await empty(past(i.id))).toBe(true);
  });
});
