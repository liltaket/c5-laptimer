// ---------- the race session ----------
// The timer runs the race as a session of rounds under a format (st.race, the rules of race_logic.h),
// and the page ranks them by the same rules.
const RANKS = [["laps", "Laps"], ["best", "Best lap"], ["best3c", "3 in a row"], ["best3", "Best 3"]];
const AUTOS = [[0, "Off"], [30, "30 s"], [60, "1 min"], [120, "2 min"]];
const ARCHIVE = "c5races";            // finished sessions kept in this browser
const form = v => new URLSearchParams(Object.entries(v).map(([k, x]) => [k, typeof x === "boolean" ? +x : x]));
let fmtSent = null;                    // format fields sent and not reported back yet
let roundSel = null;                   // the round shown: null the latest, a round's n, or "session"
let finalLaps = 0;                     // the final's laps being chosen
let utcOff = null;                     // UTC ms minus the timer's ms, once the time of day is known
let lastSess = null;                   // {boot, race}: the session last seen, to keep it when the timer restarts
const busyState = s => s === "staged" || s === "running" || s === "finishing";
// The format while the timer's is not read yet: nothing of it is shown or sent.
const UNREAD = {end_by: "laps", laps: 3, mins: 2, holeshot: true, auto: 0, delay_min: 2, delay_max: 5, min_lap_ms: 0, rank: "laps"};
// Effective race session: blends the fast timer.race/timer.start signal into
// st.race so starts and start-tone transitions show without waiting for extra
// LoRa round-trips, and never exposes a busy state without a current round.
function session() {
  const rs = raceState(), now = timerNow(), ripe = rs === 1 && goAt != null && now >= goAt && raceSent?.act !== "abort";   // the page counts down by itself between the answers
  if (st?.race) {
    const R = {...st.race, rounds: [...olderRounds(), ...st.race.rounds]}, last = R.rounds.at(-1);
    if (rs > 0 && (!busyState(R.state) || !last || last.end_ms != null)) {
      const f = R.format, n = (last?.n || 0) + 1, ask = askedFor(n), isFinal = !!ask?.laps;
      const syn = {
        n, guess: !ask, final: isFinal, end_by: isFinal ? "laps" : f.end_by,
        laps: isFinal ? ask.laps : f.laps, mins: f.mins, holeshot: f.holeshot,
        min_lap_ms: f.min_lap_ms, start: startNow(), end_ms: null, pending: true,
      };
      return {...R, state: rs === 2 || ripe ? "running" : "staged", rounds: [...R.rounds, syn]};
    }
    if (R.state === "staged") {
      if (rs === 0) return {...R, state: "idle", rounds: R.rounds.slice(0, -1)};
      const start = goAt ?? (last.start === oldStart ? Infinity : last.start);   // R can still tell of a start since cancelled
      return {...R, state: rs === 2 || ripe ? "running" : "staged", rounds: start === last.start ? R.rounds : [...R.rounds.slice(0, -1), {...last, start, pending: true}]};
    }
    return R;
  }
  return {state: "idle", next: null, format: UNREAD, rounds: [], reading: true};
}
// The timer keeps the last 32 rounds of a session; those before them are the ones this browser kept, with who flew them.
let older = {is: "", list: []};
function olderRounds() {
  const n = st.race.rounds[0]?.n || 0, is = `${sessKey(st.race)}:${n}`;
  if (older.is !== is) older = {is, list: n > 1 ? (archived().find(d => d.key === sessKey(st.race))?.rounds || []).filter(r => r.n < n && r.end_ms != null) : []};
  return older.list;
}
// Rounds of the session that neither the timer nor this browser has, "1–3, 5", or "".
function lostRounds(S) {
  const have = new Set(S.rounds.map(r => r.n)), out = [];
  for (let n = 1; n < (S.rounds.at(-1)?.n || 0); n++) if (!have.has(n)) { if (out.at(-1)?.[1] === n - 1) out.at(-1)[1] = n; else out.push([n, n]); }
  return out.map(([a, b]) => a === b ? a : `${a}–${b}`).join(", ");
}
const lostSayRounds = S => { const l = lostRounds(S); return l && `Round${/\D/.test(l) ? "s" : ""} ${l} ${/\D/.test(l) ? "are" : "is"} not in this browser and not counted.`; };
function fmtNow() {
  const f = session().format;
  if (fmtSent && !fmtSent.unsent && Object.entries(fmtSent.v).every(([k, v]) => f[k] === v)) fmtSent = null;
  const m = prefs.lentMins, own = m && m.key === sessKey() && f.end_by === "mins" && f.mins === m.limit ? {mins: m.mins} : {};
  return {...f, ...own, ...(fmtSent?.v || {})};
}
// A round by laps, and every final, also ends at a limit: the timer has one number of minutes for that and for a timed
// round's time. This browser keeps the two apart, and sends the one that fits.
const LIMIT = 10;
const limitMins = () => prefs.race.limit || LIMIT;
const byLimit = rd => rd.end_by === "laps" && rd.end_ms != null && rd.end_ms >= rd.start + rd.mins * 60000;
// The limit is said while it is short: under ten minutes, or under a minute a lap.
const fmtSay = f => f.end_by === "laps" ? `first to ${f.laps} lap${f.laps > 1 ? "s" : ""}${f.mins < Math.max(LIMIT, f.laps) ? `, max ${f.mins} min` : ""}` : `${f.mins} minute${f.mins > 1 ? "s" : ""}`;
function setEnd(by) {
  const f = fmtNow(); if (by === f.end_by) return;
  if (f.end_by === "mins") { prefs.race.mins = f.mins; prefs.lentMins = null; savePrefs(); }
  setFormat({end_by: by, mins: by === "laps" ? limitMins() : prefs.race.mins});
}
const steppedMins = (was, el) => Math.min(30, Math.max(1, was + +el.dataset.d));
function setFormat(v) {   // sent shortly after the last change, so a few presses make one command
  fmtSent = {v: {...(fmtSent?.v || {}), ...v}, unsent: true};   // unsent: a value set back at once still goes out
  soon("format", 400, sendFormat);
  redrawRace();
}
function redrawRace() { if (view === "timing" && mode === "race") renderTiming(); else if (view === "settings") renderSettings(); }
async function sendFormat() {
  notSoon("format");
  const sent = fmtSent; if (!sent) return true;
  const drop = () => { if (fmtSent !== sent) return; fmtSent = null; redrawRace(); };
  sent.unsent = false;
  return sent.way = (async () => {
    try { await command(`cmd=format&${form(sent.v)}`); } catch (e) { drop(); return false; }
    return new Promise(end => watch("race", () => { fmtNow(); return fmtSent !== sent; }, good => { if (!good) drop(); end(good); }));
  })();
}
// What was changed goes to the timer before a start. True when the timer has it all.
async function formatIn() {
  while (fmtSent) if (!await (fmtSent.unsent ? sendFormat() : fmtSent.way)) return false;
  return true;
}
// A final in a timed format borrowed the minutes for its limit: the timed round's go back when it is over, or did not
// start within a minute. Not when someone has gone on since, or long after: then the timer's format is left as it is.
function giveBackMins(now) {
  const m = prefs.lentMins, S = session(); if (!m || S.reading || busyState(S.state)) return;
  const last = S.rounds.at(-1), n = last?.n || 0, age = Date.now() - m.at, flown = n === m.n && last.final, never = n === m.n - 1 && age < 600000;
  if (!now && never && age < 60000) return;
  prefs.lentMins = null; savePrefs();
  if ((flown || never) && m.key === sessKey() && S.format.end_by === "mins" && S.format.mins === m.limit) setFormat({mins: m.mins});
}
// One round by the timer's rules: who is in, their counted laps, and the order (most laps, then who got there first).
// One that is over is worked out again only when something it comes from is another: the passes, the line-ups, the names or the channels.
let madeViews = {of: [], by: new Map()};
function roundView(rd, ctx) {
  if (ctx || rd.end_ms == null) return makeView(rd, ctx);
  const of = [passes, passes.length, lineups, prefsWas, JSON.stringify(st?.slots?.map(s => [s.on, s.mhz])), boot()], key = JSON.stringify(rd); if (of.some((x, i) => x !== madeViews.of[i])) madeViews = {of, by: new Map()};
  return madeViews.by.get(key) || madeViews.by.set(key, makeView(rd)).get(key);
}
function makeView(rd, ctx = {passes, boot: boot(), now: timerNow(), out: takenOut(), ok: keptIn()}) {
  const end = rd.end_ms ?? ctx.now, all = ctx.pilots || racePilots(), who = ctx.pilots && !rd.who ? ctx.pilots : roundPilots(rd);
  // A channel nobody in the heat flies on shows only when it has passes.
  const guests = all.filter(p => !who.some(x => x.seat === p.seat)).map(p => ({...p, id: "", key: `s${p.seat}`, guest: true}));
  const seats = new Map([...who, ...guests].map(p => [p.seat, {p, in: false, done: false, laps: [], last: 0, first: 0, holeshotAt: null, doubt: false, out: []}]));
  for (const x of passesFrom(rd.start, ctx.passes, ctx.boot)) {
    if (x.ms > end) break;
    const s = seats.get(x.seat); if (!s || s.done) continue;
    const from = s.in ? s.last : rd.start, clockOnly = !s.in && rd.holeshot;
    if (ctx.out[passId(x)]) { s.out.push({at: x.ms, ms: x.ms - from}); continue; }
    if (!clockOnly && x.ms - from < rd.min_lap_ms) continue;
    const doubt = !!x.doubt && !ctx.ok[passId(x)];
    if (!s.in) { s.first = clockOnly ? x.ms : rd.start; if (clockOnly) s.holeshotAt = x.ms; }
    if (!clockOnly) s.laps.push({ms: x.ms - from, at: x.ms, doubt, unsure: doubt || s.doubt});
    s.in = true; s.last = x.ms; s.doubt = doubt; if (clockOnly) s.startDoubt = doubt;
    if (rd.end_by === "laps" ? s.laps.length >= rd.laps : x.ms >= rd.start + rd.mins * 60000) s.done = true;
  }
  const rows = [...seats.values()].filter(s => s.in || !s.p.guest).map(s => { const L = s.laps.map(l => l.ms), sure = s.laps.map(l => l.unsure ? 0 : l.ms);
    return {p: s.p, lapAt: s.laps, laps: L, sure, out: s.out, startDoubt: !!s.startDoubt, n: L.length, done: s.done, in: s.in, at: s.last, holeshotAt: s.holeshotAt, total: L.length ? s.last - s.first : 0,
      best: bestOf(sure), last: L.at(-1) || 0, avg: avgOf(L), best3: best3Of(sure)}; });
  rows.sort((a, b) => b.n - a.n || (a.n ? a.at - b.at : 0) || a.p.seat - b.p.seat);
  let fastest = 0; rows.forEach(x => { if (x.best && (!fastest || x.best < fastest)) fastest = x.best; });
  const lead = rows[0] || {n: 0};
  rows.forEach((x, i) => {
    x.pos = x.n ? i + 1 : 0; x.isFast = !!x.best && x.best === fastest;
    x.gap = !x.n ? "–" : i === 0 ? (x.done ? (rd.end_ms != null ? "Winner" : "Finished") : "Leader") : x.n < lead.n ? `+${lead.n - x.n} lap${lead.n - x.n > 1 ? "s" : ""}` : `+${((x.at - lead.at) / 1000).toFixed(2)}`;
  });
  return {rd, rows, lead};
}
// The round on the board: the one picked, or the latest; before any round, the pilots with nothing yet.
function shownRound(S = session()) {
  return roundSel === "session" ? null : S.rounds.find(r => r.n === roundSel) || S.rounds.at(-1) || null;
}
function raceView() {
  const rd = shownRound();
  if (rd) return roundView(rd);
  const f = fmtNow();
  return roundView({n: 0, final: false, end_by: f.end_by, laps: f.laps, mins: f.mins, holeshot: f.holeshot, min_lap_ms: f.min_lap_ms, start: Infinity, end_ms: null});
}
// The session over its finished qualifying rounds, ranked the format's way.
function sessionView(S = {...session(), format: fmtNow()}, ctx) {
  const qs = S.rounds.filter(r => !r.final && r.end_ms != null && !(ctx ? r.off : discarded(r))), rank = S.format.rank;
  const by = new Map();   // by pilot, whatever heat or channel they flew
  for (const rd of qs) for (const r of roundView(rd, ctx).rows) {
    if (!r.in) continue;
    const a = by.get(r.p.key) || by.set(r.p.key, {rounds: 0, top: null, laps: 0, sure: [], best3c: 0}).get(r.p.key);
    a.p = r.p;
    a.rounds++; a.laps += r.n; a.sure.push(...r.sure.filter(Boolean));
    if (!a.top || r.n > a.top.n || (r.n === a.top.n && r.total < a.top.total)) a.top = {n: r.n, total: r.total};
    if (r.best3 && (!a.best3c || r.best3 < a.best3c)) a.best3c = r.best3;
  }
  for (const p of ctx ? S.rounds.some(r => r.who) ? [] : ctx.pilots : everyone()) if (by.has(p.key)) by.get(p.key).p = p; else by.set(p.key, {p, rounds: 0, top: null, laps: 0, sure: [], best3c: 0});
  const rows = [...by.values()].map(a => {
    const best = bestOf(a.sure), best3 = fast3(a.sure);
    const val = rank === "laps" ? (a.top?.n ? a.top : null) : rank === "best" ? best || null : rank === "best3c" ? a.best3c || null : best3 || null;
    return {p: a.p, rounds: a.rounds, best, laps: a.laps, val};
  });
  const key = r => r.val == null ? [1, 0, 0] : rank === "laps" ? [0, -r.val.n, r.val.total] : [0, r.val, 0];
  rows.sort((a, b) => { const x = key(a), y = key(b); return x[0] - y[0] || x[1] - y[1] || x[2] - y[2] || a.p.seat - b.p.seat; });
  const lead = rows[0];
  rows.forEach((r, i) => {
    r.pos = r.val != null ? i + 1 : 0;
    r.say = r.val == null ? "–" : rank === "laps" ? `${r.val.n} lap${r.val.n > 1 ? "s" : ""}, ${mmss(r.val.total)}` : sec(r.val);
    r.gap = r.val == null ? "–" : i === 0 ? "Leader" : rank === "laps" ? (r.val.n < lead.val.n ? `+${lead.val.n - r.val.n} lap${lead.val.n - r.val.n > 1 ? "s" : ""}` : `+${((r.val.total - lead.val.total) / 1000).toFixed(2)}`)
      : `+${((r.val - lead.val) / 1000).toFixed(2)}`;
  });
  return {rows, rank, rounds: qs.length};
}
function raceCommand(body, meta = {}) {
  unlockAudio();
  const sent = raceSent = {at: performance.now(), failed: st?.cmd?.failed || 0, end: new AbortController(), ...meta};
  if (meta.act === "session") { if (view === "timing" && mode === "race" && roundSel === "session") renderSessionHead(); }
  else renderPanel();
  command(body, sent.end.signal).then(() => pokeRefresh(), () => {
    if (raceSent !== sent) return;
    raceSent = null;
    if (view === "timing" && mode === "race") { if (meta.act === "session" && roundSel === "session") renderSessionHead(); else renderPanel(); }
  });   // command() shows why
}
// Start was pressed and has not gone out: called off, or too late to be a surprise.
const START_WAIT_MS = 20000;
function dropStart(say) { startWait = null; if (say) toast(say, {ms: 6000}); if (view === "timing" && mode === "race") renderTiming(); }
async function startRace(final) {
  if (startWait || inRound()) return;
  unlockAudio(); roundSel = null; racePop = null; moving = null;
  giveBackMins(true);
  const f = fmtNow(), limit = limitMins();
  if (final && f.end_by === "mins" && f.mins !== limit) {
    prefs.lentMins = {key: sessKey(), n: (session().rounds.at(-1)?.n || 0) + 1, at: Date.now(), mins: f.mins, limit}; savePrefs();
    setFormat({mins: limit});
  }
  const seats = jobsFor(raceNeeds()).length;
  const wait = startWait = {at: performance.now(), say: seats ? "Setting channels" : "Starting"}, show = () => { if (startWait === wait && view === "timing" && mode === "race") renderTiming(); };
  if (fmtSent || seats) show(); else setTimeout(show, 300);   // or behind a change made before
  let good = false;
  try { good = await formatIn() && await toRace(); } catch (e) { console.error(e); }   // the format and the race's channels first: the start does not go out before the timer has them
  if (startWait !== wait) return;
  if (!good || mode !== "race" || inRound() || !online() || !raceNeeds().length) return dropStart();
  startWait = null;   // drawn when the start is sent, so that the button does not say Start in between
  planRound(final);
  const ms = planStartCall(final, fmtNow()), delay = ms != null ? `&delay=${ms}` : "";   // no call: the timer draws
  // Not carried out after the page has given it up: the last moment for it, on the timer's clock, which wraps at 2^32.
  const by = st.timer.now != null ? `&by=${Math.round(timerNow() + RACE_SENT_MS) % 2 ** 32}` : "";
  raceCommand(`cmd=start${final ? `&final=1&laps=${finalLaps}` : ""}${delay}${by}`, {act: "start"});
  if (view === "timing") renderTiming();
}
function stopRace(act = "stop") {
  if (startWait) { dropStart(); if (!inRound()) return; }   // a round that someone else started meanwhile is stopped as well
  // It names its round, so that one held up on its way spares the next; not one the timer has not told of yet, nor a countdown.
  const S = session(), cur = S.rounds.at(-1);
  raceCommand(`cmd=stop${busyState(S.state) && cur && !cur.pending ? `&start=${cur.start}` : ""}`, {act});
}
// The session as it stands, for a CSV and the archive: its rounds, its passes and who flew. Of Practice also who had which
// channel when, with their names, and when it was stopped.
const practiceNow = () => ({log: flewLog(), stops: stops(), out: takenOut(), ok: keptIn()});
// The same of a start that has ended: as it is kept, or as it was at the last answer if another tab has put the next one in its place.
const practiceLast = ({boot, practice: was}) => ({log: prefs.flew[boot] || was.log, stops: prefs.session[boot]?.stops || was.stops, out: prefs.session[boot]?.out || was.out, ok: prefs.session[boot]?.ok || was.ok});
// Of Practice: whoever has a channel that is on, and the channels that somebody flew on before they were turned off.
const flownPilots = () => { const on = new Set(seatsOn()), flew = new Set(passes.filter(p => p.boot === boot()).map(p => p.seat)); return slotsNow().flatMap((_, i) => on.has(i) || flew.has(i) ? [seatPilot(i)] : []); };
function sessionData(S = session(), b = boot(), ps = S.rounds.length ? racePilots() : flownPilots(), utc = utcOff, P = practiceNow()) {
  const first = S.rounds[0]?.start ?? 0, L = lineups[sessKey(S, b)]?.r || {}, off = lineups[sessKey(S, b)]?.off || {};
  return {key: `${b}:${S.session}`, saved: Date.now(), utcOff: utc, rank: S.format.rank, rounds: S.rounds.filter(r => !r.pending).map(r => ({...r, off: undefined, ...(L[r.n] ? {who: L[r.n].s, heat: L[r.n].l} : {}), ...(off[r.n] ?? r.off ? {off: true} : {}), short: isShort(r, b)})),
    pilots: ps.map(p => ({seat: p.seat, name: p.name, mhz: p.mhz, id: p.id, key: p.key})),
    passes: passes.filter(x => x.boot === b && x.ms >= first).map(packPass), ...P, names: Object.fromEntries(P.log.flatMap(([, , id]) => profile(id) ? [[id, nameOf(id)]] : [])), minLap: prefs.minLap, maxLap: prefs.maxLap};
}
// Kept in this browser. A copy kept before is added to, never cut: it can hold passes and rounds this page came too late for.
function archiveSession(data) {
  const old = archived(), had = old.find(d => d.key === data.key);
  if (!had && !(data.rounds.some(r => r.end_ms != null && !r.off) || data.passes.length)) return;
  if (had) {
    const by = new Map(data.rounds.map(r => [r.n, r])), at = x => `${x[0]}:${x[1]}`, seen = new Set(data.passes.map(at));
    for (const r of had.rounds) {
      const now = by.get(r.n);
      if (!now) { if (r.end_ms != null) by.set(r.n, r); }   // the timer keeps the last 32 rounds
      else if (now.start === r.start) by.set(r.n, {...(r.who ? {who: r.who, heat: r.heat} : {}), ...now, end_ms: now.end_ms ?? r.end_ms, short: now.short && (r.end_ms == null || !!r.short)});
    }
    data = {...data, pilots: [...data.pilots, ...data.rounds.length ? [] : had.pilots.filter(p => !data.pilots.some(x => x.seat === p.seat))], utcOff: data.utcOff ?? had.utcOff, out: data.out ?? had.out, ok: data.ok ?? had.ok, log: joinFlew(had.log || [], data.log), names: {...had.names, ...data.names}, stops: data.stops.length < had.stops?.length ? had.stops : data.stops, rounds: [...by.values()].sort((a, b) => a.n - b.n), passes: [...data.passes, ...had.passes.filter(x => !seen.has(at(x)))].sort((a, b) => a[1] - b[1])};
    if (alike({...data, saved: 0}, {...had, saved: 0})) return;
  }
  let n = 0;   // a practice takes no more than three of the places
  let room = ARCHIVE_MOST; const texts = [data, ...old.filter(d => d !== had)].filter(d => d.rounds.length || ++n <= 3).slice(0, 20).map(d => JSON.stringify(d)).filter((t, i) => (room -= t.length) >= 0 || !i);
  keepWrite(ARCHIVE, `[${texts.join()}]`);
  older.is = "";
}
let arch = {text: "", list: []};
function archived() {
  const text = keepRead(ARCHIVE) || "[]";
  if (text !== arch.text) arch = {text, list: keepJson(ARCHIVE, []).filter(d => typeof d?.key === "string" && [d.rounds, d.passes, d.pilots].every(Array.isArray) && [...d.rounds, ...d.pilots].every(isObj)).map(d => ({...d, passes: d.passes.filter(isKeptPass)}))};
  return arch.list;
}
// The session that goes on is kept too, but it is not earlier. A round that a restart of the timer cut short counts if
// someone flew in it, and so does a practice.
const earlier = () => archived().filter(d => d.key !== sessKey() && (d.rounds.length ? d.rounds.some(r => !r.off && (r.end_ms != null || d.passes.some(x => x[1] >= r.start))) : practiceOf(d)));
// A practice kept without rounds, as one long round: {rd, laps}, or null when nobody flew a lap. Longer than the maximum lap is a landing.
const practices = new WeakMap();
function practiceOf(d) {
  if (!d) return null;
  if (practices.has(d)) return practices.get(d);
  const by = countLaps(d.passes.map(openPass), {cuts: d.stops || [], out: d.out || {}, ok: d.ok || {}, min: d.minLap || 0, max: d.maxLap || Infinity}, x => d.log ? satBy(x, d.log) : "");   // log: not kept by an older page
  const rows = [...by].map(([key, at]) => {
    const {seat} = at.at(-1) || {}, had = d.pilots.find(p => p.seat === seat), mhz = had?.mhz, mine = key === `s${seat}`;
    return {p: {seat, mhz, id: "", name: "", ...(mine ? d.log ? {name: label(mhz)} : had : {id: key, name: d.names?.[key] || nameOf(key) || label(mhz)}), key}, lapAt: at.flatMap(x => x.lap ? {ms: x.lap, at: x.ms, unsure: x.unsure} : [])};
  }).filter(r => r.p.seat != null).sort((a, b) => b.lapAt.length - a.lapAt.length || a.p.seat - b.p.seat), laps = rows.reduce((n, r) => n + r.lapAt.length, 0);
  practices.set(d, laps ? {rd: {n: 0, final: false}, rows, laps} : null); return practices.get(d);
}
// The session is kept as soon as a round has finished, and again when a late pass, a discarded round or a ranking changes it.
let keptAs = "";
const KEPT = "c5passes";   // {start: list}: each timer's passes since it started, as the page was left, for Practice after a reload
const KEPT_MOST = 1500000, ARCHIVE_MOST = 2500000;   // characters: a browser keeps some five million for a page
const isKeptPass = x => Array.isArray(x) && Number.isFinite(x[0]) && Number.isFinite(x[1]);   // [seat, ms, id], and a 1 after them for one that the timer doubts
const packPass = p => p.doubt ? [p.seat, p.ms, p.id, 1] : [p.seat, p.ms, p.id], openPass = ([seat, ms, id, doubt]) => ({seat, ms, id, doubt});
function keptPasses() {   // an older page kept one start's: {boot, list}
  const all = keepJson(KEPT, {}), was = Array.isArray(all.list) ? {[all.boot]: all.list} : all;
  return Object.fromEntries(Object.entries(was).filter(([, l]) => Array.isArray(l)).map(([k, l]) => [k, l.filter(isKeptPass)]));
}
function joinPasses(a, b = []) {
  const have = new Set(a.map(([s, ms]) => `${s}:${ms}`)); return [...a, ...b.filter(([s, ms]) => !have.has(`${s}:${ms}`))].sort((x, y) => x[1] - y[1]).slice(-PASSES_KEPT);
}
function keepSession(leaving) {
  if (leaving && boot()) {
    let all = keptPasses(); const b0 = boot();
    const had = all;
    for (const b of new Set([...passes.map(p => p.boot).filter(b => b !== b0), b0])) {   // those of the timers used before it, too: of each the last start
      const list = joinPasses(passes.filter(p => p.boot === b).map(packPass), had[b]);   // another tab may have more
      if (list.length) all = keepStart(all, b, list);
    }
    for (const k of Object.keys(all)) if (+k !== b0 && JSON.stringify(all).length > KEPT_MOST) delete all[k];   // the oldest first
    keepWrite(KEPT, JSON.stringify(all));
  }
  const S = session(); if (!st?.race || !S.rounds.length || behind && !leaving) return;
  const last = S.rounds.findLast(r => r.end_ms != null), first = S.rounds[0].start;
  if (!last && !leaving) return;
  const is = leaving ? "" : JSON.stringify([sessKey(), S.format.rank, S.rounds.map(r => r.end_ms), lineups[sessKey()], practiceIs().out, practiceIs().ok, utcOff != null, passesFrom(first).filter(p => p.ms <= last.end_ms).length]);
  if (is && is === keptAs) return;
  keptAs = is; archiveSession(sessionData());
}
addEventListener("pagehide", () => { if (st) keepSession(true); });
document.addEventListener("visibilitychange", () => { if (document.hidden && st) keepSession(true); });   // a phone may end a hidden page without a word
// After a reload: the passes since the timer started that this browser kept, for the timer no longer has them all.
let recalled = "";
function recall() {
  const key = boot() && sessKey(); if (!key || key === recalled) return;
  recalled = key;
  if (addPasses([...keptPasses()[boot()] || [], ...archived().find(d => d.key === key)?.passes || []].map(x => ({...openPass(x), boot: boot(), peak: 0}))).length && view === "timing") renderTiming();
}
const archCtx = d => ({passes: d.passes.map(x => ({...openPass(x), boot: 0})), out: d.out || {}, ok: d.ok || {}, pilots: d.pilots.map(p => ({key: `s${p.seat}`, ...p})), boot: 0, now: Infinity});
// Every counted lap of a session, with UTC when the GPS gave the time.
function sessionCsv(d) {
  const ctx = archCtx(d);
  const q = v => /[",\n]/.test(v) ? `"${String(v).replace(/"/g, '""')}"` : v;
  const lines = ["round,final,pilot,channel,lap,lap_s,pass_utc,pass_timer_ms,heat,passes_missing,doubted"];
  const views = d.rounds.length ? d.rounds.filter(rd => !rd.off).map(rd => roundView(rd, ctx)) : [];
  views.push(...[practiceOf(d.rounds.length ? d.loose : d)].filter(Boolean));
  for (const {rd, rows} of views) for (const r of rows) r.lapAt.forEach((l, i) => lines.push([rd.n || "practice", rd.final ? 1 : 0, q(r.p.mhz || r.p.id ? r.p.name : `Channel ${r.p.seat + 1}`), r.p.mhz ? label(r.p.mhz) : "", i + 1,
    (l.ms / 1000).toFixed(3), d.utcOff != null ? new Date(l.at + d.utcOff).toISOString() : "", l.at, rd.heat || "", rd.short ? 1 : 0, l.unsure ? 1 : 0].join(",")));
  return "\ufeff" + lines.join("\n") + "\n";   // the mark tells Excel that names are in UTF-8
}
function download(name, text) {
  const a = Object.assign(document.createElement("a"), {href: URL.createObjectURL(new Blob([text], {type: "text/csv"})), download: name});
  document.body.appendChild(a); a.click(); a.remove(); setTimeout(() => URL.revokeObjectURL(a.href), 1000);
}
const csvName = d => { const t = pastWhen(d); return `${d.rounds.length ? "race" : "practice"}-${t == null ? `undated-${startNo(d.boot)}` : new Date(t).toISOString().slice(0, d.utcOff == null ? 10 : 16).replace(/[:T]/g, "-")}.csv`; };
