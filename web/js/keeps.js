// ---------- what this page keeps in the browser ----------
// localStorage for good, sessionStorage for this tab. A browser can refuse both (site data blocked) or be
// full: the page then goes on with what it has in memory, and the status panel says that it is not kept.
const mem = new Map();
let keepBad = "";   // "blocked" or "full"
function keepRead(key, tab = false) {
  if (mem.has(key)) return mem.get(key);
  try { return (tab ? sessionStorage : localStorage).getItem(key); } catch (e) { keepBad = "blocked"; return null; }
}
function keepWrite(key, text, tab = false) {   // null: forget it
  try {
    const box = tab ? sessionStorage : localStorage;
    if (text == null) box.removeItem(key); else box.setItem(key, text);
    mem.delete(key); if (!mem.size) keepBad = "";
  } catch (e) { console.warn(e); mem.set(key, text); keepBad = /quota/i.test(e.name) ? "full" : "blocked"; }
}
function keepJson(key, or, tab) {   // or: when nothing is kept, or something of another kind than this
  try {
    const x = JSON.parse(keepRead(key, tab)); if (x == null) return or;
    if (or == null ? typeof x === "object" : alikeKind(x, or)) return x;
    console.warn(`${key}: not what the page keeps there`);
  } catch (e) { console.warn(e); }
  return or;
}
const alikeKind = (x, y) => typeof x === typeof y && Array.isArray(x) === Array.isArray(y) && (x === null) === (y === null) && (typeof x !== "number" || Number.isFinite(x));
const BANDS = {
  R: [5658, 5695, 5732, 5769, 5806, 5843, 5880, 5917], F: [5740, 5760, 5780, 5800, 5820, 5840, 5860, 5880],
  A: [5865, 5845, 5825, 5805, 5785, 5765, 5745, 5725], B: [5733, 5752, 5771, 5790, 5809, 5828, 5847, 5866],
  E: [5705, 5685, 5665, 5645, 5885, 5905, 5925, 5945], L: [5362, 5399, 5436, 5473, 5510, 5547, 5584, 5621],
};
const BAND_NAMES = {R: "Raceband", F: "Fatshark", A: "Boscam A", B: "Boscam B", E: "Boscam E", L: "Lowband"};
const MIN_MHZ = 5180, MAX_MHZ = 5917;
// A channel's colour, R1 to R8 (other bands in seat order): with it, the text that can be read on it. A pilot has the colour of the channel they fly on.
const COLORS = ["#DC3329", "#F27B16", "#EDBB0C", "#35AE55", "#14ABA6", "#2590F2", "#6D4FE3", "#E24A9F"];
// The same colours for the timer's lamps, which need them purer to look alike.
const LAMPS = ["#FF0000", "#FF5000", "#FFB000", "#00FF00", "#00FFA0", "#0050FF", "#6E00FF", "#FF0078"];
const hue = seat => `--c:${COLORS[seat]};--on:${seat === 0 || seat === 6 ? "#fff" : "#111"}`;
// F1 and F3 are nobody's choice, and too near R3 and R4: whoever is heard there gets those. One that is on already keeps its name until it is turned off.
const plain = mhz => mhz === 5740 ? 5732 : mhz === 5780 ? 5769 : mhz;
const label = mhz => { for (const [b, f] of Object.entries(BANDS)) { const i = f.indexOf(mhz); if (i >= 0) return `${b}${i + 1}`; } return mhz ? `${mhz}` : "?"; };
const DEFAULTS = {minLap: 4000, maxLap: 60000,
                  race: {mins: 2}, session: {}, flew: {},   // the two of each timer, by its start (startOf)
                  profiles: [], seated: Array(8).fill(""), clipAt: Array(8).fill(""),   // see pilots, channels and heats
                  heats: null, heatNext: 0, heatsSet: false, benched: [], raceUse: null, raced: false,
                  callouts: {on: true, name: true, time: true, diff: false, best: true, speed: true, voice: "", rate: 1, chime: true, dsp: false},
                  syncTrig: {},   // whether the triggers go along when one timer's settings are written to another, by the pair of them
                  mph: false,   // speeds are told in mph
                  link: "",   // the address of the server for live links
                  expert: false};   // all of the settings are shown
// Several tabs of a browser share what is kept. Before a write, what another tab wrote since this one last read
// it (was) is taken in: what only one of them changed stands, and what both changed is this tab's.
const alike = (a, b) => JSON.stringify(a) === JSON.stringify(b), copy = x => JSON.parse(JSON.stringify(x));
const isObj = x => !!x && typeof x === "object";
const whole = x => Array.isArray(x) ? x.some(y => isObj(y) && !y.id) : "s" in x;   // the heats, and a round's line-up: half of each would put a pilot in two places
function merge(was, mine, theirs) {
  if (alike(mine, theirs) || alike(theirs, was)) return mine;
  if (alike(mine, was)) return theirs;
  if (!isObj(mine) || !isObj(theirs) || Array.isArray(mine) !== Array.isArray(theirs) || whole(mine) || whole(theirs)) return was === undefined && theirs !== undefined ? theirs : mine;
  if (!Array.isArray(mine)) {
    const out = {};
    for (const k of new Set([...Object.keys(mine), ...Object.keys(theirs)])) { const v = merge(was?.[k], mine[k], theirs[k]); if (v !== undefined) out[k] = v; }
    return out;
  }
  if (![...mine, ...theirs].every(isObj)) return mine.length === theirs.length ? mine.map((x, i) => merge(was?.[i], x, theirs[i])) : mine;
  const at = (list, id) => list?.find(x => x.id === id);
  return [...new Set([...mine, ...theirs].map(x => x.id))].map(id => merge(at(was, id), at(mine, id), at(theirs, id))).filter(Boolean);
}
// prefs as they are kept, and as an older page kept them. What is not of the kind it should be is left out, and is as on the first day.
function fitPrefs(from) {
  const p = {...from}, D = DEFAULTS, ids = x => Array.from({length: 8}, (_, i) => typeof x[i] === "string" ? x[i] : ""), bad = [];
  for (const k of ["flew", "session"]) if (isObj(p[k]) && "boot" in p[k]) { const {boot, ...x} = p[k]; p[k] = boot ? {[boot]: k === "flew" ? x.log : x} : {}; }   // of one start only, before there were several timers
  if (p.flew === null) delete p.flew;
  for (const k in D) if (k in p && !(D[k] === null ? p[k] === null || Array.isArray(p[k]) : alikeKind(p[k], D[k]) || typeof D[k] === "boolean" && typeof p[k] === "string")) { bad.push(k); delete p[k]; }
  for (const [k, good] of Object.entries({flew: x => Array.isArray(x) && x.every(y => Array.isArray(y) && (y.length === 3 || y.length === 4)), session: x => isObj(x) && Number.isFinite(x.from) && (x.stops === undefined || Array.isArray(x.stops))}))
    if (p[k]) { const all = Object.entries(p[k]), ok = all.filter(([, x]) => good(x)); if (ok.length < all.length) { bad.push(k); p[k] = Object.fromEntries(ok); } }
  if (p.profiles) { const ok = p.profiles.filter(x => isObj(x) && typeof x.id === "string" && typeof x.name === "string"); if (ok.length < p.profiles.length) { bad.push("profiles"); p.profiles = ok; } }
  if (p.heats && !p.heats.every(x => isObj(x) && !Array.isArray(x))) { bad.push("heats"); p.heats = null; }
  for (const k of ["seated", "clipAt"]) if (p[k]) p[k] = ids(p[k]);
  if (bad.length) console.warn(`Kept settings that could not be read: ${bad}`); 
  return p;
}
const saved = fitPrefs(keepJson("c5gate", {}));
// As another tab wrote them. One with a page from before several timers knows of one start only: who flew when is left as it is here.
function readPrefs() { const x = keepJson("c5gate", {}), p = fitPrefs(x); if (["flew", "session"].some(k => isObj(x[k]) && "boot" in x[k])) delete p.flew, delete p.session; return p; }
let prefsWas = copy(saved);   // as last read or written here
let flownOf = null;           // everyone's laps in Practice, until something they come from changes
const prefs = {...DEFAULTS, ...saved, race: {...DEFAULTS.race, ...(saved.race || {})},
  callouts: {...DEFAULTS.callouts, ...(saved.callouts?.time === false && {best: false}) /* before they were switches of their own, no time meant only the name */, ...(saved.callouts || {})}};
drawSound(); orderLaps();
// The longest lap is not below the shortest: the base station refuses that, and the pilots' channels sent with it.
function shortestMax() { return Math.max(10000, Math.ceil(prefs.minLap / 10000) * 10000); }
function orderLaps() { if (prefs.maxLap < prefs.minLap) prefs.maxLap = shortestMax(); }
function takePrefs(kept) {
  const mine = prefs.flew; for (const k in kept) prefs[k] = merge(prefsWas[k], prefs[k], kept[k]);
  for (const b in prefs.flew) if (mine[b] && kept.flew?.[b] && !alike(mine[b], kept.flew[b])) prefs.flew = {...prefs.flew, [b]: joinFlew(kept.flew[b], mine[b])};
  orderLaps();
  prefsWas = {...prefsWas, ...copy(kept)}; flownOf = null; drawSound();
}
function savePrefs() {
  takePrefs(readPrefs());
  prefsWas = copy(prefs); keepList("c5gate", JSON.stringify(prefs)); syncKept();
}

