// ---------- earlier sessions ----------
// Those the timer has saved (GET /api/laps: every pass and round, from every start, the newest first) and those this browser
// kept, as one list: the laps from the timer, the names from here. They are history: never on the board, never called out.
const PAST_STEP = 6, PAST_APART = 3 * 3600000;   // so many are shown at a time; so long a silence ends a session
let past = {}, pastFor = null, pastBusy = false, pastAt = -Infinity, pastOpen = false, pastShow = PAST_STEP, pastSel = "", pastAsk = false, pastCut = null;   // past: {state: "ok", "none" or "broken", saved, recs, more}; pastCut: {area, at, sent}, cleared here up to that place, sent: the dongle has it
async function getSaved(before) {
  if (theirs()) return null;
  const of = timerId(), r = await fetch(`/api/laps${before == null ? "" : `?before=${before}`}`, {cache: "no-store", signal: AbortSignal.timeout(READ_MS)});
  if (r.status === 404 || r.status === 400) return null;   // older firmware
  if (!r.ok) throw Error(r.statusText);
  const got = await r.json(); if ((got.timer_id ?? null) !== of) throw Error("of another timer"); for (const x of got.laps || []) if (x.boot != null) x.boot = startOf(of, x.boot);
  const cut = got.saved?.clearing && pastCut?.area === got.saved.area ? pastCut.at : 0;
  if (cut && got.laps?.some(x => x.at <= cut)) { got.laps = got.laps.filter(x => x.at > cut); got.more = false; }   // the dongle gives them until the timer has heard it
  return got;
}
const pastRests = () => inRound() || flying() || !!ties?.aside;   // not read then
// Down to the sessions that are shown, a page at a time. What is known already is kept, unless something was missing in it.
async function readPast() {
  const who = pastFor, cut = pastCut, open = pastOpen, left = () => who !== pastFor || cut !== pastCut || pastRests();   // an answer from before a clearing says nothing of it
  pastBusy = true;
  try {
    let got = await getSaved(open ? 0 : null); if (left()) return;
    if (!got?.saved?.works) return void (past = {state: got ? "broken" : "none"});
    const same = past.saved?.area === got.saved.area, known = same && past.recs && !past.recs.some(x => x.gap) ? past.recs : [], lowest = l => l.findLast(x => x.at)?.at;
    if (past.saved?.clearing && !got.saved.clearing) toast("The laps saved on the timer are cleared");
    past = {state: "ok", saved: got.saved, recs: same && past.recs || [], more: same && !!past.more};
    if (!open) return;
    let top = got.laps, more = got.more;
    while (more && known.length && lowest(top) > known[0].at) { got = await getSaved(lowest(top)); if (left() || !got?.laps) return; top = top.concat(got.laps); more = got.more; }
    const low = lowest(top), i = known.findIndex(x => x.at < low);
    past = {...past, recs: i < 0 ? top : top.concat(known.slice(i)), more: i < 0 ? more : past.more};
    while (past.more && pastOpen && pastSessions().length < pastShow) {
      drawPast(); got = await getSaved(lowest(past.recs)); if (left() || !got?.laps) return;
      past = {...past, recs: past.recs.concat(got.laps), more: got.more && got.laps.length > 0};
    }
  } catch (e) { if (!past.state) past = {state: "broken"}; }   // else what was read stays, and it is asked again
  finally { pastBusy = false; pastAt = performance.now(); drawPast(); }
}
function tendPast() {
  const who = `${direct()}:${(direct() ? ties?.id : timerId()) || ""}`; if (who !== pastFor) { pastFor = who; past = {}; pastAt = -Infinity; pastSel = ""; pastAsk = false; drawPast(); }
  if (pastBusy || !$("past") || pastRests() || pastCut?.sent === false) return;
  const since = performance.now() - pastAt, wants = pastOpen && past.state === "ok" && past.more && pastSessions().length < pastShow;
  if (since > (past.saved?.clearing ? 2000 : !past.state || wants || pastOpen && !past.recs?.length && past.saved?.laps ? 1000 : pastOpen ? 60000 : 120000)) readPast();
}
// What the timer has saved, as sessions like those kept here (sessionData), the oldest first.
function savedSessions(recs, more) {
  const off = new Map(), order = new Map(), when = x => x.ms ?? x.start ?? x.end, race = session().rounds[0]?.start ?? Infinity;
  for (const x of recs) if (x.utc != null && !off.has(x.boot)) off.set(x.boot, x.utc - x.ms);   // the last date of a start is for all of it
  const list = recs.filter(x => x.boot != null && x.utc == null && x.cleared == null).reverse(); list.forEach(x => order.has(x.boot) || order.set(x.boot, order.size));
  list.sort((a, b) => order.get(a.boot) - order.get(b.boot) || when(a) - when(b));
  const out = []; let d = null, of = null, n = 0, lent = false;
  for (const x of list) {
    if (x.boot !== of) of = x.boot, d = null, n = 0, lent = false;
    if (x.lent != null) { lent = x.lent; d = null; continue; }
    if (of === boot() && (when(x) >= race || x.n != null && when(x) >= sessionFrom() && d?.rounds.at(-1)?.end_ms !== null)) continue;   // of the race or the practice that goes on
    if (x.end != null) { const r = d?.rounds.findLast(r => r.n === x.round); if (r) r.end_ms = d.last = x.end; continue; }
    if (!d || when(x) - d.last > PAST_APART || x.round <= (d.rounds.at(-1)?.n ?? 0))
      out.push(d = {key: `t${of}:${when(x)}`, boot: of, lent, utcOff: off.get(of) ?? null, rank: "laps", rounds: [], passes: [], seats: {}, cut: false, minLap: prefs.minLap, maxLap: prefs.maxLap});
    d.last = when(x);
    if (x.round) { d.rounds.push({n: x.round, final: x.final, end_by: x.end_by, laps: x.laps, mins: x.mins, holeshot: x.holeshot, min_lap_ms: x.min_lap_ms, start: x.start, end_ms: null}); continue; }
    if (x.n !== (n + 1) % 65536) { d.cut = true; const r = d.rounds.at(-1); if (r && (r.end_ms == null || r.end_ms >= x.ms)) r.short = true; }
    n = x.n; d.passes.push(packPass({...x, id: x.n})); d.seats[x.seat] = x.mhz;
  }
  for (const d of out) d.pilots = Object.entries(d.seats).map(([seat, mhz]) => ({seat: +seat, name: "", mhz, id: "", key: `s${seat}`}));
  return more ? out.slice(1) : out;   // the oldest one is not read to its beginning
}
// The same session, kept here too: its names, and what was discarded.
function withKept(d, had) {
  const at = x => `${x[0]}:${x[1]}`, seen = new Set(d.passes.map(at)), names = new Map(had.pilots.map(p => [p.seat, p])), by = new Map(had.rounds.map(r => [r.start, r]));
  const rounds = d.rounds.map(r => { const k = by.get(r.start); by.delete(r.start); return k ? {...r, end_ms: r.end_ms ?? k.end_ms, who: k.who, heat: k.heat, off: k.off} : r; });
  return {...d, ...(had.log && {log: had.log, names: had.names, stops: had.stops}), utcOff: d.utcOff ?? had.utcOff, rank: had.rank, out: {...d.out, ...had.out}, ok: {...d.ok, ...had.ok}, rounds: [...rounds, ...by.values()].sort((a, b) => a.start - b.start),
    passes: [...d.passes, ...had.passes.filter(x => !seen.has(at(x)))].sort((a, b) => a[1] - b[1]), pilots: [...had.pilots, ...d.pilots.filter(p => !names.has(p.seat))]};
}
const pastWhen = d => { const at = d.rounds[0]?.start ?? d.passes[0]?.[1]; return at != null && d.utcOff != null ? at + d.utcOff : d.saved ?? null; };   // null: nobody knows
let pastMade = {};
function pastSessions() {
  const own = earlier(), is = JSON.stringify([own.map(d => d.key), boot(), sessionFrom(), session().rounds[0]?.start, prefs.minLap, prefs.maxLap]);
  if (pastMade.is === is && pastMade.recs === past.recs && pastMade.more === past.more && pastMade.text === arch.text) return pastMade.list;
  const left = new Set(own), list = [];
  for (let d of savedSessions(past.recs || [], past.more)) {
    const starts = new Set(d.rounds.map(r => r.start)), at = new Set(d.passes.map(x => `${x[0]}:${x[1]}`));
    for (const had of own) if (left.has(had) && [d.boot, startNo(d.boot)].includes(+had.key.split(":")[0]) && (had.rounds.some(r => starts.has(r.start)) || had.passes.some(x => at.has(`${x[0]}:${x[1]}`)))) { left.delete(had); d = withKept(d, had); }
    const inside = ms => d.rounds.some((r, i) => ms >= r.start && ms <= (r.end_ms ?? d.rounds[i + 1]?.start ?? Infinity));
    if (d.rounds.length) d.loose = {...d, rounds: [], passes: d.passes.filter(x => !inside(x[1]))};
    if (d.rounds.some(r => !r.off) || practiceOf(d.rounds.length ? d.loose : d)) list.unshift(d);
  }
  for (const d of [...left].reverse()) {   // only here: among the others by its date
    const t = pastWhen(d), i = list.findIndex(x => pastWhen(x) != null && pastWhen(x) < t); list.splice(i < 0 ? past.more ? 0 : list.length : i, 0, d);
  }
  pastMade = {is, recs: past.recs, more: past.more, text: arch.text, list}; return list;
}
const anyPast = () => earlier().length > 0 || past.saved?.laps > 0 || !!past.saved?.clearing;
const pastWho = p => p.name || label(p.mhz);
const pastRows = d => d.rounds.length ? sessionView({rounds: d.rounds, format: {rank: d.rank}}, archCtx(d)).rows.filter(r => r.laps).map(r => ({p: r.p, n: r.laps, best: r.best}))
  : practiceOf(d).rows.filter(r => r.lapAt.length).map(r => ({p: r.p, n: r.lapAt.length, best: bestOf(r.lapAt.map(l => l.unsure ? 0 : l.ms))})).sort((a, b) => (a.best || 1e12) - (b.best || 1e12));
function pastItem(d) {
  const laps = n => `${n} lap${n === 1 ? "" : "s"}`, t = pastWhen(d), open = pastSel === d.key, rs = d.rounds.filter(r => !r.off).length, loose = d.rounds.length ? practiceOf(d.loose)?.laps : 0, first = rs && sessionView({rounds: d.rounds, format: {rank: d.rank}}, archCtx(d)).rows[0];
  const what = [d.rounds.length ? `${rs} round${rs === 1 ? "" : "s"}` : `${d.lent ? "A friend" : "Practice"}, ${laps(practiceOf(d).laps)}`, loose ? `${loose} other lap${loose === 1 ? "" : "s"}` : "", first?.pos ? `${esc(pastWho(first.p))} first` : ""].filter(Boolean).join(", ");
  const rows = open ? pastRows(d) : [], fast = bestOf(rows.map(r => r.best));
  return `<li><button class="pt-open" data-past="${esc(d.key)}" aria-expanded="${open}"><span>${t == null ? "Date unknown" : new Date(t).toLocaleString("en-GB", {dateStyle: "medium", timeStyle: "short"})}</span><span>${what}${d.cut ? `<em>some missing</em>` : ""}</span></button><button class="btn" data-arch="${esc(d.key)}" aria-label="Save as CSV">CSV</button>
    ${open ? `<ol>${rows.map(r => `<li>${chip(r.p.seat, r.p.mhz)}<b>${given(r.p) || UNKNOWN_CUT}</b><span class="t">${laps(r.n)}</span><span class="t ${r.best && r.best === fast ? "fast" : ""}">${sec(r.best)}</span></li>`).join("") || `<li><span>No laps timed</span></li>`}</ol>` : ""}</li>`;
}
function drawPast() {
  const el = $("past"); if (!el) return;
  if (!anyPast() && past.state !== "broken" || mode === "race" && roundSel !== "session" && session().rounds.length) return void morph(el, "");   // under a round they would be far from what they are
  const all = pastOpen ? pastSessions() : [], list = all.slice(0, pastShow), s = past.saved, rests = pastRests(), reads = pastOpen && !rests && past.state !== "none" && past.state !== "broken" && (!past.recs?.length && s?.laps && !s.clearing || past.more && all.length < pastShow);
  const notes = [past.state === "broken" && "The laps saved on the timer cannot be read.", s && !s.all && !s.clearing && !direct() && "Not all of the timer's laps are here.", s?.lost > 0 && "Some laps could not be saved on the timer.", rests && past.more && all.length < pastShow && "The rest is read after the round."].filter(Boolean);
  morph(el, `<details class="deep" id="archbox" ${pastOpen ? "open" : ""}><summary>Earlier sessions</summary>${!pastOpen ? "" : `<ul class="arch">${list.map(pastItem).join("")}</ul>${notes.map(x => `<p class="pt-note">${x}</p>`).join("")}
    ${pastAsk ? `<div class="pt-ask" role="alert"><p><b>Clear the laps saved on ${ties?.timers?.length > 1 && inUse() ? esc(tieName(inUse())) : "the timer"}?</b>${earlier().length ? "The sessions this browser has kept stay." : "They cannot be brought back."}</p><div><button class="btn danger" data-act="pastclear">Clear</button><button class="btn" data-act="pastkeep">Keep</button></div></div>`
      : `<div class="pt-foot">${reads ? `<span class="faint">Reading…</span>` : all.length > pastShow || past.more ? `<button class="btn" data-act="pastmore">Older</button>` : ""}${s?.clearing ? `<span class="faint">Clearing the timer's laps…</span>` : s?.laps ? `<button class="lnk" data-act="pastask">Clear the timer's laps</button>` : ""}</div>`}`}</details>`);
}
async function clearPast() {
  pastAsk = false; const newest = past.saved?.newest; if (newest == null) return drawPast();
  const of = direct() ? "" : pastFor.split(":")[1], cut = pastCut = {area: past.saved.area, at: newest, sent: false}; past = {...past, saved: {...past.saved, clearing: true}}; drawPast();
  try { await api("/api/laps", `clear=${newest}&area=${past.saved.area}${of && `&timer=${of}`}`, AbortSignal.timeout(LOST_MS)); cut.sent = true; past.recs = []; past.more = false; pastSel = ""; } catch (e) { pastCut = null; past.saved.clearing = false; toast(unheard(e) ? "No answer: the laps may still be there" : e.message); }
  pastAt = performance.now(); drawPast();
}
function newSession() {
  const S = session();
  raceCommand("cmd=session", {act: "session", prevSession: S.session, hadFinished: S.rounds.some(r => r.end_ms != null)});
}
// Race state transitions, start-tone timing, and voice announcements driven from one effective state.
let prevEff = null;
let stagedKey = "", goKey = "", finishKey = "", endedKey = "", stagedAt = 0;   // stagedAt: the start of the round in stagedKey
let autoWarnNext = null, startCueT = 0;
let calledHeat = null;   // the heat the ten-second call named: not named again at the start
const roundKeyOf = (S, rd) => rd ? `${boot()}:${S.session ?? 0}:${rd.n}` : "";
// The result is said once every pass of the round is read. After a dropout they come in parts, oldest first,
// and a word too early could name the wrong winner.
const PASSES_QUIET_MS = 1000;
let ending = null;   // {key, n, at: when the last pass of the round came}: over, and not said yet
function sayResult(fresh) {
  if (!ending) return;
  const S = session(), rd = S.rounds.find(r => r.n === ending.n), quiet = performance.now() - ending.at;
  if (busyState(S.state)) { ending = null; return; }   // the next one has begun
  if (rd?.end_ms == null || roundKeyOf(S, rd) !== ending.key) { if (quiet > LOST_MS) ending = null; return; }
  if (fresh.some(p => p.ms <= rd.end_ms)) { ending.at = performance.now(); return; }
  // Complete at once when the pass that ended it is here, or on the timer's own page; else when no more come.
  if (behind || !online() || !direct() && quiet < PASSES_QUIET_MS && !passes.some(p => p.boot === boot() && p.ms >= rd.end_ms)) return;
  ending = null;
  const done = roundView(rd), w = done.rows[0];
  if (mode !== "race") return;
  if (w?.n && roundOver(done)) {
    playFinishTone();
    const over = rd.final ? "Final finished" : "Race finished", clip = rd.final ? "final_finished" : "race_finished", alone = done.rows.filter(r => r.in).length < 2;
    if (prefs.callouts.on) { const who = calledAs(w.p); say(alone || !who ? over : `${over}. ${who} wins`, alone ? [clip] : [clip, w.p, "wins"]); }
  } else {
    playCancelTone();
    if (prefs.callouts.on) say("Race stopped", ["race_stopped"]);
  }
}
// Wake up right on the start, once it is known.
function cueStart(rd) {
  clearTimeout(startCueT);
  if (Number.isFinite(rd.start)) startCueT = setTimeout(() => { syncRaceFlow(); tickPanel(); }, Math.max(0, rd.start - timerNow()));
}
const START_LATE_MS = 1500;   // the start tone later than this would only mislead
function syncRaceFlow(announceNow = true) {
  const S = session(), cur = S.rounds.at(-1), key = roundKeyOf(S, cur);
  if (!st || S.reading) return;
  if (raceSent) {
    const lost = (st.cmd?.failed || 0) > raceSent.failed;
    const done = lost
      || (raceSent.act === "start" && busyState(S.state))
      || (raceSent.act === "abort" && !busyState(S.state) && S.state !== "waiting")
      || (raceSent.act === "stop" && !busyState(S.state))
      || (raceSent.act === "session" && S.session !== raceSent.prevSession);
    if (done) {
      const wasAct = raceSent.act;
      raceSent = null;
      if (lost && view === "timing" && mode === "race") {
        if (wasAct === "session" && roundSel === "session") renderSessionHead(); else renderPanel();
      }
    }
  }
  if (!prevEff) {   // first state after load: never announce history
    prevEff = {state: S.state, key, rd: cur};
    if (key) {
      if (S.state === "staged") {
        stagedKey = key; stagedAt = cur.start;
        cueStart(cur);
      } else if (S.state === "running") { stagedKey = goKey = key; }
      else if (S.state === "finishing") { stagedKey = goKey = finishKey = key; }
      else { stagedKey = goKey = finishKey = endedKey = key; }
    }
    return;
  }
  const was = prevEff.state, changed = was !== S.state || prevEff.key !== key;
  if (S.state !== "staged") idleAt = st.timer.now ?? 0;
  if (S.state === "waiting") cueAutoCall(S);
  if (S.state === "staged" && cur) {
    cueStart(cur);
    // Stopped just as it started, the timer takes the round back and gives its number to the next.
    if (stagedKey === key && Number.isFinite(cur.start) && Math.abs(cur.start - stagedAt) > 1500) stagedKey = goKey = finishKey = endedKey = "";
    if (key && stagedKey !== key && Number.isFinite(cur.start)) {
      stagedKey = key; stagedAt = cur.start;
      if (announceNow && mode === "race") callStaged(cur);
    }
  } else if (S.state === "running" && cur) {
    clearTimeout(startCueT);
    if (key && goKey !== key) {
      goKey = key;
      const late = timerNow() - cur.start;
      if (announceNow && mode === "race" && late > -START_LATE_MS && late < START_LATE_MS) {
        if (stagedKey === key) hush();   // nothing is said over the tone
        playStartTone();
      }
    }
  } else if (S.state === "finishing" && cur) {
    if (key && finishKey !== key) {
      finishKey = key;
      if (announceNow && mode === "race") {
        playTimeUpTone();
        if (prefs.callouts.on) say("Time is up, finish your lap", ["time_up"]);
      }
    }
  } else if (was === "staged" && S.state === "idle") {
    clearTimeout(startCueT);
    stagedKey = ""; goKey = ""; clearTimeout(startCallT);
    if (announceNow && mode === "race") {
      playCancelTone();
      if (prefs.callouts.on) say("Start cancelled", ["start_cancelled"], {interrupt: true});
    }
  } else if ((was === "running" || was === "finishing") && (S.state === "idle" || S.state === "waiting")) {
    clearTimeout(startCueT);
    const endKey = prevEff.key || key;
    if (endKey && endedKey !== endKey) {
      endedKey = endKey;
      if (announceNow) ending = {key: endKey, n: prevEff.rd?.n ?? cur?.n, at: performance.now()};
    }
  } else if (!busyState(S.state)) {
    clearTimeout(startCueT);
    if (was === "waiting" && S.state === "idle") {   // auto-start turned off, maybe after its call
      clearTimeout(startCallT);
      if (announceNow && mode === "race" && prefs.callouts.on && autoCalled && timerNow() - autoCalled.next < 3000) say("Start cancelled", ["start_cancelled"], {interrupt: true});
      autoCalled = null;
    }
  }
  const prevN = prevEff.rd?.n ?? 0;
  prevEff = {state: S.state, key, rd: cur};
  if (changed) {
    if (busyState(S.state) && (cur?.n ?? 0) !== prevN) roundSel = null;
    if (view === "timing" && mode === "race") renderTiming();
    else if (view === "settings") renderRaceLocks();
  }
}
// The timer started again and nobody asked it to, as when its power went: the round or the practice is gone from it. The
// page starts anew as well, and says where the laps are. True when it started again.
let seatedAt = null;   // the start that seatHere() was done for
let bootWas = null, backAt = -Infinity, restartAt = -Infinity;   // backAt: a restart that was waited for; restartAt: one that was not
const RESTART_SAY_MS = 600000;
function noteRestart() {
  const b = boot(), was = bootWas; if (!b) return false;
  bootWas = {boot: b, off: !!power()?.turning_off};
  if (!was || was.boot === b) return false;
  roundSel = sheetSeat = lapOpen = zoomed = ending = null; if (!sameTimer(was.boot, b)) return true;
  const asked = was.off || restarting || updating() || performance.now() - backAt < 20000;
  if (!asked && (lastSess?.race.rounds.length || passes.some(p => p.boot === was.boot))) restartAt = performance.now();
  return true;
}
// Seen on each answer: the time of day, a session to keep before a timer restart or a new session loses it, and format/error updates.
function watchSession() {
  utcOff = st?.timer?.utc != null ? st.timer.utc - st.timer.now : lastSess && lastSess.boot !== boot() ? null : utcOff;
  if (!listRead()) return;   // the rest sets the heat that is up: with the next answer
  if (lastSess && lastSess.boot !== boot()) {   // the timer restarted: its session is gone, this page still has it. Or it is another timer
    archiveSession(sessionData(lastSess.race, lastSess.boot, lastSess.pilots, lastSess.utcOff, practiceLast(lastSess)));
    const cut = sameTimer(lastSess.boot, boot()) && busyState(lastSess.state) && lineups[`${lastSess.boot}:${lastSess.race.session}`]?.r[lastSess.n]?.h;   // the heat that was up flies again
    if (Number.isInteger(cut) && prefs.heats[cut]) { prefs.heatNext = cut; savePrefs(); }
    lastSess = null;
    prevEff = null;
  }
  if (seatedAt !== boot()) { seatedAt = boot(); seatHere(); }
  const S = st?.race; if (!S) return;
  let newSess = false;
  if (lastSess && lastSess.race.session !== S.session) {   // the rounds were forgotten, from this phone or another
    const hadFinished = lastSess.race.rounds.some(r => r.end_ms != null);
    archiveSession(sessionData(lastSess.race, lastSess.boot, lastSess.pilots, lastSess.utcOff, lastSess.practice));
    newSess = true;
    roundSel = null;
    const kept = keptLineups(), key = `${boot()}:${S.session}`; if (kept) takeLineups(kept);
    if (!lineups[key]) { lineups[key] = {at: Date.now(), r: {}}; saveLineups(); if (!Object.entries(roundsTold).some(([k, r]) => r?.b === boot() && roundNo(k)[0] === S.session)) prefs.heatNext = 0; }   // else another page saw it first, and may be some heats on
    savePrefs();
    if (raceSent?.act === "session") {
      raceSent = null;
      toast(hadFinished ? "New session started (previous kept in this browser)" : "New session started");
    }
  }
  const n = S.rounds.at(-1)?.n ?? 0;
  const prevFk = lastSess?.fk;
  const fk = JSON.stringify(S.format) + JSON.stringify(st.timer.laprf ?? null) + (st.cmd?.error || "") + waitSay("race") + waitSay("seat");   // changed by another phone, LiveTime came or went, a command was lost or takes long
  lastSess = {boot: boot(), n, state: S.state, race: S, pilots: S.rounds.length ? racePilots() : flownPilots(), utcOff, fk, practice: practiceNow()};
  if (newSess || (prevFk && prevFk !== fk)) {
    if (view === "timing" && mode === "race") renderTiming();
    else if (view === "settings") renderRaceLocks();
  }
}

function onPasses() {
  if (view !== "timing") return;
  const S = session();
  if (mode === "race" && (raceState() === 2 || S.state === "running" || S.state === "finishing")) {
    if (!prefs.callouts.on || !prefs.callouts.chime) tone(1250, 60, .04);
  }
  if (mode === "practice") tickPractice();
  else { renderBoard(); if (sheetSeat != null) renderSheet(); if (!busyState(S.state)) renderPanel(); }   // the result beside: its passes may come after the round ends
}

