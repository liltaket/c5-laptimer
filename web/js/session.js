// ---------- session ----------
let mode = new URLSearchParams(location.search).get("mode") === "race" ? "race" : "practice";
const HASH_VIEWS = {"#settings": "settings", "#signal": "signal", "#update": "settings"};   // #update: Settings at Update
let view = HASH_VIEWS[location.hash] || "timing";
let rankBy = "best";
// The practice of each start: prefs.session[start], {from, stops, out}.
const practiceIs = () => prefs.session[boot()] || {from: 0, stops: []};
function setPractice(x) { prefs.session = keepStart(prefs.session, boot(), {...practiceIs(), ...x}); savePrefs(); }
const sessionFrom = () => practiceIs().from;
// When Practice was stopped and resumed, in turn, on the timer's clock: an odd number while it is stopped. A timer that restarted knows none.
const stops = () => practiceIs().stops || [];
const stoppedAt = () => stops().length % 2 ? stops().at(-1) : null;
// The passes taken out by hand, {"seat:ms": 1}, for as long as the timer runs, in Practice and in the race. The timer still
// has them. And those that the timer doubts and somebody has kept.
const passId = x => `${x.seat}:${x.ms}`;
const takenOut = () => practiceIs().out || {}, keptIn = () => practiceIs().ok || {};
function takeOut(ids, out, say) {
  const all = {...takenOut()}; for (const id of ids) if (out) all[id] = 1; else delete all[id];
  setPractice({out: all}); passTold();
  if (say) { const b = boot(); toast(say, {act: "Undo", ms: 10000, run: () => { if (b === boot()) takeOut(ids, !out); }}); }
}
function keepPass(id) { setPractice({ok: {...keptIn(), [id]: 1}}); passTold(); }
function passTold() { gogDo.add("best"); if (view === "timing") renderTiming(); }
function stopSession() {
  const s = stops();
  setPractice({stops: [...s, Math.max(Math.round(timerNow()), s.at(-1) || 0)]}); tickPractice(true);
}
let ac;
function unlockAudio() {
  try { if (audio().state !== "running") ac.resume().catch(() => {}); } catch (e) {}
}
async function tone(f, ms, vol = .08, delayMs = 0) {
  if (elsewhere()) return;   // another tab makes the sound
  try {
    unlockAudio();   // now, while a tap still counts
    if (chan) await caughtUp(); if (elsewhere()) return;
    const t0 = ac.currentTime + delayMs / 1000, end = t0 + ms / 1000;
    const o = ac.createOscillator(), g = ac.createGain();
    o.frequency.value = f;
    g.gain.setValueAtTime(.0001, t0);
    g.gain.linearRampToValueAtTime(vol, t0 + .006);
    g.gain.setValueAtTime(vol, Math.max(t0 + .006, end - .04));
    g.gain.exponentialRampToValueAtTime(.0001, end);
    o.connect(g).connect(ac.destination); o.start(t0); o.stop(end + .01);
  } catch (e) {}
}
const playStartTone = () => tone(880, 650, .14);
const playTimeUpTone = () => { tone(660, 120, .1); tone(660, 120, .1, 180); };
const playFinishTone = () => { tone(660, 140, .1); tone(880, 260, .11, 155); };
const playCancelTone = () => tone(330, 220, .09);
const playPracticeTone = () => { tone(660, 100, .06); tone(880, 150, .06, 95); };
// A race command sent and not yet reflected in the timer's state: its button says so at once, until confirmed or expired.
let raceSent = null;
const RACE_SENT_MS = 8000;

const numbersOf = new WeakMap();   // a pilot's passes: their numbers. flown() makes a new list when they change
function lapNumbers(at) {
  let n = numbersOf.get(at); if (n) return n;
  const laps = at.flatMap(x => x.lap || []), sure = at.flatMap(x => x.lap ? [x.unsure ? 0 : x.lap] : []);   // sure: the same laps, 0 for one that is no best before somebody has kept it
  numbersOf.set(at, n = {laps, sure, n: laps.length, best: bestOf(sure), best3: best3Of(at.map(x => x.unsure ? 0 : x.lap)), avg: avgOf(laps), last: laps.at(-1) || 0});
  return n;
}
function practiceView() {
  const t = stoppedAt() ?? timerNow(), from = sessionFrom(), by = flown(); let fastest = 0, fast = null, total = 0, first = Infinity;
  // Those on their channels, and whoever has flown and left it: the laps stay.
  const here = practicePilots(), keys = new Set(here.map(p => p.key));
  const left = [...by].flatMap(([key, at]) => { if (keys.has(key) || !at.some(x => x.lap)) return []; const {seat} = at.at(-1), {mhz} = slotsNow()[seat]; return [{seat, on: true, mhz, name: nameOf(key) || label(mhz), id: profile(key) ? key : "", key, left: true}]; });
  const rows = [...here, ...left].map(p => {
    const at = by.get(p.key) || [], num = lapNumbers(at), {best} = num;
    if (at.length) first = Math.min(first, at[0].ms);
    if (best && (!fastest || best < fastest)) { fastest = best; fast = p; }
    total += num.n;
    return {p, at, ...num};
  });
  const key = {best: r => r.best || 1e12, best3: r => r.best3 || 1e12, laps: r => -r.n}[rankBy];
  rows.sort((a, b) => key(a) - key(b) || (a.best || 1e12) - (b.best || 1e12));
  rows.forEach((r, i) => { r.pos = key(r) < 1e12 && (rankBy !== "laps" || r.n) ? i + 1 : 0; r.isFast = r.p === fast; });
  const start = from || first, active = start < Infinity, S = stops(); let time = active ? Math.max(0, t - start) : 0;
  for (let i = 1; i < S.length; i += 2) time -= Math.max(0, S[i] - Math.max(S[i - 1], start));
  return {rows, fastest, fast, total, time, active};
}
