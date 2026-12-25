// ---------- firmware (base station + timer, kept in step) ----------
// Both devices are published together in latest.json (firmware/tools/ota_publish.py). When both
// have an update, the page updates the timer over the gate link and then the base station, and
// reloads into the new page. Either device can also be updated on its own or from a file.
const PUBLISHED = "https://raw.githubusercontent.com/liltaket/c5-laptimer/firmware-updates/";
// The timer update's steps (Updater::Step) in five the page shows, each with about how long it takes (s):
// a small change took 27 s in all, a whole image about 2 minutes.
const UP_PHASES = [["Prepare", ["check", "restart", "prepare"], 6], ["Connect", ["fast"], 2], ["Send", ["send"], 0],
  ["Install", ["verify", "reboot"], 6], ["Keep", ["confirm"], 17]];
const UP_RATE = 7600;   // bytes a second the fast link carries, resends counted (a whole image: about 100 s)
// About how long sending takes (s); a weak link falls back to a slower setting and resends more.
const upSendS = (bytes, weak = false) => 1 + bytes / (weak ? UP_RATE / 2 : UP_RATE);
// About how long a whole timer update takes (s): the steps around the sending, and the sending.
const upTakesS = (bytes, weak) => UP_PHASES.reduce((a, x) => a + x[2], 0) + upSendS(bytes, weak);
const UP_DOING = ["Preparing", "Connecting", "Sending", "Installing", "Finishing"];
const ST_BACK_MS = 90000;   // the base station back after its restart, or the update counts as failed
const ST_RATE = 45000, PKG_RATE = 65000;   // bytes a second the base station takes of its own image and of the timer's package, flash writes counted
const CHAIN_WAIT_MS = 60000;   // after the base station restarts, how long to wait for the timer to answer
const CHAIN_TTL_MS = 10 * 60 * 1000;
const CHAIN_AGAIN_MS = 3000;   // what failed while it waits is tried again this soon
let ota = null, otaFailed = false, otaT = 0;   // GET /api/ota, polled
let modemOld = false;                          // the base station's modem says a version too old for updates
let otaIn = false;                             // a poll is out: the one running schedules the next
let pub = null, pubWhy = "Asking GitHub…";     // latest.json, or why there is none
let pubIn = false;                             // latest.json is on its way
let pubChecking = false;                       // manual Check in flight
let upBusy = null;                             // timer action in flight: {what, pct}
let stBusy = null;                             // base station action in flight: {what: download|upload|restart, pct, id, at}
const UP_LATE = ["verify", "reboot", "confirm"];   // the radio has nothing left to send: the base station can write its own image
let ahead = null;                              // that image, fetched while the timer's is sent: {id, file}
let besidePct = null;                          // how much of it is up, while it is
let stSeenAt = 0;                              // when the base station last answered with what it runs, as one image waits
let upMsg = null;                              // {text, cls} under the button
let upLogOpen = false, fwManualOpen = false;
let upEndFor;                                  // the package on the base station when the timer update ended
let upSawFor;                                  // the package this page watched go over
let pubAt = 0;                                 // when latest.json was last asked for (Date.now)
let upAt = {k: -1, ms: 0};                     // the timer phase running, and since when (this page's clock)
let upSeen = -1e9;                             // when an update last ran: the timer restarts for a while after it
let upLeft = null;                             // the time left shown, eased so it does not jump about
// Both devices, one press. The timer first: its new firmware is kept only once the base station has heard it, so
// the base station follows when the pair is known to work. The other way round only when it must be (stationFirst);
// that one goes on after the reload, and so does one that a page from before began.
let fwChain = null;   // {tmFirst, step: "station"|"wait"|"timer", began, version, timerId, stationVersion, resumedAt, waitAt, stS, tmS, pub, why, againAt,
                      //  beside: "waits" (the base station has its image, and restarts once the timer's is kept) or "no" (it goes after)}
let fwRest = null;    // one that stopped before the timer got its update: its button goes on with it
let stJustUpdated = null;   // version text, set once after a base station update's reload
let stBoth = null;          // the timer's build when that was the second of both
const build = id => id ? id.slice(0, 8) : "";
const upSecs = s => s < 90 ? `${Math.round(s)} s` : `${Math.round(s / 6) / 10} min`;
const upAbout = s => s < 10 ? "a few seconds" : s < 60 ? `about ${Math.ceil(s / 5) * 5} s` : `about ${Math.ceil(s / 30) / 2} min`;
const vShort = v => esc((v || "unknown").replace(/\+.*$/, ""));   // the version without its build tag
// "0.1.0-alpha.4" against another: <0, 0, >0 (numbers, then a pre-release below none).
function cmpVersion(a, b) {
  const p = v => { const [main, pre = ""] = (v || "").replace(/\+.*$/, "").split("-"); return [main.split(".").map(Number), pre]; };
  const [ma, pa] = p(a), [mb, pb] = p(b);
  for (let k = 0; k < 3; ++k) if ((ma[k] || 0) !== (mb[k] || 0)) return (ma[k] || 0) - (mb[k] || 0);
  if (pa === pb) return 0;
  if (!pa || !pb) return pa ? -1 : 1;
  return pa.localeCompare(pb, undefined, {numeric: true});
}
// The published timer package for this base station: the one with deltas when it says it has the room
// (alpha.9 says none and keeps less), else the one every station takes.
const tmPackage = () => { const d = pub?.delta_package; return d && stn?.package_room >= tmBytes(d) ? d : pub; };
// What the base station gets of it: the package's head and the one part this timer needs (cutPackage).
const PKG_HEAD = 8, PART_HEAD = 196;
const tmBytes = p => { const x = upPart(p.parts, ota?.timer?.id); return x ? PKG_HEAD + PART_HEAD + x.bytes : p.bytes; };
// What the timer would be sent from a package (or latest.json): the changes from its own build, or the whole.
const upPart = (parts, id) => parts?.find(x => x.kind === "delta" && x.from === id) || parts?.find(x => x.kind === "full");
const tmFits = () => !!(ota?.package && ota.timer && upPart(ota.package.parts, ota.timer.id));   // the package there has what this timer needs
const upKnown = id => !!pub?.history?.some(h => h.id === id);   // a timer build that was published
// The timer's version in full when the package or GitHub names its build (the timer sends 24 characters).
const upVersion = t => vShort(pub?.history?.find(h => h.id === t.id)?.version || (ota?.package?.id === t.id ? ota.package.version : t.version));
// Protocol versions and compatibility between the two ends.
const stProto = () => stn?.firmware?.protocol || ota?.protocol || 1;
const tmProto = () => ota?.timer?.protocol || 1;
function fwMismatch() {
  const fw = stn?.firmware, t = ota?.timer;
  if (!fw || !t || t.update_mode) return null;
  if (tmProto() > stProto()) return {who: "station", text: "The timer runs a newer link protocol than the dongle. Update the dongle so both match."};
  const minT = pub?.station?.min_timer_protocol || 1;
  if (pub?.station && fw.id === pub.station.id && tmProto() < minT)
    return {who: "timer", text: "The dongle needs a newer timer firmware. Update the timer so both match."};
  return null;
}
// The published timer firmware requires a newer base station protocol than the one running now.
const stationFirst = () => tmNeedsStationFirst() || stn?.package_room < tmBytes(tmPackage());
const tmNeedsStationFirst = () => !!(pub && stn?.firmware && (pub.min_station_protocol || 1) > stProto());
const stDiff = () => !!(stn?.firmware && pub?.station && stn.firmware.id !== pub.station.id);
const stNeeds = () => !!(stDiff() && cmpVersion(stn.firmware.version, pub.station.version) < 0);
const stTest = () => !!(stDiff() && cmpVersion(stn.firmware.version, pub.station.version) >= 0);
const stUpToDate = () => !!(stn?.firmware && pub?.station && stn.firmware.id === pub.station.id);
const stEstS = () => pub?.station ? 5 + pub.station.bytes / ST_RATE : 20;
// After the timer: what is left when it writes its image beside the timer's last steps.
const stAfterS = () => stn?.firmware?.beside && !stationFirst() ? Math.max(5, stEstS() - UP_PHASES[3][2] - UP_PHASES[4][2]) : stEstS();
const tmDiff = () => !!(pub && ota?.timer && !theirs() && !ota.timer.update_mode && ota.timer.id !== pub.id);
function upNewer() { return !!(tmDiff() && upKnown(ota.timer.id)); }
const tmTest = () => !!(tmDiff() && !upKnown(ota.timer.id));
const tmUpToDate = () => !!(pub && ota?.timer && !ota.timer.update_mode && !ota.timer.on_trial && ota.timer.id === pub.id);
const tmReady = () => !!(ota && !ota.active && ota.link && ota.modem_ok && ota.timer && !ota.timer.on_trial);
const tmEstS = () => {
  const part = pub && ota?.timer && ota.timer.id !== pub.id ? upPart(tmPackage().parts, ota.timer.id) : null;
  return part ? tmBytes(tmPackage()) / PKG_RATE + upTakesS(part.bytes, linkQuality(st?.link).q === 1) : 40;
};
const fwHasUpdate = () => stNeeds() || upNewer();
// Newer than all GitHub lists: a release takes minutes to show there, so the list is old rather than the device wrong.
const stAhead = () => stTest() && cmpVersion(stn.firmware.version, pub.station.version) > 0;
const tmAhead = () => tmTest() && cmpVersion(ota.timer.version, pub.version) > 0;
const listOld = () => stAhead() || tmAhead();
// While either device updates or the page waits to continue step 2, link blips are expected.
const upRuns = () => !!ota?.active || !!ota?.resumable || upBusy?.what === "upload" || upBusy?.what === "start" || !!stBusy || !!fwChain;
const updating = () => !direct() && (upRuns() || performance.now() - upSeen < 20000);
// How the last timer update ended, while that is still news: this page watched it, or it began minutes ago.
const UP_NEWS_MS = 10 * 60 * 1000;
function upOutcome() {
  const o = ota;
  if (!o || o.active || (o.step !== "done" && o.step !== "failed") || upEndFor !== o.package?.id) return null;
  return upSawFor === o.package?.id || o.elapsed_ms < UP_NEWS_MS ? o.step : null;
}
// The timer runs the base station's package for good.
const upKept = () => { const t = ota?.timer; return !!t && t.id === ota.package?.id && !t.update_mode && !t.on_trial; };
// The new image runs and answers: said after SURE_MS of answers from one and the same start of the timer, long before the
// timer has kept it. What waits for it to be kept, such as the base station's restart or the next update, still does.
const SURE_MS = 3000;
let sure = null;        // {boot, at, replies}: since when all has been well without a break
let upSaid = null;      // the package said to run
function noteSure() {
  const t = ota?.timer, n = st?.link?.replies;
  if (ota && !["confirm", "done", "failed"].includes(ota.step)) upSaid = null;
  if (ota?.step !== "confirm" || !ota.link || !online() || !t || t.id !== ota.package?.id || t.update_mode || receiverDown() || !boot()) sure = null;
  else if (sure?.boot !== boot() || n < sure.replies) sure = {boot: boot(), at: performance.now(), replies: n};
  else if (upSaid !== t.id && performance.now() - sure.at >= SURE_MS && n - sure.replies >= 3) { upSaid = t.id; renderUpdate(); }
}
// Said while the timer has yet to keep it, and nothing else is left to do.
const upEarly = () => ota?.step === "confirm" && upSaid != null && upSaid === ota.package?.id && !fwChain?.tmFirst && !stBusy && !stn?.firmware?.waits;
function saveChain(c) {
  fwChain = c; fwRest = null;
  keepWrite("fwChain", c ? JSON.stringify(c) : null, true);
}
// Restore a paired update that just reloaded after the base station restarted, or a standalone notice.
{
  try {
    const raw = keepRead("fwChain", true);
    if (raw) {
      const c = JSON.parse(raw);
      if ((c?.step === "wait" || c?.step === "timer") && Date.now() - c.resumedAt < CHAIN_TTL_MS) {
        fwChain = {...c, step: "wait", waitAt: performance.now(), againAt: 0};
        if (c.pub) pub = c.pub;   // what the update began with: GitHub may be out of reach just now
        view = "settings";
      } else keepWrite("fwChain", null, true);
    }
  } catch (e) { keepWrite("fwChain", null, true); }
  asideUp = keepRead("asideUp", true);
  const v = keepRead("stUpdated", true);
  if (v) { keepWrite("stUpdated", null, true); stJustUpdated = v; stBoth = keepRead("stBoth", true); keepWrite("stBoth", null, true); setTimeout(() => toast(`${stBoth ? "Both now run" : "The dongle now runs"} ${v}`), 800); }
}
function updateSection() {
  return `<section class="sec" id="s-update"><h2>Update</h2>
      <p>Keep both powered and nearby while updating.</p>
      <div class="upwrap"><div class="card fwcard" id="upcard"><div class="hero" id="uphero"></div><div class="upslot"><div class="facts fwfacts" id="upfacts"></div><ol class="upphases" id="upphases"></ol></div></div>
        <div class="upbtns" id="upbtns"></div>
        <p class="note" id="upnote" role="status"></p>
        <div class="uppop" id="upnotes" role="dialog" aria-label="What is new" hidden></div></div>
      <details class="deep" id="uplogbox"><summary>Log</summary><pre class="uplog" id="uplog"></pre></details>
      <details class="deep xp" id="fwmanual"><summary>Individual updates &amp; files</summary>
        <div class="fwmanual" id="fwmanualbtns"></div>
        <p class="note" style="margin-top:4px">Signed packages only. When updating both from files, send the timer's first.</p>
        <label class="upfile"><span>Dongle, <b>station.c5u</b></span><input type="file" id="stfile" accept=".c5u,application/octet-stream"></label>
        <label class="upfile"><span>Timer, <b>update.c5u</b></span><input type="file" id="upfile" accept=".c5u,application/octet-stream"></label></details>
      <details class="deep"><summary>How it works</summary>
        <ol class="steps"><li>When both have an update, the timer goes first. The dongle restarts into its own once the new timer firmware has answered it.</li>
          <li>The timer's firmware goes over a faster link. The page reloads when the dongle has restarted.</li>
          <li>Each device keeps the new firmware only after it starts and answers; otherwise the old one comes back by itself.</li></ol></details></section>`;
}
// Where the timer update is: the phase, how far into it (0–1), and how far overall (0–1).
function upProgress() {
  const o = ota, steps = o?.steps || [], sd = o?.send, state = n => steps.find(x => x.name === n)?.state;
  const sendS = sd?.total ? upSendS(sd.total) : 20;
  const phases = UP_PHASES.map(([name, of, s], k) => {
    const st = of.map(state);
    return {name, s: k === 2 ? sendS : s, state: st.includes("failed") ? "failed" : st.includes("active") ? "active" : st.every(x => x === "done") ? "done" : "pending"};
  });
  const k = phases.findIndex(x => x.state === "active");
  if (k !== upAt.k) upAt = {k, ms: performance.now()};
  let f = 0;
  if (k === 2 && sd?.total) f = sd.bytes / sd.total;
  else if (k >= 0) f = Math.min(.9, (performance.now() - upAt.ms) / 1000 / phases[k].s);   // by the clock: it never claims the end
  const total = phases.reduce((a, x) => a + x.s, 0);
  const all = phases.reduce((a, x, i) => a + (x.state === "done" ? x.s : i === k ? f * x.s : 0), 0) / total;
  const now = k === 2 && sd?.eta_s != null ? sd.eta_s : k >= 0 ? Math.max(1, phases[k].s - (performance.now() - upAt.ms) / 1000) : 0;
  const left = now + phases.reduce((a, x, i) => a + (i > k && x.state === "pending" ? x.s : 0), 0);
  return {phases, k, f, all, left};
}
// Progress of a base station update (0–1) and its 3 phases.
function stProgress() {
  const b = stBusy;
  if (!b) return {all: 0, k: -1, f: 0, left: 0, phases: [{name: "Download", state: "pending"}, {name: "Write", state: "pending"}, {name: "Restart", state: "pending"}]};
  const d = b.what === "download", u = b.what === "upload", r = b.what === "restart";
  const uf = (b.pct || 0) / 100, rf = r ? Math.min(.95, (performance.now() - b.at) / 12000) : 0;
  const all = d ? .06 : u ? .1 + .65 * uf : .75 + .25 * rf;
  const left = Math.max(2, (1 - all) * stEstS());
  return {
    all, left,
    k: d ? 0 : u ? 1 : 2,
    f: d ? .5 : u ? uf : rf,
    phases: [
      {name: "Download", state: d ? "active" : "done"},
      {name: "Write", state: d ? "pending" : u ? "active" : "done"},
      {name: "Restart", state: r ? "active" : "pending"},
    ],
  };
}
const upInfo = () => upNotes().length
  ? `<button class="upi" data-act="upnotes" aria-expanded="${!$("upnotes")?.hidden}" aria-label="What is new">i</button>` : "";
function upHero() {
  const o = ota, t = o?.timer, sd = o?.send, fw = stn?.firmware, ps = pub?.station;
  const hero = (label, word, cls, line, pct = null, right = "") => `<div class="pb-top"><span>${label}</span><b class="t ${cls}">${word}</b></div>
      <div class="pbar ${pct == null ? "off" : cls === "good" ? "chg" : cls === "bad" ? "low" : ""}"><i style="width:${(100 * Math.min(1, pct || 0)).toFixed(1)}%"></i></div>
      <div class="pb-line"><span>${line}</span><span class="t">${right}</span></div>`;
  const pair = !!fwChain, tmFirst = !!fwChain?.tmFirst, stS = fwChain?.stS || 20, tmS = fwChain?.tmS || 45, share = (tmFirst ? tmS : stS) / (stS + tmS);
  // One device's own progress and time left, as a part of both.
  const part = (f, second) => !pair ? f : second ? share + (1 - share) * f : share * f;
  // 1. Base station updating (alone or step 1 of a paired update)
  if (stBusy) {
    const sp = stProgress(), left = pair && !tmFirst ? sp.left + tmS : sp.left;
    const word = stBusy.what === "download" ? "Downloading" : stBusy.what === "upload" ? `Sending ${stBusy.pct || 0} %` : "Restarting";
    const line = pair && !tmFirst ? "The timer is next. Don't unplug either."
      : stBusy.what === "restart" ? "The page reloads by itself once the dongle is back." : "Keep the dongle plugged in.";
    return hero(pair ? `Dongle · ${tmFirst ? 2 : 1} of 2` : "Dongle", word, "", line, part(sp.all, tmFirst), `${upAbout(left)} left`);
  }
  // 2. Both: waiting for the timer to be there, after the base station's restart or before it began
  const tmLabel = pair ? `Timer · ${tmFirst ? 1 : 2} of 2` : "Timer", tmLine = tmFirst ? "The dongle is next. Don't unplug either." : "Don't unplug the timer or the dongle.";
  if (fwChain?.step === "wait") {
    return hero(tmLabel, "Waiting for timer", "",
      `${tmFirst ? "" : `Dongle updated to ${esc(fwChain.stationVersion)}. `}${chainLack()?.[0] || "Trying again in a moment."}`, part(0, !tmFirst),
      `${upAbout(tmFirst ? tmS + stS : tmS)} left`);
  }
  if (fwChain?.beside === "waits" && !o?.active) return hero("Dongle · 2 of 2", "Ready", "", "It restarts in a moment. Don't unplug it.", part(.75, true), `${upAbout(stS)} left`);
  const updated = () => hero("Firmware", "Updated", "good", stUpToDate() || !ps ? `Both the dongle and the timer now run ${upVersion(t)}.` : `The timer now runs ${upVersion(t)}.`, 1);
  if (upEarly()) return updated();
  // 3. Timer updating (alone or step 2 of a paired update)
  if (o?.active || upBusy) {
    if (upBusy && !o?.active) {
      const word = upBusy.what === "download" ? "Downloading" : upBusy.what === "upload" ? `Uploading ${upBusy.pct || 0} %` : upBusy.what === "cancel" ? "Cancelling" : "Starting";
      const f = upBusy.what === "upload" ? .05 + .05 * (upBusy.pct || 0) / 100 : .04;
      return hero(tmLabel, word, "", tmLine, part(f, !tmFirst));
    }
    const p = upProgress(), sending = p.k === 2 && sd?.total;
    upLeft = upLeft == null || p.left > upLeft * 1.3 ? p.left : Math.min(upLeft, upLeft + (p.left - upLeft) * .3);
    const label = pair ? tmLabel : p.k >= 0 ? `Step ${p.k + 1} of 5` : "Updating";
    return hero(label, sending ? `Sending ${Math.floor(100 * p.f)} %` : UP_DOING[p.k] || "Updating", "",
      besidePct != null ? "The dongle updates meanwhile. Don't unplug." : fwChain?.beside === "waits" ? "The dongle is ready too. Don't unplug either." : tmLine, part(p.all, !tmFirst), `${upAbout(tmFirst ? upLeft + stS : upLeft)} left`);
  }
  upLeft = null;
  if (fw?.waits) return hero("Dongle", "Ready", "", "It has its new firmware and restarts into it once the timer has kept its own.");
  // 4. Recent completion or failure
  const end = upOutcome();
  if (end && upKept() && !upNewer()) return updated();
  if (o?.resumable) return hero("Update", "Paused", "check", "Nothing is timed while the timer waits, up to a minute.",
    sd?.total ? sd.bytes / sd.total : null, sd?.total ? `${Math.floor(100 * sd.bytes / sd.total)} % sent` : "");
  if (end === "failed" && !upKept()) {
    const was = t && !t.update_mode && !t.on_trial ? upVersion(t) : "";
    const back = upSaid === o.package?.id && (!t || t.id !== upSaid);   // said to run, and it went back
    const line = back ? `The update did not hold.${t ? ` The timer runs ${upVersion(t)}.` : ""}` : !t ? "The timer keeps the firmware it had." : t.update_mode ? "The timer is going back to the firmware it had."
      : t.on_trial ? `The timer tries ${upVersion(t)} and keeps it once it has run a while.` : `Nothing changed: the timer runs ${was} as before.`;
    return hero("Update", o.error === "cancelled" ? "Cancelled" : "Not updated", "check", line);
  }
  if (stJustUpdated && (stBoth ? (!t || t.id === stBoth) && !fwHasUpdate() : stUpToDate() && tmUpToDate())) {
    return hero("Firmware", "Updated", "good", `Both the dongle and the timer now run ${esc(stJustUpdated)}.`, 1);
  }
  // 5. Initial loading
  if (!o && !otaFailed) return hero("Firmware", "Asking…", "wait", "Asking the dongle.");
  if (!o && otaFailed) return hero("Firmware", "No answer", "bad", "The dongle does not answer.");
  // 6. Protocol mismatch between running base station and timer
  const mm = fwMismatch();
  if (mm) return hero("Firmware", "Version mismatch", "check", mm.text);
  // 7. Timer in recovery/trial states
  if (t?.update_mode) return hero("Timer", "Unfinished", "check", "An update stopped. Start it again, or the timer goes back to its firmware within 2 minutes.");
  if (t?.on_trial) return hero("Timer", "On trial", "check", `The timer runs ${upVersion(t)} and keeps it once it has answered for a while.`);
  // 8. Updates available
  const sn = stNeeds(), tn = upNewer(), ver = vShort((tn ? pub : ps)?.version);
  if (sn && tn) {
    if (!o.link || !t) return hero("Both devices", "Update available", "", `${ver} is ready. Update dongle now, timer once it is on.`);
    return hero("Both devices", "Update available", "", `${ver} updates both: ${stationFirst() ? "dongle first, then timer" : "timer first, then dongle"}.`);
  }
  if (sn) {
    const extra = tmUpToDate() ? "The timer is up to date." : !o.link ? awayNow() ? `${esc(guestSay(inUse().guest, "the timer"))}.` : joining() ? "The timer is connecting." : "The timer does not answer." : tmAhead() ? "The timer runs a newer version." : tmTest() ? "The timer runs an unpublished build and is left as it is." : "The timer is left as it is.";
    return hero("Dongle", "Update available", "", `Only the dongle. ${extra}`);
  }
  if (tn) {
    if (tmNeedsStationFirst()) return hero("Firmware", "Dongle first", "check", `${ver} needs a newer dongle first.`);
    const extra = stUpToDate() ? "The dongle is up to date." : "The dongle is left as it is.";
    return hero("Timer", "Update available", "", `Only the timer. ${extra}`);
  }
  // 9. Up to date / test builds / offline / no timer
  if (modemOld) return hero("Firmware", "Modem too old", "bad", "Flash the radio modem over USB first.");
  if (!o.modem_ok) return hero("Firmware", "Asking…", "wait", "Waiting for the dongle's radio modem.");
  if (stUpToDate() && tmUpToDate()) return hero("Firmware", "Up to date", "good", `Both run the newest version.`);
  if (tmUpToDate() && !ps) return hero("Timer", "Up to date", "good", `Timer runs ${vShort(pub.version)}.`);
  if (listOld()) return hero("Firmware", "Newer than listed", "wait", "GitHub's list is probably old. The page looks again by itself.");
  if (stTest() || tmTest()) {
    const target = vShort((pub || ps)?.version);
    const who = stTest() && tmTest() ? "Both run" : stTest() ? "Dongle runs" : "Timer runs";
    return hero("Firmware", "Test build", "check", `${who} an unpublished build. You can go back to ${target}.`);
  }
  if (t && tmFits() && o.package.id !== t.id) return hero("Timer", "Ready", "", `Build ${build(o.package.id)} is loaded on the dongle.`);
  if (!o.link && joining()) return hero("Timer", "Connecting", "wait", "Waiting for its first answer.");
  if (!o.link) return hero("Timer", "No timer", "bad", stUpToDate() ? `Dongle is up to date. Turn the timer on to check it.` : "Turn the timer on and bring it closer.");
  if (!t) return hero("Firmware", "Asking…", "wait", "Waiting for the timer.");
  if (!pub) return hero("Firmware", pubWhy === "Could not reach GitHub" ? "Offline" : "Nothing new", "wait",
    pubWhy === "Could not reach GitHub" ? "No internet here. A file works too." : `${esc(pubWhy)}.`);
  if (theirs() && t.id !== pub.id) return hero("Dongle", "Up to date", "good", `Only its owner updates ${esc(tieName(inUse()))}.`);
  return hero("Firmware", "Up to date", "good", `Running ${vShort(pub.version)}.`);
}
function upFacts() {
  const o = ota, t = o?.timer, fw = stn?.firmware, ps = pub?.station, q = linkQuality(st?.link);
  const when = d => { const x = new Date(d); return isNaN(x) ? "" : x.toLocaleDateString("en-GB", {day: "numeric", month: "short", year: "numeric"}); };
  // Base station row
  let stDot = "unk", stVal = "Asking…", stSub = "&nbsp;";
  if (fw) {
    stVal = vShort(fw.version);
    if (fwMismatch()?.who === "station") { stDot = "bad"; stSub = `needs update · ~${upSecs(stEstS())}`; }
    else if (fw.waits) { stDot = "warn"; stSub = "new firmware written"; }
    else if (stNeeds()) { stDot = "warn"; stSub = `→ ${vShort(ps.version)} · ~${upSecs(stEstS())}`; }
    else if (stAhead()) { stDot = ""; stSub = "newer than listed"; }
    else if (stTest()) { stDot = "warn"; stSub = `build ${build(fw.id)} · unpublished`; }
    else if (stUpToDate()) { stDot = ""; stSub = fw.on_trial ? `being tried out` : `up to date`; }
    else { stDot = fw.on_trial ? "warn" : ""; stSub = `build ${build(fw.id)}${fw.on_trial ? " · on trial" : ""}`; }
  }
  // Timer row
  const part = pub && t && t.id !== pub.id ? upPart(tmPackage().parts, t.id) : null;
  const partInfo = part ? `${kb(part.bytes)}, ~${upSecs(upTakesS(part.bytes, q.q === 1))}` : "";
  let tmDot = "unk", tmOut = o?.link === false && !joining(), tmVal = tmOut ? awayNow() ? esc(guestSay(inUse().guest)) : "No answer" : joining() ? "Connecting" : "Asking…", tmSub = tmOut ? awayNow() ? "take it back first" : "turn timer on" : "&nbsp;";
  if (t) {
    tmVal = `${upVersion(t)}${t.update_mode ? " (update mode)" : t.on_trial && !upEarly() ? " (on trial)" : ""}`;
    if (fwMismatch()?.who === "timer") { tmDot = "bad"; tmSub = partInfo || "needs update"; }
    else if (tmNeedsStationFirst() && upNewer()) { tmDot = "warn"; tmSub = "update dongle first"; }
    else if (t.update_mode || t.on_trial && !upEarly()) { tmDot = "warn"; tmSub = `build ${build(t.id)}`; }
    else if (upNewer()) { tmDot = "warn"; tmSub = `→ ${vShort(pub.version)}${partInfo ? ` · ${partInfo}` : ""}`; }
    else if (tmAhead()) { tmDot = ""; tmSub = "newer than listed"; }
    else if (tmTest()) { tmDot = "warn"; tmSub = `build ${build(t.id)} · unpublished`; }
    else if (tmUpToDate() || upEarly() && t.id === pub?.id) { tmDot = ""; tmSub = `up to date`; }
    else { tmDot = ""; tmSub = `build ${build(t.id)}`; }
  }
  // Available row: makes scope (both / timer only / base station only) explicit at a glance.
  const newest = pub || ps;
  const sn = stNeeds(), tn = upNewer();
  const totalS = tn && o?.link && t ? tmEstS() + (sn ? stAfterS() : 0) : sn ? stEstS() : 0;
  const availSub = !newest ? (/reach/.test(pubWhy) ? "no internet" : "&nbsp;")
    : sn && tn ? `both · ~${upSecs(totalS)}`
    : sn ? `dongle only · ~${upSecs(stEstS())}`
    : tn ? `timer only${part ? ` · ~${upSecs(upTakesS(part.bytes, q.q === 1))}` : ""}`
    : when(newest.date);
  const avail = !newest ? fact("Available", pubWhy.replace(/…$/, ""), /reach/.test(pubWhy) ? "bad" : "", availSub)
    : fact("Available", `${vShort(newest.version)}${upInfo()}`, fwHasUpdate() ? "new" : "", availSub);
  return `${stFact("Dongle", stDot, stVal, stSub)}
    ${stFact("Timer", tmDot, tmVal, tmSub)}
    ${avail}
    ${fact("Link", `${barsIcon(q.q >= 3 ? 3 : q.q || 0)}${q.word}`, {good: "", check: "warn", wait: ""}[q.cls] ?? "bad", q.q >= 2 ? "close enough" : q.q ? "move closer first" : flying() ? "simulator is on" : "&nbsp;")}`;
}
// Unified release notes across base station and timer, grouped by version (newest first).
const UP_NOTES_MAX = 5;
function upNotes() {
  const split = s => (s || "").split(/\s*[;\n]\s*/).filter(Boolean).map(i => i.charAt(0).toUpperCase() + i.slice(1).replace(/\.$/, ""));
  const t = ota?.timer, fw = stn?.firmware;
  const th = pub?.history || [], tTo = th.findIndex(x => x.id === t?.id);
  const tSlice = th.slice(0, tTo > 0 ? Math.min(tTo, UP_NOTES_MAX) : 1);
  const sh = pub?.station?.history || (pub?.station ? [pub.station] : []), sTo = sh.findIndex(x => x.id === fw?.id);
  const sSlice = sh.slice(0, sTo > 0 ? Math.min(sTo, UP_NOTES_MAX) : 1);
  const map = new Map();
  const add = (x, kind) => {
    const items = split(x.notes);
    if (!items.length) return;
    const v = vShort(x.version);
    if (!map.has(v)) map.set(v, {version: v, date: x.date, station: [], timer: []});
    const row = map.get(v);
    if (x.date && (!row.date || x.date > row.date)) row.date = x.date;
    row[kind] = items;
  };
  sSlice.forEach(x => add(x, "station"));
  tSlice.forEach(x => add(x, "timer"));
  return [...map.values()].sort((a, b) => cmpVersion(b.version, a.version)).slice(0, UP_NOTES_MAX);
}
function upNotesHead() {
  const t = ota?.timer, fw = stn?.firmware, candidates = [];
  if (stDiff() && !stAhead()) candidates.push(vShort(fw.version));
  if (t && pub && t.id !== pub.id && upKnown(t.id)) candidates.push(upVersion(t));
  if (candidates.length) {
    candidates.sort(cmpVersion);
    return `since ${candidates[0]}`;
  }
  return stUpToDate() || tmUpToDate() ? "in this version" : "";
}
function renderUpNotes() {
  const p = $("upnotes");
  if (!p || p.hidden) return;
  const b = document.querySelector("[data-act=upnotes]");
  if (!b) return closeUpNotes();
  const when = d => { const x = new Date(d); return isNaN(x) ? "" : x.toLocaleDateString("en-GB", {day: "numeric", month: "short"}); };
  const notes = upNotes(), head = upNotesHead();
  const h = pub?.history || [], to = h.findIndex(x => x.id === ota?.timer?.id);
  const older = to > UP_NOTES_MAX ? to - UP_NOTES_MAX : 0;
  const ul = list => `<ul>${list.map(i => `<li>${esc(i)}</li>`).join("")}</ul>`;
  const body = n => n.station.length && n.timer.length
    ? `<p class="unkind">Dongle</p>${ul(n.station)}<p class="unkind">Timer</p>${ul(n.timer)}`
    : ul(n.station.length ? n.station : n.timer);
  morph(p, `<div class="unhead"><b>What is new</b><span>${head}</span></div>`
    + notes.map(n => `<div class="unver"><h4><span>${n.version}</span><small>${when(n.date)}</small></h4>${body(n)}</div>`).join("")
    + (older ? `<div class="unmore">And ${older} older version${older > 1 ? "s" : ""}.</div>` : ""));
  const w = p.parentElement.getBoundingClientRect(), r = b.getBoundingClientRect();
  p.style.top = `${r.bottom - w.top + 8}px`;
  p.style.left = `${Math.max(0, Math.min(r.left - w.left - 12, w.width - p.offsetWidth))}px`;
}
function openUpNotes(open) {
  const p = $("upnotes");
  if (!p) return;
  p.hidden = !open;
  document.querySelectorAll("[data-act=upnotes]").forEach(b => b.setAttribute("aria-expanded", open));
  renderUpNotes();
  const b = open && document.querySelector("[data-act=upnotes]");
  if (!b) return;
  const r = b.getBoundingClientRect(), room = innerHeight - r.bottom - 8 - (narrow.matches ? 76 : 16), want = p.offsetHeight;
  if (room < want) scrollBy({top: Math.min(want - room, r.top - 80), behavior: calm.matches ? "auto" : "smooth"});
}
const closeUpNotes = () => openUpNotes(false);
document.addEventListener("keydown", e => {
  if (e.key !== "Escape") return;
  if (sheetSeat != null) closeSheets(); else if (racePop) openRacePop(null); else if (rulesOpen) closeRules();
});
document.addEventListener("keydown", e => { if (e.key === "Escape" && $("pair")) closePair(); });
document.addEventListener("keydown", e => { if (e.key === "Escape" && $("upnotes") && !$("upnotes").hidden) closeUpNotes(); });
// Stepper items for the current update mode (paired 6-step, base station 3-step, or timer 5-step).
function fwStepper() {
  const o = ota, pair = !!fwChain;
  if (stBusy && !pair) {
    const sp = stProgress();
    return {cls: "stonly", items: sp.phases.map((x, k) => ({name: x.name, state: x.state, f: k === sp.k ? sp.f : 0}))};
  }
  const p = o && o.step !== "idle" ? upProgress() : {phases: UP_PHASES.map(([name]) => ({name, state: "pending"})), k: -1, f: 0};
  const timerItems = p.phases.map((x, k) => ({name: x.name, state: x.state, f: k === p.k ? p.f : 0}));
  if (!pair) return {cls: "", items: timerItems};
  // Both: the base station is one step beside the timer's five, before or after them.
  const tmFirst = !!fwChain.tmFirst, all = state => UP_PHASES.map(([name]) => ({name, state, f: 0}));
  const both = (station, timer) => ({cls: "pair", items: tmFirst ? [...timer, station] : [station, ...timer]});
  const station = (state, f) => ({name: "Dongle", state, f});
  if (stBusy) return both(station("active", stProgress().all), all(tmFirst ? "done" : "pending"));
  const ahead = besidePct != null ? .1 + .65 * besidePct / 100 : fwChain.beside === "waits" ? .75 : 0;   // as stProgress
  const other = station(!tmFirst ? "done" : ahead ? "active" : "pending", tmFirst ? ahead : 1);
  if (fwChain.step === "wait") {
    const wf = Math.min(.7, (performance.now() - (fwChain.waitAt || performance.now())) / 15000), items = all("pending");
    items[0] = {...items[0], state: "active", f: wf};
    return both(other, items);
  }
  return both(other, timerItems);
}
function syncFwDots() {
  const show = !direct() && !updating() && (fwHasUpdate() || !!fwMismatch());
  document.querySelector('.snav [data-goto="update"]')?.classList.toggle("has-up", show);
  $("setlink")?.classList.toggle("has-up", show);
}
function renderUpdate() {
  syncFwDots();
  if (!$("upcard")) return;
  const o = ota, t = o?.timer, fw = stn?.firmware, ps = pub?.station;
  const early = upEarly(), active = !!stBusy || !!fwChain || !!o?.active || !!upBusy || besidePct != null;
  const failed = upOutcome() === "failed" && !upKept();
  const during = active && !early || failed;
  morph($("uphero"), upHero());
  morph($("upfacts"), upFacts());
  const stp = fwStepper();
  $("upphases").className = `upphases ${stp.cls}`;
  morph($("upphases"), stp.items.map(x => `<li class="${x.state}"><i style="--f:${(x.f || 0).toFixed(3)}"></i><span>${x.name}</span></li>`).join(""));
  $("upfacts").setAttribute("aria-hidden", during); $("upphases").setAttribute("aria-hidden", !during);
  // Primary action: one clear button that always keeps base station and timer in step.
  const held = !active && updateBlock();
  const canSt = !!(fw && ps && fw.id !== ps.id && !fw.waits);
  const canTmPub = !!(pub && tmReady() && t.id !== pub.id && !tmNeedsStationFirst());
  const pkgFits = !!(tmReady() && tmFits() && o.package.id !== t.id);
  const getPub = !!(pub && t && t.id !== pub.id && !(o.package?.id === pub.id && tmFits()));
  const canBoth = !!(canSt && pub && tmReady() && t.id !== pub.id);
  const verb = (stTest() || tmTest()) && !fwHasUpdate() ? "Return" : "Update";
  // What GitHub's version is offered for. The way back from an old list stands among the individual updates only.
  const back = listOld() && !fwHasUpdate();
  const offer = canBoth && ((stNeeds() && upNewer()) || (stTest() && tmTest())) ? ["fwboth", `${verb} both to ${vShort(pub.version)}`]
    : canSt && (stNeeds() || (!upNewer() && stTest()) || tmNeedsStationFirst()) ? ["stget", tmNeedsStationFirst() && upNewer() ? `Update dongle first (${vShort(ps.version)})` : `${stTest() ? "Return" : "Update"} dongle to ${vShort(ps.version)}`]
    : canTmPub ? [getPub ? "upget" : "upstart", `${tmTest() ? "Return" : "Update"} timer to ${vShort(pub.version)}`] : null;
  const offerButton = cls => `<button class="btn${cls}" data-act="${offer[0]}" ${held ? "disabled" : ""}><span class="t">${offer[1]}</span></button>`;
  // A chain that stopped goes on with the timer, unless that has its firmware by now or GitHub has another.
  const rest = !active && fwRest && t?.id !== fwRest.timerId && (!pub || pub.id === fwRest.timerId);
  if (upMsg?.held && !held) upMsg = rest ? {text: `Dongle updated to ${fwRest.stationVersion}. The timer is next.`, cls: ""} : null;
  let btns = "";
  if (stBusy) {
    const lbl = ({download: "Downloading…", upload: `Sending ${stBusy.pct || 0} %`, restart: "Restarting…"})[stBusy.what];
    btns = `<button class="btn dark busy" disabled><span class="t">${lbl}</span></button>`;
  } else if (fwChain?.step === "wait") {
    btns = `<button class="btn" data-act="fwcancel">Cancel</button>`;
  } else if (early) {   // the next one waits until this one is kept
    btns = offer ? `<button class="btn dark" disabled><span class="t">${offer[1]}</span></button>` : `<button class="btn" disabled>Check</button>`;
  } else if (o?.active || upBusy?.what === "cancel") {
    const lbl = upBusy?.what === "cancel" ? "Cancelling…" : "Cancel";
    btns = `<button class="btn ${upBusy?.what === "cancel" ? "busy" : ""}" data-act="upcancel" ${upBusy || besidePct != null ? "disabled" : ""}>${lbl}</button>`;   // no answer while it takes its own image
  } else if (upBusy) {
    const lbl = ({download: "Downloading…", upload: `Uploading ${upBusy.pct || 0} %`, start: "Starting…"})[upBusy.what];
    btns = `<button class="btn dark busy" disabled><span class="t">${lbl}</span></button>`;
  } else if (o?.resumable) {   // the link failed: the timer still has what it got
    btns = `<button class="btn dark" data-act="upstart" ${held ? "disabled" : ""}>Continue</button><button class="btn" data-act="upcancel">Stop</button>`;
  } else if (failed && pkgFits && !canSt) {
    btns = `<button class="btn dark" data-act="upstart" ${held ? "disabled" : ""}>Try again</button>`;
  } else if (rest) {
    btns = `<button class="btn dark" data-act="fwgo" ${held || modemOld ? "disabled" : ""}><span class="t">Update timer to ${fwRest.version}</span></button>`;
  } else if (offer) {
    if (!back) btns = offerButton(" dark");
  } else if (pkgFits) {
    btns = `<button class="btn dark" data-act="upstart" ${held ? "disabled" : ""}><span class="t">Update timer to ${vShort(o.package.version)}</span></button>`;
  }
  if (!active) {
    btns += `<button class="btn ${pubChecking ? "busy" : ""}" data-act="fwcheck" ${pubChecking ? "disabled" : ""}>${pubChecking ? "Checking…" : "Check"}</button>`;
  }
  morph($("upbtns"), btns);
  // Secondary individual controls folded inside "Individual updates & files" when both are offered together.
  let mbtns = !active && back && offer ? offerButton("") : "";
  if (!active && canBoth) {
    mbtns += `<button class="btn" data-act="stget" ${held ? "disabled" : ""}>Dongle only</button>`;
    mbtns += `<button class="btn" data-act="${getPub ? "upget" : "upstart"}" ${held || tmNeedsStationFirst() ? "disabled" : ""} title="${tmNeedsStationFirst() ? "Update the dongle first" : ""}">Timer only</button>`;
  }
  morph($("fwmanualbtns"), mbtns);
  // Under the button: why a race holds it, why an update stopped, or status note.
  const why = failed && o.error !== "cancelled" ? `${cap(o.error || "it stopped")}. ` : "";
  const note = upMsg || (held && btns ? {text: held, cls: ""} : failed ? {text: `${why}${stNeeds() ? "The dongle is left as it is. " : ""}${o.resumable ? "Continue goes on where it stopped." : "Try again, or keep using the timer as it is."}`, cls: ""}
    : !active && fw?.refused ? {text: `The dongle keeps its firmware: ${fw.refused}.`, cls: ""} : null);
  const n = $("upnote");
  n.textContent = note?.text || ""; n.className = `note ${note?.cls || ""}`;
  $("uplogbox").open = upLogOpen;
  $("fwmanual").open = fwManualOpen;
  $("uplog").textContent = (o?.log || []).join("\n") || "Nothing yet.";
  const sf = $("stfile"), uf = $("upfile");
  if (sf) sf.disabled = active || !fw;
  if (uf) uf.disabled = active || !o?.modem_ok;
  if (during) closeUpNotes(); else renderUpNotes();
}
// Continue step 2 of a paired update once the restarted base station hears the timer again.
// The timer has kept its part. After do=aside the dongle is at the other one by then, and ota.timer is that one.
const chainKept = (c = fwChain) => ota?.timer?.id === c.timerId || c.aside && !ties?.aside && ota?.step === "done";
function tickChain() {
  const c = fwChain, t = ota?.timer;
  if (c?.step !== "wait") return;
  // It was for the older timer, and the dongle is back at the one that waited: nothing of it is for that one.
  if (c.aside && !ties?.aside) {
    if (!ties || !stn || stn.firmware?.waits) return;
    const both = c.tmFirst && stn.firmware?.id === c.pub?.station?.id; if (!both) setAsideUp(null);
    saveChain(null); upMsg = both ? {text: `Both the dongle and the timer now run ${c.version}.`, cls: "ok"} : {text: c.tmFirst ? "The update was interrupted. Look for the older timer again." : `Dongle updated to ${c.stationVersion}. Look for the older timer again to update it.`, cls: ""};
    return renderUpdate();
  }
  if (!c.of && ota?.timer_id) return saveChain({...c, of: ota.timer_id});
  if (leftTimer(c.of)) return chainStop(OTHER);
  if (pub?.id !== c.timerId && Date.now() - pubAt > CHAIN_AGAIN_MS) lookPublished();
  if (t && t.id === c.timerId && !t.on_trial && !ota.active) {
    if (c.tmFirst && stn?.firmware?.id !== c.pub?.station?.id) return c.beside === "waits" ? saveChain({...c, step: "timer"}) : chainStation();   // the page was reloaded
    saveChain(null);
    upMsg = {text: `Both the dongle and the timer now run ${c.version}.`, cls: "ok"};
    return renderUpdate();
  }
  if (ota?.active && ota.package?.id === c.timerId) return saveChain({...c, step: "timer", began: true});   // it runs: the page was reloaded, or only the answer was lost
  if (c.began && ota?.step === "failed") return saveChain(null);   // it ended while the page was away
  const held = updateBlock();
  if (held || modemOld) return chainStop(`Timer update paused: ${held || "the dongle's modem is too old."}`, "", !!held);
  const lack = chainLack();
  if (!lack && performance.now() >= c.againAt) {
    saveChain({...c, step: "timer", began: true});
    if (ota.package?.id === pub.id && tmFits()) upStart(c.of); else upGet(c.of);
  } else if (performance.now() - c.waitAt > CHAIN_WAIT_MS) chainStop(lack ? lack[1] : c.why);
}
// What a waiting chain still lacks: [what the page says meanwhile, the reason to give when the time is up], or null.
// After its start the base station hears its modem first, then the timer, then the race.
function chainLack() {
  if (!st || !stn || !ota || otaFailed) return ["Waiting for it to answer.", "It does not answer now."];
  if (!ota.modem_ok) return ["Waiting for its radio modem.", "Its radio modem did not answer."];
  if (!ota.link) return awayNow() ? [`${esc(guestSay(inUse().guest, "the timer"))}.`, `${guestSay(inUse().guest, "the timer")}: take it back first.`] : ["Waiting for the link to update the timer.", "The timer did not answer: turn it on and bring it closer."];
  if (!ota.timer || ota.timer.on_trial) return ["Asking the timer what it runs.", "The timer did not say which firmware it keeps."];
  if (reading) return ["Reading the race from the timer.", "The race could not be read from the timer."];
  if (pub?.id !== fwChain.timerId) return ["Trying to reach GitHub.", pub ? "GitHub has another version now." : `${pubWhy}.`];
  return tmNeedsStationFirst() ? ["The timer's update needs a newer dongle.", "The timer's update needs a newer dongle."] : null;
}
// The chain ends before the timer has its update: say why. With the base station done, the button goes on with the timer.
function chainStop(why, cls = "", held = false) {
  const c = fwChain;
  saveChain(null); if (!c.tmFirst) fwRest = c;
  upMsg = {text: c.tmFirst ? `${why} Nothing was updated.` : `Dongle updated to ${c.stationVersion}. ${why}`, cls, held};
  renderUpdate();
}
// A step failed in a way that can pass: the chain waits and tries it again.
const chainAgain = why => saveChain({...fwChain, step: "wait", began: false, why, againAt: performance.now() + CHAIN_AGAIN_MS});
const newChain = (step, tmFirst) => ({tmFirst, step, aside: !!ties?.aside, version: vShort(pub.version), timerId: pub.id, of: ota?.timer_id || undefined, stationVersion: vShort(pub.station.version),   // timerId: the firmware the timer is to run; of: which timer, the first one in use if there was none
  stS: tmFirst ? stAfterS() : stEstS(), tmS: tmEstS(), pub, resumedAt: Date.now(), waitAt: performance.now(), againAt: 0});
function fwBoth() {
  if (stationFirst()) return stGet(true);
  upMsg = null; stJustUpdated = null; if (!ahead?.file) ahead = null;
  saveChain(newChain("wait", true)); tickChain(); renderUpdate();
}
// The timer runs its new firmware for good: now the base station.
function chainStation() { saveChain({...fwChain, step: "station"}); stGet(true); }
function chainGo() {
  upMsg = null;
  saveChain({...fwRest, of: ota?.timer_id || undefined, step: "wait", waitAt: performance.now(), againAt: 0, resumedAt: Date.now()});
  tickChain(); renderUpdate(); otaPoll();
}
// GET /api/ota. Until the modem has answered after a start, modem_ok is false and its text is empty: not known, not too old.
async function askOta() {
  const named = !!st?.link?.modem;
  ota = await api("/api/ota");
  otaFailed = false; modemOld = named && !ota.modem_ok; noteSure();
}
// The update's state from the base station, and GitHub's newest when it is due.
async function otaRead() {
  if (!stn && !stnBusy) loadStation();
  // GitHub again each minute while settings are open (sooner while it was out of reach), else each half hour, or two minutes with an old list: a release shows up without a reload
  if (!fwChain && Date.now() - pubAt > (view !== "settings" ? (listOld() ? 2 : 30) * 60000 : pubWhy === "Could not reach GitHub" ? 10000 : 60000)) lookPublished(false);
  try { await askOta(); } catch (e) { otaFailed = true; }
  if (ota?.active) { upSeen = performance.now(); upSawFor = ota.package?.id; if (ties?.aside) setAsideUp(ties.aside.id); } else if (ota?.step === "failed" && ties?.aside) setAsideUp(null);
  if (ota && ota.step !== "done" && ota.step !== "failed") upEndFor = undefined;
  else if (ota && upEndFor === undefined) upEndFor = ota.package?.id;
  if (upBusy?.what === "start" && (ota?.active || ota?.step === "failed")) upBusy = null;
  if (upBusy?.what === "cancel" && !ota?.active && !ota?.resumable) upBusy = null;
  const beside = fwChain?.beside === "waits" && fwChain.step === "timer";
  if (beside && !stBusy) await besideRead();
  else if (!fwChain && !stnBusy && stn?.firmware?.beside && (stn.firmware.waits || UP_LATE.includes(ota?.step))) loadStation();   // another tab updates both
  if (fwChain?.step === "timer" && !upBusy && besidePct == null && !stBusy && !(beside && ota?.step === "done") && ota && !ota.active && (ota.step === "done" || ota.step === "failed")) {
    const sv = fwChain.stationVersion, {tmFirst} = fwChain;
    if (ota.step === "failed" || !tmFirst) saveChain(null);
    else if (chainKept() && !ota.timer?.on_trial) chainStation();
    if (ota.step === "failed" && !tmFirst) upMsg = {text: `Dongle now runs ${sv}. Timer stayed on its previous firmware: ${ota.error || "update stopped"}.`, cls: ""};
  }
  tickChain(); tickBeside();
  renderUpdate();
}
async function otaPoll() {
  clearTimeout(otaT);
  if (otaIn) return;
  otaIn = true;
  try { if ((st || fwChain) && !direct()) await otaRead(); } catch (e) { console.error(e); }   // a fault in drawing it ends no polling
  otaIn = false;
  // Soon while the page has no state yet, an update or chain runs, or the station still asks the timer what it runs.
  otaT = setTimeout(otaPoll, !st ? 300 : ota?.active || upBusy || fwChain || (view === "settings" && ota?.link && !ota.timer) ? 500
    : view === "settings" || ota?.resumable ? 2000 : 15000);
}
async function lookPublished(manual = false) {
  if (pubIn && !manual) return;
  pubAt = Date.now(); pubIn = true;
  if (manual) { pubChecking = true; upMsg = null; renderUpdate(); }
  let ok = false;
  try {
    const bust = manual ? Date.now() : Math.floor(Date.now() / 60000);
    const r = await fetch(`${PUBLISHED}latest.json?t=${bust}`, {cache: "no-store", signal: AbortSignal.timeout(8000)});
    if (r.status === 404) { pub = null; pubWhy = "Nothing published yet"; ok = true; }
    else if (!r.ok) throw new Error();
    else { pub = await r.json(); pubWhy = ""; ok = true; }
  } catch (e) { if (!pub) pubWhy = "Could not reach GitHub"; }   // a newest already read stays: it was true a minute ago
  pubIn = false;
  if (manual) {
    if (!direct()) {
      try { await askOta(); } catch (e) {}
      try { stn = await api("/api/station"); } catch (e) {}
    }
    pubChecking = false;
    if (!ok) upMsg = {text: "Could not reach GitHub.", cls: "bad"};
    else if (!fwHasUpdate() && !fwMismatch()) upMsg = {text: listOld() ? "Checked — GitHub's list is still the older one." : "Checked — up to date.", cls: ""};
  }
  tickChain();
  renderUpdate();
}
// A published package {package, bytes}, whole.
async function getPackage(p) {
  const r = await fetch(PUBLISHED + p.package, {cache: "no-store", signal: AbortSignal.timeout(120000)}).catch(() => { throw new Error("Could not reach GitHub. Try again, or use a file."); });
  if (!r.ok) throw new Error(`GitHub answered ${r.status}. Try again in a few minutes.`);
  const blob = await r.blob();
  if (blob.size !== p.bytes) throw new Error("The download came out the wrong size. Try again.");
  return blob;
}
// The timer's package to the base station, which checks its signatures before it says yes.
async function sendPackage(file) {
  const tell = pct => { upBusy = {what: "upload", pct}; renderUpdate(); }; tell(0);
  const j = await postFile("/api/ota/package", "package", file, tell);
  if (!j?.ok) throw j?.error ? Object.assign(new Error(`The dongle refused it: ${j.error}`), {refused: true}) : new Error("The upload did not finish. Try again.");
}
// A file to the base station: its answer, or null if none came. tell: the percent sent so far.
const postFile = (path, field, file, tell) => new Promise(done => {
  const x = new XMLHttpRequest(), fd = new FormData(); fd.append(field, file, file.name || "update.c5u");
  x.open("POST", path);
  x.upload.onprogress = ev => { if (ev.lengthComputable) tell(Math.floor(100 * ev.loaded / ev.total)); };
  x.onloadend = () => { let j = null; try { j = JSON.parse(x.responseText); } catch (e) { /* no answer */ } if (j?.sim) j.error = SIM_ON; done(j); };
  x.send(fd);
});
// of: the timer that the button was pressed for, if one was in use. Another page can choose another one before the update begins.
const OTHER = "Another timer is in use now.", leftTimer = of => !!of && !!ota && ota.timer_id !== of;
async function upStart(of = ota.timer_id) {
  upBusy = {what: "start"}; upMsg = null; renderUpdate();
  try { await api("/api/ota", `action=start${of ? `&timer=${of}` : ""}`); } catch (e) {
    upBusy = null;
    const why = `${cap(e.message)}.`;
    if (fwChain) chainAgain(why); else upMsg = {text: why, cls: "bad"};
  }
  otaPoll();
}
// The package with only the part for the timer that runs this build: the base station sends no other, and all of them take
// it a while to write. Each part has its own manifest and signature, so it is checked as before.
async function cutPackage(blob, id) {
  const b = new Uint8Array(await blob.arrayBuffer()), v = new DataView(b.buffer), parts = [], bad = () => new Error("The download is not an update package. Try again.");
  if (!isPackage(b)) throw bad();
  let at = PKG_HEAD;
  for (let k = 0; k < b[5]; k++) {
    const to = at + PART_HEAD <= b.length ? at + PART_HEAD + v.getUint32(at + 12, true) : Infinity;
    if (to > b.length) throw bad();
    parts.push({kind: b[at + 4] === 2 ? "delta" : "full", from: hexId(b, at + 84), at, to}); at = to;
  }
  const part = upPart(parts, id); if (at !== b.length) throw bad();
  if (!part) throw new Error("GitHub's package has nothing for the firmware the timer runs.");
  return new Blob([b.slice(0, 5), Uint8Array.of(1, 0, 0), b.subarray(part.at, part.to)]);
}
async function upGet(of = ota?.timer_id) {
  upBusy = {what: "download"}; upMsg = null; renderUpdate();
  try {
    if (!stn) await loadStation();
    const blob = await getPackage(tmPackage()), same = () => { if (leftTimer(of)) throw new Error(OTHER); }; same();
    await sendPackage(new File([await cutPackage(blob, ota?.timer?.id)], "update.c5u"));
    await askOta(); same();
    if (ota.package?.id !== pub.id) throw new Error("The dongle holds another package than the one sent.");
  } catch (e) {
    upBusy = null;
    if (!fwChain) upMsg = {text: e.message, cls: "bad"};
    else if (leftTimer(of)) chainStop(OTHER);
    else if (e.refused) chainStop(`Timer update could not start: ${e.message}`, "bad");
    else chainAgain(e.message);
    renderUpdate(); return;
  }
  upStart(of || ota.timer_id);
}
async function upFile(file) {
  if (!file) return;
  upMsg = null;
  try { await sendPackage(file); upMsg = {text: `${file.name} is on the dongle. Press Update timer to install it.`, cls: "ok"}; }
  catch (e) { upMsg = {text: e.message, cls: "bad"}; }
  upBusy = null; otaPoll();
}
async function upCancel() {
  upBusy = {what: "cancel"}; renderUpdate();
  try { await api("/api/ota", "action=cancel"); } catch (e) { upBusy = null; upMsg = {text: e.message, cls: "bad"}; }
  otaPoll();
}
const isPackage = b => b.length >= PKG_HEAD + PART_HEAD && String.fromCharCode(...b.slice(0, 4)) === "C5UP" && String.fromCharCode(...b.slice(8, 12)) === "C5U1";
const hexId = (b, at) => [...b.slice(at, at + 8)].map(x => x.toString(16).padStart(2, "0")).join("");
// A package's first manifest: the image's ELF id and version, or null (not a package).
async function stPeek(file) {
  const b = new Uint8Array(await file.slice(0, PKG_HEAD + PART_HEAD).arrayBuffer());
  return isPackage(b) ? {id: hexId(b, 8 + 92), version: new TextDecoder().decode(b.slice(8 + 100, 8 + 132)).replace(/\0.*$/s, "")} : null;
}
async function stSend(file) {
  const peek = await stPeek(file);
  if (!peek) throw new Error("That is not an update package.");
  if (peek.id === stn?.firmware?.id) throw new Error(`The dongle already runs ${vShort(peek.version)}.`);
  stBusy = {what: "upload", pct: 0}; renderUpdate();
  await stUpload(file, pct => { stBusy = {what: "upload", pct}; renderUpdate(); });
  await stRestart(peek);
}
// An image to the base station, which checks it: {waits}, whether it stays there until the timer has kept its own.
async function stUpload(file, tell) {
  const j = await postFile("/api/station/firmware", "firmware", file, tell); if (j?.ok) return j;
  throw new Error(j?.error ? `The dongle refused it: ${j.error}. It keeps its firmware.` : "The upload did not finish. The dongle keeps its firmware: try again.");
}
// It restarts into the new firmware {id, version}: back when it answers with it.
async function stRestart(peek) {
  stBusy = {what: "restart", id: peek.id, at: performance.now()}; renderUpdate();
  for (const end = performance.now() + ST_BACK_MS; performance.now() < end;) {
    await new Promise(r => setTimeout(r, 1000));
    renderUpdate();
    let s = null; try { s = await api("/api/station"); } catch (e) { continue; }
    if (s.firmware?.id === peek.id) {
      const c = fwChain;
      // Kept for the page that comes, not begun here: this one goes on until the base station has answered with it.
      if (c && !c.tmFirst) keepWrite("fwChain", JSON.stringify({...c, step: "wait", resumedAt: Date.now()}), true);
      else {
        saveChain(null);
        keepWrite("stUpdated", vShort(peek.version), true); keepWrite("stBoth", c?.timerId || (tmUpToDate() && peek.id === pub.station?.id ? pub.id : null), true);
      }
      if (location.hash !== "#update") history.replaceState(null, "", `${location.pathname}${location.search}#update`);
      location.reload();
      return;
    }
    if (s.firmware?.waits) { stn = s; stSeenAt = performance.now(); stBusy = null; return; }   // it only did not answer for a while
    if (s.firmware?.refused) { stn = s; throw new Error(`${cap(s.firmware.refused)}. The dongle keeps its firmware.`); }
    if (s.firmware && performance.now() - stBusy.at > 20000) { stn = s; throw new Error("The dongle restarted into its old firmware: the new one did not start. Try again, or keep it as it is."); }
  }
  throw new Error("The dongle has not come back. Check its USB cable or power.");
}
function stFailed(e) {
  const c = fwChain; stBusy = null; saveChain(null);
  upMsg = {text: `${c?.tmFirst && (!ota?.timer || chainKept(c)) ? `The timer now runs ${c.version}. The dongle was not updated: ` : ""}${e.message}`, cls: "bad"}; renderUpdate();
}
const stFetch = async ps => new File([await getPackage(ps)], "station.c5u");
// Both, the timer first: a base station that can ("beside") takes its own image while the timer checks and tries the new
// one, and by itself restarts into it once that is kept, or drops it if not. What goes wrong here is done after the timer.
function tickBeside() {
  const c = fwChain, ps = pub?.station;
  if (!c?.tmFirst || c.step !== "timer" || c.beside || besidePct != null || !ps || !ota?.active || !stn?.firmware?.beside) return;
  const late = UP_LATE.includes(ota.step);
  if (ahead?.id !== ps.id && (late || ota.step === "send")) {
    const a = ahead = {id: ps.id, file: null};
    stFetch(ps).then(f => { a.file = f; }, console.warn);   // then after the timer
  }
  if (late && ahead.file) stBeside(ahead.file);
}
async function stBeside(file) {
  besidePct = 0; renderUpdate();
  let got = null;
  try { got = await stUpload(file, pct => { besidePct = pct; renderUpdate(); }); }
  catch (e) { console.warn(e); try { if ((await api("/api/station")).firmware?.waits) got = {waits: true}; } catch (e2) { console.warn(e2); } }   // perhaps only its answer was lost
  besidePct = null; stSeenAt = performance.now();
  if (fwChain) saveChain({...fwChain, beside: got ? "waits" : "no"});   // else the timer's update has failed meanwhile
  if (fwChain && got && !got.waits) stRestart(fwChain.pub.station).catch(stFailed);
  otaPoll();
}
// Its image is there: until the timer has kept its own, and then its restart.
async function besideRead() {
  let f = null; try { stn = await api("/api/station"); f = stn.firmware; stSeenAt = performance.now(); } catch (e) { /* it restarts, or is busy: below */ }
  const c = fwChain;
  if (!c || ota?.step === "failed" || f?.waits) return;
  if (f?.refused) { if (ota?.active) return; if (chainKept()) return stFailed(new Error(`${cap(f.refused)}. The dongle keeps its firmware.`)); saveChain(null); upMsg = {text: `Nothing was updated: ${f.refused}.`, cls: "bad"}; return; }
  if (f || performance.now() - stSeenAt > 3000) stRestart(c.pub.station).catch(stFailed);
}
async function stGet(both = false) {
  upMsg = null; stJustUpdated = null;
  if (both && !fwChain) fwChain = newChain("station", false);
  stBusy = {what: "download"}; renderUpdate();
  try {
    const ps = pub.station;
    await stSend(ahead?.id === ps.id && ahead.file || await stFetch(ps));
  } catch (e) { stFailed(e); }
}
async function stFile(file) {
  if (!file) return;
  upMsg = null; stJustUpdated = null;
  try { await stSend(file); } catch (e) { stBusy = null; upMsg = {text: e.message, cls: "bad"}; renderUpdate(); }
}
const langName = l => { try { return new Intl.DisplayNames(["en"], {type: "language"}).of(l.replace("_", "-")); } catch (e) { return l; } };   // eSpeak's "en-US-NYC" is no language to it
function renderVoices() {
  const s = $("voice"); if (!s) return;
  if (!voices.length && !robot) readVoices();   // some browsers fill the list without telling
  const cur = voice();
  s.innerHTML = !voices.length ? `<option value="">${robot ? cur ? esc(robot.name) : "Backup voice" : "No voices yet"}</option>` : voices.map(v =>
    `<option value="${esc(voiceKey(v))}" ${v === cur ? "selected" : ""}>${esc(v.name)} · ${esc(langName(v.lang))}${v.localService ? "" : " · needs internet"}</option>`).join("");
  const n = $("voicenote"); if (n) n.textContent = !voices.length ? robot ? `This browser only has a robotic voice, ${cur ? "used until the backup voice has been downloaded" : "so the backup voice speaks"}. For a natural one: ${VOICE_HELP}` : "" : cur && !cur.localService ? "This voice needs internet. Without it, another one speaks." : voiceTier(voices[0]) >= 2 ? "" : `This device only has basic, robotic voices. For a natural one: ${VOICE_HELP}`;
}
async function loadStation() {
  stnBusy = true;
  try { stn = await api("/api/station"); } catch (e) { console.warn(e); }   // else what it said last stands
  stnBusy = false; renderUpdate(); renderLink();
}
async function loadTimer() {
  tmrBusy = true;
  try { tmr = await api("/api/timer"); } catch (e) { toast(`Timer settings: ${e.message}`); }
  tmrBusy = false;
  if (view === "settings" && direct()) { const y = scrollY; renderSettings(); scrollTo(0, y); }
}
// The timer's settings forms, sent like a form.
const post = (path, data) => api(path, new URLSearchParams(data).toString());
async function saveChannels() {
  if (racing()) return toast("Channels cannot change during a race");
  const jobs = draft.map((d, i) => ({d, i})).filter(({i}) => seatEdited(i));
  const bad = jobs.find(({d}) => d.on && (d.mhz < MIN_MHZ || d.mhz > MAX_MHZ));
  if (bad) { toast(`Channel ${bad.i + 1}: ${bad.d.mhz} MHz is outside ${MIN_MHZ}-${MAX_MHZ}`); return; }
  if (draft.some((d, i) => seatClash(i))) { toast("Two pilots are on the same frequency: move one of them first"); return; }
  const want = jobs.map(({d, i}) => ({i, on: d.on, mhz: d.mhz})), way = on => { chSending = on; if (view === "settings") renderPilots(); };
  way(true);
  const good = await sendSeats(() => want);
  // One that was lost stays an unsent change here.
  for (const w of want) { const x = slotsNow()[w.i]; if (draft && x?.on === w.on && (!w.on || x.mhz === w.mhz) && draft[w.i].on === w.on && draft[w.i].mhz === w.mhz) draft[w.i] = {...x}; }
  if (good) toast("Saved on the timer");
  way(false);
}
async function saveName() {
  try {
    await post("/api/name", {name: $("tname").value.trim().toLowerCase()}); tmr = null; toast("Name saved");
  } catch (e) { toast(e.message); }
  if (!tmr) loadTimer();
}
// The LEDs and the beep: each change goes out as it is made, on its own, and the timer keeps the rest. One made while
// another is on its way follows it. If one is lost, the page goes back to what the timer has.
let ledNext = null, ledHas = null;   // changes to send; what the timer has, while any are on their way
async function saveLeds(change) {
  const sending = !!ledHas; ledHas ||= {...tmr.leds};
  Object.assign(tmr.leds, change); ledNext = {...ledNext, ...change}; showLeds();
  if (sending) return;
  try {
    while (ledNext) {
      const {pilot, beep, ...d} = ledNext, sent = ledNext; ledNext = null;
      if (beep != null) d.beep = +beep;
      pilot?.forEach((c, i) => d[`p${i + 1}`] = c);
      await post("/api/leds", d); Object.assign(ledHas, sent);
    }
  } catch (e) { ledNext = null; if (tmr) Object.assign(tmr.leds, ledHas); toast(`Not saved: ${e.message}`); showLeds(); }
  ledHas = null;
}
function showLeds() {   // in place: a colour picker stays open, and a name being typed stays typed
  const l = tmr?.leds; if (!l || !$("lbr")) return;
  $("lbr").value = l.brightness; $("lbrv").textContent = `${l.brightness} %`; $("lidle").value = l.idle;
  document.querySelector("[data-act=beep]").setAttribute("aria-checked", l.beep); document.querySelector("[data-act=lamps]").hidden = ownLamps(l);
}

