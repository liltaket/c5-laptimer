// ---------- how the timer spent a day ----------
// GET /api/modes: its log, newest first, a page at a time. What is missing or not known is left empty: it is never drawn as awake, at rest or off.
const DAY_MODES = {awake: "Awake", rest: "Resting", deep_sleep: "Deep sleep", cable: "On cable", off: "Off"};
const DAY_WHY = {signal: ["Video", `<path d="M12 21v-9M8.500 8.500a5 5 0 0 1 7 0M5.500 5.500a9.200 9.200 0 0 1 13 0"/><circle cx="12" cy="12" r="1.200" fill="currentColor"/>`], race: ["Race", `<path d="M6 21V4h12l-3 4 3 4H6"/>`], command: ["Command", `<path d="m5 4 14 7-6 2-2 6z"/>`],
  start: ["Turned on"], network: ["Network"], setting: ["Settings"], unplugged: ["Unplugged"], poe: ["PoE"], usb: ["USB"], asked: ["Turned off"], flat: ["Battery empty"]};
DAY_WHY.drone = DAY_WHY.signal;   // the same, on a channel without a seat
const DAY_AGAIN = 60000;
let modeLog = {items: [], more: false, state: ""}, modeLogAt = -Infinity, modeLogBusy = false, dayStart = null, dayBox = null, dayAt = null;   // state: "" not read yet, "ok", "none" there is no log here, "broken"; dayStart: null follows the newest
const midnight = (ms, days = 0) => { const d = new Date(ms); return new Date(d.getFullYear(), d.getMonth(), d.getDate() + days).getTime(); };
// Read back to the first item before `from`, which holds at midnight. What is known already is kept, unless something was missing in it.
async function readModes(from) {
  if (modeLogBusy) return;
  modeLogBusy = true; let left = false;
  try {
    let items = [], before = 0, more = true;
    const of = timerId(), old = modeLog.items, whole = !old.some(x => x.gap);
    while (more) {
      const r = await fetch(`/api/modes?before=${before}`, {cache: "no-store", signal: AbortSignal.timeout(READ_MS)});
      if (r.status === 404 || r.status === 400) { modeLog = {items: [], more: false, state: "none"}; return; }   // older firmware
      if (!r.ok) throw Error(r.statusText);
      const j = await r.json(); if (of !== timerId() || (j.timer_id ?? null) !== of) return void (left = true);   // of the timer before a change
      if (!j.log?.works) { modeLog = {items: [], more: false, state: "broken"}; return; }
      items = items.concat(j.items); more = j.more;
      const last = items.findLast(x => !x.gap), i = whole && last ? old.findIndex(x => x.at === last.at && x.boot === last.boot && x.ms === last.ms) : -1;
      if (i >= 0) { items = items.concat(old.slice(i + 1)); more = modeLog.more; }
      const dated = items.findLast(x => x.utc != null), end = items.findLast(x => !x.gap);
      if (!end || dated && dated.utc < (from ?? midnight(items.find(x => x.utc != null).utc))) break;
      before = end.at;
    }
    modeLog = {items, more, state: "ok"};
  } catch (e) { if (!modeLog.state) modeLog.state = "broken"; }   // else the last ones stay
  finally { modeLogAt = left ? -Infinity : performance.now(); modeLogBusy = false; drawDay(); }
  // The day before was empty, and the one shown instead is not read to its start yet.
  const first = modeLog.items.findLast(x => x.utc != null)?.utc; if (modeLog.more && dayStart != null && dayBox && dayBox.day < dayStart && first >= dayBox.day) readModes(dayBox.day);
}
function seeDay() { if (!noBatt(power()) && !theirs() && setPage === pageOf("battery") && !flying() && performance.now() - modeLogAt > DAY_AGAIN) readModes(dayStart); else drawDay(); }
// Its stretches and battery readings, oldest first, with their times in ms.
function dayParts() {
  const spans = [], batt = []; let was = null;
  for (const x of modeLog.items.toReversed()) {
    if (x.gap) { was = null; continue; }
    const len = x.last ? x.seen_ms : x.for_ms;
    if (x.utc != null) {
      const a = Math.max(x.utc, spans.at(-1)?.b ?? 0), b = x.utc + (len ?? 0), l = spans.at(-1);
      if (x.pct != null) batt.push({t: x.utc, n: x.pct, on: !!was && was.for_ms != null && !["off", "unknown"].includes(was.mode)});
      if (DAY_MODES[x.mode] && len != null && b > a) { if (l?.m === x.mode && a - l.b < 1500) l.b = b; else spans.push({a, b, m: x.mode, why: x.why}); }
    }
    was = x.utc == null ? null : x;
  }
  return {spans, batt};
}
const dayHm = (t, end) => end && t === midnight(t) ? "24:00" : new Date(t).toTimeString().slice(0, 5);
const dayLasts = ms => { const m = Math.round(ms / 60000); return m < 1 ? "< 1 min" : m < 60 ? `${m} min` : `${Math.floor(m / 60)} h${m % 60 ? ` ${m % 60} min` : ""}`; };
const dayOf = days => dayStart == null ? days.at(-1) : days.findLast(d => d <= dayStart) ?? days[0];   // an empty day is passed over
function drawDay() {
  const el = $("day"); if (!el) return;
  if (noBatt(power())) return void (el.hidden = true);
  const {spans, batt} = dayParts(), noDate = modeLog.items.length && !modeLog.items.some(x => x.utc != null);
  el.hidden = modeLog.state !== "broken" && !spans.length && !noDate; if (el.hidden) return;   // an older timer has nothing in it
  if (modeLog.state === "broken" || !spans.length) { dayBox = null; return void morph(el, `<p>The timer's log ${noDate ? "has no dates yet" : "cannot be read"}.</p>`); }
  const days = [...new Set(spans.flatMap(s => [midnight(s.a), midnight(s.b - 1)]))].sort((a, b) => a - b), day = dayOf(days), end = midnight(day, 1), i = days.indexOf(day);
  const today = midnight(Date.now()), name = day === today ? "Today" : day === midnight(today, -1) ? "Yesterday" : new Date(day).toLocaleDateString("en-GB", {weekday: "short", day: "numeric", month: "short"});
  const of = spans.filter(s => s.b > day && s.a < end).map(s => ({...s, from: s.a, to: s.b, a: Math.max(s.a, day), b: Math.min(s.b, end)})), hour = (t, up) => { const d = new Date(t); if (up && (d.getMinutes() || d.getSeconds() || d.getMilliseconds())) d.setHours(d.getHours() + 1); d.setMinutes(0, 0, 0); return d.getTime(); };
  const a = hour(of[0].a), z = Math.min(end, hour(of.at(-1).b, true)), W = z - a, x = t => +((t - a) / W * 100).toFixed(3), lv = batt.filter(b => b.t >= a && b.t <= z), side = v => v < 5 ? "l" : v > 95 ? "r" : "";
  const step = [1, 2, 3, 4, 6].find(k => W / 36e5 / k <= (narrow.matches ? 6 : 12)) || 6, hrs = []; for (let t = a; t <= z; t += step * 36e5) hrs.push(t);
  const tot = {}; for (const s of of) tot[s.m] = (tot[s.m] || 0) + s.b - s.a;
  const gap = of.at(-1).b - of[0].a - Object.values(tot).reduce((p, q) => p + q, 0), near = (t, n) => (lv.findLast(b => b.t <= t) ?? lv[0]).n > n, tag = (b, last) => b ? `<em class="${last ? x(b.t) < 91 ? "e" : near(b.t - W / 10, b.n) ? "r u" : "r" : x(b.t) > 9 ? "s" : near(b.t + W / 10, b.n) ? "l u" : "l"}" style="left:${x(b.t)}%;top:${100 - b.n}%">${b.n} %</em>` : "";
  const total = (cls, ms, word) => `<div><span><i class="${cls}"></i></span><b class="t">${ms ? dayLasts(ms) : "–"}</b><small>${word}</small></div>`, turn = (to, d, label) => `<button type="button" class="dn" data-day="${to}" aria-label="${label}" ${to ? "" : "disabled"}>${icon(`<path d="${d}"/>`, 16)}</button>`;
  dayBox = {day, of, lv, a, W, idle: `<span>${dayHm(of[0].a)}–${dayHm(of.at(-1).b, true)}</span>`};
  morph(el, `<div class="dayh">${turn(days[i - 1] ?? (modeLog.more ? midnight(day, -1) : ""), "m14.500 6-6 6 6 6", "The day before")}<b>${name}</b>${turn(days[i + 1] ?? "", "m9.500 6 6 6-6 6", "The day after")}<span class="dsay t" id="dsay" role="status">${dayBox.idle}</span></div>
    <div class="dplot" id="dplot" tabindex="0" role="group" aria-label="What the timer did, hour by hour: the arrow keys go through it">${lv.length ? `<div class="dlvl"><svg viewBox="0 0 100 100" preserveAspectRatio="none" aria-hidden="true"><path d="${lv.map((b, k) => `${k && b.on ? "L" : "M"}${x(b.t)} ${100 - b.n}${b.on || lv[k + 1]?.on ? "" : "h.01"}`).join("")}"/></svg>${tag(lv[0])}${lv.length > 1 ? tag(lv.at(-1), true) : ""}</div>` : ""}
      <div class="dband">${of.map(s => `<i class="d-${s.m}" style="left:${x(s.a)}%;width:calc(${x(a + s.b - s.a)}% - 1px)"></i>`).join("")}</div><div class="dcur" id="dcur" hidden></div></div>
    <div class="dhrs t" aria-hidden="true">${hrs.map(t => `<span class="${side(x(t))}" style="left:${x(t)}%">${dayHm(t, t > a).slice(0, 2)}</span>`).join("")}</div>
    <div class="dtots">${Object.keys(DAY_MODES).filter(m => tot[m] || ["awake", "rest", "cable"].includes(m)).map(m => total(`d-${m}`, tot[m], DAY_MODES[m])).join("")}${gap > 6e4 ? total("d-none", gap, "Not known") : ""}</div>`);
  if (dayAt) pointDay(dayAt.t);
}
// The stretch at a time, or the nearest within `reach`: when it was, what caused it, and the battery there.
function pointDay(t, reach = 0) {
  const {of, lv, a, W} = dayBox, far = s => Math.max(s.a - t, t - s.b, 0), i = of.reduce((m, s, k) => far(s) < far(of[m]) || far(s) === far(of[m]) && s.b - s.a < of[m].b - of[m].a ? k : m, 0), s = of[i], plot = $("dplot"), cur = $("dcur");
  if (far(s) > reach) return unpointDay();
  t = Math.max(s.a, Math.min(s.b, t)); dayAt = {t, i};
  plot.classList.add("on"); plot.querySelectorAll(".dband i").forEach((e, k) => e.classList.toggle("at", k === i));
  const b = s.m === "off" ? null : lv.filter(b => b.t >= s.a - 6e4 && b.t <= s.b + 6e4).reduce((m, b) => !m || Math.abs(b.t - t) < Math.abs(m.t - t) ? b : m, null), w = DAY_WHY[s.why];
  cur.hidden = false; cur.style.left = `${(t - a) / W * 100}%`; cur.classList.toggle("bare", !b); if (b) cur.style.setProperty("--y", `${(100 - b.n) * .88}px`);
  $("dsay").innerHTML = `${w ? `<span>${w[1] ? icon(w[1], 15) : ""}${w[0]}</span>` : `<span>${DAY_MODES[s.m]}</span>`}<b>${dayHm(s.a)}–${dayHm(s.b, true)}</b>${b ? `<span>${b.n} %</span>` : ""}`;
}
function unpointDay() { dayAt = null; if (!dayBox || !$("dplot")) return; $("dplot").classList.remove("on"); $("dcur").hidden = true; $("dsay").innerHTML = dayBox.idle; }
function dayPointer(e) {
  const plot = dayBox && e.target.closest?.("#dplot"); if (!plot) return void (dayAt && unpointDay());
  const r = plot.getBoundingClientRect(); pointDay(dayBox.a + (e.clientX - r.left) / r.width * dayBox.W, 12 / r.width * dayBox.W);
}
document.addEventListener("pointermove", e => { if (e.pointerType === "mouse") dayPointer(e); }); document.addEventListener("pointerdown", dayPointer);
document.addEventListener("keydown", e => {
  if (e.target.id !== "dplot" || !dayBox) return;
  if (e.key === "Escape") return unpointDay();
  const by = {ArrowLeft: -1, ArrowRight: 1}[e.key]; if (!by) return;
  e.preventDefault(); const s = dayBox.of[Math.max(0, Math.min(dayBox.of.length - 1, dayAt ? dayAt.i + by : 0))]; pointDay((s.a + s.b) / 2);
});
document.addEventListener("focusout", e => { if (e.target.id === "dplot") unpointDay(); });
document.addEventListener("click", e => { const b = e.target.closest?.("[data-day]"); if (!b || b.disabled) return; dayStart = +b.dataset.day; dayAt = null; dayBox && dayStart < dayBox.a && modeLog.more ? readModes(dayStart) : drawDay(); });

// The timer's power saving: timer.saving in the state (over the gate link too), or /api/hw on the timer's own page.
const REST_MINS = [5, 15, 30, 60], LOOKS = [1, 2, 4, 8];
function renderSaving() {
  if (!$("savrows")) return;
  const s = setNow("saving"), live = online();
  $("savwait").hidden = !!s; $("savrows").hidden = !s;
  if (!s) { $("savwait").textContent = !direct() ? (st?.timer ? "The timer has not reported its power saving: its firmware may not have it." : flying() ? noChannelsYet() : "Waiting for the timer…")
    : hwErr ? `The timer does not answer: ${hwErr}.` : "Asking the timer…"; return; }
  for (const b of document.querySelectorAll("[data-sav]")) {
    b.setAttribute("aria-checked", !!s[b.dataset.sav]);
    b.disabled = !live || (b.dataset.sav === "gps_sleep" && !s.rest);   // only matters while it rests
  }
  $("savrare").hidden &&= s.looks_per_s === 4 && s.gps_sleep !== false && s.eth_off !== false;   // nobody needs to change these: they are here to be put back
  document.querySelectorAll("[data-restmin],[data-looks]").forEach(b => b.disabled = !live || !s.rest);
  segKnob("restseg", `[data-restmin="${s.rest_min}"]`); segKnob("lookseg", `[data-looks="${s.looks_per_s}"]`);
  const cable = live && s.rest && {usb: "On USB power: it stays awake.", poe: "On PoE: it stays awake."}[power()?.source];
  $("restnote").textContent = [REST_MINS.includes(s.rest_min) ? "" : `Now ${s.rest_min} min, set elsewhere.`, cable || ""].filter(Boolean).join(" ") || (resting() ? "Resting now." : "Without a race, pass or command.");
  $("looksnote").textContent = !LOOKS.includes(s.looks_per_s) ? `Now ${s.looks_per_s} a second, set elsewhere.` : "More notices a video transmitter sooner, fewer saves more.";
  sayWay("savsending", "saving");
}

