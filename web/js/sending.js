// ---------- settings on their way ----------
// A setting sent is watched until the timer reports it. One that is refused or lost goes back to what the timer
// has, and that is said beside it. The base station names what failed in cmd.error until one of its kind goes through.
const LOST_MS = 10000;   // without a word from the base station, which says in cmd.waiting which command it still tries
const ABOUT = {race: /race|rounds/, power: /the power settings|turning off/, saving: /power saving/, seat: /seat/, detect: /detection|calibration/, restart: /restart/, find: /search for a channel/};
// What waits a moment for the next press goes out at once when the page changes to another timer: it was meant for this one.
const later = new Map();   // what: {t, run}
function notSoon(what) { clearTimeout(later.get(what)?.t); later.delete(what); }
function soon(what, ms, run) { notSoon(what); later.set(what, {run, t: setTimeout(() => { later.delete(what); run(); }, ms)}); }
const onWay = [];        // {about, seats, at, failed, has: the timer has it, end(good)}
const notSaved = {};     // about: {text, at}
function watch(about, has, end, seats = null) {
  delete notSaved[about];
  onWay.push({about, seats, at: performance.now(), failed: st?.cmd?.failed || 0, has, end});
}
// cmd.error if it is about this, in the page's words: a seat is a channel here.
function lostError(about, seats) {
  const e = st?.cmd?.error; if (!e || !ABOUT[about].test(e.split(":")[0])) return "";   // after the colon: why it was refused
  const n = e.match(/seat (\d)/)?.[1]; if (n && seats && !seats.includes(n - 1)) return "";
  return `${cap(inPageWords(e))}.`;
}
function checkSent(fresh) {   // fresh: with an answer about the timer
  noteLate();
  for (const w of [...onWay]) {
    if (fresh && st.cmd?.waiting) w.at = performance.now();   // not lost yet
    const why = (st?.cmd?.failed || 0) > w.failed ? lostError(w.about, w.seats) : "", good = !why && w.has();
    if (!good && !why && performance.now() - w.at < LOST_MS) continue;
    onWay.splice(onWay.indexOf(w), 1);
    if (!good) { notSaved[w.about] = {text: why || "The timer did not confirm the change.", at: performance.now()}; toast(notSaved[w.about].text, {ms: 6000}); }
    w.end(good);
  }
}
const inPageWords = s => s.replace("change of seat", "change of channel").replace("seat change", "channel change");
// What the base station still tries, or no longer sends but has not heard about: "" for the first second. Older ones do not say.
function waitSay(about) {
  const w = st?.cmd?.waiting; if (!w || !ABOUT[about].test(w.what)) return "";
  return !w.sending ? "Waiting to hear whether the timer got it." : w.ms >= 1000 ? `Sending ${inPageWords(w.what)}…` : "";
}
// A command told as lost can turn out to have been carried out: its answer was what got lost.
let lateWas = null, errorWas = "";
function noteLate() {
  const {late, error} = st.cmd || {};
  if (lateWas != null && late > lateWas) {
    for (const k of Object.keys(notSaved)) if (ABOUT[k].test(errorWas)) delete notSaved[k];
    const what = errorWas.match(/did not confirm (.*)/)?.[1]; toast(`Done after all${what ? `: ${inPageWords(what)}` : ""}.`, {ms: 6000});
  }
  lateWas = late; errorWas = error || errorWas;
}
// What the page says beside the settings: on their way, or why the last one did not arrive.
function lostSay(about) {
  const n = notSaved[about], t = lostError(about) || (n && performance.now() - n.at < 60000 ? n.text : "");
  return t && `${t}${/did not confirm/.test(t) ? ` ${direct() ? "Try" : "Check the link and try"} again.` : ""}`;
}
function sayWay(id, about) {
  const el = $(id), lost = lostSay(about); if (!el) return;
  el.textContent = onWay.some(w => w.about === about) ? waitSay(about) || (direct() ? "Saving on the timer…" : "Sending to the timer…") : lost;
  el.classList.toggle("bad", !!lost && !onWay.some(w => w.about === about));
}

