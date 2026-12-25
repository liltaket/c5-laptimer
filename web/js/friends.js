// ---------- a friend's timer ----------
// One that its owner has left can be used by whoever is near: one press, and it is its owner's again when they are back. The dongle
// tells which there are (/api/timers: others), and who came back. Its name, update, power and detection stay its owner's.
const theirs = () => inUse()?.mine === false;   // the one in use is a friend's
const friends = () => followed && reachable && performance.now() - followedGot < FOLLOWED_MS ? followed.others.filter(o => !tieOf(o.id)).sort((a, b) => b.alone - a.alone || b.rssi - a.rssi) : [];
const ownersTimer = owner => owner ? `${owner}'s timer` : "Somebody's timer";
const friendName = o => `${ownersTimer(o.owner)}${friends().some(x => x.id !== o.id && x.owner === o.owner) ? ` ${o.id.slice(-4)}` : ""}`;
// Why a timer cannot be used, or not be started, in words. t: whose it is, and the friend who uses it.
const FRIEND_WHY = {owner: t => `${t.owner || "Its owner"} is here`, flew: () => "Somebody just flew there", guest: t => t.guest ? guestSay(t.guest) : "Somebody else uses it",
  round: () => "In a round", link: () => "Does not answer", old: () => "Needs an update"};
const friendWhy = (code, wait, t) => `${FRIEND_WHY[code]?.(t) ?? "Not now"}${wait ? `, free in ${wait < 60 ? `${wait} s` : `${Math.ceil(wait / 60)} min`}` : ""}`;
const guestSay = g => `${g.by || "Somebody"} ${g.round ? "is in a round" : "uses it"}`;
// Why Start cannot be pressed on the timer in use, or "". That a round runs, or that the link is down, the page knows sooner by itself.
function startNot() {
  const t = inUse(), f = t && nowOf(t.id);
  return f?.start === false && /^(owner|flew|guest|old)$/.test(f.start_why) ? friendWhy(f.start_why, f.start_wait_s, f) : "";
}
const useIt = o => `<button class="lnk" data-tie="guest" data-id="${o.id}">Use ${esc(friendName(o))}</button>`;
function friendRow(o, off, bars = "") {
  const asks = tieStep() === "joining" && ties.step_id === o.id;
  return tieRow(tieMark(), esc(friendName(o)), o.alone ? "Free to use" : esc(o.why ? friendWhy(o.why, o.wait_s, o) : cap(o.no || "in use")), bars + (o.alone ? tieBtn(asks ? "Asking…" : "Use it", "guest", o.id, {off, busy: asks}) : "")) + tieSaid(o.id);
}
const friendList = off => { const L = friends(); return L.length ? `<h2>Friends' timers</h2><div class="card">${L.map(o => friendRow(o, off)).join("")}</div>` : ""; };
// What /api/timers told anew: an owner who is back, and what /api/pair is then asked about at once.
function heardFriends(was) {
  const b = followed.back, use = followed.timers.find(t => t.use), said = g => g && `${g.by} ${g.round}`;
  if (was && b && b.id !== was.back?.id) toast(`${b.owner || "The owner"} is back${use ? `. ${tieOf(use.id) ? tieName(tieOf(use.id)) : "Another timer"} counts laps now` : " and has the timer"}`, {ms: 6000});
  if (ties && ((use?.id ?? null) !== (inUse()?.id ?? null) || followed.timers.some(t => tieOf(t.id) && said(tieOf(t.id).guest) !== said(t.guest)))) askTies();
}
