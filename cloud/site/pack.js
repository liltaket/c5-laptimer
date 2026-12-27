// One pilot's pack: what its laps come to, and how it is carried in a link. All that the pack report needs, which is also put out by itself.

/** A channel's colour, by seat, and the text that can be read on it: the same as on the timer's page. */
export const COLORS = ["#DC3329", "#F27B16", "#EDBB0C", "#35AE55", "#14ABA6", "#2590F2", "#6D4FE3", "#E24A9F"];
export const onColor = (/** @type {number} */ c) => c === 0 || c === 6 ? "#fff" : "#111";

export const sec = (/** @type {number} */ ms) => ms ? (ms / 1000).toFixed(2) : "–";
export const plus = (/** @type {number} */ ms) => `+${(ms / 1000).toFixed(2)}`;
export const sum = (/** @type {number[]} */ a) => a.reduce((x, y) => x + y, 0);
const middle = (/** @type {number[]} */ a) => { const s = [...a].sort((x, y) => x - y), i = s.length >> 1; return s.length % 2 ? s[i] : (s[i - 1] + s[i]) / 2; };

/** One pack: laps in ms, in the order flown. `even`: half of the laps are within this much of the middle one; null
 * for fewer than four. `lost`: how much longer each lap took than the best. `worst`: which lap lost the most.
 * One that the timer is not sure of (`unsure`) is neither, and has lost nothing. With only such laps `best` is 0, and `bestAt` and `worst` -1.
 * @param {number[]} laps @param {boolean[]} [unsure] */
export function packStats(laps, unsure = []) {
  const best = Math.min(...laps.filter((_, i) => !unsure[i])), lost = laps.map((l, i) => unsure[i] ? 0 : l - best), mid = middle(laps), sure = best < Infinity;
  return {n: laps.length, best: sure ? best : 0, bestAt: laps.findIndex((l, i) => l === best && !unsure[i]), avg: sum(laps) / laps.length, even: laps.length < 4 ? null : middle(laps.map(l => Math.abs(l - mid))), lost, lostAll: sum(lost), worst: sure ? lost.findIndex((l, i) => l === Math.max(...lost) && !unsure[i]) : -1};
}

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
