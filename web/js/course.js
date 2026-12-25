// ---------- a course of several timers (beta) ----------
// The lap timer and up to four more, in the order they are flown past. The dongle works out each lap's stretches and speeds
// (basestation/common/course_board.h). It knows seats, not people: whose a lap was, and so the boards, is made here.
let course = null, courseBusy = false, courseOut = 0, courseTurn = 0;   // courseOut: changes on their way; courseTurn: another after each. course: what /api/course said; null: not asked yet, false: none (older firmware, or the timer's own page)
const noSplits = () => ({next: 0, laps: new Map(), ends: new Map()});   // laps by seat:start, ends the same by seat:end
let splits = noSplits(), splitTag = null, splitsBusy = false, outTold = "", stretchBest = [];   // outTold: the passes taken out here, as the dongle knows them
const onCourse = () => course?.timers?.length > 1;
const noRoom = () => !!course?.no_room && !!kept?.course;   // the dongle holds a course (/api/kept), and had no memory for it when it started
const placeName = (t, i) => t.name || (tieOf(t.id) ? tieName(tieOf(t.id)) : i ? "Another timer" : "The timer");
const placeAt = i => { const T = course.timers; i %= T.length; return placeName(T[i], i); };   // the last stretch ends where the first begins
async function askCourse() {
  if (courseBusy || direct()) return;
  courseBusy = true;
  await readCourse().catch(e => { if (!unheard(e)) course = false; });
  courseBusy = false; drawTies(); drawCourse();
}
// Which of the timers it holds the dongle follows, and hears now (/api/timers). followed: null: not known, false: an older one, which
// follows only the timer in use.
let followed = null, followedAt = -Infinity, followedGot = -Infinity;
async function askFollowed() {
  if (followed === false || !st || direct() || flying() || performance.now() - followedAt < 5000) return;
  followedAt = performance.now();
  const was = followed; try { followed = await api("/api/timers"); followedGot = performance.now(); heardFriends(was); } catch (e) { if (e.sim) followed = null; else if (!unheard(e) && !(e.status >= 500)) followed = false; }
  renderLink(); drawTies(); drawCourse(); drawSplits();
}
// Why a place on the course has no times now: [in a word, in a sentence, what to do], in HTML, or null.
function placeWhy(i) {
  const t = course.timers[i], name = esc(placeName(t, i)); if (!i) return null;   // the timer in use, or the course says that it is not
  if (!followed) return t.heard == null ? ["No link", `${name}: no link`] : null;
  const f = followed.timers.find(x => x.id === t.id); if (!f) return tieOf(t.id) ? null : ["Not added", `${name} is not added`, `Add it above, or take it out here.`];
  return f.why === "channel" ? ["Other channel", `${name} is on another channel`]   // what to do is said with the timers
    : f.why === "room" ? ["No room", `No room for ${name}`, `${cap(server())} hears ${followed.max} timers at once. Turn off one that is not on the course.`] : !f.up ? joining() ? ["Connecting", `Connecting to ${name}`] : ["No link", `Waiting for ${name}`] : null;
}
// An answer from before a change, or between two, would put back what was just written over.
let courseAt = 0;   // when it was read last
async function readCourse() {
  const turn = courseTurn, a = await api("/api/course");
  if (turn === courseTurn && !courseOut) { course = a; courseAt = Date.now(); }
}
// On every answer: tag is another when a lap is new or has changed, and null without a course.
async function syncSplits(tag, asked) {
  if (direct() || splitsBusy || !st?.timer) return;
  const out = () => Object.keys(takenOut()).slice(-40).join();
  if (tag == null) {   // no course is followed: gone, or the dongle keeps one it had no memory for
    if (asked <= courseAt) return;   // the dongle can have said so before it got the course
    const was = onCourse(); if (was) course = null; if (was || course === null && kept?.course) askCourse(); else if (course?.no_room) drawCourse();
    if (splits.run != null) splits = noSplits(); splitTag = null; return drawSplits();
  }
  if (tag === splitTag && out() === outTold) return drawSplits();
  splitsBusy = true;
  try {
    for (let more = true; more;) {
      const a = await api(`/api/splits?since=${splits.next}`); if ((a.timer_id ?? null) !== timerId()) return void (splitsBusy = false);   // it follows the change of timer a moment later: with the next answer
      a.boot = startOf(a.timer_id, a.boot); const other = a.run !== splits.run || a.boot !== splits.boot;
      if (other || a.course !== splits.course) { const from0 = !splits.next; splits = {...noSplits(), run: a.run, boot: a.boot, course: a.course}; if (other) outTold = ""; if (!from0) continue; }
      if (course?.rev !== a.course || !course.timers.length || course.timers.some(t => t.heard == null)) { await readCourse(); drawCourse(); }
      for (const l of a.laps) {
        const at = passId({seat: l.seat, ms: l.start}), end = x => passId({seat: x.seat, ms: x.end}), was = splits.laps.get(at); if (was && splits.ends.get(end(was)) === was) splits.ends.delete(end(was));
        splits.laps.delete(at); if (!l.gone) { splits.laps.set(at, l); if (l.end) splits.ends.set(end(l), l); }
      }
      while (splits.laps.size > PASSES_MAX) { const [at, l] = splits.laps.entries().next().value; splits.laps.delete(at); splits.ends.delete(passId({seat: l.seat, ms: l.end})); }   // no longer than the passes
      announceSpeeds(a.laps); if (a.laps.length && mode === "race" && sheetSeat != null) renderSheet();   // Practice draws an open lap by itself
      splits.next = a.next; more = a.more;
    }
    if (out() !== outTold) { const now = out(); await api("/api/splits", `boot=${startNo(boot())}&out=${now}`, AbortSignal.timeout(LOST_MS)); outTold = now; }
    splitTag = tag;
  } catch (e) { console.warn(e); }   // asked again with the next answer
  splitsBusy = false; drawSplits();
}
const splitOf = (seat, end) => onCourse() ? splits.ends.get(passId({seat, ms: end})) : null;
const perHour = mps => Math.round(mps * (prefs.mph ? 2.23694 : 3.6)), hourly = () => prefs.mph ? "mph" : "km/h", speed = leg => leg.mps_sure ? `${perHour(leg.mps)}<i> ± ${Math.max(1, perHour(leg.mps_err))}</i> ${hourly()}` : leg.mps && expert() ? `~${perHour(leg.mps)} ${hourly()}` : "";
const legTime = leg => `${leg.sure ? "" : "~"}${sec1(leg.ms)}`;   // in tenths: two timers do not agree on more
const speedBig = leg => `${perHour(leg.mps)}<i> ± ${Math.max(1, perHour(leg.mps_err))} ${hourly()}</i>`;
const speedOver = (leg, i) => speed(leg) && `${speed(leg)} over ${course.timers[i].m} m`;   // a speed is never told without its length
function legWhy(leg, i) {
  const T = course.timers, ends = [i + 1, i].map(k => k % T.length), late = ends.find(k => k && T[k].heard == null) ?? ends.find(placeWhy) ?? ((i + 1) % T.length || i);
  return {flying: "", waiting: `${placeName(T[late], late)} is not heard yet`, none: "Not seen", unknown: "Channel then not known", several: "Seen more than once", order: "Flown in another order", start: "From the start tone"}[leg.why] ?? "";
}
const legList = l => l ? `<ul class="leglist">${l.legs.map((g, i) => `<li><span>${esc(placeAt(i))} to ${esc(placeAt(i + 1))}</span><span class="t">${g.ms ? speedOver(g, i) : esc(legWhy(g, i))}</span><b class="t">${g.ms ? legTime(g) : "–"}</b></li>`).join("")}</ul>` : "";
const legLine = l => l ? `<li class="legline">${l.legs.map((g, i) => `<span>To ${esc(placeAt(i + 1))} <b class="t">${g.ms ? legTime(g) : "–"}</b>${g.ms && speed(g) ? ` <span class="t">${speedOver(g, i)}</span>` : ""}</span>`).join("")}</li>` : "";
// The lap being flown as far as it has come, and paler what the lap before it had.
function tileLegs(r) {
  if (!onCourse() || !r.at.length) return "";
  // A pass is here a moment before its lap is read: until then this stands as it did before the pass.
  const lapAt = p => splits.laps.get(passId(p)), pass = r.at.at(-1), at = r.at.length > 1 && !lapAt(pass) && !splitOf(pass.seat, pass.ms) ? r.at.at(-2) : pass;
  const now = r.cur != null && lapAt(at), was = splitOf(at.seat, at.ms), auto = st?.detect?.mode === "auto";
  return course.timers.map((_, i) => {
    const a = now && now.legs[i], g = a?.ms ? a : was && was.legs[i], best = g?.ms && g.ms === stretchBest[i];
    return `<span class="${g && g === a || !now ? "" : "was"}"><small>To ${esc(placeAt(i + 1))}${auto && course.timers[i].m ? `, ${course.timers[i].m} m` : ""}</small><b class="t ${best ? "fast" : ""}">${g?.ms ? speed(g) || legTime(g) : "–"}</b>${g?.ms && speed(g) ? `<em class="t">${legTime(g)}</em>` : ""}</span>`;
  }).join("");
}
// In Practice this session's laps, in a race those of the round or the session shown.
function splitLaps() {
  const all = [...splits.laps.values()].filter(l => !isStray({seat: l.seat, ms: l.start})), S = session();
  if (mode === "practice") { const from = sessionFrom(), cuts = stops(); return all.filter(l => l.start >= from && !(cuts.filter(c => c <= l.start).length % 2) && !cuts.some(c => c > l.start && c <= l.end)); }   // nor a lap over a pause
  const R = roundSel === "session" ? S.rounds.filter(r => !r.final && r.end_ms != null && !discarded(r)) : [shownRound(S)].filter(Boolean);
  return all.filter(l => R.some(r => l.start >= r.start && l.start <= (r.end_ms ?? Infinity)));
}
// One board for each stretch: a pilot's highest speed there, or without one that is good enough the shortest time.
// A record needs company: a speed more than 10 % over that pilot's next one waits for another like it.
const topSpeed = legs => { const v = legs.filter(g => g.mps_board).sort((a, b) => b.mps - a.mps); return v.find((g, i) => !v[i + 1] || g.mps <= 1.1 * v[i + 1].mps); };
const noSpeed = g => !g ? "" : g.mps_err === null ? `For speeds, turn on <a href="#settings" data-sec="detect">Auto detection</a>` : !g.mps_board && g.sure ? "Too short for a speed board" : "";
function drawSplits() {
  const el = $("splits"); if (!el || view !== "timing") return;
  if (!onCourse() || splits.run == null) { stretchBest = []; topWas = null; return morph(el, noRoom() ? `<h1 class="sph">Splits<span class="beta">Beta</span></h1><div class="stretches"><section class="card"><p>Not enough memory for your course. ${toSettings("course", "Settings")}</p></section></div>` : ""); }
  const rounds = flownRounds(), laps = splitLaps().filter(l => l.end != null).map(l => ({...l, key: flownBy({seat: l.seat, ms: l.start}, rounds) || `s${l.seat}`})), T = course.timers;
  const boards = T.map((t, i) => {
    const by = new Map(); for (const l of laps) if (l.legs[i].ms) by.set(l.key, [...by.get(l.key) || [], l]);
    const rows = [...by.values()].map(L => {
      const legs = L.map(l => l.legs[i]), sure = legs.filter(g => g.sure), top = topSpeed(legs);
      return {l: L.find(l => l.legs[i] === top) || L.at(-1), top, ms: sure.length ? Math.min(...sure.map(g => g.ms)) : 0};
    }), fast = rows.some(r => r.top);
    return {i, fast, why: t.m && !fast ? noSpeed(laps.findLast(l => l.legs[i].ms)?.legs[i]) : "", rows: rows.filter(r => fast ? r.top : r.ms).sort((a, b) => fast ? b.top.mps - a.top.mps : a.ms - b.ms)};
  });
  stretchBest = boards.map(b => b.rows[0] && (b.fast ? b.rows[0].top.ms : b.rows[0].ms)); noteTop(boards);
  const beta = `<span class="beta">Beta</span>`, name = l => { const id = /^s\d$/.test(l.key) ? "" : l.key; return `<b>${showName({id, name: nameOf(id) || label(l.mhz), mhz: l.mhz})}</b>`; };
  const tops = boards.filter(b => b.fast), rest = boards.filter(b => !b.fast), nth = l => mode === "practice" ? flown().get(l.key)?.filter(x => x.lap && x.ms <= l.end).length : 0;
  morph(el, (tops.length ? `<h1 class="sph">Top speed${beta}</h1><div class="tops">${tops.map(({rows: [first, ...more], i}) => `<section>
      <div class="card topc" style="${hue(first.l.seat)}"><div><small>${esc(stretchName(i))}${nth(first.l) ? `, lap ${nth(first.l)}` : ""}</small><span>${chip(first.l.seat, first.l.mhz)}${name(first.l)}</span></div><strong class="t fast">${speedBig(first.top)}</strong></div>
      <ol>${more.map(({l, top}, k) => `<li style="${hue(l.seat)}"><span class="t">${k + 2}</span>${chip(l.seat, l.mhz)}${name(l)}<strong class="t">${speedBig(top)}</strong></li>`).join("")}</ol></section>`).join("")}</div>` : "")
    + (rest.length ? `<h1 class="sph">Splits${tops.length ? "" : beta}</h1><div class="stretches">${rest.map(({rows, why, i}) => {
    const deaf = [i, (i + 1) % T.length].map(placeWhy).find(Boolean)?.[1];
    return `<section class="card"><h2><span>${esc(placeAt(i))} to ${esc(placeAt(i + 1))}</span>${T[i].m ? `<small class="t">${T[i].m} m</small>` : ""}</h2>${rows.length ? `<ol>${rows.map(({l, ms}, k) =>
      `<li style="${hue(l.seat)}"><span class="t">${k + 1}</span>${chip(l.seat, l.mhz)}${name(l)}<strong class="t ${k ? "" : "fast"}">${sec1(ms)}</strong></li>`).join("")}</ol>` : deaf ? "" : "<p>No times yet</p>"}${deaf || why ? `<p>${deaf || why}</p>` : ""}</section>`; }).join("")}</div>` : ""));
}
const stretchName = i => `${placeAt(i)} to ${placeAt(i + 1)}, ${course.timers[i].m} m`;
// A new top speed is shown over the head of the TV for a moment: one that beats another here, on a lap that ended just now,
// and by enough to be another number. Not the first one, nor what is read again after a restart or in another round.
const TOP_MS = 6000;
let topWas = null, topNow = null;   // topWas: {of, mps by stretch}; topNow: {at, i, l, top}
function noteTop(boards) {
  const of = [splits.run, splits.course, mode, mode === "practice" ? sessionFrom() : `${roundSel}:${shownRound(session())?.n}`].join(), mps = boards.map(b => b.fast ? b.rows[0].top.mps : 0);
  const beat = topWas?.of !== of ? [] : boards.filter(({i}) => topWas.mps[i] && perHour(mps[i]) > perHour(topWas.mps[i]) && timerNow() - boards[i].rows[0].l.end < 10000);
  topWas = {of, mps};
  if (beat.length) { const b = beat.sort((a, b) => mps[b.i] - mps[a.i])[0]; topNow = {at: performance.now(), i: b.i, ...b.rows[0]}; }
}
function drawTvTop(el) {
  const on = !!topNow && onCourse() && performance.now() - topNow.at < TOP_MS; el.classList.toggle("on", on); if (!on) return;
  const {l, top, i} = topNow, id = /^s\d$/.test(l.key) ? "" : l.key; el.style.cssText = hue(l.seat);
  morph(el, `<div><h2>${esc(nameOf(id) || label(l.mhz))}</h2><p>Top speed, ${esc(stretchName(i))}</p></div><b class="t">${speedBig(top)}</b>`);
}
// The course itself, under the timers in Settings, for whoever has more than one.
const UPARR = icon(`<path d="M12 19V5M6 11l6-6 6 6"/>`);
function drawCourse() {
  const el = $("s-course"); if (!el) return;
  const T = course?.timers || [], off = inRound() || updating() || flying() ? "disabled" : "", use = inUse(), auto = st?.detect?.mode === "auto";
  el.hidden = !!tieSub || !T.length && !noRoom() || !course; if (el.hidden) return morph(el, "");
  const place = (t, i) => `<div class="crt"><i></i><span class="inp"><input data-cplace="${i}" value="${esc(t.name)}" placeholder="${esc(placeName({id: t.id}, i))}" aria-label="Name of place ${i + 1}" maxlength="20" autocomplete="off" spellcheck="false" enterkeyhint="done" ${off}></span><small>${placeWhy(i)?.[0] || ""}</small><span class="r">${i > 1 ? `<button type="button" class="x" data-course="up" data-at="${i}" aria-label="Move ${esc(placeName(t, i))} up" ${off}>${UPARR}</button>` : ""}${i ? `<button type="button" class="x" data-course="less" data-at="${i}" aria-label="Take ${esc(placeName(t, i))} out" ${off}>✕</button>` : ""}</span></div>
    <div class="crl"><i></i><span class="inp"><input data-cfar="${i}" value="${t.m ?? ""}" placeholder="Length" aria-label="Length from ${esc(placeName(t, i))} to ${esc(placeAt(i + 1))}, in metres" inputmode="decimal" maxlength="7" autocomplete="off" enterkeyhint="done" ${off}><em>m</em></span><small>${!t.m || !auto ? "" : t.m < 25 ? "Too short for a speed" : t.m < 50 ? "50 m or more for the board" : ""}</small></div>`;
  morph(el, `<h2>Course<span class="beta">Beta</span></h2><p>The time from each timer to the next, on every lap. With a length also the speed.</p>
    ${noRoom() ? `<div class="card"><div class="sure"><p><b>Not enough memory for your course</b>Laps go on without splits.</p><div><button type="button" class="btn dark" data-course="again" ${off}>Try again</button><button type="button" class="btn" data-course="none" ${off}>Remove course</button></div></div></div>` : ""}
    ${T.length ? `${use && T[0].id && T[0].id !== use.id && !courseTurns && !tiesOut ? `<div class="card"><div class="sure"><p><b>The course starts at ${esc(placeAt(0))}</b>${esc(tieName(use))} counts the laps, so no stretches are timed.</p><div><button type="button" class="btn dark" data-course="turn" ${off}>Start at ${esc(tieName(use))}</button></div></div></div>` : ""}
      <div class="card crs">${T.map(place).join("")}<div class="crt end"><i></i><b>${esc(placeAt(0))}</b></div>${T.map((t, i) => placeWhy(i)).filter(w => w?.[2]).slice(0, 1).map(w => `<p class="note">${w[1]}. ${w[2]}</p>`).join("")}${T.some(t => t.m) && st?.detect && !auto ? `<p class="note">For speeds, turn on <a href="#settings" data-sec="detect">Auto detection</a>.</p>` : ""}</div>
      ${T.some(t => t.m) ? `<div class="card xp">${srow("Speeds in mph", "", sw(prefs.mph, 'data-act="mph"', "Speeds in mph"))}</div>` : ""}` : ""}
    <div class="addrow">${T.length ? `<button type="button" class="btn" data-course="none" ${off}>Remove course</button>` : ""}</div>`);
}
const placeText = s => { s = tieText(s); while (new TextEncoder().encode(s).length > 20) s = [...s].slice(0, -1).join("").trim(); return s; };
const courseForm = T => [`n=${T.length}`, ...T.flatMap((t, i) => [["id", t.id], ["name", t.name], ["m", t.m]].filter(([, v]) => v).map(([k, v]) => `${k}${i}=${v}`))].join("&");   // as it is: nothing there unescapes it
// Two fields changed at once go one after the other, and the second knows of the first.
let courseSent = Promise.resolve();
const sendCourse = what => { courseOut++; courseTurn++; return courseSent = courseSent.then(() => postCourse(what)); };
async function postCourse(what) {
  let sent = true;
  try { await api("/api/course", what, AbortSignal.timeout(LOST_MS)); } catch (e) { sent = false; toast(unheard(e) ? `${cap(server())} does not answer` : cap(e.message), {ms: 6000}); }
  courseTurn++; if (--courseOut) return;   // the next one holds this change too, and reads for both
  for (let n = 1; ; n++) {   // it was saved: what is here is old until it is read back
    try { await readCourse(); break; } catch (e) { if (!unheard(e)) { course = false; break; } if (!sent || n === 5) { course = null; break; } }   // not shown, and asked for again
    await new Promise(r => setTimeout(r, 500)); if (courseOut) return;
  }
  drawTies(); drawCourse();
}
// What is changed next begins with what a button changed just before, once that has been read back. Where place i is then: -1 when it is gone.
let courseStep = false;
async function courseRead() {   // every change has got there and is read back
  for (let was; was !== courseSent;) await (was = courseSent);
  if (course === null) await readCourse().catch(e => console.warn(e));
}
async function courseNow(i) {
  const id = course.timers[i]?.id; await courseRead();
  return !course ? -1 : id ? course.timers.findIndex(t => t.id === id) : i;
}
async function courseDo(what, i) {
  if (what === "more" && courseOut) return;   // pressed twice
  if (what === "again") return sendCourse(JSON.parse(kept.course));
  if (courseOut && /less|up/.test(what) && (i = await courseNow(i)) < (what === "up" ? 2 : 1)) return;   // it is there already
  const T = course.timers.map(({id, name, m}) => ({id, name, m})), use = inUse(), at = what === "turn" && i || use?.id, held = ties.timers, add = t => ({id: t.id, name: "", m: null});
  if (what === "none") { const had = noRoom() ? JSON.parse(kept.course) : courseForm(T); sendCourse("n=0").then(() => { if (!onCourse()) toast("Course removed", {act: "Undo", ms: 10000, run: () => sendCourse(had)}); }); return; }
  if (what === "more") T.push(...T.length ? [] : [add(use)], add(held[i]));
  else if (what === "less") { T.splice(i, 1); T[i - 1].m = null; if (T.length < 2) T.length = 0; }   // two stretches became one
  else if (what === "up") { [T[i - 1], T[i]] = [T[i], T[i - 1]]; for (const k of [i - 2, i - 1, i]) T[k].m = null; }
  else if (what === "turn") { const k = T.findIndex(t => t.id === at); if (k > 0) T.push(...T.splice(0, k)); else T[0] = {...T[0], id: at}; }
  courseStep = true; await sendCourse(courseForm(T)); if (!courseOut) courseStep = false;
}
// The laps are counted at another timer now. If it is on the course, that begins there: the way round and the lengths are the same.
// Else the course stays, and says that it begins at another.
let courseTurns = false;   // laps are being moved to another timer: nothing is said about the course until it is done
async function turnCourse(before, to) {   // to: the timer that the dongle took, also when what it holds could not be read since
  await courseRead();
  const T = course?.timers;
  if (to && onTrack(to) && T[0].id !== to) { T[0].id ??= before; await courseDo("turn", to); }   // the first may be without an id: it was the one that counted
  courseTurns = false; drawCourse();
}
async function courseSet(t) {
  let i = +(t.dataset.cplace ?? t.dataset.cfar); const typed = t.value;
  if (courseStep) {   // typed at a place that has moved since
    const name = t.dataset.cplace, was = i; i = await courseNow(i); t.value = course?.timers[was]?.[name ? "name" : "m"] ?? ""; if (i < 0) return;
    t = document.querySelector(`[data-${name ? "cplace" : "cfar"}="${i}"]`) || t; t.value = typed;
  }
  const T = course.timers.map(({id, name, m}) => ({id, name, m}));
  if (t.dataset.cplace) t.value = T[i].name = placeText(t.value);
  else {
    const v = t.value.trim().replace(",", "."), m = Math.round(v * 10) / 10; if (v && !(m >= 1 && m <= 5000)) { t.value = T[i].m ?? ""; return toast("A length is 1 to 5000 m"); }
    t.value = T[i].m = v ? m : "";
  }
  course.timers.forEach((x, k) => Object.assign(x, T[k])); sendCourse(courseForm(T));
}

