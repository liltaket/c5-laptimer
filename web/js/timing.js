// ---------- timing view ----------
// The race keeps practice's shape: the bar with the clock and the next step, then the board. The page is
// made once and only its numbers change, so a round starting or a format set on another phone moves nothing.
let racePop = null;     // what is unfolded from the bar: "format", "final" or null
let boardKey = "";      // the round on the board, so picking another does not light its laps as new
function renderTiming() { if (!st?.slots && $("psheet")?.firstElementChild) closeSheet(); keepTyped(drawTiming); }   // its channels are gone, and so would be the way out of it
// Drawn anew by itself, such as when another page changed something: a name being typed stays, and the place in it.
function keepTyped(draw) {
  const find = () => document.querySelector("#pickform input"), was = find(), {value, selectionStart: a, selectionEnd: b} = was || {}, on = !!was && was === document.activeElement; draw();
  const now = find(); if (!was || !now || now === was) return;
  now.value = value; if (on) { now.focus({preventScroll: true}); now.setSelectionRange(a, b); }
}
function drawTiming() {
  if (mode === "practice") return renderPractice();
  const S = session(), sess = roundSel === "session", kind = sess ? "session" : "round";
  if ($("main").firstElementChild?.dataset.kind !== kind) {
    $("main").innerHTML = `<div class="prac race" data-kind="${kind}"><div id="panel"></div><div id="heats"></div>
      <div class="rankrow"><div><h1 id="lbh"></h1><p id="lbsub"></p></div><div class="rk"><div id="rtabs"></div>${tvButton()}</div></div>
      ${sess ? `<div id="sesshead"></div>` : ""}
      <div class="lb ${kind}"><div class="cols" id="cols"></div><div id="rows"></div></div>
      ${sess ? `<div id="sessfoot"></div>` : ""}<div id="splits"></div><div id="past"></div></div><div id="psheet"></div>`;
    rowEls.clear(); rowLaps.clear(); delete $("heats").dataset.at;
  }
  const rd = shownRound(S), f = fmtNow(), rankName = (RANKS.find(([k]) => k === f.rank) || RANKS[0])[1], key = `${kind}:${roundKeyOf(S, rd)}`;
  if (boardKey !== key) { boardKey = key; rowLaps.clear(); }
  morph($("cols"), (sess ? ["", "Pilot", rankName, f.rank === "best" ? "Laps" : "Best lap", "Rounds", "Gap"] : ["", "Pilot", "This lap", "Last lap", "Best", "Average", "Total", "Gap"]).map(h => `<span>${h}</span>`).join(""));
  $("lbh").textContent = sess ? "Session" : rd ? roundName(rd) : "Leaderboard";
  const sub = sess ? RANK_SAY[f.rank] : rd ? `${cap(`${heatSay(rd)}${fmtSay(rd)}${rd.holeshot ? "" : ", no holeshot"}`)}. ${rd.end_by === "laps" ? "Placed by who gets there first." : "Placed by laps, then by who got there first."}` : heatsOn() ? `Heat ${heatName(prefs.heatNext)} is up` : "", off = !sess && discarded(rd);
  const cut = sess ? S.rounds.filter(r => !r.final && r.end_ms != null && !discarded(r) && isShort(r)) : rd && Number.isFinite(rd.start) && isShort(rd) ? [rd] : [], coming = st?.older_coming && cut.some(r => r.short == null);   // coming: the dongle has started again and has the newest passes, so far
  morph($("lbsub"), `${coming ? "Earlier passes are still being read. " : cut.length ? `<b class="missed">${sess ? `Round ${cut.map(r => r.n).join(", ")}: some` : "Some"} passes did not reach this page, so laps may be too few.</b> ` : ""}${sess && lostRounds(S) ? `<b class="missed">${lostSayRounds(S)}</b> ` : ""}${off ? "Discarded: it does not count in the session." : esc(sub)}${!sess && rd?.end_ms != null ? ` <button class="lnk" data-off="${rd.n}">${off ? "Count it again" : "Discard round"}</button>` : ""}`);
  morph($("rtabs"), roundTabs(S));
  const tabs = $("rtabs").firstElementChild;   // many rounds scroll; the newest is in view
  if (tabs && tabs.dataset.n !== String(S.rounds.length)) { tabs.dataset.n = S.rounds.length; tabs.scrollLeft = tabs.scrollWidth; }
  if (sess) renderSessionHead(); drawPast();
  renderPanel(); renderBoard(); renderSheet(); renderLink();
}
// What the session counts: a round goes to who is first over the line, the session to the best of what each pilot flew, so their leaders can differ.
const RANK_SAY = {laps: "Placed by each pilot's best round: most laps, then the shortest time.",
  best: "Placed by the fastest lap of the finished rounds.",
  best3c: "Placed by the fastest three laps in a row in one round.",
  best3: "Placed by the three fastest laps of all finished rounds."};
const roundName = r => r?.final ? "Final" : r?.n ? `Round ${r.n}` : "Race";
const heatSay = rd => { const l = lineupOf(rd)?.l; return l ? `heat ${l}, ` : ""; };
const roundSay = r => { const l = lineupOf(r)?.l; return `${roundName(r)}${l ? `, heat ${l}` : ""}`; };
// Did the round run its course, or was it stopped before anyone had finished?
const roundOver = v => !!v.rows[0]?.done || (v.rd.end_by === "mins" && v.rd.end_ms != null && v.rd.end_ms >= v.rd.start + v.rd.mins * 60000);
// The rounds as tabs: the session first, then each round, the final last. None before the first round.
function roundTabs(S) {
  if (!S.rounds.length) return "";
  const sel = roundSel === "session" ? "session" : (shownRound(S)?.n ?? null);
  return `<div class="rtabs" role="group" aria-label="Round shown"><button data-round="session" aria-pressed="${sel === "session"}">Session</button>${S.rounds.map(r =>
    `<button data-round="${r.n}" ${discarded(r) ? `class="off"` : ""} aria-label="${cap(roundSay(r))}${discarded(r) ? ", discarded" : r.end_ms == null ? ", running" : ""}" aria-pressed="${sel === r.n}">${r.final ? "Final" : r.n}${lineupOf(r)?.l ? `<small>${lineupOf(r).l}</small>` : ""}${r.end_ms == null ? `<i class="live"></i>` : ""}</button>`).join("")}</div>`;
}
function renderSessionHead() { keepFocus(drawSessionHead); }
function drawSessionHead() {
  const S = session(), clearing = raceSent?.act === "session";
  $("sesshead").innerHTML = `<div class="sess-acts">${seg("rankseg2", "Rank the session by", "srank", RANKS, busyState(S.state) ? " disabled" : "")}</div>`;
  placeKnob("rankseg2", `[data-srank="${fmtNow().rank}"]`);
  $("sessfoot").innerHTML = `<div class="sess-acts"><button class="btn" data-act="csv" ${S.rounds.some(r => r.end_ms != null) ? "" : "disabled"}>Export CSV</button>${clearing
    ? `<button class="btn busy" disabled>Starting new session…</button>`
    : `<button class="btn" data-hold="newsess" ${busyState(S.state) || !S.rounds.length ? "disabled" : ""}>Hold for new session</button>`}
      ${utcOff == null ? `<span class="faint">The timer does not know the time of day, so the CSV has its own times.</span>` : ""}${clockNo ? `<span class="faint">${esc(cap(clockNo))}. <button class="lnk" data-act="clock">Use this device's clock</button></span>` : ""}</div>`;
}
const stepper = (attrs, val, what, least = false, most = false) => `<div class="step"><button ${attrs} data-d="-1" aria-label="Less ${what}" ${least ? "disabled" : ""}>−</button><span class="t">${val}</span><button ${attrs} data-d="1" aria-label="More ${what}" ${most ? "disabled" : ""}>+</button></div>`;
// The race's large button stays where it is and changes what it does, so a double tap, or the finger still on it, would
// press what came in its place. A press counts for what the button said when it began, and not in its first moment on
// the screen: by when the finger came down, as a page that is busy hears of it late.
const TURN_MS = 700;
const meaning = el => el?.dataset.act || el?.dataset.hold || "";
let mainIs = "", mainAt = -TURN_MS, pressOn = null, pressAt = null, pressT = 0;   // pressAt: also when what was pressed had no meaning
const lastPress = {};   // Practice's Stop and New session: when each was last pressed
function misTap(el) {
  const t = performance.now(), at = pressAt ?? t, a = meaning(el), again = ["pstop", "clear"].includes(a) && at - lastPress[a] < TURN_MS;
  if (pressOn != null && pressOn !== a || el.matches("#panel .main") && at - mainAt < TURN_MS || again) return true;
  lastPress[a] = t; return false;
}
function renderPanel() {
  const P = $("panel"); if (!P || view !== "timing" || mode !== "race") return;
  renderHeats();
  P.dataset.rx = receiverDown();
  const S = session(), f = fmtNow(), linked = online(), lt = st?.timer?.laprf, ltRace = !!lt?.race, cur = S.rounds.at(-1);
  const nextN = (cur?.n || 0) + 1, name = roundSay(cur), no = startNot(), nextHeat = heatsOn() ? `heat ${heatName(prefs.heatNext)}` : "", busyAct = raceSent && raceSent.act !== "session" ? raceSent : null;
  const ltLine = (lt?.client ? `<p class="lt"><i></i>${ltRace ? "LiveTime is running a race" : "LiveTime connected"}</p>` : "") + lostLine("race") + lostLine("seat");
  const stat = (k, id, v = "") => `<div class="sb-stat ${id === "p-fast" ? "fastest" : ""}"><span class="sb-k">${k}</span><b class="t" ${id ? `id="${id}"` : ""}>${v}</b></div>`;
  const clock = (dot, k) => `<div class="sb-clock"><span class="sb-k">${dot ? `<i class="dot ${dot}"></i>` : ""}<span id="p-state">${k}</span></span><b class="t" id="p-clock"></b></div>`;
  const bar = (left, acts) => {
    morph(P, `${ltLine}<div class="sbar">${left}<div class="sb-acts">${acts}</div></div>`);
    const main = P.querySelector(".main"), now = main && meaning(main); if (now && now !== mainIs) { if (mainIs) { mainAt = Infinity; setTimeout(() => { mainAt = performance.now(); }); } mainIs = now; }   // busy in between, and back to the same: no new button
  };
  if (S.reading) { bar(clock("", flying() ? "Waiting" : linked && st.race_mode === false ? "Update the timer to race" : linked || !st && reachable ? READING : noLink()), ""); return tickPanel(); }
  if (busyState(S.state)) {
    racePop = null;
    const staged = S.state === "staged";
    bar(clock(staged ? "wait" : "go", staged ? `${name}: waiting for the start tone` : name) + (staged ? "" : stat("Lap", "p-lap") + stat("Fastest lap", "p-fast")),
      busyAct ? `<button class="cta ghost busy main" disabled>${staged ? "Cancelling…" : "Stopping…"}</button>`
        : staged ? `<button class="cta ghost main" data-act="abort">Cancel start</button>` : `<button class="cta main" data-hold="stop">Hold to stop</button>`);
    return tickPanel();
  }
  // Idle, or waiting for auto-start: the last round's result, then the format and the next start.
  const waiting = S.state === "waiting", done = !waiting && cur?.end_ms != null ? roundView(cur) : null, w = done?.rows[0], over = done && roundOver(done);
  const left = startWait ? clock("wait", startWait.say) : done && discarded(cur) ? `<div class="sb-clock"><span class="sb-k"><span id="p-state">${name}</span></span><b class="w">Discarded</b></div>`
    : done ? `<div class="sb-clock"><span class="sb-k"><span id="p-state">${name} ${byLimit(cur) ? `ended at the ${cur.mins} min limit` : `${over ? "finished in" : "stopped at"} ${mmss(cur.end_ms - cur.start)}`}</span></span>
      <b class="w">${w?.n ? `<span>${esc(w.p.name)}</span> ${over ? "wins" : "led"}` : "No laps timed"}</b></div>
      ${w?.n ? stat("Laps", "", `${w.n}<small>in ${mmss(w.total)}</small>`) + stat("Fastest lap", "p-fast") : `<p class="sb-hint">Check the <a href="#settings" data-sec="channels">channels in Settings</a>.</p>`}`
    : waiting ? clock("wait", `Round ${nextN}${nextHeat ? `, ${nextHeat},` : ""} starts in`)
    : clock("", flying() ? "Waiting" : tieStep() === "forgetting" ? "Forgetting a timer" : !linked ? noLink() : safeMode() ? "The timer is in safe mode" : receiverDown() ? "The 5.8 GHz receiver has stopped" : ltRace ? "LiveTime is running a race" : no ? esc(no) : !raceSeats().length ? "No channels on" : "Ready")
      + stat("Pilots", "", heatsOn() ? `${placed().length}<small>in ${prefs.heats.length} heats</small>` : Object.keys(heatWho(0)).length) + stat("Start tone", "", `${f.delay_min === f.delay_max ? f.delay_min : `${f.delay_min}–${f.delay_max}`} s<small>after Start</small>`);
  const canStart = linked && !no && !receiverDown() && raceNeeds().length && !ltRace && !busyAct && !startWait, starting = busyAct?.act === "start";
  const qualified = !waiting && S.rounds.some(r => !r.final && r.end_ms != null && !discarded(r));
  if (!finalLaps) finalLaps = f.laps;
  if (racePop === "final" && !qualified) racePop = null;
  const pop = (id, lbl, body) => `<div class="rules"><button class="cta ghost" data-racepop="${id}" aria-expanded="${racePop === id}">${lbl}</button><div class="rulespop" ${racePop === id ? "" : "hidden"}>${body}</div></div>`;
  const limitField = mins => `<div class="field"><span>Time limit</span>${stepper("data-lstep", `${mins} min`, "time")}</div>`;
  const auto = f.auto ? `, auto ${(AUTOS.find(([s]) => s === f.auto) || [0, `${f.auto} s`])[1]}` : "";
  bar(left, `${pop("format", `${cap(fmtSay(f))}${auto}`, `
      <div class="field"><span>Ends after</span>${seg("fmtseg", "A round ends after", "fmt", [["laps", "Laps"], ["mins", "Time"]])}</div>
      <div class="field"><span>${f.end_by === "laps" ? "Laps" : "Minutes"}</span>${stepper("data-rstep", f.end_by === "laps" ? f.laps : f.mins, f.end_by === "laps" ? "laps" : "minutes")}</div>
      ${f.end_by === "laps" ? limitField(f.mins) : ""}
      ${shortestField("data-rshort", f.min_lap_ms, !f.min_lap_ms)}
      <div class="field"><span>Holeshot<small>The first pass starts the clock</small></span>${sw(f.holeshot, 'data-act="holeshot"', "Holeshot: the first pass starts the pilot's clock")}</div>
      <div class="field"><span>Auto-start</span>${seg("autoseg", "Start the next round by itself after", "auto", AUTOS)}</div>`)}
    ${qualified ? pop("final", "Final", `<div class="field"><span>First to</span>${stepper("data-fstep", `${finalLaps} lap${finalLaps > 1 ? "s" : ""}`, "laps in the final")}</div>${limitField(f.end_by === "laps" ? f.mins : limitMins())}${heatsOn() && racePop === "final" ? `
      <p class="fin-k">The best ${Object.keys(finalWho()).length} of the session</p><ul class="fin">${whoList(finalWho()).map(p => `<li>${chip(p.seat, p.mhz)}<span>${esc(p.name)}</span>${p.moved ? `<small>new channel</small>` : ""}</li>`).join("")}</ul>` : ""}${lostRounds(S) ? `<p class="fin-k">${lostSayRounds(S)}</p>` : ""}
      <button class="cta go" data-act="final" ${canStart ? "" : "disabled"}>Start the final</button>`) : ""}
    ${waiting && !startWait ? (busyAct?.act === "abort" ? `<button class="cta halt busy" disabled>Stopping…</button>` : `<button class="cta halt" data-act="abort">Stop countdown</button>`) : ""}
    ${startWait ? `<button class="cta ghost main" data-act="abort">Cancel start</button>` : starting ? `<button class="cta go busy main" disabled>Starting…</button>`
      : `<button class="cta go main" data-act="start" ${canStart ? "" : "disabled"}>${waiting ? "Start now" : nextHeat ? `Start ${nextHeat}` : `Start round ${nextN}`}</button>`}`);
  if (racePop === "format") placeFormat();
  tickPanel();
}
// The marks under the chosen format; they need the popover open to be measured.
function placeFormat() {
  const f = fmtNow();
  placeKnob("fmtseg", `[data-fmt="${f.end_by}"]`);
  if ($("autoseg")) { if (AUTOS.some(([s]) => s === f.auto)) placeKnob("autoseg", `[data-auto="${f.auto}"]`); else segKnob("autoseg", `[data-auto="${f.auto}"]`); }
}
function openRacePop(id) {
  racePop = id; if (id === "final") finalLaps = fmtNow().laps;
  renderPanel();
}
const lostLine = about => { const w = waitSay(about), t = w || lostSay(about); return t && `<p class="note ${w ? "" : "bad"} lost">${esc(t)}</p>`; };
// What the race's clock shows: the time flown, the time left, or the time to the next round.
function raceClock(S) {
  const cur = S.rounds.at(-1), now = timerNow(), f = S.state === "staged" && cur ? cur : fmtNow(), full = x => x.end_by === "mins" ? x.mins * 60000 : 0;
  if (S.state === "waiting") return (S.next ?? now) - now;
  if (S.state !== "running" && S.state !== "finishing") return full(f);
  if (!cur) return 0;
  const el = Math.max(0, now - cur.start);
  return !full(cur) ? el : S.state === "finishing" ? 0 : Math.max(0, full(cur) - el);
}
function tickPanel() {
  if (view !== "timing" || mode !== "race") return;
  const S = session();
  if (prevEff && prevEff.state !== S.state) { syncRaceFlow(); return; }   // staged -> running right on the start mark
  const put = (id, html) => { if ($(id)) morph($(id), html); };
  const cur = S.rounds.at(-1), v = cur && S.state !== "staged" ? roundView(cur) : null;
  if (v) { const b = v.rows.find(r => r.isFast); put("p-fast", b ? `<span class="fast">${sec(b.best)}</span><small>${esc(b.p.name)}</small>` : "–"); }
  const c = $("p-clock"); if (!c) return;
  const now = timerNow(), ms = raceClock(S);
  if (S.state === "running" || S.state === "finishing") {
    if (cur) {
      const timed = cur.end_by === "mins", over = timed && !ms;
      put("p-state", `${roundSay(cur)}${over ? ": time is up, last laps" : timed ? ": time left" : ""}`);
      put("p-lap", timed ? `${(v.lead.n || 0) + 1}` : `${Math.min(cur.laps, (v.lead.n || 0) + 1)}<small>of ${cur.laps}</small>`);
    }
  } else if (S.state === "waiting") {
    if (S.next != null && ms > 0 && ms <= 10500 && autoWarnNext !== S.next) {
      autoWarnNext = S.next;
      if (prefs.callouts.on) { say(nextRoundText(), ["next_round"]); calledHeat = heatsOn() ? heatName(prefs.heatNext) : null; }
    }
  }
  const [a, b] = clockParts(ms); put("p-clock", `${a}<span class="ms">${b}</span>`);
}
// Rows slide to a new place when draw() moves them. They are measured only when what they stand by (is) has changed.
const slidIs = new WeakMap();
function slideRows(els, is, ms, draw) {
  if (slidIs.get(els) === is) return draw();
  slidIs.set(els, is); const first = new Map(); for (const [k, el] of els) if (el.isConnected && el.className.includes("row")) first.set(k, el.getBoundingClientRect().top);
  draw();
  for (const [k, el] of els) {
    if (!first.has(k) || !el.isConnected) continue;
    const dy = first.get(k) - el.getBoundingClientRect().top;
    if (Math.abs(dy) > 1) motion(el, [{transform: `translateY(${dy}px)`}, {transform: "none"}], ms);
  }
}
// Lit once: a row put in another place would else light up again.
document.addEventListener("animationend", e => { if (/^(hit|flash|tvhit)$/.test(e.animationName)) e.target.classList.remove("hit", "tvhit"); });
const rowEls = new Map();
const rowLaps = new Map();   // pilot: laps shown on its row, to light the row on a new one
const CELLS = ["cur", "last", "best", "avg", "total", "gap"];
const SCELLS = ["val", "second", "rounds", "gap"];
// A pilot's row, made again only when its name, channel or colour change. It opens the pilot's laps.
function rowEl(p, cells = CELLS) {
  const sig = `${p.name}|${p.mhz}|${p.seat}`;
  let el = rowEls.get(p.key); if (el?.dataset.sig === sig) return el;
  el = document.createElement("button"); el.className = "row"; el.dataset.sig = sig; el.dataset.pseat = p.key; el.style.cssText = hue(p.seat);
  el.innerHTML = `<span class="pos t"></span><span class="who"><span class="nm">${chip(p.seat, p.mhz)}<b>${showName(p)}</b></span><span class="under t"><span data-k="laps"></span><span class="sub"></span></span></span>
    ${cells.map(k => `<span class="n t ${k === "last" || k === "val" ? "a" : k === "gap" ? "g" : ""}" data-k="${k}"></span>`).join("")}`;
  rowEls.set(p.key, el); return el;
}
function renderBoard() {
  const box = $("rows"); if (!box || view !== "timing" || mode !== "race") return;
  const say = html => { morph(box, `<p class="empty">${html}</p>`); box.dataset.order = ""; }, S = session(), sess = roundSel === "session";
  // Before the first round the heats above say it all: no board without a time on it.
  const early = !sess && !!st?.slots && !S.reading && !S.rounds.length && !busyState(S.state) && raceNeeds().length > 0;
  const out = early || !st?.slots ? outSay() : "";
  for (const e of [box.parentElement, $("lbh"), $("lbsub")]) e.hidden = early && !(out && e === box.parentElement); document.querySelector(".rankrow .tvgo").hidden = early;
  document.querySelector(".rankrow").hidden = early && narrow.matches && !$("rtabs").firstElementChild;
  $("cols").hidden = !!out;
  if (out || !st?.slots) return say(out || noChannelsYet());
  if (!raceNeeds().length) return say(noChannels());
  const v = sess ? sessionView() : raceView(), rd = v.rd || {end_by: "laps", laps: 0};
  if (sess && !v.rounds) return say("No round has finished yet.");
  slideRows(rowEls, `${boardKey},${v.rows.map(r => `${r.p.key}:${r.pos}:${r.n ?? r.laps}`)}`, 400, () => fillBoard(v, rd, sess, box));
}
function fillBoard(v, rd, sess, box) {
  const els = v.rows.map(r => rowEl(r.p, sess ? SCELLS : CELLS)), order = els.map(el => el.dataset.pseat + el.dataset.sig).join();
  if (box.dataset.order !== order) { box.replaceChildren(...els); box.dataset.order = order; }
  const live = !sess && rd.start <= timerNow() && rd.end_ms == null;
  v.rows.forEach((r, i) => {
    const el = els[i], set = (k, val) => setText(el.querySelector(`[data-k=${k}]`), val);
    const sub = html => morph(el.querySelector(".sub"), html);
    setText(el.querySelector(".pos"), r.pos || "–");
    el.classList.toggle("lead", r.pos === 1);
    if (sess) {
      const [k, val] = v.rank === "best" ? ["Laps", r.laps || "–"] : ["Best", sec(r.best)];
      set("val", r.say); set("second", val); set("rounds", r.rounds || "–"); set("gap", r.gap);
      sub(`<span>${k} <b>${val}</b></span><span>Rounds <b>${r.rounds || "–"}</b></span>`);
      return;
    }
    const lc = el.querySelector("[data-k=laps]"), lk = `${rd.end_by}:${r.n}/${rd.laps}`;
    if (lc.dataset.v !== lk) {
      lc.dataset.v = lk;
      lc.innerHTML = rd.end_by !== "laps" ? `${r.n} lap${r.n === 1 ? "" : "s"}` : rd.laps > 10 ? `${r.n} of ${rd.laps} laps`
        : `<span class="ldots" role="img" aria-label="${r.n} of ${rd.laps} laps">${Array.from({length: rd.laps}, (_, i) => `<i class="${i < r.n ? "on" : ""}"></i>`).join("")}</span>`;
    }
    el.classList.toggle("doubt", r.startDoubt || r.lapAt.some(l => l.doubt)); const was = rowLaps.get(r.p.key); rowLaps.set(r.p.key, r.n);
    if (was != null && r.n > was) replay(el, "hit");   // a lap: the row lights in its colour
    set("cur", r.done ? "Done" : live && r.in ? sec1(Math.max(0, timerNow() - r.at)) : "–");
    set("last", sec(r.last)); set("best", sec(r.best)); set("avg", sec(r.avg));
    el.querySelector("[data-k=best]").classList.toggle("fast", !!r.isFast);
    set("total", r.total ? mmss(r.total) : "–"); set("gap", r.gap);
    sub(r.best ? `<span>Best <b class="${r.isFast ? "fast" : ""}">${sec(r.best)}</b></span>` : "");
  });
}
// One pilot's laps in the round shown, or in every finished round of the session: {r: the pilot's numbers, items: laps and headings}.
function raceLaps(who) {
  const S = session(), sess = roundSel === "session", one = shownRound(S);
  const views = (sess ? S.rounds.filter(r => !r.final && r.end_ms != null && !discarded(r)) : one ? [one] : []).map(rd => roundView(rd));
  const items = []; let all = [], sure = [], best3 = 0, isFast = false, p = null;
  for (const v of views) {
    const r = v.rows.find(x => x.p.key === who); if (r) p = r.p; if (!r || !r.in && !r.out.length) continue;
    if (sess) items.push({brk: roundName(v.rd)});
    const id = at => passId({seat: r.p.seat, ms: at}), its = r.out.map(x => ({gone: true, id: id(x.at), at: x.at, l: x.ms})); if (r.holeshotAt != null) its.push({id: id(r.holeshotAt), at: r.holeshotAt, l: r.holeshotAt - v.rd.start, doubt: r.startDoubt});
    r.lapAt.forEach((l, i) => its.push({n: i + 1, id: id(l.at), at: l.at, l: l.ms, doubt: l.doubt, unsure: l.unsure, legs: legLine(splitOf(p.seat, l.at)), pos: 1 + v.rows.filter(o => o !== r && o.lapAt[i] && o.lapAt[i].at < l.at).length}));
    items.push(...its.sort((a, b) => a.at - b.at)); all = all.concat(r.laps); sure = sure.concat(r.sure.filter(Boolean)); if (r.best3 && (!best3 || r.best3 < best3)) best3 = r.best3;
    isFast = isFast || !sess && r.isFast;
  }
  p ||= (sess ? everyone() : roundPilots(one)).find(x => x.key === who);
  const any = fmtNow().rank === "best3";   // what the session is ranked by: any three laps
  return p && {r: {p, n: all.length, best: bestOf(sure), avg: avgOf(all), best3: any ? fast3(sure) : best3, any, isFast}, items};
}

