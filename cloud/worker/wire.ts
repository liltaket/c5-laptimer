// What the pilot's page sends and what viewers get. Everything from outside goes through the
// checks here: only the fields named are kept, so nothing else a page might send can be stored.
import { BATCH_LAPS, PILOTS_MAX, ROUNDS_MAX } from "./limits";

/** A pilot: `k` a key within the link, `c` the colour's number (the seat, 0-7). */
export interface Pilot { k: string; name: string; ch: string; c: number }
/** A round. `start` and `end` are on the same clock as `Lap.at`; `end` is null while it runs. */
export interface Round { k: string; n: number; final: boolean; by: "laps" | "mins"; laps: number; mins: number; heat: string; start: number; end: number | null; who: string[] }
/** The session the pilot's page shows now. `max`: a gap longer than this is a landing (ms). */
export interface Session { s: string; kind: "practice" | "race"; pilots: Pilot[]; rounds: Round[]; max: number }
/** A lap. `at`: when it ended, ms on the timer's clock moved to about UTC. `r`: its round, "" in practice.
 * `unsure`: the timer doubts a pass that it begins or ends with, and nobody has kept it. There only when it is so. */
export interface Lap { id: string; s: string; p: string; ms: number; at: number; r: string; unsure?: true }

/** Where a lap is: its id, session and pilot. */
export type Place = Pick<Lap, "id" | "s" | "p">;

/** One request from the pilot's page. `n` counts them from 1, `tag` tells two pages with the same `n` apart.
 * `age`: how long ago the timer was read (ms), null when the page has not read it. */
export interface Batch { key: string; n: number; tag: string; now: number; age: number | null; set: Session | null; put: Lap[]; del: Place[]; end: boolean }

/** A track, named by the pilot. `place` goes up when the timer is moved: laps are only compared within one. */
export interface Track { k: string; name: string; place: number }
/** A batch for a history. `start`: which start of the timer the laps are from, and when that was on their clock. */
export interface Note extends Batch { track: Track | null; start: { k: string; at: number } | null }
/** What the pilot changes in a history: a track's name, the track of a session, one pilot's laps in a session from one time to
 * another to delete, a pilot to forget. */
export interface Change { track: { k: string; name: string } | null; move: { s: string; track: string; place: number }[]; drop: { s: string; name: string; from: number; to: number }[]; forget: string | null }

/** Who opens a history. The dongle's key reads, adds and changes laps, and is replaced only by itself. Only a recovery link makes
 * another recovery link or a key for another dongle, or puts every other key out of use. */
export type Kind = "dongle" | "recovery";
/** What the history's page gets. `runs`: one for each time in the air: when its first lap ended, and the laps in ms. */
export interface Past { you: Kind; tracks: Track[]; sessions: { s: string; track: string; place: number; pilots: { name: string; runs: { at: number; laps: number[] }[] }[] }[] }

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

// The clock of the pilot's computer may show any year: how far off it is, the server sees by itself.
const CLOCK = 4_000_000_000_000;
const time = (x: unknown, what: string) => int(x, -CLOCK, CLOCK, what);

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
  return { id: id(l.id, "lap.id"), s: id(l.s, "lap.s"), p: id(l.p, "lap.p"), ms: int(l.ms, 1, 3_600_000, "lap.ms"), at: time(l.at, "lap.at"), r: l.r === "" || l.r === undefined ? "" : id(l.r, "lap.r"), ...(l.unsure === true ? { unsure: true } : {}) };
}

export function readBatch(x: unknown): Batch {
  const o = obj(x, "body");
  if (o.v !== 1) bad("v");
  return {
    key: readKey(o.key), n: int(o.n, 1, 1_000_000, "n"), tag: id(o.tag, "tag"), now: time(o.now, "now"), age: o.age === undefined ? null : int(o.age, 0, CLOCK, "age"),
    set: o.set === undefined || o.set === null ? null : readSession(o.set),
    put: list(o.put, BATCH_LAPS, "put").map(readLap), del: list(o.del, BATCH_LAPS, "del").map(y => { const d = obj(y, "del"); return { id: id(d.id, "del.id"), s: id(d.s, "del.s"), p: id(d.p, "del.p") }; }), end: o.end === true,
  };
}

function readTrack(x: unknown): Track {
  const t = obj(x, "track"), name = cleanText(t.name, 40);
  return { k: id(t.k, "track.k"), name: name || bad("track.name"), place: int(t.place ?? 1, 1, 99, "track.place") };
}
export function readNote(x: unknown): Note {
  const b = readBatch(x), set = (x as { set?: { track?: unknown; start?: unknown } | null }).set, t = set?.track, start = set?.start === undefined ? null : obj(set.start, "start");
  return { ...b, track: t === undefined || t === null ? null : readTrack(t), start: start && { k: id(start.k, "start.k"), at: time(start.at, "start.at") } };
}
export function readChange(x: unknown): Change {
  const o = obj(x, "body");
  return {
    track: o.track === undefined ? null : readTrack(o.track),
    move: list(o.move, 400, "move").map(y => { const m = obj(y, "move"); return { s: id(m.s, "move.s"), track: m.track === "" ? "" : id(m.track, "move.track"), place: int(m.place, 1, 99, "move.place") }; }),
    drop: list(o.drop, 400, "drop").map(y => { const d = obj(y, "drop"); return { s: id(d.s, "drop.s"), name: cleanText(d.name, 24), from: time(d.from, "drop.from"), to: time(d.to, "drop.to") }; }),
    forget: o.forget === undefined ? null : cleanText(o.forget, 24),   // "": those without a name
  };
}

export const readKey = (x: unknown): string => typeof x === "string" && /^[\w-]{43}$/.test(x) ? x : bad("key");
export const isLinkId = (x: string): boolean => /^[\w-]{22}$/.test(x);

/** To a viewer, as JSON over its WebSocket. First take out `del`, then put in `put`. Times on the server's clock: add `off` to `Lap.at`. `seen`: when the timer was last read. */
export type News =
  | { t: "all"; now: number; off: number; seen: number; ended: number | null; set: Session | null; laps: Lap[] }
  | { t: "news"; now: number; off: number; seen: number; set?: Session; put?: Lap[]; del?: Pick<Lap, "id" | "p">[] }
  | { t: "end"; ended: number };
/** Why the server closed a viewer's socket. */
export const CLOSE = { ended: 4410, gone: 4404, full: 4429, talk: 4400 } as const;
