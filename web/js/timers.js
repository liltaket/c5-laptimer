// ---------- whose timer it is ----------
// The first dongle a timer is paired with owns it. Somebody else's borrows it, once whoever has the timer has opened it on
// its own page, until it is given or taken back. The dongle's side is in basestation/common/pairs.h, the timer's in
// firmware/src/pair_api.h; both answer /api/pair, and this page shows what they say. The timers' names are the dongle's.
let ties = null, tiesAt = -Infinity, tiesBusy = null;   // ties: what /api/pair said; null not asked yet
let tiesOut = false, tiesHeard = 0;   // the last ask had no answer; when there was one
let rowFrom = null;   // {key, half, at}: when the timer began to show its row, on this page's clock, and how far off that can be

const tieStep = () => ties?.step || "", tieBusy = () => /finding|exchanging|row|adding|taking|forgetting/.test(tieStep());
const tieOf = id => ties?.timers?.find(t => t.id === id), inUse = () => ties?.timers?.find(t => t.use);
const lentTo = t => t.lent.to || "another dongle";
// One without a name of its own is called after its owner, and so goes on being right when the owner changes: Bruno's timer, then Bruno's timer 2.
function tieBase(t, short) {
  if (t.name) return t.name; if (t.borrowed) return t.owner ? `${t.owner}'s timer` : "Borrowed timer";
  const k = ties.timers.filter(x => !x.borrowed && !x.name).indexOf(t);
  return `${ties.owner && !short ? `${ties.owner}'s timer` : "Timer"}${k ? ` ${k + 1}` : ""}`;
}
// short: for a narrow line, without our own owner's name. One of two with the same name gets a part of its number.
function tieName(t, short) { const n = tieBase(t, short); return ties.timers.some(x => x !== t && tieBase(x, short) === n) ? `${n} ${t.id.slice(-4)}` : n; }
// That name on one line, whatever its length. Where another timer's begins alike, it is cut before the word that tells them apart, not in it.
function tieCut(t) {
  const n = [...tieName(t, true)], same = Math.max(0, ...ties.timers.filter(x => x !== t).map(x => { const o = [...tieName(x, true)], i = n.findIndex((c, i) => c !== o[i]); return i < 0 ? 0 : i; }));
  const at = same < 6 ? n.length : n.lastIndexOf(" ", same - 1) + 1 || same, part = (a, b) => esc(n.slice(a, b).join(""));
  return `<b class="cut" title="${esc(tieName(t))}"><span>${part(0, at)}</span>${at < n.length ? `<span>${part(at)}</span>` : ""}</b>`;
}
const NAME_MAX = 16;   // what is typed: so much stands on one line in the menu. Longer ones from before stay.
// What a name can be there: 24 bytes, and none of what the answer is written with.
function tieText(s) {
  s = s.replace(/["\\]/g, "'").replace(/&/g, "+").replace(/[\x00-\x1f\x7f]/g, " ").trim();
  while (new TextEncoder().encode(s).length > 24) s = [...s].slice(0, -1).join("").trim();
  return s;
}
const tiesEvery = () => $("pair") || tieBusy() || ties?.open_s || ties?.row ? 400 : view === "settings" && /^(link|dongle)$/.test(setPage) || ties?.aside ? 1500 : 15000;
function askTies() {
  return tiesBusy ??= (async () => {
    const from = tiesAt = performance.now(), was = ties;
    try {
      ties = await api("/api/pair"); tiesOut = false; tiesHeard = performance.now(); if (ties.row_ms) rowHeard((tiesHeard - from) / 2);
      if (course === null && view === "settings") askCourse();   // it could not be read, or a change to it did not arrive
      if (was && !direct() && ties.id !== was.id) otherTimer();
      else if (ties.timers?.some(t => was?.timers && !was.timers.some(x => x.id === t.id))) { joinAt = performance.now(); followedAt = -Infinity; }   // one more, which the dongle now begins to follow
      if (was?.aside && !ties.aside) asideOver(was.aside.id);
      if (was && direct() && ties.made > was.made) { toast(ties.lent ? `Lent to ${lentTo(ties)}` : `Paired with ${ties.owner ? `${ties.owner}'s dongle` : "the dongle"}`); tieSure = null; }
    } catch (e) { tiesOut = unheard(e); }   // what it said last stands
    tiesBusy = null;
    if (!was !== !ties && view === "settings") renderSettings(); else { drawTies(); drawCourse(); }
    if (was && ties.id !== was.id) renderLink();   // the status says so at once, not with the next answer about the timer
    drawSim();
  })();
}
// The dongle's answer is half the way old when it comes: the quickest one tells it best.
function rowHeard(half) {
  const key = ties.row?.join(), at = tiesHeard - half - ties.row_ms;
  if (key && (rowFrom?.key !== key || half < rowFrom.half || Math.abs(at - rowFrom.at) > half + rowFrom.half + 100)) rowFrom = {key, half, at};
}
const tiesNow = async () => { await tiesBusy; await askTies(); };   // asked after what was just done
// The passes and rounds here stay with the timer they came from: each start of a timer has a number of its own.
function otherTimer() {
  for (const {t, run} of later.values()) { clearTimeout(t); run(); } later.clear();
  if (raceSent) { raceSent.end.abort(); raceSent = null; } startWait = null;
  if (st) st = {...st, timer_id: ties.id, timer: null, slots: null, detect: null, race: null, link: st.link && {...st.link, up: false}};
  joinAt = performance.now(); followedAt = -Infinity; draft = slotsWas = restarting = null;
  for (const w of onWay.splice(0)) w.end(false);   // of the one before
  modeLog = {items: [], more: false, state: ""}; modeLogAt = -Infinity; dayStart = null;
  for (const k in sigEdit) delete sigEdit[k]; for (const k in sigLost) delete sigLost[k]; for (const k in notSaved) delete notSaved[k];
  if ($("psheet")?.firstElementChild) closeSheets();
  for (const id of ["rsconfirm", "offconfirm"]) if ($(id)) showBox(id, false);   // asked about the one before
}
// The dongle greets a timer that it did not follow anew when it is chosen: not heard is no fault yet. Simulated, one of two was heard
// after 1.5 to 7 s, and one of four within 10 s 19 times in 20. While the dongle still reads what it needs of it, the time starts over.
const JOIN_MS = 10000; let joinAt = -Infinity;
const joining = () => performance.now() - joinAt < JOIN_MS && !!inUse();
const noLink = () => !reachable ? "Offline" : stale || !st || st.link?.up ? "Connecting" : linkQuality(st.link).word;   // the word for a timer that cannot be reached now, the same everywhere
// As it is, not as a form: neither end unescapes it. True when it was taken; else the page has said why not.
async function tieDo(what) {
  let good = true;
  try { await api("/api/pair", what, AbortSignal.timeout(LOST_MS)); } catch (e) { good = false; toast(unheard(e) ? `${cap(server())} does not answer` : cap(e.message), {ms: 6000}); }
  await tiesNow(); return good;
}
const tieHeld = () => inRound() || updating() || flying();   // the dongle takes nothing of this then

// A timer with firmware from before pairing answers only a dongle without a timer. The one in use can wait for a while, so
// that the older one is heard and gets its update; the dongle goes back to it by itself.
let asideUp = null; const setAsideUp = id => { if (asideUp !== id) keepWrite("asideUp", asideUp = id, true); };   // whose place it has, once this tab saw the older one being updated. Kept over a reload: the dongle can get new firmware right after
// It is over. After an update the timer can be paired, once the dongle is done with its own part too.
function tendAside() {
  if (!asideUp || !ties || ties.aside) return;
  if (tiesOut || fwChain || stBusy || stnBusy || !stn || stn.firmware?.waits) return;
  setAsideUp(null); if (!ties.id || view !== "settings" || $("pair") || inRound()) return;
  toTimers().then(() => openPair());
}
function asideOver(id) { const t = tieOf(id); if (t?.use && !asideUp) toast(`${tieName(t)} is in use again`); }
function tieAside(off) {
  const w = tieOf(ties.aside.id), up = online(), upd = updating(), min = Math.max(1, Math.ceil(ties.aside.left_s / 60)), v = up && ota?.timer?.version;
  return `<div class="card">${tieRow(tieMark(), up ? "Older timer" : `Looking for the older timer${SEEK}`, upd ? "Updating" : v ? vShort(v) : up ? "" : "Turn it on and bring it closer.", up && !upd ? `<button type="button" class="btn dark" data-goto="update">Update</button>` : "")}
    ${tieRow(tieMark(), esc(tieName(w)), upd ? "Waits" : `Waits, in use again in ${min} min`, tieBtn("Go back", "use", w.id, {off}))}</div>`;
}

// The page in Settings.
let tieSub = "", tieHow = "", tieSure = null, tieEdit = null, tieWhy = "", tieWhyAt = "";   // tieSub: "search"; tieHow: the locked timer that is explained; tieSure: {act, id} asked before it is done; tieEdit: the id of the timer being named, or "owner"; tieWhy: why the last one did not go through, and tieWhyAt with which timer
const CASE = "M-45 -47H45A7 7 0 0 1 52 -40V40A7 7 0 0 1 45 47H-12.93A17 17 0 0 1 -25 42L-47 20A17 17 0 0 1 -52 7.93V-40A7 7 0 0 1 -45 -47Z";   // the timer from above, in mm
const LID = "M-34 -36H34A7 7 0 0 1 41 -29V29A7 7 0 0 1 34 36H-8A10 10 0 0 1 -15 33L-38 10A10 10 0 0 1 -41 3V-29A7 7 0 0 1 -34 -36Z";
const tieMark = lock => `<svg width="32" height="32" viewBox="-54 -54 108 108" fill="currentColor" aria-hidden="true"><g transform="rotate(-90)"><path fill-rule="evenodd" d="${CASE}${LID}"/><path opacity=".16" d="${LID}"/></g>${lock ? `<g transform="translate(-4 -5) scale(2.1)"><path d="M-4 0V-4.4a4 4 0 0 1 8 0V0" fill="none" stroke="currentColor" stroke-width="2.6"/><rect x="-7" y="-1.4" width="14" height="11" rx="2.4"/></g>` : ""}</svg>`;
const SHUT = `<svg class="lock" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" aria-hidden="true"><path class="sh" d="M8 11.5V7.5a4 4 0 0 1 8 0v4"/><rect x="5" y="10.5" width="14" height="10" rx="2.6" fill="currentColor" stroke="none"/></svg>`;
const PEN = icon(`<path d="M4 20h4L19 9l-4-4L4 16z"/>`), SWAP = icon(`<path d="M4 8.5h14M14 4.500l4 4-4 4M20 15.500H6M10 11.500l-4 4 4 4"/>`);
const SEEK = `<span class="seek" aria-hidden="true"><i></i><i></i><i></i></span>`;
const tieBtn = (text, act, id = "", o = {}) => `<button type="button" class="btn ${o.dark ? "dark" : ""} ${o.busy ? "busy" : ""}" data-tie="${act}" data-id="${id}" ${o.off || o.busy ? "disabled" : ""}>${text}</button>`;
const tieRow = (pic, name, sub, right = "") => `<div class="tm">${pic}<span><b>${name}</b>${sub ? `<small>${sub}</small>` : ""}</span><span class="r">${right}</span></div>`;
const tieAsk = (title, text, word) => `<div class="sure" role="alert"><p><b>${title}</b>${text}</p><div>${tieBtn("No", "unsure")}${tieBtn(word, "yes", "", {dark: true, off: !direct() && tieHeld()})}</div></div>`;
const tieForm = (id, value, what) => `<form class="renam" id="tieform" data-id="${id}"><span class="inp"><input maxlength="${NAME_MAX}" value="${esc(value)}" aria-label="${what}" placeholder="${what}" autocomplete="off" spellcheck="false" enterkeyhint="done"></span><button class="btn">Save</button></form>`;
// What is asked first. alone: the timer did not answer, and only this end can be told.
const CABLE_PAGE = "the timer's page (192.168.4.1 by network cable)";   // eth.cpp gives this address on a cable straight to a computer
const TIE_ASK = {
  forget: t => t.borrowed ? [`Give it back to ${esc(t.owner || "its owner")}?`, "To borrow it again you need its cable.", "Give back"] : ["Remove yourself as owner?", "Anyone can then make it theirs.", "Remove owner"],
  take: t => t.lent?.round && [`${esc(cap(lentTo(t)))} is in a round`, "Take the timer back anyway?", "Take back"],
  alone: t => t.borrowed ? ["The timer did not answer", "Forget it here anyway? The timer keeps this dongle until its owner takes it back or it is lent again.", "Forget"]
    : ["The timer did not answer", "Forget it here anyway? Its owner must then be removed on " + CABLE_PAGE + ".", "Forget"],
  giveup: () => ["Give it up?", "If the timer did add this dongle, remove the owner on the timer's own page before the next try.", "Give up"],
  anew: t => ["Pair with it again?", `Its old key${t.name ? " and name" : ""} here ${t.name ? "are" : "is"} gone after that. If the timer still has its owner, it can then only be freed on ${CABLE_PAGE}.`, "Pair again"],
  damaged: () => ["Forget what cannot be read?", "The timer keeps this dongle as its owner: remove it on " + CABLE_PAGE + ", then add it again.", "Forget"]};
const TIE_SEND = {forget: id => `do=forget&id=${id}`, alone: id => `do=forget&alone=1&id=${id}`, take: id => `do=take&id=${id}`, use: id => `do=use&id=${id}`, giveup: () => "do=cancel&alone=1", damaged: () => "do=forget&damaged=1"};
async function tieGo(act, id) {
  const t = tieOf(id), q = TIE_ASK[act]?.(t);
  if (q && !(tieSure?.act === act && tieSure.id === id)) { tieSure = {act, id}; return drawTies(); }
  tieSure = null; tieWhy = ""; if (act === "anew") return tieAnew(id);
  const before = inUse()?.id; courseTurns = act === "use"; const good = await tieDo(TIE_SEND[act](id)); if (act === "use") turnCourse(before); if (good && act === "giveup" && tieSub) return seekTimers();
  if (!good || !/take|forget/.test(act)) return;
  while (/taking|forgetting/.test(tieStep())) { await new Promise(r => setTimeout(r, 400)); await askTies(); }
  if (tieStep() !== "failed") return;
  tieWhy = ties.why ? `${cap(ties.why)}.` : ""; tieWhyAt = id; if (act === "forget" && tieOf(id) && (t.borrowed || t.kept === false)) tieSure = {act: "alone", id}; drawTies();   // one that is kept would be nobody's for ever
}
// The dongle takes no new key over one it holds, whatever a search hears: that one is forgotten here, and the timer looked for anew.
async function tieAnew(id) {
  if (!await tieDo(`do=forget&alone=1&id=${id}`) || !await tieDo("do=find")) return;
  for (; tieSub; await new Promise(r => setTimeout(r, 300)), await askTies()) {
    if (tieFound().some(f => f.id === id && /free|borrow/.test(f.state))) return TIE.blink(id);
    if (tieStep() !== "finding") return;   // the list says what there is
  }
}
function tieAsked(id) { const q = tieSure?.id === id && TIE_ASK[tieSure.act](tieOf(id)); return q ? tieAsk(...q) : ""; }   // what was asked can have settled itself
// Another owner. The one before can be a pilot who was made by mistake, as when somebody typed the timer's name.
const ownEdit = () => ownAsks() ? `<form class="renam" id="ownform"><span class="inp"><input maxlength="24" aria-label="The owner's name" placeholder="Name" autocomplete="off" autocapitalize="words" spellcheck="false" enterkeyhint="done"></span><button class="btn">Save</button>${ownKind()}</form>` : `<div class="renam">${ownPick("btn")}</div>`;
async function ownChange(v, club) {
  const was = pilotNamed(ties.owner || " "); tieEdit = null; const p = await ownIs(v, club, tieDo); if (p === false) return;
  tieSure = was && was !== p && profile(was.id) ? {act: "extra", id: was.id, to: p?.id} : null; drawTies();
}
const ownMoves = () => gog && gog.pilots.includes(tieSure.id) && tieSure.to && !gog.pilots.includes(tieSure.to);
function ownExtra() {
  const p = profile(tieSure.id), to = profile(tieSure.to); if (!p) return "";
  return `<div class="sure" role="alert"><p><b>Remove the pilot ${esc(p.name)} too?</b>${ownMoves() ? `Their goggles become ${esc(to.name)}'s. ` : gog && gog.pilots.includes(p.id) ? "Their goggles are removed too. " : ""}Laps already flown keep the name.</p><div>${tieBtn("Keep", "unsure")}${tieBtn("Remove", "yes")}</div></div>`;
}
async function ownDrop() {
  const {id, to} = tieSure, moves = ownMoves(); tieSure = null; drawTies();
  if (gog && gog.pilots.includes(id) && !await setGog(moves ? {pilot: id, to} : {pilot: id, forget: 1})) return;   // it has said why, and the pilot stays
  await dropPerson(id); drawTies();
}
const tieSaid = id => tieWhy && !tieSure && tieWhyAt === id ? `<p class="note bad" role="alert" style="margin:0;padding:0 18px 14px">${esc(tieWhy)}</p>` : "";
let linkFacts = "";   // of the link, as renderLink() has it
const keptLater = () => (keepRead("keepLater", true) || "").split(","), tieKeeper = t => t.kept === false && !keptLater().includes(t.id) ? `<div class="keeper"><p>To make it final, press <b>Keep this owner</b> on ${CABLE_PAGE}.</p>${tieBtn("Later", "later", t.id)}</div>` : "";
// Whose it is, and the way out of that.
function tieWhose(t, off) {
  const forget = word => tieBtn(tieStep() === "forgetting" ? "Asking…" : word, "forget", t.id, {off, busy: tieStep() === "forgetting"});
  return t.borrowed ? tieRow(SWAP, esc(t.owner || "Its owner"), "Owner, lent to you", forget("Give back"))
    : tieRow(SHUT, `${esc(ties.owner || "This dongle")} <button type="button" class="edit" data-tie="edit" data-id="owner" aria-label="Change the owner">${PEN}</button>`, t.kept === false ? "Owner for now" : "Owner", forget("Remove owner")) + (tieEdit === "owner" ? ownEdit() : tieSure?.act === "extra" ? ownExtra() : "");
}
const tieFacts = () => `<div class="facts xp ${flying() ? "old" : ""}">${linkFacts}</div>`, tieNamed = t => tieEdit === t.id ? tieForm(t.id, t.name || "", "The timer's name") : "", tiePen = t => `<button type="button" class="edit" data-tie="edit" data-id="${t.id}" aria-label="Rename">${PEN}</button>`;
function tieHero(t) {   // the only timer, or the one that anybody can use
  const L = st?.link, q = linkQuality(L), off = tieHeld() || tieBusy();
  const head = `<div class="hero"><div class="pb-top"><span class="pown">${tieMark()}<span>${t ? esc(tieName(t)) : "Timer"}</span>${t ? tiePen(t) : ""}</span>${t?.lent ? "" : `<b class="${q.cls}">${barsIcon(L?.up ? Math.min(q.to, q.from) : 0)}${q.word}</b>`}</div></div>${t ? tieNamed(t) : ""}`;
  const why = tieSaid(t?.id);
  if (t?.lent) return `<div class="card">${head}${tieRow(SWAP, esc(cap(lentTo(t))), t.lent.round ? "Has borrowed it, and is in a round" : "Has borrowed it", tieStep() === "taking" ? `<small>Asking the timer${SEEK}</small>${tieBtn("Cancel", "stop")}` : tieBtn("Take back", "take", t.id, {off}))}${why}${tieAsked(t.id)}</div>`;
  const whose = !t ? tieRow(icon(`<path d="M8 11V7.500a4 4 0 0 1 7.700-1.500"/><rect x="5" y="10.500" width="14" height="10" rx="2.600"/>`), "No owner", "Anybody's dongle can use it", ties.pending ? "" : tieBtn("Make it yours", "first", "", {dark: true, off}))
    : tieWhose(t, off) + tieKeeper(t);
  return `<div class="card">${head}${tieFacts()}${t && tieSure?.act !== "extra" && tieAsked(t.id) || whose}${why}</div>`;
}
// Held, but on another channel than the one in use, so that the dongle hears only one of them at a time (followed). While it asks
// another timer, or before it was read again, that is said of another one in use.
const isApart = id => followed.timers.some(f => f.id === id && f.why === "channel");
const tieApart = t => !t.lent && !tieBusy() && !!inUse() && !inUse().lent && !!followed && followed.timers.some(f => f.use && f.id === inUse().id) && isApart(t.id);
// What helps then, said for one of them at a time. The dongle moves the one in use to where more of its own timers are, once
// nothing goes on (basestation/common/pairs.h): not a borrowed one, nor one with firmware from before that.
function apartHelp(t) {
  const use = inUse(), stays = ties.timers.some(x => x !== use && !x.borrowed && !isApart(x.id));   // the one in use has company where it is
  return `<div class="keeper"><p><b>Not heard beside ${esc(tieName(use))}.</b> ${t.borrowed || use.borrowed ? "A borrowed timer cannot change channel: give it back, then borrow it again with its cable."
    : `${stays ? "Press Count laps here, and it changes channel" : "They get the same channel"} after 5 minutes without laps. If not, ${toSettings("update", stays ? "update it" : "update the timers")}.`}</p></div>`;
}
// One of several: its line, what can be done with it, and once opened its name and whose it is. What cannot help now is only in there.
let tieOpen = null;
function tieMany(t, i, all) {
  const off = tieHeld() || tieBusy(), open = tieOpen === t.id, up = linkUp(tieLink(t)), apart = !t.use && !!followed && tieApart(t), free = !t.use && !t.lent;
  const here = free ? tieBtn("Count laps here", "use", t.id, {off}) : "", place = free && course && !noRoom() && !onTrack(t.id) && course.timers.length < course.max ? tieAdd(t, off) : "";
  const now = t.lent ? t.use && tieStep() === "taking" ? `<small>Asking the timer${SEEK}</small>${tieBtn("Cancel", "stop")}` : tieBtn("Take back", "take", t.id, {off}) : up || followed === false ? place + here : apart ? here : "";
  const asked = tieSure?.act !== "extra" && tieAsked(t.id), more = !now && place + here;
  return `<div class="mtw"><div class="mt ${open ? "on" : ""}"><button type="button" class="all" data-tie="row" data-id="${t.id}" aria-expanded="${open}" aria-label="${tieSays(t)}"></button>${tieLine(t, true, open)}</div>${now ? `<div class="mtd">${now}</div>` : ""}
    ${asked || (open ? `${more ? `<div class="mtd">${more}</div>` : ""}${tieNamed(t)}${t.use ? tieFacts() : ""}${t.lent ? "" : tieWhose(t, off)}` : "") + tieKeeper(t) + tieSaid(t.id) + (apart && t === all.find(x => !x.use && tieApart(x)) ? apartHelp(t) : "")}</div>`;
}
const tieAdd = (t, off) => `<button type="button" class="btn dark" data-course="more" data-at="${ties.timers.indexOf(t)}" ${off ? "disabled" : ""}>Add to course</button>`;
const tieFound = () => (ties.found || []).slice().sort((a, b) => b.rssi - a.rssi);
// A timer from before pairing answers a dongle without a timer, but no search. ties.older: there may be one near by, a guess.
const tieOld = () => ties.older ? `There may be an older timer near. It needs new firmware first: ${toSettings("update", "Update")}.` : heardBefore ? `The timer that answers this dongle was not found. It probably needs new firmware first: ${toSettings("update", "Update")}.` : "";
let tieSeeks = false;      // a search is asked for: what the last one found is not the answer
let heardBefore = false;   // it was linked, to a timer it has not paired with, when the search began
function tieSearch() {
  const on = tieSeeks || tieStep() === "finding", off = tieHeld(), rows = (tieSeeks ? [] : tieFound()).map(f => {
    const q = barsIcon(f.rssi > -75 ? 3 : f.rssi > -100 ? 2 : 1), t = tieOf(f.id), name = f.owner ? `${esc(f.owner)}'s timer` : f.state === "free" ? "New timer" : "Somebody's timer";
    if (f.state === "mine") return tieRow(tieMark(), t ? esc(tieName(t)) : name, "In your list already", q);
    if (t && f.state !== "locked") return t.borrowed && f.state === "borrow" ? tieRow(tieMark(), esc(tieName(t)), `Ready to borrow again. The old loan${t.name ? " and the name you gave it" : ""} here ${t.name ? "are" : "is"} gone then.`, q + (ties.pending ? "" : tieBtn("Borrow again", "renew", f.id, {dark: true, off})))
      : tieRow(tieMark(), esc(tieName(t)), "In your list already", q + (ties.pending ? "" : tieBtn("Pair again", "anew", f.id, {off}))) + tieAsked(f.id);
    if (f.state !== "locked") return tieRow(tieMark(), name, f.no ? esc(cap(f.no)) : f.state === "free" ? "Free" : "Ready to borrow", q + (ties.pending ? "" : tieBtn("Blink", "blink", f.id, {dark: true, off})));
    const open = tieHow === f.id;
    return `<button type="button" class="tm" data-tie="how" data-id="${f.id}" aria-expanded="${open}">${tieMark(true)}<span><b>${name}</b><small>Locked</small></span><span class="r">${q}${DOWN}</span></button>${open ? `<p class="how">${t ? "Its owner may have taken it back. To borrow it again" : "To borrow it"}, press Pair with a dongle on ${CABLE_PAGE}.</p>` : ""}`;
  }).join("");
  return `<h2>Add timer${on ? SEEK : ""}</h2>${tiePending(off)}<div class="card">${rows || `<p class="empty" style="padding:16px 18px" role="status">${on ? "Searching…" : !ties.timers.length && tieOld() || "No timer found. Turn it on and bring it closer."}</p>`}</div>
${!on && ties.aside !== undefined && inUse() && !ties.pending && (ties.older || !tieFound().some(f => /free|borrow/.test(f.state) && !tieOf(f.id))) ? `<div class="card"><div class="sure" role="status"><p><b>${ties.older ? "There may be an older timer near" : "Is it an older timer?"}</b>Firmware from before pairing does not answer a search. ${esc(tieName(inUse()))} can wait while you update it.</p><div>${tieBtn("Find older timer", "aside", "", {off})}</div></div></div>` : ""}
    <div class="addrow">${on ? "" : tieBtn("Search again", "search", "", {off})}${tieBtn(on ? "Cancel" : "Back", "home")}</div>`;
}
const tieWarn = (title, text, btns) => `<div class="card"><div class="sure"><p><b>${title}</b>${text}</p><div>${btns}</div></div></div>`;
// One that may have been added stands in the way of every other, until it is.
const tiePending = off => !ties.pending ? "" : tieStep() === "adding" ? tieWarn(`Adding the timer${SEEK}`, esc(ties.why ? `${cap(ties.why)}.` : ""), "") : tieSure?.act === "giveup" ? `<div class="card">${tieAsk(...TIE_ASK.giveup())}</div>` : tieWarn("A timer may have been added", "It did not answer in time. Turn it on and try again.", tieBtn("Add again", "again", "", {dark: true, off}) + tieBtn("Give up", "giveup", "", {off}));
function drawTies() {
  if (view !== "settings") return; if (direct()) return drawDongle();
  const el = $("mytimers"); if (!el) return; if (!ties) return morph(el, `<h2>Timer</h2><p class="empty">Waiting for the dongle…</p>`); if (looksAsked === null) askLooks();
  if (!!tieSub !== $("s-battery").hidden) renderBattery();   // the search has the page to itself
  if (tieSub) return morph(el, tieSearch());
  const T = ties.timers, use = inUse(), off = tieHeld() || tieBusy(), one = T.length < 2 && !ties.aside, rows = T.filter(t => !(one && t === use) && t.id !== ties.aside?.id);
  morph(el, `<h2>${T.length > 1 ? "Timers" : "Timer"}</h2>
    ${ties.damaged ? tieSure?.act === "damaged" ? `<div class="card">${tieAsk(...TIE_ASK.damaged())}</div>` : tieWarn(ties.damaged > 1 ? `${ties.damaged} timers cannot be read` : "A timer cannot be read", "What this dongle had stored about it is damaged.", tieBtn("Forget", "damaged", "", {off})) : ""}
    ${tiePending(off)}
    ${ties.aside ? tieAside(off) : ties.state === "damaged" || !one && use ? "" : tieHero(use)}${rows.length ? `<div class="card mts">${rows.map(tieMany).join("")}</div>` : ""}
    <div class="addrow">${T.length >= 8 ? `<p class="note" style="margin:0">Eight timers is the most.</p>` : !ties.pending && !ties.aside && (T.length || ties.damaged) ? tieBtn("Add timer", "search", "", {off}) : ""}${tieHeld() ? `<p class="note" style="margin:0">${flying() ? "Not while the simulator is on." : updating() ? "Not during an update." : "Not during a round."}</p>` : ""}</div>`);
}
async function seekTimers() { tieSub = "search"; tieHow = ""; tieSure = tieEdit = null; heardBefore = !!st?.link?.up && !inUse(); tieSeeks = true; drawTies(); await tieDo("do=find"); tieSeeks = false; drawTies(); }
function endSeek() { ++pairRun; tieSub = ""; if (tieStep() === "finding") tieDo("do=cancel"); drawTies(); }   // the link waits for the search, and no card opens after it

// The timer's own page.
const TONES = {red: ["Red", "#F0352B"], yellow: ["Yellow", "#FFC21A"], blue: ["Blue", "#2A66FF"], white: ["White", "#F6F9FF"]};   // as they look, not as the lights are driven
const tieKeys = (row, inside = "") => `<div class="keys">${row.map(c => TONES[c]).map(([n, c]) => `<span style="--k:${c};--t:${/White|Yellow/.test(n) ? "#111" : "#fff"}"><i>${inside}</i>${n}</span>`).join("")}</div>`;
function drawDongle() {
  const el = $("dongles"); if (!el) return; if (!ties) return morph(el, `<h2>Dongle</h2><p>Asking the timer…</p>`);
  const {owner, kept, lent, open_s: open, row, row_s: left} = ties, who = esc(owner || "A dongle"), off = inRound(), pair = tieBtn("Pair with a dongle", "open", "", {off});
  if (row) return morph(el, `<h2>Dongle</h2><div class="card"><div class="opn"><b>Same on the dongle's page?</b>${tieKeys(row)}<i style="--left:${left / .6}%"></i><p>Then press Add there. If not, press No.</p></div></div>`);
  if (open) { const min = Math.ceil(open / 60);
    return morph(el, `<h2>Dongle</h2><div class="card"><div class="opn"><b>Open for ${min} minute${min === 1 ? "" : "s"}</b><i style="--left:${open / 6}%"></i><p>${ties.look === "tried" ? "That did not become a pair. Try again: " : "Now "}press Make it yours or Add timer on the dongle's page.<small>${owner ? `The timer stays ${esc(owner)}'s. The dongle borrows it. ` : ""}Neither there? Update the dongle first.</small></p><div class="btns"><a class="btn dark" target="_blank" rel="noopener" href="http://192.168.7.1/#settings">Open 192.168.7.1</a>${tieBtn("Close", "close")}</div></div></div>`); }
  const paired = ties.state === "paired", bad = ties.state === "damaged";
  morph(el, `<h2>Dongle</h2><div class="card">${bad ? tieRow(SHUT, "The owner cannot be read", "What the timer had stored is damaged") : paired ? tieRow(SHUT, who, kept ? "Owner" : "Owner for now") : tieRow(tieMark(), "No owner", ties.erased ? "The timer's settings were lost at a start, and its owner with them" : "Works without a dongle too")}${lent ? tieRow(SWAP, esc(cap(lentTo(ties))), "Has borrowed it") : ""}
    ${tieSure?.act === "remove" ? tieAsk(bad ? "Remove the owner?" : `Remove ${who} as owner?`, `The next dongle to pair can then own it.${lent ? " It ends the loan too." : ""}`, "Remove owner") : tieSure?.act === "keep" ? tieAsk(`Keep ${who} as owner?`, "Only that dongle can change it after this.", "Keep") : ""}</div>
    ${tieSure ? "" : `${paired && !kept ? `<p class="note">Keep this owner makes it final. Until then the owner can be removed here.</p>` : ""}<div class="addrow">${paired && !kept ? tieBtn("Keep this owner", "ask", "keep", {dark: true}) : ""}${bad || paired && !kept ? tieBtn("Remove owner", "ask", "remove", {off}) : ""}${pair}${off ? `<p class="note" style="margin:0">Not during a round.</p>` : ""}</div>`}`);
}

