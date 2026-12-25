// ---------- the screen stays on ----------
// A phone that locks stops the page and its callouts. While laps are called here the screen is kept on: with the browser's
// wake lock, which wants https, or else by playing a film, as every browser keeps the screen on for one. Each has its terms:
// - Safari: one with sound, not muted, without `loop`. So the film has a silent sound track. As "ambient" sound it mixes with
//   the pilot's music instead of stopping it;
// - Chrome: muted will do, if it takes a fifth of the view. Muted, Android gives it neither the sound nor a player;
// - Firefox: one with a sound track, also muted.
// No browser tells whether the screen really stays on, so the page promises nothing.
const FILM = "data:video/mp4;base64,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ARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHAAAAD2WIggF85///w9FAAFXn4AEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAHARggBwEYIAcBGCAH";   // a minute of black and silence
const CALM_MS = 30 * 60000;   // a practice session nobody has flown in for so long was left on
let film = null, filmBlocked = false, wakeLock = null, noWakeLock = !navigator.wakeLock;
function callsLaps() {
  if (!prefs.callouts.on || elsewhere() || document.hidden) return false;
  if (mode === "race") return racing();
  const last = passes.at(-1), t = Math.max(sessionFrom(), stops().at(-1) || 0, last?.boot === boot() ? last.ms : 0);
  return stoppedAt() == null && t > 0 && timerNow() - t < CALM_MS;
}
function tendScreen(tapped) {
  const on = callsLaps() || tv !== null && !document.hidden;
  if (!noWakeLock) {
    if (on) wakeLock ??= navigator.wakeLock.request("screen").then(l => { l.onrelease = () => { wakeLock = null; }; return l; }, e => { console.warn(e); noWakeLock = true; });
    else wakeLock?.then(l => l?.release());
    return;
  }
  if (tapped === true) filmBlocked = false;
  if (!film) {
    const safari = !!navigator.audioSession;
    if (!(safari ? tapped === true : on)) return;   // loaded in a tap, Safari lets it play later without one
    film = Object.assign(document.createElement("video"), {src: FILM, playsInline: true, disableRemotePlayback: true, muted: !safari, tabIndex: -1, ariaHidden: "true"});
    film.style.cssText = "position:fixed;inset:0;width:100%;height:100%;z-index:-1;opacity:0;pointer-events:none";
    film.onended = tendScreen;
    if (safari) navigator.audioSession.type = "ambient";
    film.load();
  }
  if (!on) { film.pause(); film.remove(); }   // out of the page, or the phone would show it as playing
  else if (film.paused && !filmBlocked) {
    if (!film.isConnected) document.body.append(film);
    film.play().catch(e => { if (e.name !== "AbortError") { console.warn(e); filmBlocked = true; } });   // until the next tap
  }
}
addEventListener("click", () => tendScreen(true), true);
document.addEventListener("visibilitychange", tendScreen);
// A phone that locked all the same: the laps flown meanwhile were not said.
let ranAt = Date.now(), slept = 0;
setInterval(() => {
  const gap = Date.now() - ranAt; ranAt += gap; if (gap > MAX_AGE_MS) slept += gap;
  if (document.hidden || !slept) return;
  const s = Math.round(slept / 1000); slept = 0;
  if (s >= 15 && prefs.callouts.on && (mode === "race" ? racing() : practiceView().active && stoppedAt() == null)) toast(`This page slept for ${s < 90 ? `${s} s` : `${Math.round(s / 60)} min`}: no callouts then`, {ms: 8000});
}, 1000);

