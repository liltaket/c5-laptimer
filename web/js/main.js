// ---------- shared ----------
// A message stands over a warning, not on it.
function overWarning() { const b = document.querySelector(".banner"); if (!$("toast").hidden) $("toast").style.setProperty("--ban", b?.offsetHeight && getComputedStyle(b).position === "fixed" ? `${b.offsetHeight + 8}px` : "0px"); }
function copyText(text) {   // no clipboard for a page over plain http. -> whether it went
  const t = Object.assign(document.createElement("textarea"), {value: text}); t.style.position = "fixed"; document.body.append(t); t.select();
  const ok = document.execCommand("copy"); t.remove(); return ok;
}
function toast(t, {act, run, ms = 2200} = {}) {   // act: a button in it, and what it does
  if (t === SIM_ON) { ms = 5000; act = "Stop simulator"; run = SIM.turn; }
  const el = $("toast"); el.textContent = t; el.hidden = false; overWarning(); clearTimeout(toast.h); toast.h = setTimeout(() => el.hidden = true, ms);
  if (act) el.append(Object.assign(document.createElement("button"), {textContent: act, onclick: () => { el.hidden = true; run(); }}));
}
function placeKnob(id, sel) { const seg = $(id), on = seg?.querySelector(sel); if (!on) return; const k = seg.querySelector("i"); k.style.width = `${on.offsetWidth}px`; k.style.transform = `translateX(${on.offsetLeft - 3}px)`; seg.querySelectorAll("button").forEach(b => b.setAttribute("aria-pressed", b === on)); }
const viewOf = () => HASH_VIEWS[location.hash] || "timing";   // as `view` starts
let gotoSec = location.hash === "#update" || fwChain ? "update" : spotCame && !setupCame ? "music" : null;   // the Settings section to show once Settings is drawn
// A section asked for from elsewhere stays in view while the sections above it fill in (the timer's
// settings and hardware report arrive a moment later), for 3 s or until the user scrolls.
let pinSec = null;
function showSec(id, smooth) {
  if (isHidden(id)) { gotoSec = id; return renderSettings(); }   // draws all of it, and comes back here
  const pg = pageOf(id);
  openPage(pg);
  if (id !== "update") $(`s-${id}`)?.querySelectorAll("details.deep").forEach(d => { d.open = true; });   // a link here asks for the details (not the update's: its card says it)
  if (id === pg) return;   // the page itself: its top
  $(`s-${id}`)?.scrollIntoView(smooth ? {behavior: "smooth"} : undefined);
  pinSec = {id, until: performance.now() + 3000};
}
new ResizeObserver(() => { if (pinSec && view === "settings" && performance.now() < pinSec.until) $(`s-${pinSec.id}`)?.scrollIntoView(); }).observe($("main"));
for (const t of ["wheel", "touchstart", "keydown"]) addEventListener(t, () => { pinSec = null; }, {passive: true});
let navIs = "";
function navSync() {
  const cur = view === "timing" ? mode : view, name = direct() ? "Timer" : st || flying() ? "Dongle" : ""; if (navIs === cur + name) return;
  navIs = cur + name;
  document.querySelectorAll(".tabs [data-nav]").forEach(b => b.setAttribute("aria-current", b.dataset.nav === cur ? "page" : "false"));
  $("setlink").setAttribute("aria-current", view === "settings" ? "page" : "false");
  const on = document.querySelector(".tabs [aria-current=page]"), m = $("tabmark");
  if (on && m) {
    const y = `translateY(${on.offsetTop}px)`, h = `${on.offsetHeight}px`;
    if (m.style.transform !== y || m.style.height !== h) {
      const first = !m.style.height;   // its first place: no slide in
      if (first || calm.matches) m.style.transition = "none";
      m.style.transform = y; m.style.height = h;
      if (first || calm.matches) { m.offsetWidth; m.style.transition = ""; }
    }
  }
  $("devname").textContent = name;
}
addEventListener("resize", () => { $("tabmark").style.height = navIs = ""; navSync(); });   // a new layout: the marker jumps, it does not slide
const enter = () => motion($("main"), narrow.matches ? [{opacity: 0}, {opacity: 1}] : [{opacity: 0, transform: "translateY(6px)"}, {opacity: 1, transform: "none"}], 200);   // on a phone Start is fixed inside it, and would jump
let viewWas = null;
function render(stays) {   // stays: the same view with something new in it, and a setup open over it goes on
  if (view !== "settings") lentExpert = false;
  if (viewWas === "settings" && view !== "settings" && unsent() && !chSending) toast("Channel changes are not sent to the timer yet", {act: "Send", run: () => saveChannels().catch(() => {}), ms: 8000});
  if (!landing && !stays) closePair();
  viewWas = view; sheetSeat = lapOpen = null; document.querySelector("header").inert = false;
  leavePop();
  navSync();
  if (view === "timing") renderTiming();
  else if (view === "signal") renderSignal();
  else { stn = null; tmr = null; const pg = setNarrow.matches && !gotoSec && history.state?.page; setList = !pg; if (pg) setPage = pg; renderSettings(); pollHw(); otaPoll(); }
  enter();
}
function setMode(m) {
  if (m === mode) return;
  mode = m; const u = new URL(location); u.searchParams.set("mode", mode); history.replaceState(null, "", u);
  navSync(); renderTiming(); enter();
}
function goTo(k) {
  if (k === "practice") toPractice();   // the timer still has a race's channels
  if (view === "timing") return setMode(k);
  mode = k; view = "timing"; simLeft();
  const u = new URL(location); u.searchParams.set("mode", mode); u.hash = ""; history.pushState(null, "", u);
  scrollTo(0, 0); render();
}
// Back and forward, and links to #signal and #settings: the view from the hash, the mode from ?mode=.
function fromUrl() {
  const v = viewOf(), m = new URLSearchParams(location.search).get("mode") === "race" ? "race" : "practice";
  if (location.hash === "#update") { if (view === "settings" && v === view) return showSec("update", true); gotoSec = "update"; }
  if (v === view && m === mode) return;
  view = v; mode = m; simLeft(); scrollTo(0, 0); render();
}
addEventListener("hashchange", fromUrl);
addEventListener("popstate", () => {
  const was = view; fromUrl(); if (was !== "settings" || view !== was || !setNarrow.matches) return;
  if (history.state?.page) openPage(history.state.page); else if (!setList) closePage();
});
document.addEventListener("visibilitychange", () => { if (!document.hidden) pollHw(); });
// A new one in Practice; the one before can be taken back.
function startSession() {
  if (prefs.raced || raceOwns()) toPractice();   // raced is one for all timers, the hold each timer's own
  const wasActive = practiceView().active, b = boot(), {from, stops: were} = practiceIs();
  const lastBootMs = passes.reduce((m, p) => p.boot === boot() && p.ms > m ? p.ms : m, 0);
  setPractice({from: Math.max(1, Math.round(timerNow()), lastBootMs + 1), stops: []}); gogDo.add("fresh"); renderTiming();
  const sb = $("psbar"); if (sb) replay(sb, "fresh");
  if (wasActive) toast("New practice session", {act: "Undo", ms: 10000, run: () => { if (b !== boot()) return; setPractice({from, stops: were || []}); gogDo.add("best"); if (view === "timing") renderTiming(); }});
  else toast("Practice session started");
  playPracticeTone();
  if (prefs.callouts.on) say(wasActive ? "New session" : "Practice started", [wasActive ? "new_session" : "practice_started"]);
}
// What a press does: data-act="…" by its word, the others by the attribute, which holds a value. In pairing data-tie (TIE).
const showBox = (id, on = true) => { $(id).hidden = !on; };
const ACT = {
  expert: () => flipExpert(),
  mph() { prefs.mph = !prefs.mph; savePrefs(); drawCourse(); drawSplits(); },
  start: () => startRace(false),
  final: () => startRace(true),
  abort: () => stopRace("abort"),
  setlevels: () => setLevels(),
  earlier() {
    restartAt = -Infinity; pastOpen = true; roundSel = "session";
    if (view === "timing" && mode === "race") renderTiming(); else document.querySelector("[data-nav=race]").click();
    $("archbox")?.scrollIntoView({block: "center"}); renderLink();
  },
  pastmore() { pastShow += PAST_STEP; drawPast(); tendPast(); },
  pastask() { pastAsk = true; drawPast(); },
  pastkeep() { pastAsk = false; drawPast(); },
  pastclear: () => clearPast(),
  addrno: () => pickAddress(addr.number),
  addrgo: () => moveAddress(),
  csv: () => download(csvName(sessionData()), sessionCsv(sessionData())),
  clock: () => giveTime(true),
  wake(el) {   // any command does, and it listens already
    const back = () => { el.disabled = false; el.textContent = "Wake it now"; }; el.disabled = true; el.textContent = "Waking";
    command("cmd=listen&on=1").then(() => setTimeout(() => { if (el.isConnected && resting()) { back(); toast("The timer did not wake. Try again."); } }, WAKE_MS), back);
  },
  pstop() { unlockAudio(); stopSession(); },
  clear() { unlockAudio(); startSession(); },
  holeshot: () => setFormat({holeshot: !fmtNow().holeshot}),
  discard() { draft = st.slots.map(s => ({...s})); renderPilots(); },
  shuffle() { moving = null; setHeats(prefs.heats.length, true); renderTiming(); },
  putback: () => putBack(true),
  putbackno: () => putBack(false),
  addheat() { addHeat(); renderTiming(); },
  leaveheat() { leaveHeat(moving); moving = null; renderTiming(); },
  stay() { moving = null; renderTiming(); },
  setback: () => tieSub ? endSeek() : toList(),
  calall: () => calibrate("all", "fly"),
  calfly: () => calibrate(pilots().map(p => p.seat).filter(i => st.detect.seats[i].cal === "failed"), "fly"),
  calcancel: () => calibrate("all", "cancel"),
  shareall: () => sendDet("cmd=detect&linked=1", "linked", detEdit.linked = true),
  savech: () => saveChannels(),
  seatson: () => toPractice(),
  saytest: () => testCallout(),
  testbackup: () => testCallout(true),
  poweroff: () => showBox("offconfirm"),
  poweroffno: () => showBox("offconfirm", false),
  poweroffyes() {
    showBox("offconfirm", false);
    command("cmd=poweroff").then(() => { watch("power", () => !!power()?.turning_off, good => { if (good) toast("The timer turns off in 10–15 s"); renderBattery(); }); renderBattery(); }).catch(() => {});
  },
  restart() { restartSay = {text: "", cls: ""}; renderRestart(); showBox("rsconfirm"); },
  restartno: () => showBox("rsconfirm", false),
  restartyes() { showBox("rsconfirm", false); restartTimer(); },
  savename: () => saveName(),
  lamps: () => saveLeds({pilot: LAMPS}),
  beep: () => saveLeds({beep: !tmr.leds.beep}),
  testleds: () => post("/api/leds/test", {}).catch(e => toast(e.message)),
  loraask: () => showBox("loraconfirm"),
  lorano: () => showBox("loraconfirm", false),
  upload: () => upload(),
  upstart: () => upStart(),
  upget: () => upGet(),
  upcancel: () => upCancel(),
  fwcancel: () => chainStop("Timer update cancelled."),
  fwgo: () => chainGo(),
  upnotes: () => openUpNotes($("upnotes").hidden),
  fwcheck: () => lookPublished(true),
  stget: () => stGet(false),
  fwboth: () => fwBoth(),
};
const turned = el => el.getAttribute("aria-checked") !== "true";   // what a press on a switch asks for
const PRESS = {   // the first of them that is there: (its value, the element, the event)
  sec(v, el, e) {   // a link to a Settings section; the href goes to Settings
    leavePop();
    if (view === "settings") { e.preventDefault(); fromList(() => showSec(v, true)); } else gotoSec = v;
  },
  pwr: (v, el) => sendSet("power", {charge: turned(el)}),
  ma: v => sendSet("power", {max_ma: +v}),
  full: v => sendSet("power", {full_mv: +v}),
  sav: (v, el) => sendSet("saving", {[v]: turned(el)}),
  restmin: v => sendSet("saving", {rest_min: +v}),
  looks: v => sendSet("saving", {looks_per_s: +v}),
  goto: v => fromList(() => openPage(v)),
  det: (v, el) => detFlip(v, null, turned(el)),
  detmode(v) { if (v !== detVal("mode")) { detEdit.mode = v; renderDetect(); sendDet(`cmd=detect&mode=${v}`, "mode", v); } },
  dstep: (v, el) => detStep(v, el.dataset.dseat != null ? +el.dataset.dseat : null, +el.dataset.d),
  own: (v, el) => detFlip("own", +v, turned(el)),
  calseat: v => calibrate(v, "fly"),
  test: v => hwTest(v),
  call(v, el) { if (v === "on") return flipCallouts(); prefs.callouts[v] = !prefs.callouts[v]; savePrefs(); el.setAttribute("aria-checked", prefs.callouts[v]); $("lapnote").textContent = sampleNote(); },
  names: v => namesPress(v), su: (v, el) => SETUP_DO[v](el.dataset.id),
  mus: v => MUS_DO[v](),
  "mus-how": v => musPut({how: v}), "mus-by": v => musPut({by: +v}), "mus-fade": v => musPut({fade: v}),
  tstep: (v, el) => stepTrigger(+v, DB * +el.dataset.d),
  sigof(v) { sigAt = v; renderSignal(); },
  sync: (v, el) => syncPress(v, el.dataset.id),
  fix(v, el) { setTrigger(+v, +el.dataset.val, 0); renderDetect(); },
  rank(v) { rankBy = v; renderTiming(); },
  fmt: v => setEnd(v),
  rstep(v, el) {
    const f = fmtNow(); if (f.end_by === "laps") return setFormat({laps: Math.min(50, Math.max(1, f.laps + +el.dataset.d))});
    prefs.race.mins = steppedMins(f.mins, el); prefs.lentMins = null; savePrefs(); setFormat({mins: prefs.race.mins});
  },
  lstep(v, el) {   // the limit of a round by laps, and of the final
    const f = fmtNow(), laps = f.end_by === "laps"; prefs.race.limit = steppedMins(laps ? f.mins : limitMins(), el); savePrefs();
    laps ? setFormat({mins: prefs.race.limit}) : renderPanel();
  },
  rshort(v, el) { setFormat({min_lap_ms: Math.min(60000, Math.max(0, fmtNow().min_lap_ms + 500 * +el.dataset.d))}); },
  fstep(v, el) { finalLaps = Math.min(50, Math.max(1, finalLaps + +el.dataset.d)); renderPanel(); },
  auto: v => setFormat({auto: +v}),
  srank: v => setFormat({rank: v}),
  round(v) { roundSel = v === "session" ? "session" : +v; renderTiming(); },
  off(v) { const n = +v; discardRound(n, !discarded(session().rounds.find(r => r.n === n))); },
  past(v) { pastSel = pastSel === v ? "" : v; drawPast(); },
  arch(v) { const d = pastSessions().find(x => x.key === v); if (d) download(csvName(d), sessionCsv(d)); },
  cstep(k, el) {
    const [lo, hi, step] = k === "minLap" ? [1000, Math.min(60000, prefs.maxLap), 500] : [shortestMax(), 600000, 10000];
    prefs[k] = Math.min(hi, Math.max(lo, prefs[k] + step * +el.dataset.d)); savePrefs(); gogDo.add("best"); renderTiming();
  },
  chon(v) { const d = draft[v]; d.on = !d.on; if (d.on) d.mhz = plain(d.mhz); renderPilots(); },
  pmore(v) { pilotOpen = pilotOpen === v ? null : v; gogOpen = false; renderPilots(); },
  gog(how) {
    if (how !== "add") return setGog({pilot: pilotOpen, [how]: 1}, how === "test" ? "Sent. The goggles should show LAP TIMES HERE." : "Goggles removed");
    gogOpen = !gogOpen; phraseSeen = false; gogSaid = ""; renderPilots(); $("gogform")?.querySelector("input").focus();
  },
  chanoff: v => chanOff(+v),
  hunt: v => v === "start" ? startHunt() : v === "end" ? endHunt() : takeFound(+v),
  eye(v, el) { phraseSeen = !phraseSeen; el.setAttribute("aria-pressed", phraseSeen); el.parentElement.classList.toggle("hid", !phraseSeen); },
  gogrow(v, el) { gog.row += +el.dataset.d; renderPilots(); setGog({row: gog.row}); },
  spot: v => tapSpot(v),
  nheat(v, el) { moving = null; setHeats(prefs.heats.length + +el.dataset.d); renderTiming(); },
  use(v) { moving = null; flipUse(+v); renderTiming(); },
  heatgo(v) { prefs.heatNext = +v; savePrefs(); renderTiming(); },
};
// The second tap of a double tap is not for the choice that opened under it, nor for what is under one that closed.
document.addEventListener("click", e => { if (e.isTrusted && (pressAt ?? performance.now()) - lapTurnAt < TURN_MS) { e.stopPropagation(); e.preventDefault(); } }, true);
document.addEventListener("click", e => {
  const t = e.target, d = s => t.closest(s);
  let el;
  if ((el = d("[data-tv]"))) return tvTap(el.dataset.tv, el.dataset.key);
  if (d("#snd")) return tapSound(tookSpeech);
  if (soundBlocked) { unlockAudio(); soundBlocked = false; drawSound(); }   // any tap lets the browser play
  if (!d("#dock")) leavePop();
  if (!d("#shcard,#shr")) openShare(false);
  if (d("#shr")) return openShare($("shcard").hidden);
  if ((el = d("[data-share]"))) return SHARE[el.dataset.share]?.();
  if (d(".tabs > *,.brand,#setlink,.snav [data-goto]")) closePair();
  if ((el = d("[data-sim]"))) return SIM[el.dataset.sim](el);
  if (simDead(e)) return;
  if ((el = d("[data-course]"))) return courseDo(el.dataset.course, +el.dataset.at);
  if ((el = d("[data-tie]"))) return el.disabled || TIE[el.dataset.tie](el.dataset.id);
  if (rulesOpen && !d(".rules")) closeRules();
  if ((el = d("[data-racepop]"))) return openRacePop(racePop === el.dataset.racepop ? null : el.dataset.racepop);
  if (racePop && !d(".rules")) openRacePop(null);
  if ($("upnotes") && !$("upnotes").hidden && !d("#upnotes") && !d("[data-act=upnotes]")) closeUpNotes();
  if (t.classList.contains("psheet") || d("[data-pact=close]")) return closeSheets();
  if ((el = d("[data-lap]"))) return openLap(el.dataset.lap);
  if ((el = d("[data-join]"))) { openLap(null); return takeOut([el.dataset.join], true, el.dataset.say); }
  if ((el = d("[data-cut],[data-putback],[data-keep]"))) return markLap(el);
  if (d("[data-pact=rules]")) { rulesOpen = !rulesOpen; document.querySelector(".rulespop").hidden = !rulesOpen; d("[data-pact=rules]").setAttribute("aria-expanded", rulesOpen); return; }
  if ((el = d("[data-pick]"))) { if (el.dataset.at) pick = {seat: +el.dataset.at}; return choose(el.dataset.pick); }
  if ((el = d("[data-pickhow]"))) { pick.how = el.dataset.pickhow; return renderSheet(); }
  if ((el = d("[data-who]"))) return openPick({seat: +el.dataset.who, key: el.dataset.of});
  if ((el = d("[data-spotadd]"))) return openPick({h: +el.dataset.spotadd});
  if ((el = d("[data-pseat]")) && mode === "practice") return zoomPilot(el.dataset.pseat);
  if (el) { sheetSeat = el.dataset.pseat; renderSheet(); return; }
  if (d("#setlink") && view === "settings" && setNarrow.matches) { e.preventDefault(); if (!setList) toList(); return; }
  if ((el = d("[data-nav]"))) {   // the tabs, and the brand for the timing view
    e.preventDefault();
    const k = el.dataset.nav === "home" ? mode : el.dataset.nav;
    if (k === "signal") { if (view !== "signal") location.hash = "#signal"; return; }
    return goTo(k);
  }
  if ((el = d("[data-clip]"))) { clipAction(el).catch(voiceError); return; }
  if ((el = d("[data-act]"))) return el.disabled || e.isTrusted && misTap(el) || ACT[el.dataset.act]?.(el);
  for (const k in PRESS) if ((el = d(`[data-${k}]`))) return el.disabled || PRESS[k](el.getAttribute(`data-${k}`), el, e);
  if (d("#live")) { openPop(!popOpen()); return; }
  if (d("[data-alerts]")) { openPop(true); return; }
});
document.addEventListener("keydown", e => {
  if (e.key !== "Escape") return;
  if (sheetSeat != null || lapOpen || pick) closeSheets();
  else if (moving && $("heats")) { moving = null; renderTiming(); }
  else if (zoomed && $("pbody") && !rulesOpen && !popOpen()) zoomPilot(zoomed);
  if (rulesOpen) closeRules();
  openPop(false); openShare(false);
});
document.addEventListener("input", e => {
  const t = e.target;
  if (t.closest(".secret")) sayPhrase(t.form, "");
  if (t.closest("#pairname")) fitName();
  else if (t.closest("#pairgog")) t.form.querySelector(".go").disabled = !t.value.trim();
  else if (t.closest("#pairown")) t.form.querySelector(".go").disabled = !tieText(t.value);
  else if (t.id === "lbr") $("lbrv").textContent = `${t.value} %`;
  else if (t.id === "rate") { prefs.callouts.rate = +t.value; savePrefs(); setText($("ratenow"), rateText()); }
});
document.addEventListener("toggle", e => {
  if (e.target.id === "uplogbox") upLogOpen = e.target.open;
  if (e.target.id === "detfine") detFine = e.target.open;
  else if (e.target.id === "archbox" && pastOpen !== e.target.open) { pastOpen = e.target.open; pastShow = PAST_STEP; drawPast(); tendPast(); }
  else if (e.target.id === "fwmanual") fwManualOpen = e.target.open;
}, true);
document.addEventListener("submit", e => {
  if (e.target.id === "setwho") { e.preventDefault(); return crewAdd(); }
  if (e.target.id === "setspot") { e.preventDefault(); return spotGo(); }
  if (/^(pairown|pairname|pairgog|tieform|ownform)$/.test(e.target.id)) {
    e.preventDefault(); if (e.target.id === "pairname") return pairNamed(); if (e.target.id === "pairgog") return pairPhrase(e.target);
    const v = tieText(e.target.querySelector("input").value); if (e.target.id === "tieform") { tieEdit = null; tieDo(`do=name&id=${e.target.dataset.id}&name=${v}`); return; }
    if (v) e.target.id === "pairown" ? pairOwned(v, ownClub) : ownChange(v, ownClub); return;
  }
  if (e.target.id === "linkform") { e.preventDefault(); linkGiven(e.target.querySelector("input").value); return; }
  if (e.target.id === "shcode") { e.preventDefault(); shareCoded(e.target.querySelector("input").value); return; }
  if (e.target.id === "simkey") { e.preventDefault(); simNewKey(e.target); return; }
  if (e.target.id === "simform") { e.preventDefault(); simPhrase(e.target); return; }
  if (e.target.id === "gogform") {
    e.preventDefault();
    const uid = uidOf(e.target.querySelector("input").value); if (uid) setGog({pilot: pilotOpen, uid}, "Goggles saved. Try Test goggles.", e.target);
    return;
  }
  if (!/^(newPilot|pickform)$/.test(e.target.id)) return;
  e.preventDefault();
  const input = e.target.querySelector("input"), name = input.value.trim(); if (!name) return toast("Enter a pilot name");
  const had = people().some(p => sameName(p.name, name)), p = addPerson(name);
  if (e.target.id === "pickform") return choose(p.id);
  if (had) toast(`${p.name} is already in the list`);
  input.value = ""; renderPilots();
});
document.addEventListener("change", e => {
  if (e.target.matches("[data-simwho]")) { prefs.simPilot = e.target.value; savePrefs(); if (sim?.on) simSend({on: 1, pilot: e.target.value}).catch(simFail); return; }
  if (e.target.matches("[data-addr]")) return pickAddress(+e.target.value);
  const t = e.target, row = t.closest("[data-pilot]"); if (t.closest("#gogform")) return;   // no name, and kept nowhere here
  if (row) {
    const p = profile(row.dataset.pilot), v = t.value.trim();
    if (t.type === "file") {
      if (t.files.length) changeClip(p.id, t.files[0]).catch(voiceError);
      t.value = "";
    } else if (t.dataset.field === "say") { if (v) p.say = v; else delete p.say; }
    else if (v && !renamePerson(p.id, v)) toast(`There is already a pilot called ${v}`);
    savePrefs(); arrange(); renderPilots();
    if (t.dataset.field === "name") t.value = p.name;
  } else if (t.dataset.gap) {
    t.value = Math.max(0, Math.min(1000, +t.value));
    prefs.callouts[t.dataset.gap] = +t.value; savePrefs();
  }
  else if (t.dataset.cplace || t.dataset.cfar) courseSet(t);
  else if (t.dataset.mhz) { draft[+t.dataset.mhz].mhz = +t.value; renderPilots(); }
  else if (t.id === "lbr") saveLeds({brightness: +t.value});
  else if (t.id === "lidle") saveLeds({idle: t.value});
  else if (t.id === "upfile") { upFile(t.files[0]); t.value = ""; }
  else if (t.id === "stfile") { stFile(t.files[0]); t.value = ""; }
  else if (t.id === "voice") { prefs.callouts.voice = t.value; savePrefs(); brokenVoices.clear(); speechSynthesis.cancel(); testCallout(); }
  else if (t.dataset.rfmt) {
    const k = t.dataset.rfmt, f = fmtNow();
    const v = Math.max(0, Math.min(30, Math.round(+t.value || 0))), o = k === "delay_min" ? "delay_max" : "delay_min";   // the earliest never after the latest
    setFormat({[k]: v, ...(k === "delay_min" ? v > f.delay_max : v < f.delay_min) ? {[o]: v} : {}});
  }
});
const HOLD_MS = 700;   // as the bar that fills the button
// When a finger or key did it, which a busy page hears later; by the page's own clock where the browser's is another.
const cameAt = e => { const now = performance.now(); return e.timeStamp <= now && now - e.timeStamp < 5000 ? e.timeStamp : now; };
let holdT = 0, held = null;   // {el, at: when the finger came down}
const HOLDS = {stop: () => stopRace("stop"), newsess: () => newSession()};
function holdStart(e) { const h = e.target.closest?.("[data-hold]"); if (!h || h.disabled) return; unlockAudio(); letGo(); h.classList.add("holding"); held = {el: h, act: HOLDS[h.dataset.hold], at: cameAt(e)}; waitHold(HOLD_MS); }
// A page that was busy may not have heard yet that the finger is gone: then it waits a little more for that.
function waitHold(ms) { const due = performance.now() + ms; holdT = setTimeout(() => performance.now() - due > 50 ? waitHold(100) : letGo(true), ms); }
function letGo(done) { clearTimeout(holdT); const x = held; held = null; x?.el.classList.remove("holding"); if (x && done) x.act(); }
const pressStart = e => { clearTimeout(pressT); pressAt = cameAt(e); pressOn = meaning(e.target.closest?.("[data-act],[data-hold]")) || null; };
document.addEventListener("pointerdown", pressStart, true);
document.addEventListener("keydown", e => { if (!e.repeat) pressStart(e); }, true);
for (const ev of ["pointerup", "pointercancel", "keyup"]) document.addEventListener(ev, () => { clearTimeout(pressT); pressT = setTimeout(() => { pressOn = pressAt = null; }, 500); }, true);   // its click comes after it
document.addEventListener("pointerdown", holdStart);
document.addEventListener("keydown", e => {
  if (!["Enter", " "].includes(e.key) || !e.target.closest?.("[data-hold]")) return;
  e.preventDefault(); if (!e.repeat) holdStart(e);
});
for (const ev of ["pointerup", "pointercancel", "keyup", "focusout"]) document.addEventListener(ev, e => letGo(/up$/.test(ev) && held && cameAt(e) - held.at >= HOLD_MS), true);
new ResizeObserver(() => { if (view === "timing" && mode === "practice") placeKnob("rankseg", `[data-rank="${rankBy}"]`); }).observe($("main"));

render();
otaPoll();
const initialAudio = Promise.all([firstPack, loadNames(), ...prefs.profiles.map(p => loadPilot(p).catch(voiceError))]);
initialAudio.then(renderPilots);
