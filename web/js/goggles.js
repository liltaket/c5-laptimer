// ---------- lap times in the pilots' goggles ----------
// The base station works them out and sends them, so no page has to be open. It is told who flies where, and only by a
// page with a pilot of its own in there. A pilot's UID goes there and is not kept here, and neither is what they chose to see.
let gog = null, gogBusy = false, gogWait = 0, gogAt = 0, gogFresh = false;   // gog: what /api/goggles said, at gogAt; null not asked yet, false: none (older firmware, or the timer itself). gogFresh: a new session, not told yet
const gogMine = () => gog ? gog.pilots.filter(alive) : [];
async function askGog() {
  if (gogBusy || direct()) return;
  gogBusy = true;
  try { gog = await api("/api/goggles"); gogAt = performance.now(); } catch (e) { if (unheard(e)) gogWait = performance.now() + 10000; else gog = false; }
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
// How a pilot stands, for the dongle to count on from. It counts by itself, but only the page knows of laps taken out, kept or
// given backwards. So it is told when a pilot's passes are another list than the one known here with later ones after it, when
// others of them are taken out or kept by hand, and once when it is asked anew. gogKnown: {key: {boot, at: the passes known, hand:
// those by hand, after: those until this moment the dongle has not counted}}.
const gogKnown = new Map(), gogHeld = new Map();   // gogHeld: {key: {until, ms}}, refused, and not sent again before
// [laps, best, best 3 in a row, the last two that a third can join, the last counted pass on their channel in this run, whether it is
// doubted]. at: their passes from flown(); seat: their channel now, -1 for none; part: stops().length. r: their row of makeView().
const soFarOf = ({n, best, best3}, sure, last) => { const b = last && sure.at(-1) || 0; return [n, best, best3, b && sure.at(-2) || 0, b, last?.ms || 0, +!!last?.doubt]; };
const soFar = (at, seat, part) => { const x = at.at(-1); return soFarOf(lapNumbers(at), at.map(x => x.unsure ? 0 : x.lap), x?.seat === seat && x.part === part ? x : null); };
const soFarRound = r => soFarOf(r, r.sure, r.in ? {ms: r.at, doubt: r.lapAt.at(-1)?.doubt ?? r.startDoubt} : null);
const handled = own => [...Object.keys(takenOut()).filter(own), ...Object.keys(keptIn()).filter(own).map(k => `+${k}`)].join();
const passSays = x => [x.seat, x.ms, x.lap, x.part, x.doubt, x.unsure].join();
function gogStands(mine, seats) {
  const upto = passes.findLast(x => x.boot === boot())?.ms ?? 0, S = session(), rd = busyState(S.state) ? S.rounds.at(-1) : null, by = flown(), out = [];
  const add = (key, pilot, at, own, stands, more) => out.push({key, at, hand: handled(own), form: {pilot, so_far: [boot(), upto, ...stands].join(), ...more}});
  for (const id of mine) { const at = by.get(id) || [], all = new Set([...at, ...at.out || []].map(passId)); add(id, id, at.map(passSays), k => all.has(k), soFar(at, seats.indexOf(id), stops().length)); }
  if (rd && Number.isFinite(rd.start) && rd.end_ms == null) for (const r of makeView(rd).rows) if (mine.includes(r.p.id)) {
    const at = [...r.holeshotAt != null ? [{ms: r.holeshotAt, lap: 0, doubt: r.startDoubt}] : [], ...r.lapAt.map(l => ({ms: l.at, lap: l.ms, doubt: l.doubt, unsure: l.unsure}))];
    add(`${r.p.id} ${rd.start}`, r.p.id, at.map(x => passSays({...x, seat: r.p.seat})), k => +k.split(":")[0] === r.p.seat && k.split(":")[1] >= rd.start, soFarRound(r), {round: rd.start});
  }
  return out;
}
function gogDue(mine, seats) {
  if (!gog.show) return [];
  const all = gogStands(mine, seats); for (const k of gogKnown.keys()) if (!all.some(x => x.key === k)) gogKnown.delete(k), gogHeld.delete(k);
  return all.filter(({key, at, hand}) => {
    const was = gogKnown.get(key), more = was?.boot === boot() && was.hand === hand && was.at.every((x, i) => x === at[i]) && at.slice(was.at.length).every(x => +x.split(",")[1] > was.after);
    if (more) was.at = at; return !more && !(performance.now() < gogHeld.get(key)?.until);
  });
}
async function tellStands(mine, seats) {
  for (const {key, at, hand, form} of gogDue(mine, seats)) {
    const b = boot(), held = gogHeld.get(key);
    try { await sendGog(form); gogKnown.set(key, {boot: b, at, hand, after: gogKnown.get(key)?.after ?? 0}); gogHeld.delete(key); }
    catch (e) { if (e.status !== 409) throw e; const ms = Math.min(8000, (held?.ms || 500) * 2); gogHeld.set(key, {until: performance.now() + ms, ms}); }   // it has counted a pass that is not here yet, or has no such round: a later answer tells
  }
}
async function syncGog() {   // on every answer; sends only what differs
  if (gogBusy || performance.now() < gogWait || !gog || !st?.slots || reading || behind || !online() || ties?.aside || !listRead()) return;
  const mine = gogMine(); if (!mine.length) { gogFresh = false; return gogKnown.clear(); }
  const seats = gogSeats(), now = {}, fresh = gogFresh, came = mine.filter(id => seats.some((x, i) => x === id && gog.seats[i] !== id));
  if (seats.some((id, i) => id !== "*" && (id || null) !== gog.seats[i])) now.seats = seats.join();
  if (gog.min_lap !== prefs.minLap || gog.max_lap !== prefs.maxLap) Object.assign(now, {min_lap: prefs.minLap, max_lap: prefs.maxLap});
  if (fresh) now.fresh = mine.join();
  if (!Object.keys(now).length && !gogDue(mine, seats).length) return;
  gogFresh = false;
  try {
    if (Object.keys(now).length) await sendGog(now);
    const after = Math.round(timerNow());   // it counts only what is flown from here on for whoever got a channel or began anew
    if (fresh) for (const id of mine) gogKnown.set(id, {boot: boot(), at: [], hand: "", after});
    for (const [k, was] of gogKnown) if (came.includes(k.split(" ")[0])) was.after = after;
    if (now.seats) gog.seats = seats.map((id, i) => id === "*" ? gog.seats[i] : id || null);
    if (now.max_lap) gog.min_lap = now.min_lap, gog.max_lap = now.max_lap;
    await tellStands(mine, seats);
  } catch (e) { console.warn(e); gogFresh ||= fresh; gogKnown.clear(); gog = null; gogWait = performance.now() + 10000; }   // asked anew: another phone can have removed a pilot
}
// A binding phrase opens the pilot's radio as well: hidden while it is typed, and it never leaves the page. What goes to
// the dongle is the UID that ExpressLRS makes of it: the first six bytes of its MD5.
let phraseSeen = false;
const phraseBox = (cls, what, lead = "", most = 64) => `<span class="${cls} secret ${phraseSeen ? "" : "hid"}">${lead}<input required maxlength="${most}" aria-label="${what}" placeholder="${what}" autocomplete="off" autocapitalize="off" autocorrect="off" spellcheck="false" enterkeyhint="done"><button type="button" data-eye aria-label="Show it" aria-pressed="${phraseSeen}">${icon(`<path d="M2.5 12S6 5.5 12 5.5 21.5 12 21.5 12 18 18.5 12 18.5 2.5 12 2.5 12z"/><circle cx="12" cy="12" r="2.8"/><path class="cross" d="M4 20 20 4"/>`, 20, 1.6)}</button></span>`;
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
  if (data.uid || data.phrase || data.forget || data.to) for (const k of [...gogKnown.keys()]) if ([data.pilot, data.to].includes(k.split(" ")[0])) gogKnown.delete(k);   // it counts from nothing for them
  if (f) sayPhrase(f, "");
  while (gogBusy) await new Promise(r => setTimeout(r, 100));   // what the page sends by itself; given up after LOST_MS
  let good = true;
  try { await sendGog(data, ms); if (say) toast(say); } catch (e) { good = unheard(e) ? null : false; if (f) sayPhrase(f, gogWhy(e, f.querySelector("input").value)); else toast(e.message); }
  await askGog(); return good;
}

// ---------- what they show ----------
// Up to three things, chosen for each pilot and kept on the dongle: [bit, name, note, how it looks]. The line itself is always the dongle's own.
const GOG_SHOWS = [[1, "Lap number", "", "LAP 7"], [2, "Last lap", "The only time without a word", "12.34"], [4, "Gap to best", "+ is slower, - is a new best. Not on the first lap.", "+0.35"],
  [8, "Best lap", "", "BEST 11.99"], [16, "3 in a row", "The best three laps in a row. From the third lap.", "3 IN ROW 36.90"]];
const gogWant = new Map();   // {pilot: {show}}: pressed, and not yet answered
const showOf = id => gogWant.get(id)?.show ?? gog.show[gog.pilots.indexOf(id)], showsN = show => GOG_SHOWS.filter(([bit]) => show & bit).length;
const gogSilent = id => gog.silent?.includes(id) ? `<p class="note bad gsilent" role="status">The goggles do not answer. Are they on, near the dongle, and set to the same binding phrase?</p>` : "";
const sentAgo = s => s < 90 ? `${s} s` : s < 5400 ? `${Math.round(s / 60)} min` : `${Math.round(s / 3600)} h`;
function gogCard(p) {
  const show = showOf(p.id), n = showsN(show), [line, ago] = n ? gog.lines[gog.pilots.indexOf(p.id)] : ["", null];
  return `<section class="gview" aria-label="Goggles"><b>${esc(p.name)}'s goggles</b><p>Shown for 5 seconds after each lap.</p>
    <div class="gsight" style="--row:${gog.row};--n:${Math.max(line.length, 1)}"><span>${esc(line)}</span></div>
    <p>${!n ? "Nothing is shown." : ago == null ? "An example." : `Sent ${sentAgo(ago)} ago.`}</p>${gogSilent(p.id)}
    <div class="gshows">${GOG_SHOWS.map(([bit, name, note, text]) => { const on = !!(show & bit); return `<button role="checkbox" data-gshow="${bit}" aria-checked="${on}" ${!on && n > 2 ? "disabled" : ""}>
      <i>${icon(`<path d="m5 12.5 4.5 4.5L19 7.5"/>`, 14)}</i><span><b>${name}</b>${note ? `<small>${note}</small>` : ""}</span><code>${text}</code></button>`; }).join("")}</div>
    <div class="gfoot"><span role="status">${n > 2 ? "Three at most: turn one off to choose another." : "Up to three."}</span><div class="btns"><button class="btn" data-gog="test" ${n ? "" : "disabled"}>Test goggles</button><button class="btn" data-gog="forget">Remove goggles</button></div></div></section>`;
}
async function pickShow(id, bit) {
  const now = showOf(id), show = now ^ bit; if (showsN(show) > 3) return;
  const mine = {show}; gogWant.set(id, mine); renderPilots();
  while (gogBusy) await new Promise(r => setTimeout(r, 50));
  if (gogWant.get(id) !== mine) return;   // pressed again meanwhile: that one has it all
  await setGog({pilot: id, show}); if (gogWant.get(id) === mine) { gogWant.delete(id); renderPilots(); }
}
function testGog(id) {
  const [line, ago] = gog.lines?.[gog.pilots.indexOf(id)] || ["LAP TIMES HERE", null];
  return setGog({pilot: id, test: 1}, ago == null ? `Sent. The goggles should show ${line.replaceAll(" ", "\u00a0")}` : "Sent. The goggles should show an example.");
}
// While a pilot's goggles are open here: what was sent last.
const gogShown = () => view === "settings" && !!gog?.show && gog.pilots.includes(pilotOpen) && !!document.querySelector(".gview")?.offsetParent;
