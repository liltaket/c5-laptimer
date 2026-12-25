// ---------- lap times in the pilots' goggles ----------
// The base station works them out and sends them, so no page has to be open. It is told who flies where, and only by a
// page with a pilot of its own in there. A pilot's UID goes there and is not kept here.
let gog = null, gogBusy = false, gogWait = 0;   // gog: what /api/goggles said; null not asked yet, false: none (older firmware, or the timer itself)
const gogDo = new Set();   // "fresh": a new session; "best": a pilot's best can be another than the base station thinks
const gogMine = () => gog ? gog.pilots.filter(alive) : [];
async function askGog() {
  if (gogBusy || direct()) return;
  gogBusy = true;
  try { gog = await api("/api/goggles"); gogDo.add("best"); } catch (e) { if (unheard(e)) gogWait = performance.now() + 10000; else gog = false; }
  gogBusy = false; if (view === "settings") renderPilots();
}
async function sendGog(data, ms = LOST_MS) {
  gogBusy = true;
  // The device takes a form as it stands (firmware/src/form.h), and a UID and the seats are lists.
  try { await api("/api/goggles", new URLSearchParams(data).toString().replaceAll("%2C", ","), AbortSignal.timeout(ms)); } finally { gogBusy = false; }
}
// For each channel its pilot now, "" where one of mine no longer flies, "*" what is not mine to say. Nobody flies while Practice is stopped.
function gogSeats() {
  const S = session(), mine = gogMine(), up = busyState(S.state) ? lineupOf(S.rounds.at(-1))?.s || {} : null;
  return gog.seats.map((has, i) => {
    const id = up ? up[i]?.id : stoppedAt() != null || raceOwns() ? "" : prefs.seated[i];
    return mine.includes(id) ? id : has && profile(has) ? "" : "*";
  });
}
async function syncGog() {   // on every answer; sends only what differs
  if (gogBusy || performance.now() < gogWait || !gog || !st?.slots || reading || behind || !online() || ties?.aside || !listRead()) return;
  const mine = gogMine(); if (!mine.length) return gogDo.clear();
  const seats = gogSeats(), now = {}, todo = [...gogDo];
  if (seats.some((id, i) => id !== "*" && (id || null) !== gog.seats[i])) now.seats = seats.join();
  if (gog.min_lap !== prefs.minLap || gog.max_lap !== prefs.maxLap) Object.assign(now, {min_lap: prefs.minLap, max_lap: prefs.maxLap});
  if (gogDo.has("fresh")) now.fresh = mine.join();
  if (!todo.length && !Object.keys(now).length) return;
  gogDo.clear();
  try {
    if (Object.keys(now).length) await sendGog(now);
    if (now.seats) gog.seats = seats.map((id, i) => id === "*" ? gog.seats[i] : id || null);
    if (now.max_lap) gog.min_lap = now.min_lap, gog.max_lap = now.max_lap;
    if (todo.includes("best")) for (const pilot of mine) { const laps = (flown().get(pilot) || []).map(x => x.lap).filter(Boolean); await sendGog({pilot, best: laps.length ? Math.min(...laps) : 0}); }
  } catch (e) { console.warn(e); todo.forEach(x => gogDo.add(x)); gog = null; gogWait = performance.now() + 10000; }   // asked anew: another phone can have removed a pilot
}
// A binding phrase opens the pilot's radio as well: hidden while it is typed, and it never leaves the page. What goes to
// the dongle is the UID that ExpressLRS makes of it: the first six bytes of its MD5.
let phraseSeen = false;
const phraseBox = (cls, what, lead = "") => `<span class="${cls} secret ${phraseSeen ? "" : "hid"}">${lead}<input required maxlength="64" aria-label="${what}" placeholder="${what}" autocomplete="off" autocapitalize="off" autocorrect="off" spellcheck="false" enterkeyhint="done"><button type="button" data-eye aria-label="Show it" aria-pressed="${phraseSeen}">${icon(`<path d="M2.5 12S6 5.5 12 5.5 21.5 12 21.5 12 18 18.5 12 18.5 2.5 12 2.5 12z"/><circle cx="12" cy="12" r="2.8"/><path class="cross" d="M4 20 20 4"/>`, 20, 1.6)}</button></span>`;
const UID_TYPED = /^\d+([\s,.]+\d+){5}$/;
function uidOf(text) {   // "1,2,3,4,5,6"; six numbers are a UID already
  text = text.trim(); if (!text) return "";
  return UID_TYPED.test(text) ? text.split(/[\s,.]+/).join() : md5(new TextEncoder().encode(`-DMY_BINDING_PHRASE="${text}"`)).slice(0, 6).join();
}
function md5(bytes) {   // the browser has none, and no crypto.subtle at all over http
  const n = bytes.length, len = (n + 72 >> 6) * 64, b = new Uint8Array(len), v = new DataView(b.buffer), at = [0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476], turn = [7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21];
  b.set(bytes); b[n] = 128; v.setUint32(len - 8, n * 8, true);
  for (let o = 0; o < len; o += 64) {
    let [a, x, y, z] = at;
    for (let i = 0; i < 64; i++) {
      const k = i >> 4, f = [x & y | ~x & z, z & x | ~z & y, x ^ y ^ z, y ^ (x | ~z)][k], g = [i, 5 * i + 1, 3 * i + 5, 7 * i][k] % 16, r = turn[k * 4 + i % 4];
      const t = a + f + Math.floor(2 ** 32 * Math.abs(Math.sin(i + 1))) + v.getUint32(o + g * 4, true) | 0;
      a = z; z = y; y = x; x = x + (t << r | t >>> 32 - r) | 0;
    }
    [a, x, y, z].forEach((w, i) => { at[i] = at[i] + w | 0; });
  }
  at.forEach((w, i) => v.setInt32(i * 4, w, true)); return [...b.subarray(0, 16)];
}
// Something set by hand, and what became of it.
// From a form with a phrase the reason stays under the field, with what was typed. True once the dongle has it, null when it did not answer.
let gogSaid = "";
const phraseWhy = () => `<p class="note bad pwhy" role="alert">${esc(gogSaid)}</p>`;
function sayPhrase(f, text) { gogSaid = text; const p = f.querySelector(".pwhy"); if (p) p.textContent = text; }
function gogWhy(e, typed) {
  if (unheard(e)) return "The dongle did not answer. Try again.";
  if (/^no room/.test(e.message)) return "The dongle has no room for more pilots' phrases. Remove one you no longer need, under Pilots.";
  if (/^a UID is/.test(e.message) && UID_TYPED.test(typed.trim())) return "Each of the six numbers must be 0 to 255, and not all 0.";
  return /^(a UID is|not a pilot id|give uid)/.test(e.message) ? "The page could not hand it to the dongle. Nothing is wrong with what you typed." : `${cap(e.message)}.`;
}
async function setGog(data, say, f, ms) {
  if (f) sayPhrase(f, "");
  while (gogBusy) await new Promise(r => setTimeout(r, 100));   // what the page sends by itself; given up after LOST_MS
  let good = true;
  try { await sendGog(data, ms); if (say) toast(say); } catch (e) { good = unheard(e) ? null : false; if (f) sayPhrase(f, gogWhy(e, f.querySelector("input").value)); else toast(e.message); }
  await askGog(); return good;
}

