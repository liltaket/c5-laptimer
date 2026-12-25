// What a list of laps comes to. Pure functions, used by the live page and the pack report.

/** A channel's colour, by seat, and the text that can be read on it: the same as on the timer's page. */
export const COLORS = ["#DC3329", "#F27B16", "#EDBB0C", "#35AE55", "#14ABA6", "#2590F2", "#6D4FE3", "#E24A9F"];
export const onColor = (/** @type {number} */ c) => c === 0 || c === 6 ? "#fff" : "#111";

export const sec = (/** @type {number} */ ms) => ms ? (ms / 1000).toFixed(2) : "–";
export const plus = (/** @type {number} */ ms) => `+${(ms / 1000).toFixed(2)}`;
export function clock(/** @type {number} */ ms) {
  const s = Math.max(0, Math.floor(ms / 1000)), h = Math.floor(s / 3600), m = Math.floor(s / 60) % 60, two = (/** @type {number} */ n) => String(n).padStart(2, "0");
  return h ? `${h}:${two(m)}:${two(s % 60)}` : `${m}:${two(s % 60)}`;
}
const sum = (/** @type {number[]} */ a) => a.reduce((x, y) => x + y, 0);
const middle = (/** @type {number[]} */ a) => { const s = [...a].sort((x, y) => x - y), i = s.length >> 1; return s.length % 2 ? s[i] : (s[i - 1] + s[i]) / 2; };

/** One pack: laps in ms, in the order flown. `even`: half of the laps are within this much of the middle one; null
 * for fewer than four. `lost`: how much longer each lap took than the best. `worst`: which lap lost the most.
 * One that the timer is not sure of (`unsure`) is neither, and has lost nothing. With only such laps `best` is 0, and `bestAt` and `worst` -1.
 * @param {number[]} laps @param {boolean[]} [unsure] */
export function packStats(laps, unsure = []) {
  const best = Math.min(...laps.filter((_, i) => !unsure[i])), lost = laps.map((l, i) => unsure[i] ? 0 : l - best), mid = middle(laps), sure = best < Infinity;
  return {n: laps.length, best: sure ? best : 0, bestAt: laps.findIndex((l, i) => l === best && !unsure[i]), avg: sum(laps) / laps.length, even: laps.length < 4 ? null : middle(laps.map(l => Math.abs(l - mid))), lost, lostAll: sum(lost), worst: sure ? lost.findIndex((l, i) => l === Math.max(...lost) && !unsure[i]) : -1};
}

/** @typedef {import("../worker/wire").Lap} Lap */
/** @typedef {import("../worker/wire").Session} Session */
/** @typedef {import("../worker/wire").Round} Round */

/** The best of some laps, 0 for none. One that the timer is not sure of is nobody's best, until somebody has kept it. @param {Lap[]} laps */
export const bestOf = laps => laps.reduce((best, l) => l.unsure || best && best <= l.ms ? best : l.ms, 0);

/** Where each pilot stands: in practice by the best lap, in a round by most laps and then who got there first.
 * @param {Session} set @param {Lap[]} laps all of the session @param {Round|null} round */
export function standing(set, laps, round) {
  const mine = laps.filter(l => l.r === (round?.k ?? "")).sort((a, b) => a.at - b.at || (a.id < b.id ? -1 : 1));
  const rows = set.pilots.map(pilot => {
    const own = mine.filter(l => l.p === pilot.k), ms = own.map(l => l.ms), last = ms.at(-1) ?? 0;
    let three = 0;   // three in a row, with no landing between
    own.forEach((l, i) => { const a = own[i - 2], b = own[i - 1]; if (a && b && !a.unsure && !b.unsure && !l.unsure && Math.abs(l.at - l.ms - b.at) < 50 && Math.abs(b.at - b.ms - a.at) < 50) { const t = a.ms + b.ms + l.ms; if (!three || t < three) three = t; } });
    return {pilot, laps: own, n: ms.length, last, unsure: !!own.at(-1)?.unsure, best: bestOf(own), avg: ms.length ? sum(ms) / ms.length : 0, three, at: own.at(-1)?.at ?? 0, prev: bestOf(own.slice(0, -1)), pos: 0, gap: "", isFast: false};
  }).filter(r => !round || r.n || round.who.includes(r.pilot.k));
  const fastest = Math.min(...rows.map(r => r.best || Infinity));
  rows.sort(round ? (a, b) => b.n - a.n || (a.n ? a.at - b.at : 0) || a.pilot.c - b.pilot.c : (a, b) => (a.best || Infinity) - (b.best || Infinity) || a.pilot.c - b.pilot.c);
  rows.forEach((r, i) => {
    r.pos = (round ? r.n : r.best) ? i + 1 : 0; r.isFast = r.best > 0 && r.best === fastest;
    const lead = rows[0], d = lead.n - r.n;
    r.gap = !r.pos || !i ? "" : !round ? plus(r.best - lead.best) : d ? `+${d} lap${d > 1 ? "s" : ""}` : plus(r.at - lead.at);
  });
  return rows;
}
/** @typedef {ReturnType<typeof standing>[number]} Row */

/** The last lap in a word: the fastest of all, the pilot's best so far, or how far off that. "?" when the timer is not sure of it.
 * @param {Row} r @returns {[string, string]} */
export const verdict = r => !r.last ? ["", ""] : r.unsure ? ["?", ""] : r.isFast && r.last === r.best ? ["Fastest", "fast"] : !r.prev || r.last < r.prev ? ["Best", "pb"] : [plus(r.last - r.prev), ""];

/** Every lap of a pilot, the latest first, with the runs apart: laps that do not follow on each other had a landing between. @param {Lap[]} own */
export function lapList(own) {
  /** @type {({n: number, ms: number, unsure: boolean}|null)[]} */ const out = [];
  own.forEach((l, i) => { if (i && Math.abs(l.at - l.ms - own[i - 1].at) >= 50) out.push(null); out.push({n: i + 1, ms: l.ms, unsure: !!l.unsure}); });
  return out.reverse();
}

/** What a round is called, and what it goes to. @param {Round} r */
export const roundName = r => r.final ? "Final" : `Round ${r.n}`;
export const roundSay = (/** @type {Round} */ r) => `${r.heat ? `Heat ${r.heat}, ` : ""}${r.by === "laps" ? `first to ${r.laps} lap${r.laps > 1 ? "s" : ""}` : `${r.mins} minute${r.mins > 1 ? "s" : ""}`}`.replace(/^./, c => c.toUpperCase());

/** @typedef {{set: Session|null, laps: Map<string, Lap>, off: number, seen: number, ended: number|null}} Got */
/** Puts what the server says into what a friend's page has: out with `del`, unless the lap is another pilot's by now, then in with `put`.
 * Answers who has a new lap. @param {Got} got @param {import("../worker/wire").News} m @returns {string[]} */
export function take(got, m) {
  if (m.t === "end") { got.ended = m.ended; return []; }
  got.off = m.off; got.seen = m.seen;
  if (m.t === "all") { got.laps = new Map(m.laps.map(l => [l.id, l])); got.ended = m.ended; got.set = m.set; return []; }
  if (m.set) got.set = m.set;
  for (const d of m.del ?? []) if (got.laps.get(d.id)?.p === d.p) got.laps.delete(d.id);
  const fresh = (m.put ?? []).filter(l => !got.laps.has(l.id)).map(l => l.p); for (const l of m.put ?? []) got.laps.set(l.id, l);
  return fresh;
}

const QUIET_MS = 150000;   // the pilot's page tells at least once a minute when it last read the timer
/** Has the timer not been read for a while? @param {number} seen @param {number} now */
export const isQuiet = (seen, now) => now - seen > QUIET_MS;
/** What the page says about the link: how it looks, the words, and a time to put after them.
 * @param {{ended: number|null, seen: number}} got @param {"connecting"|"on"|"lost"|"gone"|"full"|"tired"} link @param {number} now @returns {["" | "warn" | "live", string, number?]} */
export const statusOf = (got, link, now) => got.ended ? ["", "Ended", got.ended] : link === "gone" ? ["", "Ended"] : link === "connecting" ? ["", "Connecting"] : link === "lost" ? ["warn", "Reconnecting"] : link === "full" ? ["warn", "Full"] : link === "tired" ? ["warn", "Not connected"]
  : isQuiet(got.seen, now) ? ["warn", "No signal since", got.seen] : ["live", "Live"];

// ---------- a history ----------
/** @typedef {import("../worker/wire").Past} Past */
/** @typedef {{date: string, from: number, to: number, at: number, track: string, place: number, s: string[], runs: number[][], laps: number[], best: number}} Day `from`, `to`: the date, from midnight to midnight here */
/** A pilot's days, the latest first: what was flown on one date, on one track, with the timer in one place. A lap belongs to the date it
 * was flown on, whatever session it is in. The same name is the same pilot.
 * @param {Past} past @param {string} name @returns {Day[]} */
export function daysOf(past, name) {
  /** @type {Map<string, Day>} */ const days = new Map(), two = (/** @type {number} */ n) => String(n).padStart(2, "0");
  for (const x of [...past.sessions].reverse()) for (const p of x.pilots) {
    if (p.name.toLowerCase() !== name.toLowerCase()) continue;
    for (const run of p.runs) {
      let at = run.at, /** @type {Day|null} */ on = null;
      run.laps.forEach((ms, i) => {
        if (i) at += ms;
        const t = new Date(at), y = t.getFullYear(), m = t.getMonth(), n = t.getDate(), date = `${y}-${two(m + 1)}-${two(n)}`, k = `${date} ${x.track} ${x.place}`;
        let d = days.get(k); if (!d) days.set(k, d = {date, from: new Date(y, m, n).getTime(), to: new Date(y, m, n + 1).getTime(), at, track: x.track, place: x.place, s: [], runs: [], laps: [], best: Infinity});
        if (d !== on) { on = d; d.runs.push([]); if (!d.s.includes(x.s)) d.s.push(x.s); }
        d.runs[d.runs.length - 1].push(ms); d.laps.push(ms); d.at = Math.min(d.at, at); d.best = Math.min(d.best, ms);
      });
    }
  }
  return [...days.values()].sort((a, b) => b.at - a.at);
}
/** Where the timer was on a track at a time: as on the last day before it there, or the first after it. @param {Day[]} days @param {string} track @param {number} at */
export function placeAt(days, track, at) {
  const there = days.filter(d => d.track === track).sort((a, b) => a.at - b.at);
  return (there.findLast(d => d.at <= at) ?? there[0])?.place ?? 1;
}
/** Everyone in a history, who flew most first. @param {Past} past */
export function namesIn(past) {
  /** @type {Map<string, {name: string, n: number}>} */ const all = new Map();
  for (const x of past.sessions) for (const p of x.pilots) { const k = p.name.toLowerCase(), a = all.get(k) ?? {name: p.name, n: 0}; for (const r of p.runs) a.n += r.laps.length; all.set(k, a); }
  return [...all.values()].sort((a, b) => b.n - a.n).map(a => a.name);
}

// ---------- a pack in a link ----------
/** @typedef {{name: string, ch: string, c: number, at: number, laps: number[], unsure?: boolean[]}} Pack `at`: when it was flown, UTC ms. `unsure`: which laps the timer is not sure of */
/** The part after # of a report's address. It never leaves the browser. A "?" after a lap's time: the timer is not sure of it. @param {Pack} p */
export const packHash = p => String(new URLSearchParams({n: p.name, h: p.ch, c: String(p.c), t: Math.round(p.at / 1000).toString(36), l: p.laps.map((l, i) => Math.round(l).toString(36) + (p.unsure?.[i] ? "?" : "")).join(".")}));
/** @param {string} hash @returns {Pack|null} */
export function readPack(hash) {
  const q = new URLSearchParams(hash.replace(/^#/, "")), said = (q.get("l") ?? "").split(".").slice(0, 200), laps = said.map(x => parseInt(x, 36)), c = Number(q.get("c"));
  if (!laps.length || !laps.every(l => l >= 1 && l <= 3_600_000)) return null;
  const at = parseInt(q.get("t") ?? "", 36) * 1000;
  return {name: [...(q.get("n") ?? "")].slice(0, 24).join("").trim(), ch: (q.get("h") ?? "").slice(0, 6), c: Number.isInteger(c) && c >= 0 && c < 8 ? c : 0, at: at > 0 && at < 4e12 ? at : 0, laps, unsure: said.map(x => x.endsWith("?"))};
}
