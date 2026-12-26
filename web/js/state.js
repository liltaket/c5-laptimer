// ---------- from the timer or the base station ----------
let st = null, gotAt = 0, reachable = true, next = 0, run = null, lastN = 0;
let passes = [];                 // {n, boot, id, seat, ms, peak}, oldest first; those kept in this browser have no n and peak
const PASSES_MAX = 6000;           // of other starts than this one; the timer itself keeps 512, the base station 256
const PASSES_KEPT = 50000;         // of this one: eight pilots for eight hours. None goes without a word: a total or a best would go backwards
let cutAt = null;                  // the start whose oldest ones did go
let behind = false;                // more passes wait at the server than one answer holds
const direct = () => st?.via === "timer";             // the timer's own page, not over the gate link
const server = () => direct() ? "the timer" : st || flying() ? "the dongle" : "the page's server";   // only a dongle flies a simulator
// Over the gate link the race is read a moment after the timer is heard: race is null until then. A base station that has
// just started answers "reading" meanwhile, and until the first answer the page does not know the race either: nothing can
// be set that would be lost. A timer too old to have a race (race_mode false) can only be updated, and that waits for none.
let reading = true;
let stale = false;   // the dongle answers, but reads the timer anew: what is here of it is from before
const online = () => reachable && !stale && !!st && !flying() && tieStep() !== "forgetting" && (direct() || !!st.link?.up);   // the timer can be reached now, and is not being forgotten: the link is another one's after that
// The 5.8 GHz receiver is stopped, so no pass is found. With no channel on it rests, which is no fault. Over the gate link older timers do not say.
// After two starts that failed the next one is safe mode: no scanning and no LoRa.
const unread = () => !direct() && ties?.state === "damaged";   // what was stored of the pair: nothing comes of it until it is forgotten
const safeMode = () => direct() && st.safe_mode === true;
const resting = () => online() && st.timer?.resting === true;   // on battery with nothing going on: the levels stand still
const receiverDown = () => safeMode() || !!st && (direct() ? !st.scanning : st.timer?.receiver_stopped === true) && (st.slots || []).some(s => s.on);
const timerNow = () => st?.timer?.now != null ? st.timer.now + (performance.now() - gotAt) : 0;
// Which start of which timer. Each timer numbers its own starts, in 16 bits, so two can have the same: a timer's id goes before
// its number. It is made here alone, for all that an answer tells (ofTimer), and laps, line-ups, seats and rounds are kept by it.
// The timer's own page is told no id, and neither is that of a timer that is not paired.
const STARTS = 65536, startOf = (id, n) => id && n ? parseInt(id, 16) * STARTS + n : n, startNo = b => b % STARTS, sameTimer = (a, b) => Math.floor(a / STARTS) === Math.floor(b / STARTS);
function ofTimer(s) {
  if (s.timer) s.timer.boot = startOf(s.timer_id, s.timer.boot);
  for (const p of s.passes || []) p.boot = startOf(s.timer_id, p.boot);
  return s;
}
const timerId = () => st?.timer_id || null;   // the one that this page shows, and whom a command is for
const boot = () => st?.timer?.boot || 0;
// What is kept for each start: {start: what}. Of each timer only the one it is at.
const keepStart = (all, b, what) => ({...Object.fromEntries(Object.entries(all).filter(([k]) => !sameTimer(+k, b)).slice(1 - STARTS_KEPT)), [b]: what});
const STARTS_KEPT = 9;   // as many timers as a dongle can have, and one from an older page
// Kept by an older page, by the start's number alone: it is this timer's if it is at that start.
function takeStart() {
  const b = boot(), n = startNo(b), of = k => k.startsWith(`${n}:`) ? `${b}${k.slice(`${n}`.length)}` : k; if (b === n || adopted === b) return;
  adopted = b; let had = false; for (const p of passes) if (p.boot === n) p.boot = b; flownOf = gapsOf = null;
  for (const k of ["flew", "session"]) if (prefs[k][n]) { const {[n]: was, ...rest} = prefs[k]; prefs[k] = {[b]: was, ...rest}; had = true; }
  if (had) savePrefs();
  const {[n]: was, ...rest} = keptPasses(); if (was) keepWrite(KEPT, JSON.stringify(keepStart(rest, b, joinPasses(rest[b] || [], was))));
  if (Object.keys(lineups).some(k => of(k) !== k)) { lineups = Object.fromEntries(Object.entries(lineups).map(([k, L]) => [of(k), L])); saveLineups(); }
  if (archived().some(d => of(d.key) !== d.key)) keepWrite(ARCHIVE, JSON.stringify(archived().map(d => ({...d, key: of(d.key)}))));
}
let adopted = null;
const raceState = () => st?.timer?.race || 0;   // 0 stopped, 1 waiting for the start, 2 running
// The start of the round the timer is at. Over the gate link `race` can tell of a new round before `start` and
// the round itself do; `start` is then still the last round's. So while the timer waits for a start, only one
// seen ahead of its clock counts, and until there is one the start is not known: Infinity, never "now".
let goAt = null, oldStart = null, startSeen = {boot: 0, race: 0, start: null};
function noteStart() {
  const race = raceState(), start = st.timer?.start ?? null, last = st.race?.state === "staged" ? st.race.rounds.at(-1)?.start : null;
  if (startSeen.boot !== boot()) { goAt = oldStart = null; startSeen = {boot: boot(), race: 0, start: null}; }
  if (race === 0) { goAt = null; oldStart = start; }
  if (race === 1) {
    if (startSeen.race === 2) { goAt = null; oldStart = startSeen.start; }
    for (const t of [start, last]) if (t != null && t !== oldStart && t > timerNow()) goAt = t;
  }
  startSeen = {boot: boot(), race, start};
}
function startNow() {
  const t = st.timer?.start;
  return goAt ?? (raceState() === 2 && t && t !== oldStart && !st.race?.rounds.some(r => r.end_ms != null && r.start === t) ? t : Infinity);
}
let wasOnline = null;

const READ_MS = 4000;   // a read that takes longer counts as no answer, so a silent timer does not still look online
const unheard = e => e.name === "TypeError" || e.message === "No answer";   // nothing came back: it can have been done even so
const TO_TIMER = ["/api/cmd", "/api/laps", "/api/splits", "/api/ota", "/api/goggles", "/api/time"];   // for one timer: named, so that the dongle never gives it to another
// The firmware says "base station" and "gate link" in what went wrong; the page has one word for each.
const inOurWords = text => /base station|gate link/i.test(text) ? text.replace(/"(error|why|refused|text)": ?"[^"]*"/g, x => x.replace(/base station/g, "dongle").replace(/gate link/g, "link")) : text;
async function api(path, body, signal) {
  const late = e => { throw /^(Timeout|Abort)Error$/.test(e.name) ? new Error("No answer") : e; };   // Safari calls its own time limit an abort
  if (typeof body === "string" && TO_TIMER.includes(path) && !/(^|&)timer=/.test(body) && timerId()) body += `${body && "&"}timer=${timerId()}`;
  const asked = Date.now(), r = await fetch(path, body === undefined ? {cache: "no-store", signal: AbortSignal.timeout(READ_MS)}
    : {method: "POST", body, signal, headers: {"Content-Type": "text/plain"}})
    .catch(late);
  const j = JSON.parse(inOurWords(await r.text().catch(late)));
  const own = path.startsWith("/api/state") && !path.includes("timer=");   // of the one in use
  if (own) { news = r.headers.get("X-News") || ""; askNow = r.headers.get("X-Ask") === "0"; }
  if (own) queueMicrotask(() => { syncKept(r.headers.get("X-Kept"), asked); syncSplits(r.headers.get("X-Splits"), asked); });   // once st has it
  if (j.other_timer) pokeRefresh();   // it was meant for another timer than the one in use now: this page has not seen the change yet
  if (!r.ok) throw Object.assign(new Error(j.sim ? SIM_ON : j.error || r.statusText), {status: r.status, reading: !!j.reading, refused: !!j.refused, sim: !!j.sim});
  return j;
}
// Given up after LOST_MS without an answer, so that nothing waits for it for ever; a race's command when the page says it
// failed (given). It can have reached the timer even so: what the timer then tells is what the page shows.
// of: the timer it is for, the one on the page unless it was begun before a change. What waits for the answer has ended if the
// page shows another timer by then: that one has not got it.
async function command(body, given, of = timerId()) {
  let j; try { j = await toTimer(body, of, given || AbortSignal.timeout(LOST_MS)); } catch (e) { if (!given?.aborted) toast(cap(e.message)); throw e; }
  if (of !== timerId()) throw Object.assign(new Error("Another timer is in use now"), {left: true});
  return j;
}
// Handed to the dongle for one timer, which need not be the one in use. Too much at once is tried again.
async function toTimer(body, of, signal) {
  for (let tries = 0; tries < 20; tries++) {
    try { return await api("/api/cmd", of ? `${body}&timer=${of}` : body, signal); }
    catch (e) { if (!/too many|busy/.test(e.message)) throw e; await new Promise(r => setTimeout(r, 300)); }
  }
  throw new Error("Busy: try again in a moment");
}
// What a base station that restarted has not read yet stands as the page last had it, for the same start of the timer.
function carry(s) {
  if (s.via !== "gate" || !st?.timer || s.timer_id !== st.timer_id) return s;
  if (!s.timer) s.timer = {...st.timer, now: timerNow()};
  if (s.timer.boot !== boot()) return s;
  if (s.timer.now == null) s.timer = {...st.timer, race: s.timer.race, now: timerNow()};
  for (const k of ["slots", "detect", "race"]) if (s[k] === null && (k !== "race" || s.race_mode !== false)) s[k] = st[k];
  return s;
}
// The page comes with the firmware. A tab left open over an update would go on with the old one, and call passes
// beside a tab with the new: after a restart of the server it takes the new page. (The update's own tab does that itself.)
const pageURL = performance.getEntriesByType("navigation")[0]?.name.split("#")[0] || "/";   // as it was opened, so the browser's copy is only checked
const pageTag = async () => (await fetch(pageURL, {cache: "no-cache", signal: AbortSignal.timeout(READ_MS)})).headers.get("ETag");
const openedTag = pageTag().catch(e => { console.warn(e); return null; });
async function checkPage(tries = 3) {
  if (stBusy) return;
  try { const was = await openedTag, now = await pageTag(); if (was && now && was !== now) location.reload(); }
  catch (e) { console.warn(e); if (tries > 1) setTimeout(checkPage, 5000, tries - 1); }
}
// The base station keeps a question for the state until there is something new, a quarter of a second at the most, and says
// with X-Ask: 0 that the page need not rest before the next. An older one, the timer itself and one with all its few places
// taken say nothing, and the page rests as it always did. A hidden tab takes a place only if it calls the laps.
let news = "", askNow = false;
const canWait = () => st && !direct() && (!document.hidden || prefs.callouts.on);
// A fault in the page itself is not a device that does not answer. Logged once, and said, for what comes after it was not done.
let fault = "";
function ownFault(e) { reachable = true; if (fault !== `${e}`) console.error(e); fault = `${e}`; }
async function refresh() {
  const readWas = reading, first = !st, older = st?.older_coming; let heard = false, sent = performance.now();
  try {
    let s = ofTimer(await api(`/api/state?since=${next}${canWait() ? `&wait=250&news=${news}` : ""}`)); heard = true;
    if (ties && s.timer_id !== undefined && s.timer_id !== ties.id) { await tiesNow(); if (s.timer_id !== ties.id) return; }   // of the timer before a change, or another page has just made one
    if (s.run !== run) {   // the server started again: its pass numbers start again too
      const was = run;
      run = s.run; lastN = 0;
      if (was !== null) { hist.forEach(h => h.length = 0); if (ties) await tiesNow(); restarted(); checkPage(); if (sim && !flying()) askSim(); gog = null; clockAt = -Infinity; if (stn && !stBusy) loadStation(); if (next > 0) { next = 0; heard = false; sent = performance.now(); s = ofTimer(await api("/api/state?since=0")); heard = true; if (ties && s.timer_id !== undefined && s.timer_id !== ties.id) return void (run = null, next = 0); } }
    }
    reachable = true; stale = false;
    const fresh = addPasses(s.passes.filter(p => p.n > lastN));   // a restarted base station numbers the passes the page already has anew
    lastN = Math.max(lastN, s.passes.at(-1)?.n || 0); behind = s.passes.length >= 32;
    if (s.slots) {   // changed from another phone: only what is edited here stays
      if (draft && slotsWas) draft = draft.map((d, i) => d.on === slotsWas[i].on && d.mhz === slotsWas[i].mhz ? {...s.slots[i]} : d);
      slotsWas = s.slots;
    }
    s = carry(s);
    next = s.next; st = s; gotAt = performance.now(); placeHears(sent); reading = !st.race && st.race_mode !== false;
    if (online()) record();
    noteSure();
    takeStart(); const back = noteRestart();
    recall();
    watchSession();
    noteStart(); noteDropped(); noteSystems();
    checkSent(true); if (raceSent && s.cmd?.waiting && ABOUT.race.test(s.cmd.waiting.what)) raceSent.at = performance.now();   // still tried
    if (arrange() && view === "settings") renderPilots();
    listen();
    noteRounds(); keepSession(); giveBackMins();
    if (performance.now() - clockAt > CLOCK_EVERY_MS && !updating()) giveTime();
    if (gog !== null) { syncGog(); if (gogShown() && performance.now() - gogAt > 2000) askGog(); } else if (performance.now() > gogWait) askGog();
    if (back || older && !st.older_coming) { if (view === "timing") renderTiming(); else if (view === "settings") renderRaceLocks(); }
    if (fresh.length) { announce(fresh); onPasses(); }
    syncRaceFlow(); sayResult(fresh); fault = "";
  } catch (e) { if (heard) ownFault(e); else if (e.sim) { reachable = true; simTold(); } else if (e.reading) { reachable = stale = true; reading = !st?.race; joinAt = performance.now(); } else if (!updating() || performance.now() - gotAt > (stBusy || fwChain?.beside || stn?.firmware?.waits ? ST_BACK_MS : 20000)) { reachable = false; if (sim?.on) sim.state = ""; } }   // one slow answer during an update is no loss, and the dongle is away for longer only when it starts its own new firmware
  if (startWait && performance.now() - startWait.at > START_WAIT_MS) dropStart("The timer took too long. Press Start again.");
  if (st && !heard) checkSent();   // what was sent ends, also when nothing answers any more
  if (raceSent && performance.now() - raceSent.at > RACE_SENT_MS) {   // sent, but the timer's state never changed
    raceSent.end.abort(); raceSent = null; toast(direct() ? "The timer did not act on it. Try again." : "The timer has not acted on it yet. Check the link.");
    if (view === "timing" && mode === "race") renderTiming();
  }
  checkRestart(); renderRestart();
  if (reading !== readWas && !first) { if (view === "timing") renderTiming(); else if (view === "settings") renderSettings(); }   // loop() draws the first answer
  if (online() !== wasOnline) { wasOnline = online(); if (view === "timing") { if (mode === "race") renderPanel(); else tickPractice(); } }   // Start/New session follow whether the timer can be reached
  if (view === "timing" && mode === "race" && $("panel")?.dataset.rx !== String(receiverDown())) renderPanel();
  renderLink(); renderBattery(); renderSaving(); tickClock();
}

// Passes in, each once and in the timer's order; gives back the new ones.
function addPasses(list) {
  if (!list.length) return list;
  const from = Math.min(...list.map(p => p.ms)), at = p => `${p.boot}:${p.seat}:${p.ms}`, have = new Set(passes.filter(p => p.ms >= from).map(at)), fresh = list.filter(p => !have.has(at(p)) && have.add(at(p)));
  if (!fresh.length) return fresh;
  const b = fresh.at(-1).boot, now = [...passes, ...fresh];
  const here = now.filter(p => p.boot === b).sort((x, y) => x.ms - y.ms), cut = here.length - PASSES_KEPT; if (cut > 0) { here.splice(0, cut); cutAt = b; }
  passes = [...now.filter(p => p.boot !== b).slice(-PASSES_MAX), ...here];
  gapsOf = flownOf = null; return fresh;
}
// The passes of one start of the timer from a time on. They stand together in the list, in the timer's order.
function passesFrom(ms, list = passes, b = boot()) {
  let to = list.length, at; while (to && list[to - 1].boot !== b) to--;
  for (at = to; at && list[at - 1].boot === b && list[at - 1].ms >= ms;) at--;
  return list.slice(at, to);
}
// Where passes are missing, as [from, to] on the timer's clock: it numbers them in a row, so a jump is some the
// server no longer had when this page asked. (The numbers over the gate link start again after 65535.)
let gapsOf = null;   // {boot, list}, until the passes change
function gaps(b) {
  if (gapsOf?.boot === b) return gapsOf.list;
  const mine = passes.filter(p => p.boot === b && p.id != null), from = (a, b) => a - b & 65535;   // how far on a is from b
  const last = mine.slice(-64).reduce((top, {id}) => from(id, top) < 32768 ? id : top, mine.at(-1)?.id), back = p => from(last, p.id);   // the last by its time can be told before another
  const list = []; let was = null;
  for (const p of mine.sort((x, y) => back(y) - back(x))) {
    if (was ? back(was) - back(p) > 1 : p.id !== 1) list.push([Math.min(was?.ms ?? 0, p.ms), Math.max(was?.ms ?? 0, p.ms)]);
    was = p;
  }
  gapsOf = {boot: b, list}; return list;
}
const isShort = (rd, b = boot()) => rd.short ?? gaps(b).some(([from, to]) => from < (rd.end_ms ?? Infinity) && to > rd.start);

