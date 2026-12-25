// ---------- a friend's timer ----------
// A timer goes to whoever pressed last, also with its owner there, but never in a round. The dongle tells which there are near
// (/api/timers: others), and why one that was used is gone (back). Its name, update, power and detection stay its owner's.
const theirs = () => inUse()?.mine === false;   // the one in use is a friend's
const awayNow = () => !!inUse()?.guest;   // one's own, and a friend uses it: nothing here is counted
const friends = () => followed && reachable && performance.now() - followedGot < FOLLOWED_MS ? followed.others.filter(o => !tieOf(o.id)).sort((a, b) => b.alone - a.alone || b.rssi - a.rssi) : [];
const ownersTimer = owner => owner ? `${owner}'s timer` : "Somebody's timer";
const friendName = o => `${ownersTimer(o.owner)}${friends().some(x => x.id !== o.id && x.owner === o.owner) ? ` ${o.id.slice(-4)}` : ""}`;
// Why a timer cannot be used, or not be started, in words.
const FRIEND_WHY = {own: t => `Only ${t.owner || "its owner"} can use it`, guest: t => guestSay(t.guest), round: () => "In a round", update: () => "Is being updated", old: () => "Needs an update"};
const friendWhy = (code, t) => FRIEND_WHY[code]?.(t) ?? "Not now";
const guestSay = (g, what = "it") => `${g.by || "Somebody"} ${g.round ? `is in a round${/^(it|the timer)$/.test(what) ? "" : ` with ${what}`}` : `uses ${what}`}`;
const flewSay = (who, s) => `${who || "Somebody"} flew ${s < 60 ? "just now" : s < 5400 ? `${Math.round(s / 60)} min ago` : `${Math.round(s / 3600)} h ago`}`;
// One's own that somebody uses: what that means for one's laps, and what can be done.
function guestText({guest: g}) {
  const off = g.off === null ? " Some of your channels may not be counted now." : g.off?.length ? ` ${andList(g.off.map(label))} ${g.off.length > 1 ? "are" : "is"} not counted now.` : "";
  return (g.back ? g.round ? "It is yours when the round is over." : "You get it back now." : "Your laps come when you take it back.") + off;
}
function guestBtns(t, off, small) {
  const asks = tieStep() === "stopping" && ties.step_id === t.id, btn = (text, act) => small ? `<button class="lnk" data-tie="${act}" data-id="${t.id}">${text}</button>` : tieBtn(text, act, t.id, {off});
  return asks ? small ? "" : tieBtn("Taking it back…", "take", t.id, {busy: true}) : [t.guest.back ? "" : btn(t.guest.round ? "Take it after the round" : "Take it back", "take"), t.guest.round ? btn("Stop the round", "stop") : ""].join(small ? "&ensp;" : "");
}
// Why Start cannot be pressed on the timer in use, or "". That a round runs, or that the link is down, the page knows sooner by itself.
function startNot() {
  const t = inUse(), f = t && nowOf(t.id);
  return f?.start === false && /^(own|guest|old)$/.test(f.start_why) ? friendWhy(f.start_why, f) : seatsWait() ? "Reading its channels" : "";
}
const useIt = o => `<button class="lnk" data-tie="guest" data-id="${o.id}">Use ${esc(friendName(o))}</button>`;
function friendRow(o, off, bars = "") {
  const asks = tieStep() === "joining" && ties.step_id === o.id;
  return tieRow(tieMark(), esc(friendName(o)), esc(!o.alone ? o.why ? friendWhy(o.why, o) : cap(o.no || "in use") : o.guest ? guestSay({}) : o.flew_s != null ? flewSay(o.owner, o.flew_s) : "Free to use"), bars + (o.alone ? tieBtn(asks ? "Asking…" : "Use it", "guest", o.id, {off, busy: asks}) : "")) + tieSaid(o.id);
}
const friendList = off => { const L = friends(); return L.length ? `<h2>Friends' timers</h2><div class="card">${L.map(o => friendRow(o, off)).join("")}</div>` : ""; };
// Everybody else kept off one's timers, and theirs not used here either. The dongle tells each timer when it hears it.
function ownOnly(off) {
  if (ties.only_own === undefined || !ties.timers.some(t => t.mine)) return "";
  const not = ties.only_own ? ties.timers.filter(t => t.mine && t.only_own == null) : [];
  return `<div class="card">${srow("Only my own timers", not.length ? `Not told yet: ${esc(andList(not.map(tieName)))}` : "Friends cannot use yours, nor you theirs", sw(ties.only_own, `data-tie="only" ${off ? "disabled" : ""}`, "Only my own timers"))}</div>`;
}
// What /api/timers told anew: a friend's timer that is not used here any more, and what /api/pair is then asked about at once.
const BACK_SAYS = {taken: b => `${b.owner || "Its owner"} took the timer back`, other: b => `Somebody else uses ${ownersTimer(b.owner)} now`, restart: b => `${ownersTimer(b.owner)} restarted`, silent: b => `${ownersTimer(b.owner)} did not answer for a long time`};
let roundThere = null, roundCut = null;   // {id, at}: the last time a round ran on a friend's timer; {id, owner}: a restart ended it
function heardFriends(was) {
  const b = followed.back, use = followed.timers.find(t => t.use), said = g => g && JSON.stringify([g.by, g.round, g.back, g.off]);
  if (theirs() && inRound()) roundThere = {id: inUse().id, at: performance.now()};
  if (!b || use?.mine === false) roundCut = null;
  if (b && (b.id !== was?.back?.id || b.why !== was.back.why)) {
    if (b.why === "restart" && roundThere?.id === b.id && performance.now() - roundThere.at < 30000) roundCut = {id: b.id, owner: b.owner};
    if (was && !roundCut) toast(`${(BACK_SAYS[b.why] ?? BACK_SAYS.taken)(b)}${use ? `. ${tieOf(use.id) ? tieName(tieOf(use.id)) : "Another timer"} counts laps now` : ""}`, {ms: 8000});
    if (roundCut) renderLink();
  }
  if (ties && ((use?.id ?? null) !== (inUse()?.id ?? null) || followed.timers.some(t => tieOf(t.id) && said(tieOf(t.id).guest) !== said(t.guest)))) askTies();
}
// The round is lost with the timer's memory: said for as long as the dongle tells of it (a minute), and the way back to the timer.
function roundCutSay() {
  const o = friends().find(o => o.id === roundCut.id && o.alone), laps = earlier().length ? `Its laps are in <button class="lnk" data-act="earlier">Earlier sessions</button>.` : "";
  return [`${esc(ownersTimer(roundCut.owner))} restarted, and the round ended`, `${laps}${o ? ` ${useIt(o)}` : ""}`];
}
