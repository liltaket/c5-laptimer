// ---------- on a TV ----------
// ?tv in the address: the whole screen is the board, large enough to read across a room, and nothing on it needs a mouse. A
// TV that starts again shows the same: dark, or ?tv=light in daylight, and ?pilot= for one pilot alone. It follows the race.
// The look is the live link's on a TV (cloud/site).
const tvButton = () => `<button class="tvgo" data-tv="dark" title="Show on a TV" aria-label="Show on a TV">${icon('<rect x="2.5" y="4.5" width="19" height="13" rx="2.5"/><path d="M8 20.5h8"/>')}</button>`;
const tvEls = new Map(), tvSeen = new Map();   // pilot: its row, and the laps shown on it
let tv = null, tvOne = null, tvWarn = null, tvRest = 0;   // tv: null, "dark" or "light"; tvOne: the pilot shown alone; tvWarn: what stops the timing, as the page has it
function showTv(is, one = tvOne) {
  const u = new URL(location), q = u.searchParams; tv = is; tvOne = is === null ? null : one;
  for (const [k, x] of [["tv", tv], ["pilot", tvOne]]) x === null ? q.delete(k) : q.set(k, x);
  history.replaceState(history.state, "", u);
  const box = $("tv"), was = box.hidden; box.hidden = is === null; box.classList.toggle("light", is === "light"); document.documentElement.classList.toggle("ontv", is !== null);
  for (const e of [document.querySelector("header"), $("main"), $("simbar")]) e.inert = is !== null;
  if (is === null || was) { tvEls.clear(); tvSeen.clear(); box.innerHTML = ""; }
  tendScreen(); if (is !== null) drawTv(); else { if (document.fullscreenElement) document.exitFullscreen(); if (view === "timing") { renderTiming(); document.querySelector(".tvgo")?.focus({preventScroll: true}); } }
}
function tvTap(act, key) {
  if (act === "leave") return showTv(null);
  if (act === "one") return showTv(tv, tvOne === key ? null : key);
  if (tv !== null) return showTv(tv === "light" ? "dark" : "light");
  showTv("dark", mode === "practice" ? zoomed : null); tvUsed();
  document.documentElement.requestFullscreen?.().catch(() => {});   // not allowed here: it fills the window
}
// The pointer and the buttons are there while somebody uses them.
function tvUsed() { if (tv === null) return; $("tv").classList.add("used"); clearTimeout(tvRest); tvRest = setTimeout(() => $("tv").classList.remove("used"), 3000); }
for (const t of ["pointermove", "pointerdown", "keydown"]) addEventListener(t, tvUsed, {passive: true});
addEventListener("keydown", e => { if (e.key === "Escape" && tv !== null) showTv(null); });
document.addEventListener("fullscreenchange", () => { if (!document.fullscreenElement && tv !== null) showTv(null); });
// What it shows: {title, sub, clock, rows, race: the round}. The rows are practiceStats()' or roundView()'s.
function tvView() {
  const S = session(), now = timerNow();
  if (mode !== "race" && !busyState(S.state) && S.state !== "waiting") {
    const v = practiceStats(); return {title: stoppedAt() == null ? "Practice" : "Practice stopped", sub: "", clock: awayNow() ? null : v.time, rows: v.rows};
  }
  const rd = roundSel === "session" ? S.rounds.at(-1) : shownRound(S), v = rd ? roundView(rd) : raceView(), last = rd === S.rounds.at(-1), live = !!rd && rd.start <= now && rd.end_ms == null;
  for (const r of v.rows) { lastSays(r, v.rows.find(x => x.isFast)?.best); r.cur = live && r.in && !r.done ? now - r.at : null; }
  return {title: rd ? roundName(rd) : "Race", sub: S.state === "waiting" && last ? `Next round${heatsOn() ? `, heat ${heatName(prefs.heatNext)}` : ""}` : cap(rd ? `${heatSay(rd)}${fmtSay(rd)}` : `${heatsOn() ? `heat ${heatName(prefs.heatNext)}, ` : ""}${fmtSay(fmtNow())}`),
    clock: rd?.end_ms != null && !(last && S.state === "waiting") ? rd.end_ms - rd.start : raceClock(S), rows: v.rows, race: v.rd};
}
const tvLong = r => Math.max(r.last, r.avg, r.best) >= 99995;   // 100 seconds and more
const tvPace = r => `<i class="tvpace" style="transform:scaleX(${(r.best && r.cur != null ? Math.min(1, r.cur / r.best) : 0).toFixed(3)})"></i>`;
const tvSay = r => { const [t, c] = r.p.on === false ? ["Off", ""] : deltaOf(r); return `<span class="tvsay ${c}">${t}</span>`; };
// How much smaller the times are where this computer's letters are wider than the columns were made for: the last lap's figures, and a gap as long as it gets.
let tvNarrow = 0;
function tvLetters() {
  const c = document.createElement("canvas").getContext("2d"), wide = (weight, text) => { c.font = `${weight} 100px ${getComputedStyle(document.body).fontFamily}`; return c.measureText(text).width; };
  return Math.min(1, 58 / wide(600, "0"), 375 / wide(400, "+123.45"));
}
function drawTv() {
  if (tv === null) return;
  const v = tvView(), [word, cls] = flying() ? ["Simulator is on", "warn"] : !online() ? [noLink(), !reachable ? "bad" : joining() ? "" : "warn"] : ["Live", "go"], one = v.rows.find(r => r.p.key === tvOne), race = v.race;
  const box = $("tv"); box.style.setProperty("--k", tvNarrow ||= tvLetters()); box.classList.toggle("race", !!race); box.classList.toggle("long", (one ? [one] : v.rows).some(tvLong));
  if (box.dataset.is !== `${!!one}` || !box.firstChild) { box.dataset.is = `${!!one}`; box.innerHTML = `<div class="tvtop"></div><div class="tvtopv"></div><div class="tvtools"><button data-tv="light" aria-label="Light or dark">${icon('<circle cx="12" cy="12" r="8.5"/><path fill="currentColor" d="M12 3.5a8.5 8.5 0 0 1 0 17z"/>')}</button><button data-tv="leave" aria-label="Leave the TV view">${icon('<path d="M6 6l12 12M18 6 6 18"/>')}</button></div><p class="tvwarn" role="alert"></p>${one ? `<div class="tvone"></div>` : `<div class="tvcols"></div><div class="tvrows"></div>`}`; tvEls.clear(); }
  const q = s => box.querySelector(s);
  morph(q(".tvtop"), `${document.querySelector(".brand .gig").outerHTML}<div>${one ? `<h1>${chip(one.p.seat, one.p.mhz)}${given(one.p) || UNKNOWN_CUT}</h1>` : `<h1>${v.title}</h1><p>${v.sub ? esc(v.sub) : ""}</p>`}</div><div class="tvtime"><b class="t">${v.clock == null ? "–" : clockParts(v.clock)[0]}</b><span class="${cls}"><i></i>${word}</span></div>`);
  morph(q(".tvwarn"), tvWarn ? `<b>${tvWarn.title}</b> ${String(tvWarn.text || "").replace(/<[^>]+>/g, "")}` : flying() ? "New laps show here when the simulator is off." : "");
  drawTvTop(q(".tvtopv"));
  if (one) return drawTvOne(q(".tvone"), one, race);
  morph(q(".tvcols"), !v.rows.length ? "" : ["", "Pilot", "Last lap", "", "Best", "Average", ...(race ? ["Gap"] : []), "Laps"].map(h => `<span>${h}</span>`).join(""));
  const rows = q(".tvrows"); rows.style.setProperty("--n", v.rows.length);
  if (!st?.slots || !v.rows.length) { tvEls.clear(); return morph(rows, `<p class="tvempty">${st?.slots ? "No channels on" : noChannelsYet()}</p>`); }
  slideRows(tvEls, v.rows.map(r => `${r.p.key}:${r.pos}:${r.n}`).join(), 600, () => {
    const els = v.rows.map(r => {
      let el = tvEls.get(r.p.key); if (!el) { el = Object.assign(document.createElement("button"), {className: "tvrow"}); el.dataset.tv = "one"; el.dataset.key = r.p.key; tvEls.set(r.p.key, el); }
      if (el.dataset.hue !== `${r.p.seat}`) { el.dataset.hue = r.p.seat; el.style.cssText = hue(r.p.seat); }
      morph(el, `<span class="tvpos">${r.pos || "–"}</span><span class="tvwho">${chip(r.p.seat, r.p.mhz)}<b>${given(r.p) || UNKNOWN_CUT}</b></span><b class="tvlast">${sec(r.last)}</b>${tvSay(r)}<span class="${r.isFast ? "fast" : ""}">${sec(r.best)}</span><span>${sec(r.avg)}</span>${race ? `<span>${r.gap}</span>` : ""}<span>${race?.end_by === "laps" ? `${r.n}/${race.laps}` : r.n}</span>${tvPace(r)}`);
      tvHit(el, r); return el;
    });
    if (rows.childElementCount !== els.length || els.some((e, i) => rows.children[i] !== e)) rows.replaceChildren(...els);
  });
}
// A new lap: the row lights up in the pilot's colour.
function tvHit(el, r) {
  const was = tvSeen.get(r.p.key); tvSeen.set(r.p.key, r.n); if (was === undefined || r.n <= was) return;
  replay(el, "tvhit");
}
function drawTvOne(box, r, race) {
  let n = 0; const laps = race ? r.lapAt.map(x => ({lap: x.ms, unsure: x.unsure})) : r.at.slice(1), fact = (k, x, c = "") => `<div><small>${k}</small><b class="${c}">${x}</b></div>`;
  box.style.cssText = hue(r.p.seat); box.dataset.tv = "one"; box.dataset.key = r.p.key;
  morph(box, `<div class="tvbig"><b>${sec(r.last)}</b>${tvSay(r)}<div class="tvbar">${tvPace(r)}</div><div class="tvfacts">${fact("This lap", r.cur != null ? sec1(r.cur) : "–")}${fact("Best", sec(r.best), r.isFast ? "fast" : "")}${fact("3 in a row", sec(r.best3))}${fact("Average", sec(r.avg))}${fact("Laps", race?.end_by === "laps" ? `${r.n}/${race.laps}` : r.n)}</div></div>
    <ol>${laps.map(({lap: x, unsure}) => x ? `<li class="${unsure ? "" : x === r.best ? r.isFast ? "fast" : "pb" : ""}"><span>Lap ${++n}</span><em>${lapSay(x, r.best, unsure)}</em><b>${sec(x)}</b></li>` : `<li class="brk">New run</li>`).reverse().slice(0, 12).join("")}</ol>`);
  tvHit(box, r);
}

