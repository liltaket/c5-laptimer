// What the pilot's page sends and what viewers get. Everything from outside goes through the
// checks here: only the fields named are kept, so nothing else a page might send can be stored.
import { BATCH_LAPS, PILOTS_MAX, ROUNDS_MAX } from "./limits";

/** A pilot: `k` a key within the link, `c` the colour's number (the seat, 0-7). */
export interface Pilot { k: string; name: string; ch: string; c: number }
/** A round. `start` and `end` are on the same clock as `Lap.at`; `end` is null while it runs. */
export interface Round { k: string; n: number; final: boolean; by: "laps" | "mins"; laps: number; mins: number; heat: string; start: number; end: number | null; who: string[] }
/** The session the pilot's page shows now. `max`: a gap longer than this is a landing (ms). */
export interface Session { s: string; kind: "practice" | "race"; pilots: Pilot[]; rounds: Round[]; max: number }
/** A lap. `at`: when it ended, ms on the timer's clock moved to about UTC. `r`: its round, "" in practice. */
export interface Lap { id: string; s: string; p: string; ms: number; at: number; r: string }

/** One request from the pilot's page. `n` counts them from 1, `tag` tells two pages with the same `n` apart. */
export interface Batch { key: string; n: number; tag: string; now: number; set: Session | null; put: Lap[]; del: string[]; end: boolean }

export class Refused extends Error {
  constructor(readonly status: number, readonly why: string, readonly more: Record<string, unknown> = {}) { super(why); }
}

const bad = (what: string): never => { throw new Refused(400, "bad", { what }); };
const obj = (x: unknown, what: string): Record<string, unknown> => x !== null && typeof x === "object" && !Array.isArray(x) ? x as Record<string, unknown> : bad(what);
const list = (x: unknown, max: number, what: string): unknown[] => x === undefined ? [] : Array.isArray(x) && x.length <= max ? x : bad(what);
const int = (x: unknown, min: number, max: number, what: string): number => Number.isSafeInteger(x) && (x as number) >= min && (x as number) <= max ? x as number : bad(what);
const id = (x: unknown, what: string): string => typeof x === "string" && /^[\w.:-]{1,40}$/.test(x) ? x : bad(what);

// Names are what a pilot typed: control characters and those that turn the text's direction go, the length is cut.
const HIDDEN = /[\u0000-\u001f\u007f-\u009f\u061c\u200b\u200e\u200f\u2028-\u202e\u2060-\u206f\ufeff]/g;
export function cleanText(x: unknown, max: number): string {
  if (typeof x !== "string") return bad("text");
  return [...x.slice(0, 400).replace(HIDDEN, "").trim()].slice(0, max).join("").toWellFormed();
}

const EPOCH_MIN = 1_600_000_000_000, EPOCH_MAX = 4_000_000_000_000;
const time = (x: unknown, what: string) => int(x, EPOCH_MIN, EPOCH_MAX, what);

function readSession(x: unknown): Session {
  const o = obj(x, "set");
  return {
    s: id(o.s, "set.s"),
    kind: o.kind === "practice" || o.kind === "race" ? o.kind : bad("set.kind"),
    pilots: list(o.pilots, PILOTS_MAX, "set.pilots").map(y => {
      const p = obj(y, "pilot");
      return { k: id(p.k, "pilot.k"), name: cleanText(p.name, 24), ch: cleanText(p.ch, 6), c: int(p.c, 0, 7, "pilot.c") };
    }),
    rounds: list(o.rounds, ROUNDS_MAX, "set.rounds").map(y => {
      const r = obj(y, "round");
      return {
        k: id(r.k, "round.k"), n: int(r.n, 0, 9999, "round.n"), final: r.final === true,
        by: r.by === "laps" || r.by === "mins" ? r.by : bad("round.by"), laps: int(r.laps, 0, 999, "round.laps"), mins: int(r.mins, 0, 999, "round.mins"),
        heat: cleanText(r.heat ?? "", 4), start: time(r.start, "round.start"), end: r.end === null ? null : time(r.end, "round.end"),
        who: list(r.who, 8, "round.who").map(w => id(w, "round.who")),
      };
    }),
    max: int(o.max, 1000, 3_600_000, "set.max"),
  };
}

function readLap(x: unknown): Lap {
  const l = obj(x, "lap");
  return { id: id(l.id, "lap.id"), s: id(l.s, "lap.s"), p: id(l.p, "lap.p"), ms: int(l.ms, 1, 3_600_000, "lap.ms"), at: time(l.at, "lap.at"), r: l.r === "" || l.r === undefined ? "" : id(l.r, "lap.r") };
}

export function readBatch(x: unknown): Batch {
  const o = obj(x, "body");
  if (o.v !== 1) bad("v");
  return {
    key: readKey(o.key), n: int(o.n, 1, 1_000_000, "n"), tag: id(o.tag, "tag"), now: time(o.now, "now"),
    set: o.set === undefined || o.set === null ? null : readSession(o.set),
    put: list(o.put, BATCH_LAPS, "put").map(readLap), del: list(o.del, BATCH_LAPS, "del").map(y => id(y, "del")), end: o.end === true,
  };
}

export const readKey = (x: unknown): string => typeof x === "string" && /^[\w-]{43}$/.test(x) ? x : bad("key");
export const isLinkId = (x: string): boolean => /^[\w-]{22}$/.test(x);

/** To a viewer, as JSON over its WebSocket. Times on the server's clock: add `off` to `Lap.at`. */
export type News =
  | { t: "all"; now: number; off: number; seen: number; ended: number | null; set: Session | null; laps: Lap[] }
  | { t: "news"; now: number; off: number; seen: number; set?: Session; put?: Lap[]; del?: string[] }
  | { t: "end"; ended: number };
/** Why the server closed a viewer's socket. */
export const CLOSE = { ended: 4410, gone: 4404, full: 4429, talk: 4400 } as const;
