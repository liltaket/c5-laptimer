// Invented pilots who fly all day, sent with the real uploader.
import { makeShare } from "../page/share.js";

const near = (mid, spread) => mid + (Math.random() + Math.random() - 1) * spread;
const START = Date.now() - 5_000_000, clock = () => Date.now() - START;   // a timer that has been on for a while
const NAMES = [["ada", "Ada", "R1", 0, 12500], ["nils", "Nils", "R2", 1, 13100], ["kim", "Kim", "R4", 3, 12800], ["sam", "Samira", "R7", 6, 13900]];
const pilot = ([k, name, ch, c]) => ({k, name, ch, c});

/** One link, kept up by `step(now)`, which gives the session as the timer's page would. */
export function feed(base, step, {silent = 0, ends = 0, renew = 2 * 3600_000} = {}) {
  const store = new Map(); let url = "", since = 0, quiet = false;
  const share = makeShare({base, read: k => store.get(k) ?? null, write: (k, t) => t === null ? store.delete(k) : store.set(k, t), say: s => { if (s.url && s.url !== url) { url = s.url; since = Date.now(); } },
    ask: (...a) => quiet ? Promise.reject(new TypeError("no coverage")) : fetch(...a)});
  share.start();
  const t = setInterval(() => {
    const age = since && Date.now() - since;
    if (ends && age > ends) { share.end(); clearInterval(t); return; }
    if (silent) quiet = age > silent && age < renew;
    if (!ends && age > renew) { quiet = false; since = 0; share.end(); setTimeout(() => { share.forget(); share.start(); }, 5000); return; }
    share.sync({boot: 1, now: clock(), ...step(clock())});
  }, 500);
  return {get url() { return url; }};
}

/** One pilot in practice: packs of a dozen laps, with a landing between. */
export function solo(pilotNo, packs = 2, forever = true) {
  const p = NAMES[pilotNo], laps = []; let at = clock() - packs * 250_000, left = 13, next = 0;
  const fly = () => { const ms = Math.round(near(p[4], 700) + (Math.random() < .1 ? near(2200, 900) : 0)); if (left-- <= 0) { at += near(75_000, 12_000); left = 10 + Math.floor(Math.random() * 5); } return ms; };
  next = fly();
  return now => {
    while (forever || laps.length < 12 * packs) { if (at + next > now) break; at += next; laps.push({id: `1.${p[3]}:${Math.round(at)}`, p: p[0], ms: next, at: Math.round(at)}); next = fly(); }
    return {s: "p1.0", kind: "practice", max: 60_000, pilots: [pilot(p)], rounds: [], laps: laps.slice(-160)};
  };
}

/** Four pilots in rounds: first to five laps, then a pause. */
export function rounds(past = 3) {
  let session = 1, list = [];
  const make = (n, start) => {
    const laps = NAMES.map(p => { let t = start + near(3000, 1200); return Array.from({length: 5}, () => { const ms = Math.round(near(p[4], 1100) + (Math.random() < .07 ? 3500 : 0)); t += ms; return {id: `1.${session}.${n}.${p[3]}:${Math.round(t)}`, p: p[0], ms, at: Math.round(t), r: String(n)}; }); }).flat();
    const last = Math.max(...laps.map(l => l.at));
    return {k: String(n), n, final: false, by: "laps", laps: 5, mins: 10, heat: "", start: Math.round(start), last, who: NAMES.map(p => p[0]), all: laps};
  };
  list.push(make(1, clock() - past * 95_000));
  return now => {
    while (list.at(-1).last + 22_000 < now) { if (list.length >= 9) { session++; list = []; } list.push(make((list.at(-1)?.n ?? 0) + 1, (list.at(-1)?.last ?? now) + 22_000)); }
    return {s: `r1.${session}`, kind: "race", max: 600_000, pilots: NAMES.map(pilot), laps: list.flatMap(r => r.all.filter(l => l.at <= now)),
      rounds: list.filter(r => r.start <= now).map(({all, last, ...r}) => ({...r, end: last <= now ? last : null}))};
  };
}
