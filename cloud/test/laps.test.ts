import { describe, expect, it } from "vitest";
import { clock, lapList, packHash, packStats, readPack, standing, verdict } from "../site/laps.js";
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
});

describe("a pack", () => {
  it("says how even it was and where time was lost", () => {
    expect(packStats([12000, 11000, 13000, 11500, 11200])).toMatchObject({ n: 5, best: 11000, bestAt: 1, avg: 11740, even: 500, lostAll: 3700, worst: 2, lost: [1000, 0, 2000, 500, 200] });
    expect(packStats([12000]).even).toBeNull();
  });
  it("survives the way through a link, whatever the name", () => {
    const p = { name: "Åsa & <b>#1", ch: "R1", c: 0, at: 1_790_000_000_000, laps: [12345, 11999] };
    expect(readPack("#" + packHash(p))).toEqual(p);
  });
  it("takes nothing odd from a link", () => {
    for (const h of ["", "#", "#l=", "#l=zz.-1", "#l=!!", "#l=zzzzzzzzz"]) expect(readPack(h), h).toBeNull();
    expect(readPack(`#l=${Array(5000).fill("9gk").join(".")}&c=99&n=${"x".repeat(999)}`)).toMatchObject({ c: 0, at: 0, name: "x".repeat(24), laps: { length: 200 } });
  });
  it("writes long times as hours", () => { expect([clock(0), clock(61_000), clock(3_723_000)]).toEqual(["0:00", "1:01", "1:02:03"]); });
});
