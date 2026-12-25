import { describe, expect, it } from "vitest";
import { clock, daysOf, lapList, namesIn, packHash, packStats, placeAt, readPack, standing, statusOf, take, verdict } from "../site/laps.js";
import type { Lap, Round, Session } from "../worker/wire";

const pilots = [{ k: "a", name: "A", ch: "R1", c: 0 }, { k: "b", name: "B", ch: "R2", c: 1 }, { k: "c", name: "C", ch: "R4", c: 3 }];
const flown = (p: string, start: number, ms: number[], r = ""): Lap[] => { let at = start; return ms.map((m, i) => ({ id: `${r}${p}${start}${i}`, s: "s", p, ms: m, at: at += m, r })); };
const round = { k: "1", n: 1, final: false, by: "laps", laps: 3, mins: 9, heat: "", start: 0, end: null, who: ["a", "b", "c"] } satisfies Round;
const set = (more: Partial<Session> = {}): Session => ({ s: "s", kind: "practice", pilots, rounds: [], max: 60_000, ...more });

describe("the board", () => {
  it("ranks practice by best lap", () => {
    const rows = standing(set(), [...flown("a", 0, [13000, 12000]), ...flown("b", 0, [11500, 14000])], null);
    expect(rows.map(r => [r.pilot.k, r.pos, r.gap])).toEqual([["b", 1, ""], ["a", 2, "+0.50"], ["c", 0, ""]]);
    expect(rows.map(verdict)).toEqual([["+2.50", ""], ["Best", "pb"], ["", ""]]);
  });
  it("ranks a round by laps, then by who got there first, and leaves other rounds out", () => {
    const laps = [...flown("a", 0, [10000, 10000], "1"), ...flown("b", 500, [9900, 9900], "1"), ...flown("c", 0, [9000], "1"), ...flown("c", 99999, [1000, 1000, 1000], "2")];
    const rows = standing(set({ kind: "race" }), laps, round);
    expect(rows.map(r => [r.pilot.k, r.pos, r.n, r.gap])).toEqual([["a", 1, 2, ""], ["b", 2, 2, "+0.30"], ["c", 3, 1, "+1 lap"]]);
  });
  it("counts three in a row only without a landing between", () => {
    const laps = [...flown("a", 0, [10000, 10000]), ...flown("a", 90000, [9000, 9000]), ...flown("a", 200000, [11000, 11000, 11000])];
    expect(standing(set(), laps, null).find(r => r.pilot.k === "a")!.three).toBe(33000);
    expect(lapList(laps).map(l => l && l.n)).toEqual([7, 6, 5, null, 4, 3, null, 2, 1]);
  });
  it("counts a lap the timer is not sure of as flown, and as nobody's best", () => {
    const unsure = (laps: Lap[], ...which: number[]): Lap[] => laps.map((l, i) => which.includes(i) ? { ...l, unsure: true } : l);
    const laps = [...unsure(flown("a", 0, [13000, 3000, 12500, 12000, 12600]), 1), ...unsure(flown("b", 0, [12200, 4000]), 1), ...unsure(flown("c", 0, [2000]), 0)], rows = standing(set(), laps, null), a = rows[0]!;
    expect(rows.map(r => [r.pilot.k, r.pos, r.n, r.best, r.isFast, r.gap])).toEqual([["a", 1, 5, 12000, true, ""], ["b", 2, 2, 12200, false, "+0.20"], ["c", 0, 1, 0, false, ""]]);
    expect([a.avg, a.three, a.prev]).toEqual([10620, 37100, 12000]);   // the average is of all laps, as on the timer's page
    expect(rows.map(verdict)).toEqual([["+0.60", ""], ["?", ""], ["?", ""]]);
    expect(lapList(a.laps).map(l => l && l.unsure)).toEqual([false, false, false, true, false]);
    expect(standing(set(), laps.map(({ unsure: _, ...l }) => l), null).map(r => [r.pilot.k, r.best])).toEqual([["c", 2000], ["a", 3000], ["b", 4000]]);   // somebody kept them, or an old page or server does not tell
  });
  it("places a round by all laps, whichever the timer is sure of", () => {
    const rows = standing(set({ kind: "race" }), [...flown("a", 0, [5000, 5000], "1").map(l => ({ ...l, unsure: true as const })), ...flown("b", 0, [11000], "1")], round);
    expect(rows.map(r => [r.pilot.k, r.pos, r.n, r.best, r.isFast, r.gap])).toEqual([["a", 1, 2, 0, false, ""], ["b", 2, 1, 11000, true, "+1 lap"], ["c", 0, 0, 0, false, ""]]);
  });
});

describe("a pack", () => {
  it("says how even it was and where time was lost", () => {
    expect(packStats([12000, 11000, 13000, 11500, 11200])).toMatchObject({ n: 5, best: 11000, bestAt: 1, avg: 11740, even: 500, lostAll: 3700, worst: 2, lost: [1000, 0, 2000, 500, 200] });
    expect(packStats([12000]).even).toBeNull();
  });
  it("leaves a lap the timer is not sure of out of the best, the worst and the time lost, but not out of the laps", () => {
    expect(packStats([12000, 3000, 13000, 30000], [false, true, false, true])).toMatchObject({ n: 4, best: 12000, bestAt: 0, avg: 14500, lost: [0, 0, 1000, 0], lostAll: 1000, worst: 2 });
    expect(packStats([12000, 3000], [true, true])).toMatchObject({ n: 2, best: 0, bestAt: -1, avg: 7500, lost: [0, 0], lostAll: 0, worst: -1 });
  });
  it("survives the way through a link, whatever the name", () => {
    const p = { name: "Åsa & <b>#1", ch: "R1", c: 0, at: 1_790_000_000_000, laps: [12345, 11999], unsure: [false, false] };
    expect(readPack("#" + packHash(p))).toEqual(p); expect(packHash(p)).toBe(packHash({ ...p, unsure: undefined }));
    const q = { ...p, unsure: [false, true] }; expect(readPack("#" + packHash(q))).toEqual(q);
    expect(new URLSearchParams(packHash(q)).get("l")).toBe("9ix.99b?"); expect(parseInt("99b?", 36)).toBe(11999);   // as a report page from before reads it
  });
  it("takes nothing odd from a link", () => {
    for (const h of ["", "#", "#l=", "#l=zz.-1", "#l=!!", "#l=zzzzzzzzz"]) expect(readPack(h), h).toBeNull();
    expect(readPack(`#l=${Array(5000).fill("9gk").join(".")}&c=99&n=${"x".repeat(999)}`)).toMatchObject({ c: 0, at: 0, name: "x".repeat(24), laps: { length: 200 } });
  });
  it("writes long times as hours", () => { expect([clock(0), clock(61_000), clock(3_723_000)]).toEqual(["0:00", "1:01", "1:02:03"]); });
});

describe("a history's days", () => {
  const at = (d: number, h: number) => new Date(2026, 5, d, h).getTime(), fly = (s: string, track: string, place: number, day: number, h: number, runs: number[][], name = "Ada") => ({ s, track, place, pilots: [{ name, runs: runs.map((laps, i) => ({ at: at(day, h) + i * 600_000, laps })) }] });
  const past = { you: "dongle" as const, tracks: [], sessions: [fly("e", "home", 2, 3, 9, [[12000]]), fly("d", "home", 1, 2, 18, [[11000]], "ADA"), fly("c", "club", 1, 2, 12, [[20000]]), fly("b", "home", 1, 2, 9, [[13000, 12500], [12900]]), fly("a", "home", 1, 2, 8, [[9000]], "Nils")] };
  it("puts one date on one track together, and keeps tracks, places and pilots apart", () => {
    expect(daysOf(past, "ada").map(d => [d.date, d.track, d.place, d.s, d.laps, d.runs.length, d.best])).toEqual([
      ["2026-06-03", "home", 2, ["e"], [12000], 1, 12000], ["2026-06-02", "club", 1, ["c"], [20000], 1, 20000], ["2026-06-02", "home", 1, ["b", "d"], [13000, 12500, 12900, 11000], 3, 11000]]);
    expect(namesIn(past)).toEqual(["Ada", "Nils"]);
  });
  it("puts each lap on the date it was flown, also in a pack over midnight", () => {
    const late = at(3, 0) - 20_000, two = daysOf({ ...past, sessions: [{ s: "n", track: "home", place: 1, pilots: [{ name: "Ada", runs: [{ at: late, laps: [11000, 12000, 13000, 14000] }, { at: at(3, 9), laps: [10000] }] }] }] }, "Ada");
    expect(two.map(d => [d.date, d.runs, d.best])).toEqual([["2026-06-03", [[13000, 14000], [10000]], 10000], ["2026-06-02", [[11000, 12000]], 11000]]);
    expect(two.map(d => [d.from, d.to])).toEqual([[at(3, 0), at(4, 0)], [at(2, 0), at(3, 0)]]);
  });
  it("an old day moved to a track gets the place the timer had there then", () => {
    const days = daysOf({ ...past, sessions: [fly("b", "home", 3, 20, 9, [[1]]), fly("a", "home", 2, 10, 9, [[1]]), fly("0", "home", 1, 5, 9, [[1]])] }, "Ada");
    expect([1, 5, 9, 11, 19, 21].map(d => placeAt(days, "home", at(d, 12)))).toEqual([1, 1, 1, 2, 2, 3]); expect(placeAt(days, "club", at(9, 9))).toBe(1);
  });
});

describe("a friend's page", () => {
  it("takes a lap out only for the pilot who has it, and says who has a new one", () => {
    const got = { set: null, laps: new Map<string, Lap>(), off: 0, seen: 0, ended: null }, [l] = flown("a", 0, [9000]) as [Lap], news = { t: "news" as const, now: 1, off: 2, seen: 3 };
    expect(take(got, { ...news, put: [l] })).toEqual(["a"]); expect(take(got, { ...news, put: [{ ...l, p: "b" }] })).toEqual([]);
    take(got, { ...news, del: [{ id: l.id, p: "a" }] }); expect(got.laps.get(l.id)?.p).toBe("b"); take(got, { ...news, del: [{ id: l.id, p: "b" }] }); expect(got.laps.size).toBe(0);
  });
});

describe("what a friend is told about the link", () => {
  const got = { ended: null, seen: 1_000_000 };
  it("is live only while the timer is read", () => {
    expect(statusOf(got, "on", 1_060_000)).toEqual(["live", "Live"]); expect(statusOf(got, "on", 1_151_000)).toEqual(["warn", "No signal since", 1_000_000]);
    expect(statusOf({ ...got, ended: 5 }, "on", 1_060_000)).toEqual(["", "Ended", 5]); expect(statusOf(got, "lost", 1_060_000)[1]).toBe("Reconnecting"); expect(statusOf(got, "gone", 1_060_000)[1]).toBe("Ended"); expect(statusOf(got, "full", 1_060_000)[1]).toBe("Full");
  });
});
