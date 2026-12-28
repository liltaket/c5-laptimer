// ---------- the pages of Settings ----------
// Settings is a short list of pages: each opens on its own, and the list says what it is set to now.
// An old link to a section (data-sec="battery") opens the page that holds it.
const timerPage = () => ["link", ties?.timers.length > 1 ? "Timers" : "Timer"];
const dayPages = () => [["pilots", "Pilots"], ["callouts", "Callouts"], ...(SPOT_APP ? [["music", "Music"]] : []),
  ...(direct() ? [["timer", "Timer"], ["dongle", "Dongle"]] : [timerPage(), ...(simPage() ? [["sim", "Simulator"]] : []), ["update", "Update"]])];
// What nobody needs on an ordinary day is shown with Expert on (prefs.expert), and is .xp in the pages above. Hidden never
// means changed: what is set stays, and hiddenSays() tells of it. A link to something hidden shows all until Settings is left.
const expertPages = () => [["channels", "Channels"], ...(theirs() ? [] : [["detect", "Detection"]]), ["race", "Race"], ...(direct() && noBatt(power()) || theirs() ? [] : [["power", "Power"]]), ...(direct() ? [["system", "System"]] : [])];
let lentExpert = false;
const expert = () => prefs.expert || lentExpert, allPages = () => [...dayPages(), ...expertPages()], setPages = () => expert() ? allPages() : dayPages();
const pageOf = id => ({start: "race", saving: "power", leds: "timer", restart: direct() ? "system" : "power", battery: direct() ? "timer" : "link", course: "link", address: "link", share: direct() ? "system" : "link", pair: direct() ? "dongle" : "link"})[id] || id;
const isHidden = id => !expert() && (id === "leds" || id === "share" || id === "address" || !dayPages().some(([p]) => p === pageOf(id)));
// What is set to something of its own where it is not seen now, and matters for the laps or the battery.
function hiddenSays() {
  const D = st?.detect, pw = setNow("power"), sv = setNow("saving"), says = (sec, text) => `<a href="#settings" data-sec="${sec}">${text}</a>`;
  return expert() ? "" : [unsent() && says("channels", "Channel changes not sent"), !theirs() && D && D.mode !== "manual" && says("detect", `Detection: ${MODES[D.mode]?.[0] ?? D.mode}`),
    !theirs() && !noBatt(power()) && pw && !pw.charge && says("power", "Charging is off"),
    !theirs() && !noBatt(power()) && sv && !sv.rest && says("saving", "Never rests when idle")].filter(Boolean).join("");
}
function flipExpert() {
  prefs.expert = !expert(); lentExpert = false; savePrefs();
  $("setwrap").classList.toggle("expert", prefs.expert); document.querySelector("[data-act=expert]").setAttribute("aria-checked", prefs.expert);
  if (!setPages().some(([p]) => p === setPage)) { if (setNarrow.matches) keepWrite("setPage", setPage = "pilots", true); else openPage("pilots"); }
  tickSetNav(); renderDetect(); renderBattery(); renderSaving(); drawMusicSet();   // what was hidden had no width
}
let setPage = keepRead("setPage", true) || "pilots";   // the page open
let setList = true;   // below 1000 px wide the list and a page take turns: the list first
const setNarrow = matchMedia("(max-width:1000px)");
setNarrow.addEventListener?.("change", () => $("setwrap")?.classList.toggle("list", setNarrow.matches && setList));
// A page's picture in the list: what it is set to, where that can be drawn (who is on, the battery, the link).
function pageIcon(id) {
  const p = power(), L = st?.link;
  switch (id) {
    case "pilots": return st?.slots ? seatDots(upNow(), inAir()) : seatDots({});
    case "detect": return icon(`<path d="M3 18h4c3 0 3-12 5-12s2 12 5 12h4"/><path d="M3 11h4M17 11h4"/>`);
    case "race": return icon(`<path d="M5 21V4M5 4c4-2 7 2 14 0v9c-7 2-10-2-14 0"/>`);
    case "callouts": return soundIcon(prefs.callouts.on);
    case "music": return icon(`<path d="M9 18V5.500l11-2V16"/><circle cx="6.500" cy="18" r="2.500"/><circle cx="17.500" cy="16" r="2.500"/>`);
    case "channels": return icon(`<path d="M12 21v-9M8.500 8.500a5 5 0 0 1 7 0M5.500 5.500a9.200 9.200 0 0 1 13 0"/>`);
    case "power": return icon(`<path d="M13 3 5.500 13.500H12L11 21l7.500-10.500H12z"/>`);
    case "link": case "timer": return noBatt(p) && direct() ? icon(SYS.power) : p && !noBatt(p) ? `<span class="pm pmset ${modeCls(p)} ${online() || timerOff() ? "" : "si stale"}">${modeRing(p)}</span>` : barsIcon(L?.up ? Math.min(linkQuality(L).to, linkQuality(L).from) : 0);
    case "sim": return simIcon();
    case "dongle": return icon(`<rect x="8" y="9" width="8" height="12" rx="2"/><path d="M10 9V4h4v5"/>`);
    case "update": return icon(`<path d="M12 3.5v11M7.5 10.5l4.5 4.5 4.5-4.5M4.5 20h15"/>`);
    default: return icon(`<rect x="6.5" y="6.5" width="11" height="11" rx="2"/><path d="M10 6.5V3M14 6.5V3M10 21v-3.5M14 21v-3.5M6.5 10H3M6.5 14H3M21 10h-3.5M21 14h-3.5"/>`);
  }
}
const CHEV = icon(`<path d="m9 6 6 6-6 6"/>`, 16, 2, "chev");
// What a page is set to now, in a few words under its name in the list.
function pageSum(id) {
  const on = (st?.slots || []).filter(x => x.on), D = st?.detect, c = prefs.callouts, p = power(), f = fmtNow();
  switch (id) {
    case "channels": return !st?.slots ? "" : chSending ? "Sending…" : unsent() ? "Changes not sent" : `${on.length} of 8 on`;
    case "pilots": return !st?.slots ? "" : people().length ? `${people().length} pilot${people().length > 1 ? "s" : ""}` : "None yet";
    case "detect": return !st || D === null ? "" : detCalibrating() ? "Waiting for a fly-through" : MODES[detMode()][0];
    case "race": return reading ? "" : `Start tone after ${f.delay_min}–${f.delay_max} s`;
    case "callouts": return c.on ? LAP_SAYS.filter(([k]) => c[k]).map(([, t], i) => i ? t.toLowerCase() : t).join(", ") || "Only the chime" : "Off";
    case "music": return musSum();
    case "power": { if (noBatt(p)) return ""; const c = setNow("power"), s = setNow("saving"); return [c && (c.charge ? `${c.max_ma} mA` : "Charging off"), s && (s.rest ? `rest ${s.rest_min} min` : "never rests")].filter(Boolean).join(", "); }
    case "link": { const t = inUse(), n = crewSum(); return n ? n.n === n.of ? `${n.n} connected` : `${n.n} of ${n.of} connected` : t ? esc(t.guest ? guestSay(t.guest) : tieName(t)) : ties?.state === "damaged" ? "Cannot be read" : st?.link || flying() ? linkQuality(st?.link).word : ""; }
    case "sim": return flying() ? simWord() : sim == null ? "" : simOld() ? "Needs newer firmware" : "Off";
    case "dongle": return !ties ? "" : ties.state === "damaged" ? "Cannot be read" : ties.state === "paired" ? esc(ties.owner || "Paired") : "Not paired";
    case "update": return upEarly() ? "Updated" : !direct() && upRuns() ? "Updating…" : fwHasUpdate() ? "Update available" : stUpToDate() && tmUpToDate() ? "Up to date" : listOld() ? "Newer than listed" : stTest() || tmTest() ? "Test build" : "";
    case "timer": return !p ? "" : noBatt(p) ? SOURCE[p.source] || "" : battWords(p).word;
    case "system": return !st ? "" : safeMode() ? "Safe mode" : receiverDown() ? "Receiver stopped" : st.scanning ? "Receiver scanning" : "No channel on";
    default: return "";
  }
}
function tickSetNav() {
  if (view !== "settings") return;
  document.querySelectorAll("[data-sum]").forEach(e => morph(e, pageSum(e.dataset.sum)));
  morph($("xsay"), hiddenSays());
  for (const [id, t] of allPages()) setText(document.querySelector(`.snav [data-goto="${id}"] b`), t);
  document.querySelectorAll("[data-ico]").forEach(e => morph(e, pageIcon(e.dataset.ico)));
}
function openPage(id) {
  if (!setPages().some(([p]) => p === id)) id = setPages()[0][0];
  const moved = setPage !== id || setList;
  setPage = id; setList = false; keepWrite("setPage", id, true); if (id !== "sim") simLeft();
  document.querySelectorAll(".spage").forEach(e => e.hidden = e.dataset.page !== id);
  document.querySelectorAll(".snav [data-goto]").forEach(b => b.setAttribute("aria-current", b.dataset.goto === id ? "page" : "false"));
  $("setwrap")?.classList.remove("list");
  if (moved && (setNarrow.matches || scrollY > 0)) scrollTo(0, 0);
  if (id === "detect") renderDetect();
  if (id === "music") drawMusicSet();
  renderBattery(); renderSaving();   // a hidden page's choices have no width to mark
}
// On a phone a page opened from the list is a step of its own, so the browser's Back returns to the list.
function fromList(open) {
  const list = setNarrow.matches && setList; open();
  if (list && !setList) history.pushState({page: setPage}, "");
}
const toList = () => history.state?.page ? history.back() : closePage();
function closePage() { setList = true; $("setwrap")?.classList.add("list"); scrollTo(0, 0); }
function renderSettings() { keepFocus(drawSettings); }
function drawSettings() {
  if (!draft && st?.slots) draft = st.slots.map(s => ({...s}));
  if (st && direct() && !tmr && !tmrBusy) loadTimer();
  if ((st || flying()) && !direct() && !stn && !stnBusy) loadStation();
  if (gog) askGog();   // its radio can have failed since
  if (course === null) askCourse();
  if (gotoSec && isHidden(gotoSec)) lentExpert = true;
  if (!setPages().some(([p]) => p === setPage)) setPage = setPages()[0][0];
  const c = prefs.callouts;
  const nav = pages => pages.map(([id, t]) => `<button data-goto="${id}" aria-current="${id === setPage ? "page" : "false"}"><span class="ico" data-ico="${id}">${pageIcon(id)}</span><span class="nm"><b>${t}</b><small data-sum="${id}">${pageSum(id)}</small></span>${CHEV}</button>`).join("");
  const page = (id, html) => `<div class="spage" data-page="${id}" ${id === setPage ? "" : "hidden"}>${html}</div>`;
  const typed = $("npilot")?.value;   // a name half written, when the timer's settings arrive
  $("main").innerHTML = `<div class="settings ${setList && setNarrow.matches ? "list" : ""} ${expert() ? "expert" : ""}" id="setwrap">
    <nav class="snav" aria-label="Settings"><h1>Settings</h1><div id="finish"></div><div class="snavl">${nav(dayPages())}</div>
      <div class="xprow"><span><b>Expert</b><small>Every setting</small></span>${sw(expert(), 'data-act="expert"', "Expert: every setting")}</div>
      <div class="snavl xp">${nav(expertPages())}</div><div class="xsay" id="xsay">${hiddenSays()}</div><div id="again"></div></nav>
    <div class="scontent"><button class="sback" data-act="setback">${icon(`<path d="m15 6-6 6 6 6"/>`, 18, 2)}Settings</button>
    ${page("pilots", `<section class="sec" id="s-pilots"><h2>Pilots</h2><p>Everyone who flies here. Practice asks who it is when a drone is heard, and a race picks from the same list.</p>
      <div class="card" id="pcard"><div id="profiles"></div>
      <form class="who-add" id="newPilot"><span class="inp"><input id="npilot" required maxlength="20" placeholder="Name" aria-label="New pilot name" autocomplete="off"></span>
        <button class="btn">Add pilot</button></form></div>
      <div id="gogbox"></div>
    </section>`)}
    ${page("channels", `<section class="sec" id="s-channels"><h2>Channels</h2><p>The frequency of each of the timer's eight channels. Practice turns them on by itself for whoever it hears. Saved on the timer.</p>
      <div id="chbox"></div></section>`)}
    ${page("detect", `<section class="sec" id="s-detect"><h2>Detection</h2><p>How the timer decides that a pilot passed the gate. Saved on the timer.</p>
      <div id="detbox"></div></section>`)}
    ${page("race", raceSection())}
    ${SPOT_APP ? page("music", `<section class="sec" id="s-music"><h2>Music</h2><div id="musbox"></div></section>`) : ""}
    ${page("callouts", `<section class="sec" id="s-callouts"><h2>Callouts</h2><p>Spoken by this device. Keep the page open.</p>
      <p class="note" id="speaks">${speaksNote()}</p>
      <div id="namecard"></div>
      <div class="card">${srow("Voice callouts", "Race starts and finishes, and each lap.", sw(c.on, 'data-call="on"', "Voice callouts"))}
      <div class="dep">${srow("For each lap", esc(sampleNote()), `<div class="says">${LAP_SAYS.map(([k, t]) => `<label>${t}${sw(c[k], `data-call="${k}"`, t)}</label>`).join("")}</div>`, "lapnote")}
      ${srow("Chime", "Two tones before each pass.", sw(c.chime, 'data-call="chime"', "Chime"))}
      ${onCourse() && course.timers.some(t => t.m) ? srow("Speed on a stretch", `Anna, speed ${perHour(28.6)}. In ${hourly()}, as soon as the timer at its end is heard.`, sw(c.speed, 'data-call="speed"', "Speed on a stretch")) : ""}</div></div>
      <div class="card dep"><div id="browserVoice">${srow("Voice", "", `<span class="inp"><select id="voice" aria-label="Voice"></select></span>`, "voicenote")}</div>
      ${srow("Speed", null, `<span class="btns"><input type="range" min="0.7" max="1.8" step="0.1" value="${c.rate}" id="rate" aria-label="Speed"><span class="t" id="ratenow" style="width:36px;text-align:right">${rateText()}</span><button class="btn" data-act="saytest">Test</button></span>`)}</div>
      <div id="namerow"></div>
      <details class="deep ${browserSpeaks() ? "xp" : ""}" id="callmore"><summary>Backup voice</summary>
        <p class="note">Used only when this browser cannot speak, or only like a robot. It is downloaded once with internet and ${direct() ? "kept in this browser" : "kept on the dongle"}.</p>
        <div class="card" style="margin-top:12px">${srow("Backup voice", "", `<button class="btn" id="testBackup" data-act="testbackup">Test</button>`, "packStatus")}
        <div id="packControls">
          ${srow("Outdoor mode", "Make speech clearer in noisy places.", sw(c.dsp, 'data-call="dsp"', "Outdoor mode"))}
        </div></div></details>
    </section>`)}
    ${page("power", `<section class="sec" id="s-power"><h2>Power</h2><p>Saved on the timer.</p>
      <div class="card">${srow("Charging", "Off: the battery is left as it is on outside power.", sw(false, 'data-pwr="charge"', "Charging"))}
      ${srow("Charge current", "", seg("maseg", "Charge current", "ma", CURRENTS.map(m => [m, `${m} mA`])), "manote")}
      ${srow("Charge to", "", seg("fullseg", "Charge to", "full", FULLS), "fullnote")}</div>
      <p class="note hold" id="pwsending" role="status"></p></section>
    ${savingSection()}
    ${direct() ? "" : restartSection()}`)}
    ${direct() ? page("dongle", `<section class="sec" id="dongles"></section>`) + page("timer", batterySections("Timer") + timerSections()) + page("system", systemSection() + linkSection()) : page("link", `${ties ? `<section class="sec" id="mytimers"></section><section class="sec" id="s-course" hidden></section>` : `<section class="sec"><h2>Connection</h2><p>The dongle asks the timer over LoRa at 2482 MHz; the timer only answers.</p><div class="card" id="linkinfo"></div></section>`}
    ${batterySections("Battery")}
    <section class="sec xp" id="s-link"><h2>Link</h2><div class="card"><dl class="kvl" id="linkrows"></dl></div><p class="note" data-clock>${clockText()}</p></section>${linkSection()}<section class="sec xp" id="s-address" hidden></section>`) + page("sim", `<section class="sec" id="s-sim"></section>`) + page("update", updateSection())}
  </div></div>`;
  if (typed) $("npilot").value = typed;
  renderLink(); renderPilots(); renderPack(); renderHw(); renderSaving(); renderBattery(); renderUpdate(); renderRaceLocks(); renderDetect(); renderRestart(); drawTies(); drawCourse(); drawSimSet(); drawMusicSet(); drawLink(); drawAddress();
  if (gotoSec) { showSec(gotoSec); gotoSec = null; }
}
// The timer's battery, how it spent the day, and the way to turn it off.
function batterySections(title) {
  return `<section class="sec" id="s-battery"><h2>${title}</h2><div class="card" id="bstat"></div>
      <div class="card dayc" id="day" hidden></div></section>
    <section class="sec" id="s-off"><div class="card">
      ${srow("Turn off the timer", "", `<button class="btn danger" data-act="poweroff">Turn off…</button>`, "offnote")}</div>
      <div class="confirm" id="offconfirm" hidden><p><b>Turn the timer off?</b> It goes dark in 10–15 s. Plugging in power turns it on again: nothing on this page can.</p>
        <div class="btns"><button class="btn danger" data-act="poweroffyes">Turn off</button><button class="btn" data-act="poweroffno">Cancel</button></div></div></section>`;
}
function savingSection() {
  return `<section class="sec" id="s-saving"><h2>Power saving</h2><p>On battery with no network cable, the timer rests when nothing happens: no scanning, no LEDs. A video transmitter, a command, a race or power wakes it.</p>
      <p class="empty" id="savwait">Asking the timer…</p>
      <div id="savrows" hidden><div class="card">
      ${srow("Rest when idle", null, sw(false, 'data-sav="rest"', "Rest when idle"))}
      ${srow("Rest after", "", seg("restseg", "Rest after", "restmin", REST_MINS.map(m => [m, `${m} min`])), "restnote")}
      <div id="savrare" hidden>${srow("Checks while resting", "", seg("lookseg", "Checks per second while resting", "looks", LOOKS.map(n => [n, `${n}/s`])), "looksnote")}
      ${srow("GPS sleeps on battery", "It wakes every 15 minutes to set the time, and not at all while the timer rests.", sw(false, 'data-sav="gps_sleep"', "GPS sleeps on battery"))}
      ${srow("Network port off on battery", "Powers the Ethernet port down while no cable is in.", sw(false, 'data-sav="eth_off"', "Network port off on battery"))}</div></div>
      <p class="note hold" id="savsending" role="status"></p></div></section>`;
}
// The race format's quieter half; the panel beside the race board has the rest.
function raceSection() {
  const S = session(), f = fmtNow();
  if (S.reading) return `<section class="sec" id="s-start"><h2>Race</h2><p class="empty">${noChannelsYet()}</p></section>`;
  const num = (k, v, max, what, unit) => `<span class="inp num"><input type="number" min="0" max="${max}" step="1" value="${v}" data-rfmt="${k}" aria-label="${what}">${unit ? `<em>${unit}</em>` : ""}</span>`;
  return `<section class="sec" id="s-start"><h2>Race</h2><p>Saved on the timer, the same for every phone. The rest is set beside the race itself.</p><p class="note bad" id="racelost" role="status">${esc(lostSay("race"))}</p>
      ${group(srow("Start tone", "Sounds at a random moment after Start, once the callout is over.", `<span class="range">${num("delay_min", f.delay_min, 30, "Earliest start, seconds")}to${num("delay_max", f.delay_max, 30, "Latest start, seconds", "s")}</span>`))}
      <p class="note" id="racelock" hidden>Change these between rounds.</p></section>`;
}
