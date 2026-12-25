// ---------- one tab speaks ----------
// Browsers play the speech of several tabs one after the other, so two open tabs would say everything twice.
// The tabs of one browser and address agree on one that makes sound: the one last tapped, or another once that
// one is closed, stops answering, or is hidden while the other is not. Another device, or the timer's page beside
// the base station's, cannot be reached from here. (navigator.locks would do, but needs https.)
const chan = window.BroadcastChannel ? new BroadcastChannel("c5voice") : null;
const ANSWER_MS = 250, HEARD_MS = 1500, SETTLE_MS = 60, SAID_MS = 10000;
let answered = null;               // called with true when the tab that speaks answers, with false when it gives way
let settling = null;
const saidElsewhere = new Map();   // callout: when another tab took it
const asked = new Map();           // tab: {rank, at} of its last question who speaks
let hears = 0;                     // performance.now() since which this tab hears the others: what was flown before that, another may have said
let hearsOn = null;                // {boot, ms}: the latest that this can have been by the timer's clock
// An answer to a question of `sent` tells the timer's clock at some moment after that. One read late says little of when it was, so the quickest one counts.
function placeHears(sent) {
  const now = st.timer?.now; if (now == null) return;
  const ms = now + hears - sent; if (hearsOn?.boot !== boot()) hearsOn = {boot: boot(), ms}; else hearsOn.ms = Math.min(hearsOn.ms, ms);
}
const maybeSaid = ms => hearsOn?.boot === boot() && ms <= hearsOn.ms;   // flown before this page was opened and heard the other tabs, or it may have been
let handing = null, handed = null;   // while the tab that spoke has not answered a tap here: word of what it has just said comes before its answer
function elsewhere() { return !!speaker && speaker.id !== TAB; }
// Who should speak: a tab the browser lets play sound (it has been tapped) before one in view.
const rank = () => (navigator.userActivation?.hasBeenActive ?? true ? 2 : 0) + (document.hidden ? 0 : 1);
const speaksNote = () => elsewhere() ? `Another tab in this browser speaks now. <button class="lnk">Speak here</button>` : "";
function setSpeaker(s) { speaker = s; const el = $("speaks"); if (el) el.innerHTML = speaksNote(); drawSound(); }
// The sound button: [class, words, what a tap does].
function soundState() {
  return soundBlocked ? ["ask", "Tap for sound", "This browser plays no sound before a tap"]
    : !prefs.callouts.on ? ["off", "Callouts off", "Switch voice callouts on"]
    : elsewhere() ? ["off", "Another tab speaks", "Move the sound to this tab"]
    : ["", "Callouts on", "Switch voice callouts off"];
}
function drawSound() {
  const [cls, words, does] = soundState(), el = $("snd");
  el.className = `snd ${cls}`; el.title = does; el.setAttribute("aria-label", `${words}. ${does}`);
  morph(el, soundIcon(prefs.callouts.on && !soundBlocked, !elsewhere()));
  document.querySelector('[data-call="on"]')?.setAttribute("aria-checked", prefs.callouts.on);
}
function flipCallouts() {
  prefs.callouts.on = !prefs.callouts.on; savePrefs();
  if (!prefs.callouts.on) hush();
}
function tapSound(took) {   // took: the tap moved the sound here from another tab
  if (soundBlocked) { soundBlocked = false; drawSound(); tone(880, 120, .1); }
  else if (!prefs.callouts.on || !took) flipCallouts();
  toast(soundState()[1]);
}
let tookSpeech = false;            // the last tap or key moved the sound here
function claimSpeech() {
  if (!chan || speaker?.id === TAB) return;
  setSpeaker({id: TAB, at: Math.max(Date.now(), (speaker?.at || 0) + 1)}); chan.postMessage({claim: speaker});
}
if (chan) {
  chan.onmessage = ({data: m}) => {
    const mine = speaker?.id === TAB;
    if (m.ask != null) asked.set(m.id, {rank: m.ask, at: performance.now()});
    if (m.said) {
      const now = performance.now();
      for (const [k, t] of saidElsewhere) if (now - t > SAID_MS) saidElsewhere.delete(k);
      saidElsewhere.set(m.said, now);
    } else if (m.claim) {   // the latest wins, in every tab alike
      if (!speaker || m.claim.at > speaker.at || m.claim.at === speaker.at && m.claim.id >= speaker.id) { setSpeaker(m.claim); answered?.(true); if (mine) chan.postMessage({gave: m.claim.id}); }
      else if (mine) chan.postMessage({claim: speaker});
    } else if (m.gave) { if (m.gave === TAB) handed?.(); }
    else if (m.ask != null && mine) {
      if (rank() >= m.ask) chan.postMessage({claim: speaker});
      else { setSpeaker(null); chan.postMessage({yours: m.id}); }
    } else if (m.yours === TAB) answered?.(false);
    else if (m.bye && m.bye === speaker?.id) { setSpeaker(null); settleSpeech(); }
  };
  const touched = () => {
    tookSpeech = elsewhere(); if (speaker?.id === TAB) return;
    handing = new Promise(resolve => { handed = resolve; setTimeout(resolve, ANSWER_MS); }); claimSpeech();
  };
  addEventListener("pointerdown", touched, true); addEventListener("keydown", touched, true);
  addEventListener("pagehide", () => { if (speaker?.id === TAB) { setSpeaker(null); chan.postMessage({bye: TAB}); } });
  const from = () => { hears = performance.now(); hearsOn = null; }; from();
  addEventListener("pageshow", e => { if (e.persisted) from(); settleSpeech(); });
  document.addEventListener("visibilitychange", () => { if (!document.hidden) settleSpeech(); });
}
// A tab that stood still for longer than ANSWER_MS wakes up as the one that speaks, though another has taken over and said it.
// That waits to be read: one turn of the loop lets it in, and costs far less than a millisecond. Not a timer, which a hidden tab gets once a second.
const caughtUp = () => new Promise(resolve => { const c = new MessageChannel(); c.port1.onmessage = () => { c.port1.close(); resolve(); }; c.port2.postMessage(0); });
// Ask who speaks; when nobody answers, this tab does.
function settleSpeech() {
  return settling ??= (async () => {
    if (speaker?.id === TAB) return;
    const since = performance.now() - ANSWER_MS, answer = (ms, ask) => new Promise(resolve => { answered = resolve; setTimeout(resolve, ms); ask?.(); });
    let taken = await answer(ANSWER_MS, () => chan.postMessage({ask: rank(), id: TAB}));
    // Another tab that asked at the same time and comes before this one is let go first, and has longer: it is there, and on a slow computer its claim can come late.
    if (taken === undefined && [...asked].some(([id, a]) => a.at > since && (a.rank > rank() || a.rank === rank() && id > TAB))) taken = await answer(HEARD_MS);
    if (!taken) { claimSpeech(); await new Promise(resolve => setTimeout(resolve, SETTLE_MS)); }   // time for a tab that asked at the same moment
  })().finally(() => { answered = settling = null; });
}
// True when this tab says the callout; the others are told, so that none says it after taking over.
async function myTurn(key) {
  if (!chan) return true;
  if (speaker?.id === TAB) await caughtUp();
  if (speaker?.id !== TAB) await settleSpeech();
  await handing;
  if (elsewhere() || performance.now() - saidElsewhere.get(key) < SAID_MS) return false;
  chan.postMessage({said: key}); return true;
}

