// ---------- alerts ----------
// Everything that needs someone's attention, worst first. Those that float show over the page
// (the worst one, or two above the status button on a computer, and how many more); those not shown there
// head the status panel. Where they cover the page, a mild one (brief) folds into the button after a while. A floating alert waits
// ALERT_HOLD_MS, so a blip (a poll that missed, a fault latched while unplugging) does not flash by.
const ALERT_HOLD_MS = 3000, ALERT_BRIEF_MS = 12000;
const docked = matchMedia("(min-width:1100px)");   // in the sidebar: the warnings above the status button's frame, over nothing
const beside = matchMedia("(min-width:1100px) and (min-height:681px)");   // and with room for them while the panel is open
for (const m of [docked, beside]) m.addEventListener("change", () => { if (flying() && !simAsk) openPop(false); renderLink(); drawSim(); });
const alertCard = (x, more = "") => `<div class="wc ${x.lvl}">${icon(SYS.warn, 18)}<div><b>${x.title}${more}</b>${x.text ? `<p>${x.text}</p>` : ""}</div></div>`;
// LiveTime dropped out of its own heat: the timer keeps that heat for 90 s, for LiveTime to come back to.
const LT_GONE_MS = 300000;
let ltGoneAt = 0;
const ltGone = () => !!ltGoneAt && performance.now() - ltGoneAt < LT_GONE_MS;
// The base station's own radio (its modem) has stopped: the timer is not heard, and nothing it wants to send goes out.
const MODEM_MS = 8000;
let sentWas = null, sentAt = 0;
const modemDown = () => !direct() && !!st.link && !st.link.up && sentWas != null && performance.now() - sentAt > MODEM_MS;
function noteSystems() {
  const lt = st.timer?.laprf, n = st.link?.sent;
  if (lt?.client || busyState(session().state)) ltGoneAt = 0;
  else if (lt?.race) ltGoneAt = performance.now();
  if (online() && power()) offSaid = power().source !== "battery" ? -Infinity : power().turning_off ? performance.now() : offSaid;
  if (n !== sentWas || st.link?.up || updating()) { sentWas = n ?? null; sentAt = performance.now(); }
}
const alertSeen = new Map();   // alert id: when it was first seen, while it lasts
// The charger's fault register (BQ25895 REG0C) in words, the one that matters most first.
const CHARGE_FAULT = {1: "input voltage out of range", 2: "too hot, charging stopped", 3: "charging took too long"};
const NTC_FAULT = {2: "warm", 3: "cool", 5: "cold", 6: "hot"};
function chargerFaults(f) {
  const out = [];
  if (f & 0x08) out.push("battery voltage too high");
  if ((f >> 4) & 3) out.push(CHARGE_FAULT[(f >> 4) & 3]);
  if (f & 0x40) out.push("5 V boost for the LEDs overloaded");
  if (NTC_FAULT[f & 7]) out.push(`thermistor reads ${NTC_FAULT[f & 7]}`);
  if (f & 0x80) out.push("watchdog ran out");
  return out.length ? out : [`code 0x${f.toString(16).toUpperCase().padStart(2, "0")}`];
}
const toSettings = (sec, text) => `<a href="#settings" data-sec="${sec}">${text}</a>`;
// In the place of the laps, while there are none and no timer can be reached: that, and no card says it as well (renderLink).
const OUT_SAYS = /^(server|modem|isoff|link|guest)$/;
function outSay() {
  if (online() || flying() || unread() || reachable && (direct() || !st)) return "";
  const x = alerts().find(x => OUT_SAYS.test(x.id)), said = x && performance.now() - alertSeen.get(x.id) >= ALERT_HOLD_MS;
  return `<span id="out"><b class="em">${said ? x.title : `${/^No link|^Offline/.test(noLink()) ? "Connecting" : noLink()}…`}</b>${said ? x.text : ""}</span>`;
}
// What is wrong is the title; the text is what to do now, in a few words, or left out. Why it happened belongs in Settings.
function alerts() {
  const out = [], add = (id, lvl, title, text, o = {}) => out.push({id, lvl, title, text, float: lvl === "bad", ...o});
  const pw = power(), name = cap(server()), listed = !!$("mytimers")?.offsetParent, near = !listed && friends().find(o => o.alone);   // a friend's timer that can be used now. listed: the timers are on the screen, with what can be done
  if (keepBad) add("keep", "warn", keepBad === "full" ? "This browser's storage is full" : "This browser saves nothing", `${keepBad === "full" ? "Free some space" : "Allow site data"}, or new results are lost.`, {float: true, now: true});
  if (!reachable && (restarting || simWait || addrGone) || reachable && flying()) return out;   // away on purpose
  if (cutAt && cutAt === boot()) add("cut", "warn", "The first laps are no longer counted", "There are too many of them. Start a new session.", {float: true});
  if (fault) add("fault", "warn", "This page has a fault", "Load it again.", {float: true});
  if (!reachable) add("server", "bad", `${name} does not answer`, direct() ? "Check its cable and power." : "Check its cable.");
  else if (st) {
    if (pw?.turning_off && !timerOff()) add("off", "warn", "Timer turning off", "Plug in power to turn it on again.", {float: true, now: true});
    if (safeMode()) add("safe", "bad", "The timer is in safe mode", `Nothing is timed. ${toSettings("restart", "Restart it")}.`);
    else if (receiverDown()) add("scan", "bad", "Receiver stopped", `Nothing is timed. ${canRestart() ? `${toSettings("restart", "Restart the timer")}.` : "Turn the timer off and on."}`);
    if (ties?.state === "damaged") add("pair", "bad", direct() ? "The timer's owner cannot be read" : "The timer cannot be read", toSettings("pair", direct() ? "Remove the owner" : "Forget it and add it again"));
    else if (ties?.aside) add("aside", "warn", `${esc(tieName(tieOf(ties.aside.id)))} waits`, `The dongle ${online() ? "is on" : "looks for"} an older timer. ${toSettings("pair", "Timers")}`, {float: true, brief: true});
    else if (inUse()?.guest) !tieBusy() && !listed && add("guest", "warn", esc(guestSay(inUse().guest, ties.timers.length > 1 ? tieName(inUse()) : "the timer")), `${esc(guestText(inUse()))} ${guestBtns(inUse(), "", true)}`, {float: true});
    else if (!direct() && !st.link?.up && (st.link?.polls || near) && !updating() && !restarting && !simBack() && !joining() && !tieBusy() && !$("pair")) {
      if (modemDown()) add("modem", "bad", "The dongle's radio has stopped", "Unplug it and plug it in again.");
      else if (timerOff()) add("isoff", "warn", "The timer is turned off", "Plug in power to turn it on.");
      else add("link", "bad", crew()?.some(t => !t.use && linkUp(tieLink(t))) ? `${esc(tieName(inUse()))} is not connected` : "No timer connected", `${inUse() || !near ? "Check that it is on, or move closer." : ""}${near ? ` ${useIt(near)}` : ""}`);
    }
    if (roundCut) add("roundcut", "warn", ...roundCutSay(), {float: true, now: true});
    if (listFails > 2) add("list", "warn", "The pilots cannot be read from the dongle", "Names and channels wait for it. Unplug the dongle and plug it in again.", {float: true});
    const ago = performance.now() - restartAt;
    if (ago < RESTART_SAY_MS) add("restarted", "warn", "The timer restarted", earlier().length ? `The laps are in <button class="lnk" data-act="earlier">Earlier sessions</button>` : "", {float: ago < 60000, now: true});
    if (ltGone()) add("lt", "bad", "LiveTime is gone", `Reconnect it within ${direct() ? "30 s" : "1 min"}.`);
    if (dropped.n && performance.now() - dropped.at < DROPPED_MS) add("dropped", "warn", `${dropped.n} ${dropped.n > 1 ? "passes were" : "pass was"} lost`, "", {float: performance.now() - dropped.at < 60000});
    if (online() && pw) {
      const low = crew()?.filter(t => { const x = tiePower(t); return x.low && !x.turning_off; }).map(t => tieName(t)) ?? [];
      if (low.length || pw.low && !pw.turning_off) add("low", "bad", low.length ? `${esc(andList(low))}: battery low` : "Timer battery low", "Plug in power, or timing stops.");
      if (pw.faults) { const [f, ...more] = chargerFaults(pw.faults); add("fault", "bad", "Charger fault", `${cap(f)}${more.length ? `, and ${more.length} more` : ""}.`); }
      if (tempHeld(pw) && pw.cold) add("cold", "warn", "Too cold to charge", "", {float: true, brief: true});
      if (tempHeld(pw) && pw.hot) add("hot", "warn", "Too hot to charge", "Move the timer out of the sun.", {float: true, brief: true});
    }
    const no = online() && st.slots ? underSeats() : [], un = online() && st.slots ? unsureSeats() : [];
    if (no.length) add("under", "bad", `No laps for ${no.length > 1 ? `${no.length} pilots` : esc(no[0].name)}`, `The trigger is below the noise. <button class="lnk" data-act="setlevels">Set level${no.length > 1 ? "s" : ""}</button>`, {float: true});
    if (un.length) add("unsure", "warn", `Laps may be wrong for ${un.length > 1 ? `${un.length} pilots` : esc(un[0].name)}`, theirs() ? "" : `See ${toSettings("detect", "Detection")}.`, {float: true, brief: true});
    if (online() && st.timer?.gps?.receiver === "silent") add("gps", "warn", "The GPS is silent", `${canRestart() ? toSettings("restart", "Restart the timer") : "Restart the timer"} after the session.`, {float: true, brief: true});
    if (!direct() && st.link?.up && !updating() && linkQuality(st.link).cls === "check") add("weak", "warn", "The link is weak", "Raise the antennas.");
    if (!direct() && !updating()) {
      const mm = fwMismatch();
      if (mm) add("proto", "warn", "Firmware mismatch", mm.who !== "station" && theirs() ? "Its owner has to update the timer." : `${toSettings("update", `Update the ${mm.who === "station" ? "dongle" : "timer"}`)}.`, {float: true});
      else if (fwHasUpdate()) {
        const who = stNeeds() && upNewer() ? "the dongle and timer" : stNeeds() ? "the dongle" : "the timer";
        add("firmware", "info", `New firmware for ${who}`, vShort((upNewer() ? pub : pub?.station)?.version));
      }
    }
  }
  const t = performance.now();
  for (const id of [...alertSeen.keys()]) if (!out.some(x => x.id === id)) alertSeen.delete(id);
  for (const x of out) if (!alertSeen.has(x.id)) alertSeen.set(x.id, t);
  const rank = {bad: 0, warn: 1, info: 2}; return out.sort((x, y) => rank[x.lvl] - rank[y.lvl]);
}
const alertList = a => a.length ? `<section class="al">${a.map(x => alertCard(x)).join("")}</section>` : "";
// Newer firmware is news, not a warning: the last row in the panel.
const newsRow = x => `<a class="pr" href="#settings" data-sec="update" data-sys="fw" title="${x.title}: ${x.text}"><span class="ic">${icon(SYS.info, 18)}</span><span>Firmware</span><span class="v">Update</span></a>`;

