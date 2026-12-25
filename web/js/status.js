// ---------- link status ----------
// One way of the gate link: 3 bars when almost every packet arrives with
// signal to spare above what the radio can still decode (snr_floor), 1 when
// packets go missing or it is near that edge.
function dirQuality(d, floor) {
  if (!d || d.snr == null) return 0;
  const margin = d.snr - floor, loss = d.loss ?? 0;
  return loss <= 3 && margin >= 10 ? 3 : loss <= 15 && margin >= 5 ? 2 : 1;
}
// The gate link in words: the weaker way decides.
function linkQuality(L) {
  const wait = word => ({q: 0, word, cls: "wait"});
  if (flying()) return wait("Paused");
  if (unread()) return {...wait("Cannot be read"), cls: "bad"};
  if (!L?.up) return simBack() ? wait("Connecting") : restarting ? wait("Restarting") : inUse()?.lent ? wait("Lent") : tieBusy() || $("pair") ? wait("Pairing") : timerOff() ? wait("No link")
    : updating() ? wait("Updating") : ties?.aside ? wait("Looking") : L?.polls && !joining() ? {...wait("No link"), cls: "bad"} : wait("Connecting");
  const to = dirQuality(L.to_timer, L.snr_floor), from = dirQuality(L.from_timer, L.snr_floor), q = Math.min(to || from, from || to);
  return {q, to, from, word: ["Weak", "Weak", "Good", "Strong"][q], cls: q < 2 ? "check" : "good"};
}
const msOrS = ms => ms < 1000 ? `${ms} ms` : `${(ms / 1000).toFixed(1)} s`;
// Several timers: all that the dongle follows are connected at the same time, and one of them counts the laps. crew(): those there can
// be a link to, when there is more than one; null with one timer, and with a dongle that follows only the one that counts.
const crew = () => { const T = direct() || flying() || followed === false || !inUse() ? [] : ties.timers.filter(t => !t.lent); return T.length > 1 ? T : null; };
const FOLLOWED_MS = 15000;   // what /api/timers said longer ago is not told as if it were now
const nowOf = id => followed && reachable && performance.now() - followedGot < FOLLOWED_MS ? followed.timers.find(f => f.id === id) : null;
const onTrack = id => onCourse() && course.timers.some(x => x.id === id);
// The link to one of them: its bars (null: heard, but how well is not told), a word, and the colour. Red only where laps or split times are missing.
function tieLink(t) {
  const is = (word, cls, q = 0) => ({q, word, cls});
  if (t.use) { const q = linkQuality(st?.link); return is(q.cls === "good" ? "Connected" : q.word, q.cls, q.q); }
  const f = nowOf(t.id), floor = followed?.snr_floor;
  if (flying()) return is("Paused", "wait");
  if (f?.up) {
    const [to, from] = [f.to_timer, f.from_timer].map(d => floor == null ? 0 : dirQuality(d, floor)), q = Math.min(to || from, from || to) || null;
    return q === 1 ? is("Weak", "check", q) : is("Connected", "good", q);
  }
  if (tieBusy() || $("pair") || ties.aside || updating()) return is("Waits", "wait");
  if (!f) return is("", "wait");
  if (f.why) return {...is(f.why === "channel" ? "Other channel" : "No room", "wait"), apart: true};   // it is not asked: there is no link to measure
  return joining() ? is("Connecting", "wait") : is("No link", onTrack(t.id) ? "bad" : "wait");
}
const linkUp = l => l.cls === "good" || l.cls === "check";
const linkMark = l => l.q == null ? `<i class="lit1"></i>` : barsIcon(l.q);
// How many of them are connected; null until the dongle has told of each.
function crewSum() { const L = crew()?.map(tieLink); return L?.every(l => l.word) ? {n: L.filter(linkUp).length, of: L.length} : null; }
// What one of them runs on. Of the one that counts the timer itself tells more. up: whether it is heard, for one that does not count.
function tiePower(t) {
  if (t.use && power()) return power();
  const f = !t.lent && nowOf(t.id); return f?.up ? {battery: f.battery, bat_pct: f.bat_pct, source: f.source, low: f.low, turning_off: f.turning_off, charge: f.charge, resting: f.resting, up: true} : {battery: null, source: null, up: false};
}
const tieRole = t => t.lent ? `Lent to ${lentTo(t)}` : t.use ? "Counts laps" : onTrack(t.id) ? "Split times" : "Not used yet";
const DOWN = icon(`<path d="m6 9 6 6 6-6"/>`, 12, 2.6);
// Its line: what it runs on, its name, what it does, and its link. In the panel the name has the line for itself, and under it stands
// what it does or what is wrong. set: in Settings, where a press opens it; on: it is open.
function tieLine(t, set, on) {
  const l = tieLink(t), p = tiePower(t), was = t.use && !online() && !timerOff(), role = esc(tieRole(t)), mark = t.lent ? "" : l.word && !l.apart ? linkMark(l) : "";
  const pow = noBatt(p) ? `<span class="cab">${icon(SYS.power, 24)}</span>` : `<span class="pm ${modeCls(p)} ${was ? "old" : ""}">${modeRing(p)}</span>`;
  if (!set) return `${pow}${tieCut(t)}${t.lent || l.cls === "good" || !l.word ? p.low ? `<small class="bad">Battery low</small>` : `<small>${role}</small>` : `<small class="${l.cls}">${l.word}</small>`}<span class="lk ${l.cls}">${mark}</span>`;
  return `${pow}<span><b>${esc(tieName(t))}${on ? tiePen(t) : ""}${DOWN}</b><small>${role}</small></span>
    ${t.lent ? "<span></span>" : `<span class="lk ${l.cls}" title="${l.word}">${mark}${l.word}</span>`}`;
}
const tieSays = t => esc(`${tieName(t)}: ${tieRole(t)}${t.lent ? "" : `, ${tieLink(t).word}`}`);
const tieLines = () => `<section class="mts">${ties.timers.map(t => `<a class="mt" href="#settings" data-sec="link" aria-label="${tieSays(t)}">${tieLine(t)}</a>`).join("")}</section>`;
// The status button's: a link for each, and in words how many, unless the one that counts has something to say.
function crewButton(q) {
  const T = crew(), L = T.map(t => ({t, ...tieLink(t)})), sum = crewSum(), seen = L.length > 4 ? L.filter(l => l.t.use || linkUp(l)) : L;
  statusButton(seen.map(l => `<span class="${l.cls}">${linkMark(l)}</span>`).join(""), q.cls !== "good" || !sum ? q.word : sum.n === sum.of ? `${sum.n} timers` : `${sum.n} of ${sum.of}`,
    q.cls === "check" ? "warn" : q.cls === "bad" ? "bad" : "", L.map(l => `${tieName(l.t)}: ${l.word}`).join(", "));
}
const barsIcon = q => `<span class="bars q${q}" aria-hidden="true"><i></i><i></i><i></i></span>`;
const SYS = {
  power: `<path d="M9 3v5M15 3v5M6 8h12v3a6 6 0 0 1-12 0zM12 17v4"/>`,
  lt: `<circle cx="12" cy="12" r="2.2" fill="currentColor"/><path class="ring" d="M7.8 16.2a6 6 0 0 1 0-8.4M16.2 7.8a6 6 0 0 1 0 8.4"/><path class="ring b" d="M4.9 19.1a10 10 0 0 1 0-14.2M19.1 4.9a10 10 0 0 1 0 14.2"/>`,
  ltoff: `<circle cx="12" cy="12" r="2.2"/><path d="M7.8 16.2a6 6 0 0 1 0-8.4M16.2 7.8a6 6 0 0 1 0 8.4"/>`,
  rx: `<path d="M12 21V11M8 21h8M12 11 7 4M12 11l5-7"/><circle cx="12" cy="11" r="1.6" fill="currentColor"/>`,
  gps: `<path d="M20.5 3.5 3.5 10.7l7.4 2.4 2.4 7.4z"/>`,
  temp: `<path d="M14 14.2V5a2 2 0 1 0-4 0v9.2a4 4 0 1 0 4 0zM12 9v8"/>`,
  warn: `<path d="M12 4 2.8 20h18.4zM12 10v4.5M12 17.4v.1"/>`, info: `<circle cx="12" cy="12" r="9"/><path d="M12 11v5M12 7.8v.1"/>`};
const charging = p => p.charge === "pre" || p.charge === "fast";
const noBatt = p => p?.battery === false;   // it runs on a cable only: nothing of a battery is shown. null: not known, never the same
const battShown = p => p?.battery === true && p.bat_pct != null;   // none, or one the timer cannot tell from none: nothing to show
const tempHeld = p => (p.cold || p.hot) && p.battery !== false && p.source !== "battery";   // charging held off: too cold or too hot
// One column of the status button, patched in place, so a pulse goes on undisturbed.
function putSi(id, on, icon, word, cls = "", title = "", stale = false) {
  const el = document.querySelector(`[data-si=${id}]`);
  el.className = `si ${on ? "" : "no"} ${stale ? "stale" : ""}`; el.title = on ? title : "";
  if (!on) return;   // slides away with what it had
  morph(el.firstElementChild, icon);
  setText(el.lastElementChild, word); el.lastElementChild.className = cls;
}
// Battery and connection, LiveTime while it is connected, and what has failed: four at most, or no word fits.
function statusButton(link, word, cls, tip = "") {
  const p = st && power(), w = p && battWords(p), old = !online(), lt = st?.timer?.laprf, off = !!p && timerOff(), was = old && !off ? ", when last heard" : "";
  const ltOn = !!st && (!!lt?.client || !!ltGone()), rx = !!st && !old && receiverDown(), gps = !!st && !old && st.timer?.gps?.receiver === "silent" && !(ltOn && rx);
  const many = (!!p && !noBatt(p)) + ltOn + rx + gps > 2;
  $("live").classList.toggle("many", many);
  putSi("batt", !!p && !noBatt(p), p ? `<span class="pm ${modeCls(p)}">${modeRing(p)}</span>` : "", w?.word, off || old ? "" : p?.low ? "bad" : p && tempHeld(p) ? "warn" : "", w ? `Timer battery: ${w.head}, ${w.doing}${was}${w.more && `. ${w.more}`}` : "", old && !off);
  putSi("link", true, tip ? `<span class="marks">${link}</span>` : link, word, cls, tip);
  putSi("lt", ltOn, `<span class="${lt?.client ? "ok" : "bad"}">${icon(lt?.client ? SYS.lt : SYS.ltoff, 18)}</span>`, lt?.client ? "LiveTime" : "Gone", lt?.client ? "" : "bad", lt?.client ? "LiveTime is connected" : "LiveTime is gone");
  putSi("rx", rx, `<span class="bad">${icon(SYS.rx, 18)}</span>`, "Stopped", "bad", "The 5.8 GHz receiver has stopped");
  putSi("gps", gps, `<span class="warn">${icon(SYS.gps, 17)}</span>`, "Silent", "warn", "The GPS receiver is silent");
  if (st) requestAnimationFrame(() => $("live").classList.remove("still"));   // the first drawing does not slide
}
// The status panel: a name and a value for each, in words only where something is not as it should be. The rest is in tip,
// for a mouse and for screen readers, and the numbers behind it are under Settings.
const tipped = tip => `role="img" aria-label="${tip}" title="${tip}"`;
const heardAgo = () => { const s = silentMs() / 1000; return s < 90 ? `${Math.max(1, Math.round(s))} s ago` : s < 5400 ? `${Math.round(s / 60)} min ago` : `${Math.round(s / 3600)} h ago`; };
// The timer's mode: the first row of the panel, and the way to how it spent its day.
function battLine() {
  const p = power(); if (!p) return "";
  if (noBatt(p)) return `<section class="pl">${sysRow("power", "", icon(SYS.power), "Power", SOURCE[p.source] || "Cable", "", `The timer runs on ${SOURCE[p.source] || "outside power"}`, !online())}</section>`;
  const w = battWords(p), tip = `Timer battery: ${w.head}. ${w.doing}${p.bat_mv != null ? `, ${volt2(p.bat_mv)}` : ""}${w.more && `. ${w.more}`}`;
  return `<section><a class="pmrow pm ${modeCls(p)} ${online() || timerOff() ? "" : "old"}" href="#settings" data-sec="power" aria-label="${tip}" title="${tip}">${modeRing(p)}<b>${w.word}</b><span class="v t">${charging(p) && p.charge_ma && online() ? `${(p.charge_ma / 1000).toFixed(1)} A` : p.bat_mv != null ? volt2(p.bat_mv) : ""}</span></a></section>`;
}
// One fact under a card's hero: a label, a value, and a line under it when there is one.
const dbm = v => `${String(v).replace("-", "−")} dBm`;
const fact = (label, value, cls = "", under = "") => `<div><small>${label}</small><b class="${cls}">${value}</b>${under ? `<span>${under}</span>` : ""}</div>`;
const stFact = (label, cls, word, under = "") => fact(label, `<i class="st ${cls}"></i>${word}`, "", under);
// The panel's systems, a row each: a live icon, its name and one value. What the timer does not report is left out.
const sysRow = (id, cls, svg, name, value, vcls, tip, old = false) => `<div class="pr ${old ? "old" : ""}" data-sys="${id}" ${tipped(tip)}><span class="ic ${cls}">${svg}</span><span>${name}</span><span class="v t ${vcls}">${value}</span></div>`;
const TICK = `<span class="ok">${icon(`<path d="m5 12.5 4.5 4.5L19 7.5"/>`, 18)}</span>`;
function linkRow(L, q) {   // up to 3 % lost is as good as none, as in dirQuality()
  const cls = q.cls === "good" ? "ok" : q.cls === "bad" ? "bad" : q.cls === "check" ? "warn" : "", ms = L.rtt_ms != null ? `${L.rtt_ms} ms` : "", lost = L.loss ? `${L.loss} % lost` : "";
  return sysRow("link", cls, barsIcon(L.up ? Math.min(q.to, q.from) : 0), "Timer", !L.up ? q.word : L.loss > 3 ? lost : (cls === "warn" ? q.word : ms || q.word), cls === "ok" ? "" : cls || "off",
    `Link: ${q.word}${L.up ? `, ${lost || "no loss"}${ms && `, ${ms}`}` : q.cls === "bad" && L.age != null ? `, last heard ${heardAgo()}` : ""}`);
}
function rxRow() {
  if (!st.slots) return "";   // the timer has not told its channels yet
  const on = pilots(), down = receiverDown(), works = direct() ? st.scanning : st.timer?.receiver_stopped === false, n = `${on.length} ${on.length > 1 ? "channels" : "channel"}`;
  const bars = on.map(p => { const lo = floorOf(p.seat), v = st.timer?.levels?.[p.seat], hi = Math.max(peakOf(p.seat) ?? 0, (lo ?? 0) + 12 * DB);
    return `<span style="${hue(p.seat)}"><i style="transform:translateY(${lo == null || v == null ? 92 : Math.round(92 - 92 * Math.min(1, Math.max(0, (v - lo) / (hi - lo))))}%)"></i></span>`; }).join("");
  const say = safeMode() ? "Safe mode" : down ? "Stopped" : !on.length ? "No channel" : resting() ? "Resting" : "";
  return sysRow("rx", down ? "bad" : works && !say ? "ok" : "", icon(SYS.rx), "5.8 GHz", say || `<span class="lv">${bars}</span>`, down ? "bad" : say && "off",
    `5.8 GHz receiver: ${say || (works ? `scanning ${n}` : `${n} on`)}`, !online());   // an older timer does not say that it scans
}
function ltRow() {
  const lt = st.timer?.laprf; if (!lt) return "";
  const gone = !lt.client && ltGone();
  return sysRow("lt", lt.client ? "ok" : gone ? "bad" : "", icon(lt.client ? SYS.lt : SYS.ltoff), "LiveTime", lt.client ? TICK : gone ? "Gone" : "–", lt.client ? "" : gone ? "bad" : "off",
    `LiveTime: ${lt.client ? `connected, ${lt.race ? "race running" : "no race"}` : gone ? "gone during its heat" : "not connected"}`);
}
function gpsRow() {
  const g = st.timer?.gps, asleep = !g?.receiver && (resting() || power()?.source === "battery"); if (!g || (!g.receiver && !asleep)) return "";
  const fix = !!g.fix && !asleep && g.receiver !== "silent", n = fix ? g.sats : g.in_view;
  const say = asleep ? "Asleep" : g.receiver === "silent" ? "Silent" : fix ? "" : g.receiver === "setup" ? "Setting up" : "Searching", cls = fix ? "ok" : say === "Silent" ? "warn" : "";
  return sysRow("gps", cls, icon(SYS.gps), "GPS", say || (n ?? TICK), fix ? "" : cls || "off",
    `GPS: ${say || "fix"}${asleep ? resting() ? " while the timer rests" : ", and wakes every 15 minutes to set the time" : n != null && say !== "Silent" ? `, ${n} satellites${fix ? "" : " in view"}` : ""}`, !online());
}
function tempRow() {
  const p = power(); if (p?.temp_c == null) return "";
  const held = tempHeld(p) ? `too ${p.cold ? "cold" : "hot"}` : "", t = Math.round(p.temp_c);
  return sysRow("temp", held && "warn", icon(SYS.temp), "Temp", `${t}°${held && `, ${held}`}`, held && "warn", `Inside the timer: ${t} °C${held && `, ${held} to charge`}`, !online());
}
// In the sidebar the panel covers nothing, so it stays open until its button or Escape closes it. Elsewhere it lies over
// the page: a click outside it, or scrolling the page behind it, closes it too.
let popY = 0;
const popOpen = () => $("dock").classList.contains("open");
function openPop(open) {
  if (open === popOpen()) return;
  const p = $("popbox"); if (!open && p.contains(document.activeElement)) $(flying() ? "simgo" : "live").focus({preventScroll: true});
  $("dock").classList.toggle("open", open); $("live").setAttribute("aria-expanded", open);
  if (!open) { if (!flying()) simSaid = ""; if (!simHere) simAsk = ""; return drawSimSec(); }
  popY = scrollY; p.scrollTop = 0;
  if (narrow.matches) motion(p, [{opacity: 0, transform: "translateY(6px) scale(.98)"}, {opacity: 1, transform: "none"}], 180);
}
const leavePop = () => { if (!docked.matches) openPop(false); };
addEventListener("scroll", () => { if (Math.abs(scrollY - popY) > 8 && !simAsk) leavePop(); }, {passive: true});
const receiverWord = () => receiverDown() ? "Stopped" : st?.scanning ? "Scanning" : "No channel on";
function renderLink() {
  const L = st?.link;
  navSync();
  const b = $("banner"), found = alerts(), all = found.filter(x => x.lvl !== "info" && x.id !== $("out")?.dataset.id), news = found.filter(x => x.lvl === "info"), held = x => !x.now && performance.now() - alertSeen.get(x.id) < ALERT_HOLD_MS;
  tvWarn = found.find(x => !held(x) && (x.lvl === "bad" || x.float));
  const shown = all.filter(x => x.float && !held(x) && !(x.brief && !docked.matches && performance.now() - alertSeen.get(x.id) > ALERT_BRIEF_MS)).slice(0, 2);
  // The cards above the frame are not said again in it.
  const list = alertList(all.filter(x => !beside.matches || !shown.includes(x) && !(x.float && held(x))));
  const systems = () => `${online() || flying() || L?.age == null ? "" : `<section><p class="tip">Values from ${heardAgo()}</p></section>`}${crew() ? tieLines() : battLine()}<section class="pl">${direct() ? "" : crew() ? `<p class="mtn">${tieCut(inUse())}</p>` : linkRow(L, linkQuality(L))}${rxRow()}${ltRow()}${gpsRow()}${tempRow()}${news.map(newsRow).join("")}</section>`;
  let rows = [], pop = `<h2>Status</h2>${list}`;
  if (reachable && !st && flying()) statusButton(simIcon(), "Simulator", "");   // a page opened meanwhile: it is answered, and its row says the rest
  else if ((!reachable || !st) && !simWait) {
    statusButton(`<b class="${reachable ? "wait" : "down"}"></b>`, reachable ? "Connecting" : "Offline", reachable ? "" : "bad");
    pop += `<section><h4>${cap(server())}<span class="pill ${reachable ? "wait" : "bad"}">${reachable ? "Connecting" : "Offline"}</span></h4>
      ${!reachable ? "" : `<p class="tip">Waiting for its first answer.</p>`}</section>`;
  } else if (direct()) {
    statusButton(`<b></b>`, "Online", "");
    pop += systems();
  } else {
    const q = linkQuality(L), nz = L.from_timer?.noise;
    if (crew()) crewButton(q); else statusButton(barsIcon(L.up ? Math.min(q.to, q.from) : 0), q.word, q.cls === "check" ? "warn" : q.cls === "bad" ? "bad" : "");
    pop += systems();
    // Settings: the link in a word, each way as a fact, the rest folded away.
    const way = (name, d) => !d || d.rssi == null ? fact(name, "–")
      : fact(name, `${barsIcon(dirQuality(d, L.snr_floor))}${d.loss != null ? `${d.loss} % lost` : dbm(d.rssi)}`, "", `${dbm(d.rssi)}${d.snr != null ? `, SNR ${d.snr} dB` : ""}`);
    linkFacts = way("To the timer", L.to_timer) + way("From the timer", L.from_timer);

    rows = [
      ["Link", L.up ? `Up, last answer ${msOrS(L.age)} ago` : noLink()],
      ["Noise at the dongle", nz != null ? `${dbm(nz)}${L.from_timer.noise_peak != null ? `, at most ${dbm(L.from_timer.noise_peak)}` : ""}` : "–"],
      ["Round trip", L.rtt_ms != null ? `${L.rtt_ms} ms` : "–"],
      ["Answers missing", `${L.loss} % of the last polls`],
      ["Radio", L.sf ? `${ties ? `${ties.khz / 1000} MHz, ` : ""}SF${L.sf}, ${L.bw_khz} kHz, a poll every ${msOrS(L.poll_ms)}${L.idle ? ", slower while nothing happens" : ""}` : "–"],
      ["Passes lost", L.lost_passes == null ? "–" : L.lost_passes ? `${L.lost_passes}, dropped by the timer before the dongle got them` : "none"],
      ["Polls answered", `${L.replies} of ${L.polls}`],
      ["Timer", st.timer ? `boot ${startNo(boot())}, ${st.timer.seats != null ? pilots().length + " channels on" : "…"}` : "not heard yet"],
      ["Commands", st.cmd.pending ? `${st.cmd.pending} waiting` : st.cmd.error ? esc(st.cmd.error) : "none waiting"],
      ["Modem", esc(L.modem || "not heard yet")]];
  }
  morph($("pop"), pop);
  if (view === "settings" && $("linkrows")) { drawTies(); morph($("linkrows"), rows.map(([k, v]) => `<dt>${k}</dt><dd>${v}</dd>`).join("")); }
  const more1 = all.length - 1, more2 = all.length - shown.length;
  if (b) morph(b, !shown.length ? "" : `<div class="banner" role="alert" data-alerts>${shown.map((x, i) => alertCard(x, i ? "" : `${more1 > 0 ? ` <em class="one">+${more1}</em>` : ""}${more2 > 0 ? ` <em class="two">+${more2}</em>` : ""}`)).join("")}</div>`);
  overWarning();
}

// Passes the timer dropped before the base station got them: said for a while when it happens with the page open.
const DROPPED_MS = 600000;
let droppedWas = null, dropped = {n: 0, at: 0};
function noteDropped() {
  const n = st.link?.lost_passes; if (n == null) return;
  if (droppedWas != null && n > droppedWas) dropped = {n: n - droppedWas + (performance.now() - dropped.at < DROPPED_MS ? dropped.n : 0), at: performance.now()};
  droppedWas = n;
}

