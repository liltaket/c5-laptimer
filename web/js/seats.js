// ---------- who sits where ----------
// Who had which channel since the timer started: prefs.flew[start], [[from the timer's ms, seat, id or ""]] by time. The last one
// that covers a pass has it. Seat -1: the channels are a race's (1), and nobody's outside its rounds, or Practice's again (0).
const flewLog = (b = boot()) => prefs.flew[b] || prefs.seated.flatMap((id, i) => id ? [[0, i, id]] : []);
const raceOwns = () => !!flewLog().findLast(x => x[1] === -1)?.[2];
function noteFlew(...rows) {
  prefs.flew = keepStart(prefs.flew, boot(), shortFlew(joinFlew(flewLog(), rows), l => l.length <= 400)); flownOf = null;
}
// Two of them made one: nothing in it is ever taken back, so all that either has counts. Each page comes to the same order, or two
// would cut different rows of a full list and put back the other's for ever. Of the same moment on the same channel the last one
// counts: they stand as in the first list, and what only the second has stands before the row that it is before there.
function joinFlew(a, b) {
  const A = new Map(a.map((x, k) => [JSON.stringify(x), k])), at = b.map(x => A.get(JSON.stringify(x))), next = k => at.find((n, j) => j > k && n !== undefined && b[j][0] === b[k][0] && b[j][1] === b[k][1]);
  return [...a.map((x, k) => [x, k]), ...b.flatMap((x, k) => at[k] === undefined ? [[x, (next(k) ?? a.length + k + 1) - .5]] : [])].sort(([x, i], [y, j]) => x[0] - y[0] || x[1] - y[1] || i - j).map(([x]) => x);
}
// As long as it may be: the oldest go, but for the last one of each channel.
function shortFlew(log, fits) {
  while (!fits(log)) { const k = log.findIndex((x, k) => log.some((y, j) => j > k && y[1] === x[1])); if (k < 0) break; log = log.filter((_, j) => j !== k); }
  return log;
}
// The pilots on the channels are the same at every timer: one that the page comes to, or comes back to, has them from now on.
function seatHere() {
  const log = prefs.flew[boot()], now = Math.round(timerNow());
  if (!log) { prefs.flew = keepStart(prefs.flew, boot(), flewLog()); return savePrefs(); }
  const rows = prefs.seated.flatMap((id, i) => (log.findLast(x => x[1] === i)?.[2] || "") === (id || "") ? [] : [[now, i, id || ""]]); if (rows.length) { noteFlew(...rows); savePrefs(); }
}
// Somebody on a channel in Practice, "" for nobody. The laps flown there without a name become theirs; back: also those of
// whoever had it. Somebody who sat elsewhere moves, and takes only what was flown here since their last pass there.
function sit(id, seat, back) {
  const was = prefs.seated[seat] || ""; if (was === id) return;
  const now = Math.round(timerNow()), rows = [], old = id ? prefs.seated.indexOf(id) : -1; let at = now;
  if (id && (!was || back)) at = Math.max(sessionFrom(), flewLog().findLast(x => x[1] === seat)?.[0] ?? 0);
  if (old >= 0) {
    const last = passes.findLast(x => x.seat === old && x.boot === boot() && x.ms <= now); if (last && flownBy(last, []) === id) at = Math.max(at, last.ms + 1);
    rows.push([now, old, ""]);
  }
  while (flewLog().some(x => alike(x, [at, seat, id]))) at++;   // back to somebody from the same moment: a row of its own, after the other's
  noteFlew(...rows, [at, seat, id]); prefs.seated[seat] = id;
  if (!id) emptied[seat] = now;
  if (id) {
    if (old >= 0) prefs.seated[old] = ""; else prefs.benched = prefs.benched.filter(x => x !== id);
    Object.assign(profile(id), {mhz: slotsNow()[seat].mhz, at: Date.now()}); if (prefs.heatsSet) givePlace(id);
    for (const r of Object.values(lineups[sessKey()]?.r || {})) if (r.s[seat] && !r.s[seat].id && r.start >= at && !Object.values(r.s).some(x => x.id === id)) Object.assign(r.s[seat], {id, name: nameOf(id)});
    saveLineups();
  }
  savePrefs(); arrange();
}

