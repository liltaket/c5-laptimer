// ---------- the time of day, for the dates in exports, never for laps ----------
// Without a GPS the device takes it from a page: which UTC it was when its own clock said `now`. Of five answers the
// quickest is used, as read in its middle, and none during which this device's clock was set.
const CLOCK_EVERY_MS = 600000, CLOCK_AGAIN_MS = 30000, CLOCK_READS = 5;   // again: after a failure
let clockAt = -Infinity, clockBusy = false, clockNo = "", clockMine = false;   // clockNo: why this device's clock was refused; clockMine: it was taken
async function giveTime(force) {
  if (clockBusy) return;
  clockBusy = true; clockAt = performance.now(); const was = clockNo;
  try {
    let best = null;
    for (let i = 0; i < CLOCK_READS; i++) {
      const d0 = Date.now(), t0 = performance.now(), j = await api("/api/time"), rtt = performance.now() - t0, d1 = Date.now();
      if (Math.abs(d1 - d0 - rtt) < 20 && !(best?.rtt <= rtt)) best = {j, rtt, utc: Math.round((d0 + d1) / 2)};
      if (j.from === "gps") break;
    }
    const tz = -new Date().getTimezoneOffset();   // for the clock in the goggles, whoever has the time
    if (best) await api("/api/time", new URLSearchParams(best.j.from === "gps" ? {tz} : {run: best.j.run, now: best.j.now, utc: best.utc, rtt: Math.round(best.rtt), tz, ...(force ? {force: 1} : {})}).toString(), AbortSignal.timeout(LOST_MS));
    if (best) clockNo = "", clockMine = true;
  } catch (e) {
    if (e.refused) clockNo = e.message, clockMine = false;
    else if (e.name !== "SyntaxError") { console.warn(e); clockAt = performance.now() - CLOCK_EVERY_MS + CLOCK_AGAIN_MS; }   // SyntaxError: older firmware's 404 is no JSON
  }
  clockBusy = false; if (clockNo !== was && $("sessfoot")) renderSessionHead();
}
// What the timer's clock says, in this browser's time zone, and where it has it from: a wrong one shows.
const TIME = new Intl.DateTimeFormat([], {hour: "2-digit", minute: "2-digit"});
function clockText() {
  if (!st) return "";   // not heard yet
  if (utcOff == null) return "The timer does not know the time of day.";
  const at = new Date(timerNow() + utcOff), day = at.toDateString() === new Date().toDateString() ? "" : `${at.toLocaleDateString("en-GB", {dateStyle: "medium"})} `;
  return `The timer's clock: ${day}${TIME.format(at)}, from ${{ntp: "the internet", page: clockMine ? "this device" : "another device"}[st?.timer?.utc_from] || "the GPS"}.`;
}
const tickClock = () => { for (const e of document.querySelectorAll("[data-clock]")) setText(e, clockText()); };
document.addEventListener("visibilitychange", () => { if (!document.hidden) clockAt = -Infinity; });   // given with the next answer

