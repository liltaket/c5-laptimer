// ---------- who sits where ----------
// Who had which channel since the timer started: prefs.flew[start], [[from the timer's ms, seat, id or ""]] by time. The last one
// that covers a pass has it. Seat -1: the channels are a race's (1), and nobody's outside its rounds, or Practice's again (0).
// A fourth number tells who said it: so many ms after the row's own moment somebody chose it, or -1 for the pilot's radio.
// A row that the page wrote by itself has none.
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
  if (seatsWait()) { if (!prefs.flew[boot()]) { prefs.flew = keepStart(prefs.flew, boot(), []); savePrefs(); } return; }   // the channels are not one's own yet
  const log = prefs.flew[boot()], now = Math.round(timerNow());
  if (!log) { prefs.flew = keepStart(prefs.flew, boot(), flewLog()); return savePrefs(); }
  const rows = prefs.seated.flatMap((id, i) => (log.findLast(x => x[1] === i)?.[2] || "") === (id || "") ? [] : [[now, i, id || ""]]); if (rows.length) { noteFlew(...rows); savePrefs(); }
}
// Somebody on a channel in Practice, "" for nobody. The laps flown there without a name become theirs; back: also those of
// whoever had it. Somebody who sat elsewhere moves, and takes only what was flown here since their last pass there.
// from: the timer's ms, whole, when their radio named the channel, instead of somebody who has looked. Every page writes the
// same rows then. What was said later stands: whatever anybody chose for this pilot or this channel, and what a radio named.
// What the page wrote by itself does not stand in the way, but the move counts from after it. Whoever sits on the channel
// loses it: the caller has to know that they may.
function sit(id, seat, back, from) {
  const was = prefs.seated[seat] || ""; if (was === id) return;
  const told = from !== undefined, now = Math.round(timerNow()), rows = [], old = id ? prefs.seated.indexOf(id) : -1, log = flewLog(), lastOn = i => log.findLast(x => x[1] === i)?.[0] ?? 0; let at = now;
  const about = (x, k) => x[1] === seat || x[2] === id || !x[2] && log.findLast((y, j) => j < k && y[1] === x[1])?.[2] === id;
  if (told && log.some((x, k) => x[1] >= 0 && (x[3] >= 0 ? x[0] + x[3] > from && about(x, k) : x[3] < 0 && x[2] && x[0] > from && (x[1] === seat || x[2] === id)))) return;
  if (told) at = Math.max(from, lastOn(seat), old >= 0 ? lastOn(old) : 0); else if (id && (!was || back)) at = Math.max(sessionFrom(), lastOn(seat));
  if (old >= 0) {
    const last = !told && passes.findLast(x => x.seat === old && x.boot === boot() && x.ms <= now); if (last && flownBy(last, []) === id) at = Math.max(at, last.ms + 1);
    rows.push(told ? [at, old, "", -1] : [now, old, "", 0]);
  }
  while (!told && log.some(x => alike(x.slice(0, 3), [at, seat, id]))) at++;   // back to somebody from the same moment: a row of its own, after the other's
  noteFlew(...rows, [at, seat, id, told ? -1 : Math.max(0, now - at)]); prefs.seated[seat] = id;
  if (!id) emptied[seat] = now;
  if (id) {
    if (old >= 0) prefs.seated[old] = ""; else prefs.benched = prefs.benched.filter(x => x !== id);
    const p = profile(id); Object.assign(p, {mhz: slotsNow()[seat].mhz, at: told ? Math.max(p.at || 0, Date.now() - now + from) : Date.now()}); if (prefs.heatsSet) givePlace(id);
    for (const r of Object.values(lineups[sessKey()]?.r || {})) if (r.s[seat] && !r.s[seat].id && r.start >= at && !Object.values(r.s).some(x => x.id === id)) Object.assign(r.s[seat], {id, name: nameOf(id)});
    saveLineups();
  }
  savePrefs(); arrange();
}


// ---------- one's pilots on a friend's timer ----------
// Its owner's channels stay on, and the owner gets their laps afterwards. So one's own pilots, with the channel that each flies, get the
// seats that are not the owner's (owner_seats, a bit each) first, and one of the owner's only when no other is left. Back on a
// timer of one's own, each goes where that channel is there. prefs.guestAt: the friend's timer that they were placed for last.
const hostSeats = () => { if (!theirs()) return []; const n = inUse().owner_seats ?? nowOf(inUse().id)?.owner_seats; return n == null ? null : [0, 1, 2, 3, 4, 5, 6, 7].filter(i => n >> i & 1); };
let guestSat = null, guestAsk = 0;   // the start of a friend's timer that they are placed at; when that was tried last
const seatsWait = () => !direct() && (theirs() ? guestSat !== boot() : !!prefs.guestAt);
// Where each one goes: {seated, heats, jobs: what the timer has to be told first, lost: the owner's channels that go}.
function placePlan(host) {
  const slots = slotsNow().map(s => ({...s})), his = theirs(), mine = new Map(), jobs = [], lost = [], taken = new Set();
  const seatFor = (id, was, used) => {
    const mhz = profile(id)?.mhz ?? slots[was]?.mhz; let i = mine.get(mhz) ?? slots.findIndex((s, k) => s.mhz === mhz && !taken.has(k)); if (i >= 0 && !used[i]) { mine.set(mhz, i); taken.add(i); return i; }
    const free = slots.map((_, k) => k).filter(k => !used[k] && !taken.has(k)).sort((a, b) => host.includes(a) - host.includes(b) || (b === was) - (a === was) || slots[a].on - slots[b].on || b - a);
    if (!free.length) return -1; i = free[0]; taken.add(i); if (!his) return i;
    if (host.includes(i) && slots[i].on) lost.push(slots[i].mhz); slots[i].mhz = mhz; mine.set(mhz, i); return i;
  };
  const move = seats => { const out = {}; for (const [was, id] of seats) { const i = seatFor(id, +was, out); if (i >= 0) out[i] = id; } return out; };
  const sat = move(prefs.seated.flatMap((id, i) => id ? [[i, id]] : [])), heats = (prefs.heats || []).map(h => move(Object.entries(h)));
  if (his) slotsNow().forEach((s, i) => { const on = !!s.on || !!sat[i]; if (taken.has(i) && (on !== !!s.on || slots[i].mhz !== s.mhz)) jobs.push({i, on, mhz: slots[i].mhz}); });
  return {seated: prefs.seated.map((_, i) => sat[i] || ""), heats, jobs, lost};
}
async function seatGuests() {
  if (!seatsWait() || !st?.slots || !online() || racing() || !listRead() || timerId() !== ties?.id || performance.now() - guestAsk < 5000) return;
  const host = hostSeats(), at = boot(); if (!host) return;   // the timer has not told yet
  guestAsk = performance.now(); const {seated, heats, jobs, lost} = placePlan(host), good = !jobs.length || await sendSeats(() => jobs);
  if (!good || boot() !== at) return;   // tried again
  prefs.seated = seated; if (prefs.heatsSet) prefs.heats = heats;
  if (theirs()) { prefs.guestAt = timerId(); guestSat = at; } else { delete prefs.guestAt; guestSat = null; }   // the same timer is a new one the next time
  guestAsk = 0; seatHere(); savePrefs(); arrange(); seatsMoved();
  if (lost.length) toast(`No channel was free. ${inUse().owner || "The owner"}'s ${andList(lost.map(label))} ${lost.length > 1 ? "are" : "is"} not counted now`, {ms: 10000});
  if (view === "timing" && mode === "practice") toPractice();
}
