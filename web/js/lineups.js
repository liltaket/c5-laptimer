// ---------- who flies where ----------
const seatPilot = (seat, mhz = slotsNow()[seat].mhz) => ({seat, on: !!slotsNow()[seat].on, mhz, name: nameOf(prefs.seated[seat]) || label(mhz), id: prefs.seated[seat], key: prefs.seated[seat] || `s${seat}`});
// In Practice: everyone with a channel, also when the timer has it off, and those heard without a name.
const practicePilots = () => { const seats = practiceSeats(), f = mhzFor(seats); return seats.map(i => seatPilot(i, f[i])); };
// The race's channels that are off while auto-start or a round runs: they stay off until someone presses Start.
const missing = () => { const s = session().state; return busyState(s) || s === "waiting" ? raceNeeds().filter(i => !slotsNow()[i].on) : []; };
// The line-up of a heat, as a round keeps it: those the timer hears.
function heatWho(h) {
  const all = raceNeeds(), f = mhzFor(all), deaf = missing(), seats = all.filter(i => !deaf.includes(i)), nobody = !placed().length, who = {};
  for (const s of seats) {
    const id = prefs.heats?.[h]?.[s];
    if (id) who[s] = {id, name: nameOf(id), mhz: f[s]};
    else if (!heatsOn() && !prefs.seated[s] && (nobody || heardNow(s))) who[s] = {id: "", name: label(f[s]), mhz: f[s]};
  }
  return who;
}
// The channels that are on now, by who flies there in a race: with heats that is no one person.
function racePilots() {
  const who = heatsOn() ? {} : heatWho(0), named = new Set(Object.values(who).map(p => p.id));
  return seatsOn().filter(ours).map(seat => { const p = seatPilot(seat); return who[seat] ? {...p, ...who[seat], key: who[seat].id || `s${seat}`} : heatsOn() || named.has(p.id) ? {...p, id: "", name: label(p.mhz), key: `s${seat}`} : p; });
}
// Who is on each channel, for the signals and the panel. With heats: whoever flies now or next, once the timer has the race's channels.
function pilots() {
  if (mode !== "race" || heatsOn() && !prefs.raced && !inRound()) return seatsOn().map(i => seatPilot(i));
  const S = session(), up = heatsOn() && ((busyState(S.state) && lineupOf(S.rounds.at(-1))?.s) || heatWho(prefs.heatNext));
  return up ? racePilots().map(p => up[p.seat] ? {...p, id: up[p.seat].id, name: up[p.seat].name} : p) : racePilots();
}
// The final with heats: the best of the session, as many as there are channels. Each keeps their channel, or gets a free one.
function finalWho() {
  if (!heatsOn()) return heatWho(0);
  const on = raceNeeds(), f = mhzFor(on), best = sessionView().rows.filter(r => r.pos && placeOf(r.p.id)).slice(0, on.length), who = {}, late = [];
  const put = (r, s, more) => who[s] = {id: r.p.id, name: nameOf(r.p.id), mhz: f[s], ...more};
  for (const r of best) { const s = placeOf(r.p.id)?.s; if (s != null && !who[s]) put(r, s); else late.push(r); }
  for (const r of late) put(r, on.find(k => !who[k]), {moved: true});
  return who;
}
// Whose pass this is: in a round its line-up's, else whoever had the channel by then. "" for nobody known.
function flownBy(x, rounds) {
  const rd = rounds.find(r => x.ms >= r.start && x.ms <= r.end); if (rd?.s[x.seat]) return rd.s[x.seat].id;
  return satBy(x, flewLog());
}
function satBy(x, log) {
  let who = "", race = 0;
  for (const [at, seat, id] of log) if (at <= x.ms) { if (seat === x.seat) who = id; else if (seat < 0) race = id; }
  return race ? "" : who;
}
function flownRounds() {   // for flownBy()
  const S = session(), live = busyState(S.state) ? S.rounds.at(-1)?.n : null;
  return Object.entries(lineups).filter(([k]) => k.startsWith(`${boot()}:`)).flatMap(([k, L]) => Object.entries(L.r).flatMap(([n, r]) => r.end != null ? [r] : k === sessKey(S) && +n === live ? [{...r, end: Infinity}] : []));
}
// Everyone's passes in this practice session, by pilot: [{seat, ms, lap, part}]. A pass closer than the minimum lap to the
// one before is dropped. lap is 0 for the start of a run: a gap longer than the maximum lap is a landing or a crash.
// A pass while the session is stopped is nobody's, and the next one starts a run. part: how many stops and resumes came before.
// One taken out by hand is left out, and stands in the pilot's list.out. doubt: the timer is not sure of the pass and nobody has
// kept it; unsure: a lap that ends or begins with such a one, so its time may be wrong.
function flown(out = takenOut()) {
  const from = sessionFrom(), cuts = stops(), is = [boot(), from, passes.length, passes.at(-1)?.ms, prefs.minLap, prefs.maxLap, listens() && st.air.heard.map(h => `${h.mhz}@${h.since}`), listens() && slotsNow().map((_, i) => +!!hereNow(i)).join(""), ...Object.keys(out), "", ...Object.keys(keptIn())].join();
  if (flownOf?.is === is) return flownOf.by;
  const rounds = flownRounds(), stray = strays(rounds);
  const by = countLaps(passesFrom(from).filter(x => !stray.has(x)), {cuts, out, ok: keptIn(), min: prefs.minLap, max: prefs.maxLap}, x => flownBy(x, rounds));
  flownOf = {is, by, stray: new Set([...stray].map(passId))}; return by;
}
function countLaps(list, {cuts, out, ok, min, max}, owner) {   // the same for the practice that goes on and for one that is kept
  const by = new Map(), some = Object.keys(out).length > 0; let part = 0;
  for (const x of list) {
    while (cuts[part] <= x.ms) ++part;
    if (part % 2) continue;
    const key = owner(x) || `s${x.seat}`, list = by.get(key) || by.set(key, []).get(key), last = list.at(-1), gap = last?.seat === x.seat && last.part === part ? x.ms - last.ms : null, lap = gap != null && gap <= max ? gap : 0, doubt = !!x.doubt && !ok[passId(x)];
    if (some && out[passId(x)]) { (list.out ||= []).push({seat: x.seat, ms: x.ms, lap}); continue; }
    if (gap != null && gap < min) continue;
    list.push({seat: x.seat, ms: x.ms, part, lap, doubt, unsure: !!lap && (doubt || last.doubt)});
  }
  return by;
}
const isStray = x => (flown(), flownOf.stray.has(passId(x)));
const sessKey = (S = session(), b = boot()) => `${b}:${S.session ?? "local"}`;
const lineupOf = rd => rd ? rd.who ? {s: rd.who, l: rd.heat} : lineups[sessKey()]?.r[rd.n] : null;
// A round discarded here, such as a false start: left out of the session, the final and the CSV.
const discarded = rd => !!(lineups[sessKey()]?.off?.[rd?.n] ?? rd?.off);
function discardRound(n, off) {
  const S = session(), key = sessKey(S), L = lineups[key] ||= {at: Date.now(), r: {}}, h = L.r[n]?.h;
  L.off = {...L.off, [n]: off}; const told = roundsTold[roundKey(S.session ?? 0, n)]; if (told) told.off = off;   // what another page told before does not take it back
  if (h != null && S.rounds.at(-1)?.n === n) prefs.heatNext = off ? h : nextHeat(h);   // flown again, or done after all
  saveLineups(); savePrefs(); renderTiming();
}
const whoList = who => Object.entries(who).map(([seat, p]) => ({...p, name: nameOf(p.id) || p.name, seat: +seat, on: true, key: p.id || `s${seat}`}));
// Who flew a round. With heats, one this page has no line-up for goes by its channels: it never guesses.
function roundPilots(rd) {
  const L = lineupOf(rd);
  return L ? whoList(L.s) : rd?.n && !rd.guess && heatsOn() ? racePilots() : whoList(heatWho(rd?.n && !rd.guess ? 0 : prefs.heatNext));   // before the first round, or one is just about to start: who is up
}
// Everyone in today's race, with their heat.
const everyone = () => prefs.heats.flatMap((x, h) => whoList(heatWho(h)).map(p => heatsOn() ? {...p, l: heatName(h)} : p));

// Called on every answer: a round that has started gets its line-up, and the next heat is up.
function takeLineups(kept) { lineups = merge(lineupsWas, lineups, kept); lineupsWas = copy(kept); flownOf = null; }
function saveLineups() {
  if (alike(lineups, lineupsWas)) return;
  flownOf = null;
  const kept = keptLineups(); if (kept) takeLineups(kept);
  const keep = Object.entries(lineups).sort((a, b) => b[1].at - a[1].at).slice(0, 20);
  lineups = Object.fromEntries(keep);
  lineupsWas = copy(lineups); keepWrite(LINEUPS, JSON.stringify(lineups)); syncKept();
}
function noteRounds() {
  if (!st?.slots || !prefs.heats || !listRead()) return;
  const S = session(), cur = S.rounds.at(-1), key = sessKey(S), L = lineups[key] || {at: Date.now(), r: {}}, busy = busyState(S.state); let changed = false;
  if (S.reading) return;
  if (!busy) for (const n of Object.keys(L.r)) if (+n > (cur?.n || 0) && !L.r[n].ran) {   // the start was cancelled: that heat is still up
    if (L.r[n].h != null && prefs.heats[L.r[n].h]) prefs.heatNext = L.r[n].h;
    delete L.r[n]; if (L.plan?.n === +n) delete L.plan; changed = true;
  }
  for (const rd of S.rounds) {
    if (!Number.isFinite(rd.start) || rd.guess || rd.who) continue;   // its start is not known yet, or whether it is a final; or it is an older one, kept with who flew
    if (rd.end_ms != null && rd.end_ms <= rd.start) {   // an older timer's start, cancelled
      if (L.r[rd.n] && !L.r[rd.n].ran) { if (prefs.heats[L.r[rd.n].h]) prefs.heatNext = L.r[rd.n].h; delete L.r[rd.n]; changed = true; }
      continue;
    }
    const rec = L.r[rd.n], ran = rd !== cur || rd.end_ms != null || S.state === "running" || S.state === "finishing";
    const again = rec && Math.abs(rec.start - rd.start) > 1500;   // this number was given out anew
    const wrong = rec?.f != null && rec.f !== !!rd.final;   // someone else's round came before the one asked for here
    if (rec && !again && !wrong) {
      if (ran && !rec.ran || rd.end_ms != null && rec.end !== rd.end_ms) { rec.ran = ran; rec.end = rd.end_ms ?? undefined; changed = true; }
      continue;
    }
    const told = roundsTold[roundKey(S.session ?? 0, rd.n)];   // or another page did, and told who flies: before what "next" says, which has moved on by then
    if (told?.b === boot() && !askedFor(rd.n) && !(Math.abs(told.t - rd.start) > 1500) && !!told.f === !!rd.final) {
      L.r[rd.n] = {start: rd.start, ran, end: rd.end_ms ?? undefined, ...roundOf(told)};
      changed = true; continue;
    }
    if (wrong && prefs.heats[rec.h]) prefs.heatNext = rec.h;
    // With heats: only a round this page asked for, saw start, or that follows one it knows, for the heats go in order.
    if (!rec && heatsOn() && !(L.plan?.n === rd.n || L.r[rd.n - 1] || (roundSeen?.key === key && rd.n > roundSeen.n))) continue;
    const h = rd.final || !heatsOn() ? null : askedFor(rd.n) && prefs.heats[L.plan.h] ? L.plan.h : again && prefs.heats[rec.h] ? rec.h : prefs.heatNext;
    L.r[rd.n] = {start: rd.start, f: !!rd.final, h, l: h == null ? null : heatName(h), ran, end: rd.end_ms ?? undefined, s: rd.final ? L.plan?.n === rd.n && L.plan.s || finalWho() : heatWho(h ?? 0)};
    if (h != null) prefs.heatNext = nextHeat(h);
    changed = true;
  }
  for (const [k, r] of Object.entries(roundsTold)) { const [s, n] = roundNo(k); if (r?.b === boot() && s === (S.session ?? 0) && L.r[n] && !!L.off?.[n] !== !!r.off) { L.off = {...L.off, [n]: !!r.off}; changed = true; } }
  roundSeen = {key, n: cur?.n || 0};
  if (changed) { L.at = Date.now(); lineups[key] = L; saveLineups(); savePrefs(); heatsMoved(); }
}
// Before the start goes out, so a reload in between still knows the round.
function planRound(final) {
  const S = session(), key = sessKey(S), L = lineups[key] ||= {at: Date.now(), r: {}};
  L.plan = {n: (S.rounds.at(-1)?.n || 0) + 1, at: Date.now(), h: final || !heatsOn() ? null : prefs.heatNext, ...(final ? {laps: finalLaps, s: finalWho()} : {})};
  saveLineups();
}
// What a tab of this browser asked for as round n, until the timer tells of the round itself.
function askedFor(n) { const a = lineups[sessKey(st.race || {})]?.plan; return a?.n === n && Date.now() - a.at < 60000 ? a : null; }
// Another tab of this browser changed the pilots or saw a round.
addEventListener("storage", e => {
  if (e.key === ARCHIVE && st) { recalled = older.is = ""; recall(); }
  if (e.key === LINEUPS && e.newValue) takeLineups(keptLineups() || {});
  if (e.key === "c5gate" && e.newValue) { takePrefs(readPrefs()); arrange(); if (view === "timing") renderTiming(); else if (view === "settings") renderPilots(); }
});

// The live dots: a place per channel, lit in its colour when someone flies there; those in the air breathe.
function seatDots(who, air = new Set()) {
  return `<span class="seats" aria-hidden="true">${COLORS.map((c, i) => `<i${who[i] ? ` style="--c:${c}"` : ""}${air.has(i) ? ` class="air"` : ""}></i>`).join("")}</span>`;
}
const inAir = () => { const S = session(), cur = S.rounds.at(-1); return new Set(S.state === "running" || S.state === "finishing" ? roundView(cur).rows.filter(r => r.in && !r.done).map(r => r.p.seat) : []); };
// Who is up now: the round that runs, else the next heat.
function upNow() { const S = session(), L = busyState(S.state) ? lineupOf(S.rounds.at(-1)) : null; return L ? L.s : heatWho(prefs.heatNext); }
// Every place that says who is up.
function heatsMoved() { if (view === "timing" && mode === "race") { renderPanel(); renderBoard(); } }
// The race's setup and its heats, above the board: how many, on which channels, who flies in which, and who is next.
const chip = (seat, mhz) => `<small class="chip t" style="${hue(seat)}">${mhz ? label(mhz) : `Ch ${seat + 1}`}</small>`;
let moving = null;      // the pilot picked up in the heats: the next tap is their new place
function renderHeats() {
  const box = $("heats"); if (!box) return;
  const S = session(), busy = busyState(S.state), locked = busy || S.state === "waiting" || startWait, here = placed().length + noPlace().length;
  if (!st?.slots || S.reading) return morph(box, "");
  if (locked) moving = null;
  $("panel").parentElement.classList.toggle("flown", !!S.rounds.length || busy);
  morph(box, (locked ? missSay() : raceSetup(here)) + (!locked || here && heatsOn() ? heatRows(S, busy) : ""));
}
function missSay() {
  const off = missing(), ids = off.flatMap(s => prefs.heats.flatMap(x => x[s] || [])); if (!ids.length) return "";
  return `<p class="rsay" role="status"><b>${esc(andList(ids.map(nameOf)))}</b> ${ids.length > 1 ? "are" : "is"} not in the race until you press Start: ${andList(off.map(i => label(mhzFor(raceNeeds())[i])))} ${off.length > 1 ? "are" : "is"} off on the timer.</p>`;
}
function raceSetup(here) {
  const use = raceNeeds(), n = prefs.heats.length, least = heatsLeast();
  return `<div class="rset">${here > 1 ? `<div><span>Heats</span>${stepper("data-nheat", n, "heats", n <= least, n >= Math.min(here, 26))}</div>` : ""}
    <div role="group" aria-label="Channels in the race"><span>Channels</span><span class="uses">${slotsNow().map((_, i) => `<button class="t" data-use="${i}" aria-pressed="${use.includes(i)}" style="${hue(i)}">${label(mhzFor(use.includes(i) ? use : [...use, i])[i])}</button>`).join("")}</span></div>
    ${heatsOn() ? `<button class="btn" data-act="shuffle">Shuffle</button>` : ""}</div>
    <p class="rsay" role="status">${raceSay(here, use, least)}</p>`;
}
function raceSay(here, use, least) {
  if (moving) return `<b>${esc(nameOf(moving))}</b>: tap the new place. <button class="lnk" data-act="leaveheat">Take out</button> <button class="lnk" data-act="stay">Cancel</button>`;
  const none = noPlace();
  return [none.length && `<b>${esc(andList(none.map(nameOf)))}</b> ${none.length > 1 ? "have" : "has"} no place. <button class="lnk" data-act="addheat">Add a heat</button>`,
    least > 1 && prefs.heats.length === least && `${here} pilots on ${raceSeats().length} channel${raceSeats().length > 1 ? "s" : ""} need at least ${least} heats.`,
    here > 1 && !none.length && "Tap a pilot to move them.",
    online() && jobsFor(use).length && "The timer switches to these channels at Start."].filter(Boolean).join(" ");
}
const PLUS = `<svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" aria-hidden="true"><path d="M12 5v14M5 12h14"/></svg>`;
// A row per heat, all on the same columns, so that names stand in line whatever their length.
function heatRows(S, busy) {
  const cur = S.rounds.at(-1), L = lineupOf(cur), now = busy ? L?.h : null, many = heatsOn(), use = raceSeats(), f = mhzFor(raceNeeds()), all = mhzFor(use);
  const heats = prefs.heats.map((_, h) => now === h ? L.s : heatWho(h)), k = moving ? use.length : Math.max(...heats.map(w => Object.keys(w).length)), cols = k < 4 ? 3 : k === 4 ? 4 : k < 7 ? 3 : 4;
  return `<div class="heats" style="--cols:${cols}">${heats.map((who, h) => {
    const next = many && h === prefs.heatNext, flies = now === h, flew = many && !busy && L?.h === h;
    const say = flies ? S.state === "staged" ? "Get ready" : "Flying" : next ? "Next" : flew ? "Just flew" : many ? "" : `pilot${k === 1 ? "" : "s"}`;
    const seats = [...new Set([...Object.keys(who).map(Number), ...moving ? use : []])].sort((a, b) => a - b), room = !moving && !busy && use.some(s => !who[s]);
    return `<section class="heat ${flies ? "now" : next ? "next" : ""}" data-heat="${h}" aria-label="${many ? `Heat ${heatName(h)}` : "Pilots"}"><div class="heat-l"><b>${many ? heatName(h) : k}</b><span class="vw">${say}</span></div>
      <ul>${seats.map(s => { const p = who[s], own = p?.id ? prefs.seated.indexOf(p.id) : -1;
        return `<li><button data-spot="${h}:${s}" aria-pressed="${!!p?.id && p.id === moving}" class="${p ? "" : "free"}" ${busy ? "disabled" : ""}>${chip(s, p?.mhz ?? f[s] ?? all[s])}<b><span>${!p ? "Move here" : p.id ? esc(p.name) : UNKNOWN}</span>${own >= 0 && own !== s ? `<em>${label(slotsNow()[own].mhz)} in Practice</em>` : ""}</b></button></li>`; }).join("")}
        ${room ? `<li><button class="add" data-spotadd="${h}" aria-label="${many ? `Add a pilot to heat ${heatName(h)}` : "Add a pilot"}">${PLUS}<b>Add pilot</b></button></li>` : ""}</ul>
      ${many ? `<button class="heat-go" data-heatgo="${next ? nextHeat(h) : h}" ${flies && next ? "disabled" : ""}>${flies && next ? "Flies again next" : next ? "Skip" : flies || flew ? "Fly again" : "Fly next"}</button>` : ""}</section>`; }).join("")}</div>`;
}
function tapSpot(spot) {
  const [h, s] = spot.split(":").map(Number), id = prefs.heats[h][s];
  if (!moving && !id) return openPick({seat: s});   // heard without a name: the same question as in Practice
  if (!moving) moving = id;
  else { if (id !== moving) putInHeat(moving, h, s); moving = null; }
  renderTiming();
}

