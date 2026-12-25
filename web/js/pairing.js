// ---------- pairing ----------
// The timer on one side, what to do on the other, all the way: is it this one, are the colours the same, whose is it. For
// somebody's first one also lap times in the goggles, if they want them.
const PAIR_MOVE = 600, PAIR_FADE = 220;   // one rhythm: things move in the one, come and go in the other
let pairRun = 0;   // each step; an older one that still waits then stops
const pairLive = r => r === pairRun, pause = ms => new Promise(r => setTimeout(r, ms));
// The dongle can be away for a moment, or start again, at any step. The step then waits, says so on the timer's picture, and
// goes on by itself: what became of the last thing it asked for is read, not guessed.
const PAIR_AWAY_MS = 2500;
async function pairTend(o) {
  for (; o.isConnected; await pause(300)) {
    if (performance.now() - tiesAt > 800) await askTies();
    const away = tiesOut && performance.now() - tiesHeard > PAIR_AWAY_MS, on = o.querySelector(".plate .pic") || o.querySelector(".stage"); if (away) o.away = true;
    if (!away) o.querySelector(".paway")?.remove();
    else if (on && !on.querySelector(".paway")) { o.querySelector(".paway")?.remove(); fadeIn(on.appendChild(Object.assign(document.createElement("p"), {className: "paway", innerHTML: `<span role="status">The dongle does not answer</span>${SEEK}${$("pairown") || $("pairname") ? `<button type="button" data-tie="land">Skip</button>` : ""}`}))); }
  }
}
// ask() until the dongle has answered: true when it did it, false when it said no. Without an answer done() tells from what it says once it is back. null: the page has gone on.
async function pairDo(ask, done) {
  const r = pairRun;
  for (;;) {
    const good = await ask(); if (!pairLive(r)) return null; if (good != null) return good;
    do { await pause(300); await tiesNow(); if (!pairLive(r)) return null; } while (tiesOut);
    if (await done()) return pairLive(r) || null;
  }
}
let pairSent = null;   // one at a time: a No that came after the next search would end it
async function pairTold(what, done) { const o = $("pair"); if (o) o.asking = /find|blink/.test(what); try { return await pairAsks(what, done); } finally { if (o) o.asking = false; } }
const pairAsks = (what, done) => pairDo(async () => {
  await pairSent; const good = await (pairSent = api("/api/pair", what, AbortSignal.timeout(READ_MS)).then(() => true, e => { if (unheard(e)) return null; toast(cap(e.message), {ms: 6000}); return false; }));
  await tiesNow(); return good;
}, done);
const pairLost = () => { const o = $("pair"), was = o.away; o.away = false; return was && tieStep() === "idle"; };   // it was away and has forgotten the step: once more
const slide = (el, frames, o = {}) => calm.matches || !el ? null : el.animate(frames, {duration: PAIR_MOVE, easing: "cubic-bezier(.3,.7,.2,1)", fill: "backwards", ...o});
const fadeIn = (el, delay = 0) => el.animate([{opacity: 0, offset: 0}], {duration: PAIR_FADE, delay: calm.matches ? 0 : delay, easing: "ease-out", fill: "backwards"});
const riseIn = (el, delay) => { fadeIn(el, delay); slide(el, [{transform: "translateY(12px)"}, {transform: "none"}], {delay}); };
// The timer drawn, and how it looks for real and turns: web/timer/, loaded once there are timers to show. Where that does
// not come, the drawing stands. What it is stays the same through one pairing.
const DRAWN = `<div class="tim"><i class="haze"></i><svg class="tdraw" viewBox="-54 -54 108 108" aria-hidden="true"><g transform="rotate(-90)"><path class="case" d="${CASE}"/><path class="lid" d="${LID}"/><path class="lit" fill="currentColor" d="${LID}"/></g></svg></div>`;
let looks = null, looksAsked = null;   // looksAsked: false when it did not come
const askLooks = () => looksAsked ||= import("/timer/e48baaa3/timer.js").then(m => m.picture({calm: () => calm.matches, mark: "data:image/svg+xml," + encodeURIComponent(`<svg xmlns="http://www.w3.org/2000/svg" width="256" height="256" viewBox="0 0 800 800">${document.querySelector(".brand .gig").innerHTML}</svg>`)}))
  .then(p => { looks = p; }).catch(e => { console.warn(e); looksAsked = false; });
const timerPic = () => $("pair").looks?.html || DRAWN;
const SOUND = `${icon(`<path d="M11 5 6.500 9H3v6h3.500L11 19z"/><path class="w" d="M15 9.200a4 4 0 0 1 0 5.600M17.800 6.500a8 8 0 0 1 0 11"/>`, 24)}<u></u>`;
const RADIO = icon(`<path d="M17.500 7 20 2.500M6.500 7h11a4 4 0 0 1 4 3.700l.6 6.200a2.600 2.600 0 0 1-4.800 1.600L15.800 16H8.200l-1.500 2.500a2.600 2.600 0 0 1-4.800-1.600l.6-6.200A4 4 0 0 1 6.500 7z"/><path d="M8 13V10.500M16 13l1.500-2"/>`);
const stage = () => document.querySelector("#pair .stage");
// id: the timer, or none: the nearest one is looked for. from: whose it is, when it is to be borrowed.
async function openPair(id, from) {
  const r = ++pairRun; ownNew = ownClub = false; if (!looks) await Promise.race([askLooks(), pause(500)]); if (!pairLive(r)) return;
  $("pair")?.remove();
  const o = document.body.appendChild(Object.assign(document.createElement("div"), {id: "pair", innerHTML: `<div class="pfl"><div class="stage">${looks?.html || DRAWN}</div><div class="say"><h1 aria-live="polite"></h1><div class="mid"></div><div class="pacts"><button class="cta ghost" tabindex="-1"></button><button class="cta go"></button></div></div></div>`}));
  o.setAttribute("role", "region"); o.setAttribute("aria-label", "Pair a timer"); Object.assign(o, {timer: id, from, looks, came: looks?.comes(o.querySelector(".tim"))});
  pairTend(o); if (id) { pairAsk(); pairBlink(); } else pairSeek();
  o.querySelector(".go").focus({preventScroll: true});
}
function closePair() {   // a pair being added goes on without the page
  ++pairRun; const o = $("pair"); if (!o) return; o.remove(); if (o.sent || ties?.pending || o.timer && tieOf(o.timer)) tieSub = ""; drawTies();   // what became of it stands with the timers, not in the search
  if (!o.sent && (o.asking || /finding|exchanging|row/.test(tieStep()))) pairSent = Promise.resolve(pairSent).then(() => tieDo("do=cancel"));   // also what was asked for a moment ago
}
// What stays stays where it is, and what is between grows or shrinks. no: [text, what it does].
function pairSay(title, go, act, {mid = "", no, off} = {}) {
  const s = document.querySelector("#pair .say"), h = s.querySelector("h1"), m = s.querySelector(".mid"), a = s.querySelector(".pacts"), b = a.querySelector(".go"), g = a.querySelector(".ghost"), was = m.offsetHeight, first = !h.textContent;
  if (h.textContent !== title) { h.textContent = title; if (!first) fadeIn(h); }
  if (b.textContent !== go) { b.innerHTML = `<span>${go}</span>`; if (!first) fadeIn(b.firstChild); }
  b.dataset.tie = act; b.disabled = !!off; b.classList.remove("busy"); a.classList.toggle("two", !!no); g.tabIndex = no ? 0 : -1; if (no) [g.textContent, g.dataset.tie] = no;
  m.innerHTML = mid; const now = m.offsetHeight; if (first) return;
  if (was !== now) slide(m, [{height: `${was}px`}, {height: `${now}px`}]); if (mid) fadeIn(m, 160);
}
const pairLine = text => text ? `<div class="line" role="status">${text}</div>` : "";
function pairWait(text) { const b = document.querySelector("#pair .go"); b.disabled = true; b.classList.add("busy"); if (text) b.innerHTML = `<span>${text}</span>`; }
async function pairSeek() {
  const r = ++pairRun; heardBefore = !!st?.link?.up; stage().className = "stage busy";
  pairSay("Looking for your timer", "Blink", "blink", {mid: pairLine(SEEK), no: ["Cancel", "shut"], off: true});
  const none = text => { stage().className = "stage stopped"; pairSay("No timer found", "Search again", "seek", {mid: pairLine(text), no: ["Close", "shut"]}); };
  const good = await pairTold("do=find", () => tieStep() === "finding"); if (!good) return good === false && none("");
  for (let since = 0; pairLive(r); await pause(300), await askTies()) {
    const free = tieFound().filter(f => f.state === "free" && !tieOf(f.id)), over = tieStep() !== "finding"; if (free.length) since ||= performance.now();
    if (!free.length ? !over : !over && performance.now() - since < 1500) continue;
    if (free.length) { $("pair").timer = free[0].id; return pairAsk(); }
    if (!tieFound().length) return pairLost() ? pairSeek() : none(tieOld() || "Turn it on and bring it closer.");
    ++pairRun; $("pair").remove(); await toTimers(); tieSub = "search"; return drawTies();   // somebody else's: the list says how
  }
}
function pairAsk(note) {   // step 1
  ++pairRun; const {from} = $("pair"); stage().className = "stage";
  pairSay(from ? `Is this ${from}'s timer?` : "Is this your timer?", "Blink", "blink", {mid: pairLine(note && esc(note)), no: ["Cancel", "shut"]});
}
const pairWhy = () => ties.why ? `${cap(ties.why)}.` : "It was stopped. Press Blink again.";
async function pairBlink() {   // step 2: the keys are exchanged, then both ends show the colours
  const r = ++pairRun, o = $("pair"), s = stage(), from = o.from; o.sent = false; s.className = "stage busy"; pairWait();
  const good = await pairTold(`do=blink&id=${o.timer}`, () => /exchanging|row/.test(tieStep())); if (good === null) return;
  if (!good) {
    if (!tieOf(o.timer) && !ties.pending) return pairAsk();
    closePair(); await toTimers(); if (tieOf(o.timer) && !ties.pending) tieSub = "search"; return drawTies();   // held already, or another one pending: the way on is there
  }
  for (const t0 = performance.now(); pairLive(r) && tieStep() !== "row"; await pause(250), await askTies()) {
    if (tieStep() !== "exchanging") return pairLost() ? pairBlink() : pairAsk(pairWhy());
    if (performance.now() - t0 > 3000 && !o.querySelector(".line")) o.querySelector(".mid").innerHTML = pairLine("It can take up to 15 seconds.");
  }
  if (!pairLive(r)) return;
  o.away = false; const row = ties.row, long = ties.left_s; s.className = "stage keyed"; showRow(r, row, long);
  pairWatch(r);
}
function showRow(r, row, long) {
  const o = $("pair"), s = stage();
  pairSay("Same on the timer?", "Add", "add", {no: ["No", "no"], mid: tieKeys(row, SOUND) + (o.from ? pairLine("No light on the timer? Look at its page.") : "")});
  const keys = [...o.querySelectorAll(".keys span")]; keys.forEach(k => k.querySelector("u").animate([{transform: "scaleX(1)"}, {transform: "scaleX(0)"}], {duration: long * 1000, fill: "forwards"}));   // the time that is left, in the colour that is on
  // In step with the timer (kRowLeadMs in signals.h): dark for 500 ms, then 5 s a turn, each colour 750 ms and 250 dark. Told
  // from the clock every time, so nothing adds up. A dongle that does not say when the row began: from now.
  const own = performance.now(); let was = -1;
  Promise.all([pause(PAIR_MOVE), o.came]).then(function next() {   // it stands still before the colours come
    if (!pairLive(r)) return; requestAnimationFrame(next);
    const t = performance.now() - (ties.row_ms == null ? own + PAIR_MOVE : rowFrom?.at ?? own) - 500, at = (t % 5000 + 5000) % 5000, i = t >= 0 && at < 4000 && at % 1000 < 750 ? Math.floor(at / 1000) : -1;
    keys.forEach((k, n) => k.classList.toggle("beep", n === i && at % 1000 < (i ? 200 : 450)));   // the first tone is longer
    if (i === was) return; was = i; keys.forEach((k, n) => k.classList.toggle("pnow", n === i));
    if (i >= 0) s.querySelector(".tim").style.color = TONES[row[i]][1]; s.classList.toggle("on", i >= 0);
  });
}
// While the row stands, and from Add until the timer has said yes. The colours go on until then, as on the timer.
async function pairWatch(r) {
  for (;; await pause(300), await askTies()) {
    if (!pairLive(r)) return; const step = tieStep(), {timer} = $("pair");
    if (step === "row") continue;
    if (step === "adding") { const l = document.querySelector("#pair .mid .line"); if (ties.why && l?.textContent !== pairWhy()) { l?.remove(); document.querySelector("#pair .mid").insertAdjacentHTML("beforeend", pairLine(esc(pairWhy()))); } continue; }
    if (tieOf(timer) && !ties.pending) return pairWon();   // it is held once it has said yes. The laps stay with the one that counts, when that has a link
    if (!ties.pending) { const again = pairLost(); pairAsk(again ? "" : pairWhy()); return again && pairBlink(); }
    ++pairRun; stage().className = "stage stopped"; return pairSay("The timer did not say yes", "Add again", "add", {mid: pairLine(esc(pairWhy())), no: ["Give up", "giveup"]});
  }
}
async function pairAdd() {
  let r = pairRun; $("pair").sent = true; pairWait("Adding…"); document.querySelector("#pair .ghost").disabled = true;
  const again = tieStep() !== "row"; if (again) { r = ++pairRun; stage().className = "stage busy"; }
  const good = await pairTold("do=add", () => tieStep() !== "row"), g = document.querySelector("#pair .ghost"); if (g) g.disabled = false; if (!pairLive(r)) return;
  if (again) good ? pairWatch(r) : pairSay("The timer did not say yes", "Add again", "add", {no: ["Give up", "giveup"]});
}
async function pairNo(all) { ++pairRun; stage().className = "stage stopped"; pairSay("Not added", "Search again", "seek", {no: ["Close", "shut"]}); $("pair").timer = null; await pairTold(`do=cancel${all ? "&alone=1" : ""}`, () => !/exchanging|row/.test(tieStep()) && !(all && ties.pending)); }
async function pairWon() {   // step 3: the light turns white, and the plate grows out of it
  const r = ++pairRun, o = $("pair"), s = stage(), t = tieOf(o.timer), row = o.querySelector(".say"); s.className = "stage keyed"; o.querySelectorAll(".cta").forEach(b => { b.disabled = true; }); o.querySelectorAll(".pnow").forEach(k => k.classList.remove("pnow", "beep"));
  await row.animate([{opacity: 1}, {opacity: 0}], {duration: PAIR_FADE, easing: "ease-out", fill: "forwards"}).finished; row.style.visibility = "hidden";   // not a clock: the colours are gone before the light turns white, also on a slow page
  await pause(80); if (!pairLive(r)) return;
  s.querySelector(".tim").style.color = "#fff"; s.classList.add("on", ...t.borrowed ? [] : ["mine"]); await pause(t.borrowed ? 1000 : 700); if (!pairLive(r)) return;
  t.borrowed ? pairLent(t) : pairPlate();
}
function flip(a, b, el) {   // el, whose part now fills b, as if that part filled a
  const e = el.getBoundingClientRect(), k = a.width / b.width, ox = e.x + e.width / 2, oy = e.y + e.height / 2;
  return `translate(${a.x + a.width / 2 - ox - (b.x + b.width / 2 - ox) * k}px,${a.y + a.height / 2 - oy - (b.y + b.height / 2 - oy) * k}px) scale(${k})`;
}
// First whose it is, asked for a dongle's first timer only, then what the timer is called: two questions, so that neither is taken for the other.
let ownNew = false, ownClub = false;   // a new name is being typed; it is a club's, which is no pilot
const pilotNamed = v => people().find(p => sameName(p.name, v) || sameName(tieText(p.name), v));
const ownPilots = () => people().filter(p => tieText(p.name) && p !== pilotNamed(ties.owner || " ")).sort((a, b) => (b.at || 0) - (a.at || 0)).slice(0, 8);   // the rest can be typed
const ownPick = (cls = "") => `<div class="own">${ownPilots().map(p => `<button type="button" class="${cls}" data-tie="own" data-id="${p.id}">${esc(p.name)}</button>`).join("")}<button type="button" class="${cls} nw" data-tie="ownnew">New name</button></div>`;
const ownKind = () => `<div class="kind" role="group" aria-label="What the name is">${[["pilot", "Pilot"], ["club", "Club"]].map(([k, n]) => `<button type="button" data-tie="kind" data-id="${k}" aria-pressed="${(k === "club") === ownClub}">${n}</button>`).join("")}</div>`;
const ownAsks = () => ownNew || !ownPilots().length;   // for a name
function pairOwnForm() {
  return `<form class="words" id="pairown" novalidate><p>${SHUT}Paired with this dongle</p><h1>Who is the owner?</h1>${ownAsks() ? `<span class="fld"><input maxlength="24" autocomplete="off" autocapitalize="words" spellcheck="false" enterkeyhint="next" aria-label="The owner's name" placeholder="Name"></span>${ownKind()}<button class="cta go" disabled>Next</button>` : ownPick()}</form>`;
}
function pairNameForm() {
  const t = tieOf($("pair").timer); return `<form class="words" id="pairname"><p>${SHUT}<span>${esc(ties.owner)} owns it</span></p><p class="lab">Name of the timer</p><label class="name"><input maxlength="${NAME_MAX}" autocomplete="off" autocapitalize="words" spellcheck="false" enterkeyhint="done" aria-label="Name of the timer" value="${esc(tieName(t))}" placeholder="${esc(tieName(t))}">${PEN}</label><button class="cta go">Done</button></form>`;
}
function pairForm(html) {   // the next question in the place of the last
  document.querySelector("#pair .words").outerHTML = html; fitName(); [...document.querySelector("#pair .words").children].forEach((e, i) => riseIn(e, i * 60)); pairFocus();
}
function pairFocus() {   // on a phone the keyboard would hide the moment
  if (matchMedia("(hover:hover)").matches) document.querySelector("#pairown input, #pairname .go")?.focus({preventScroll: true});
}
// v: the owner's name; club: it is no pilot. send: how it is told. -> the pilot, null for a club, false when it did not go through, undefined when the page has gone on
async function ownIs(v, club, send) {
  const good = await send(`do=owner&name=${v}`, () => ties.owner === v); if (!good) return good === false ? false : undefined;
  ownNew = false; if (club) return null;
  return pilotNamed(v) || addPerson(v);
}
async function pairOwned(v, club) {
  const o = $("pair"), f = $("pairown"), r = ++pairRun, all = [...f.querySelectorAll("button,input")]; document.activeElement?.blur(); all.forEach(e => { e.disabled = true; });
  const p = await ownIs(v, club, pairTold); if (!pairLive(r)) return; if (p === false) return all.forEach(e => { e.disabled = false; });
  o.first = p; pairForm(pairNameForm());
}
function pairPlate() {   // the timer stays where it is; everything around it changes hands
  const o = $("pair"), was = o.querySelector(".stage .tim"), from = was.getBoundingClientRect(), p = document.createElement("div"); p.className = "plate";
  p.innerHTML = `<div class="pbg"></div><div class="pic">${timerPic()}</div>${ties.owner ? pairNameForm() : pairOwnForm()}`;
  o.append(p); fitName();
  const box = p.getBoundingClientRect(), big = p.querySelector(".tim"), bg = p.querySelector(".pbg"), to = big.getBoundingClientRect(), x = from.x + from.width / 2 - box.x, y = from.y + from.height / 2 - box.y, soft = 260, far = Math.hypot(box.width, box.height) + soft;   // from the middle of the timer
  if (calm.matches) fadeIn(p); else { bg.style.maskImage = bg.style.webkitMaskImage = `radial-gradient(circle at ${x}px ${y}px,#000 calc(var(--q) - ${soft}px),transparent var(--q))`; slide(bg, [{"--q": "0px"}, {"--q": `${far}px`}], {duration: 1000, easing: "cubic-bezier(.5,.05,.2,1)", fill: "both"}).finished.then(() => { bg.style.maskImage = bg.style.webkitMaskImage = ""; }); }   // it grows like light, without an edge
  was.classList.add("gone"); stage().classList.remove("on"); slide(big, [{transform: flip(from, to, big)}, {transform: "none"}], {duration: 1100}); slide(p.querySelector(".sh"), [{transform: "translateY(-3px)"}, {transform: "none"}], {delay: 900, duration: 300}); o.looks?.shows(big);
  [...p.querySelector(".words").children].forEach((e, i) => riseIn(e, 560 + i * 90));
  pairFocus();
}
function pairLent(t) {   // somebody else's: no plate in the other colour, no lock, no name to give
  const o = $("pair"), was = o.querySelector(".stage .tim").getBoundingClientRect(), p = document.createElement("div"); p.className = "plate lent";
  p.innerHTML = `<div class="pbg"></div><div class="pic">${timerPic()}</div><div class="words"><p>${SWAP}Borrowed from</p><h1 class="whose">${esc(t.owner || "its owner")}</h1><button class="cta go" data-tie="land">Done</button></div>`;
  o.append(p); fitName(); const tim = p.querySelector(".tim"); o.looks?.rests(tim); p.animate([{opacity: 0}, {opacity: 1}], {duration: 700, easing: "ease-out"}); slide(tim, [{transform: flip(was, tim.getBoundingClientRect(), tim)}, {transform: "none"}], {duration: 900});
  [...p.querySelector(".words").children].forEach((e, i) => riseIn(e, 420 + i * 90));
}
function fitName() {   // as large as it fits
  const c = fitName.c ??= document.createElement("canvas").getContext("2d"), sized = (e, text, room, h) => { c.font = `680 100px ${getComputedStyle(e).fontFamily}`; const w = (c.measureText(text).width - text.length * 6) / 100; return [Math.max(16, Math.min(h / 1.16, room / (w + .14))), w]; };
  const who = document.querySelector("#pair .whose"); if (who) { who.style.fontSize = `${sized(who, who.textContent, who.clientWidth, who.clientHeight)[0]}px`; return; }
  const i = document.querySelector("#pair .name input"); if (!i) return;
  const l = i.closest("label"), room = l.clientWidth - 46, [size, w] = sized(i, i.value || i.placeholder, room, l.clientHeight), has = !!i.value.trim();
  i.style.fontSize = `${size}px`; i.style.width = `${Math.min(room, size * (w + .14))}px`;   // the pencil stands by the name
  l.classList.toggle("has", has);
}
addEventListener("resize", fitName);
async function pairNamed() {
  const o = $("pair"), t = tieOf(o.timer), v = tieText(o.querySelector(".name input").value), r = ++pairRun, me = o.first;
  document.activeElement?.blur(); o.querySelector(".words .go").disabled = true;
  if (v && t && v !== tieText(tieName(t)) && await pairTold(`do=name&id=${o.timer}&name=${v}`, () => tieOf(o.timer)?.name === v) === null || !pairLive(r)) return;   // left as it stands it is not kept, and follows the owner
  while (me && gog === null) { await askGog(); if (!pairLive(r)) return; if (gog === null) await pause(300); }
  me && gog && !gog.pilots.length ? pairGoggles(me) : pairLand();   // a dongle that has somebody's phrase is not asked for another: that is under Pilots
}
// The goggles, from the back to the front. Each line draws itself, once: [when it begins, how long, class, path].
const GOGGLES = [[560, 440, "far", "M83 57C84 30 122 14 164 16C206 18 235 34 233 53C231.5 66 214 75 195 82.5"], [860, 240, "far", "M233 54L232 80C230.5 94 212 104 193 112"],
  [0, 520, "front", "M39.5 76.5L76 59.5Q80 57.7 84 58.4L91 59.6Q94 60.2 95.5 63C108 86 162 94 178 77Q180.5 74.5 184 75.2L191 76.5Q195.3 77.3 195 81.5L192.3 117Q192 121 188.5 123L154 146.5Q149.5 149.5 144 148.5L117 143.8C106 142 104 124 93 122C82 120 81 137 71 135.3L43.5 130.5Q39.3 129.7 38.9 125.5L35.7 82Q35.5 78.3 39.5 76.5Z"],
  [300, 300, "", "M36.6 78.8Q38 77.3 41 77.9L145 96.2Q149.5 97 153.5 95.2L194.3 78.2"], [480, 180, "", "M149.3 97V149"], [600, 240, "", "M181 112A9.5 13.5 10 1 1 162 109A9.5 13.5 10 1 1 181 112Z"]];
function pairGoggles(me) {   // step 4, only if they want it: lap times in the goggles
  ++pairRun; phraseSeen = false; gogSaid = ""; const o = $("pair"), p = o.querySelector(".plate"), old = p.querySelector(".tim"), from = old.getBoundingClientRect(), f = document.createElement("form"); f.className = "words"; f.id = "pairgog"; f.noValidate = true; f.pilot = me.id;
  f.innerHTML = `<h1>Lap times in your goggles</h1>${phraseBox("fld", "Binding phrase", RADIO)}${phraseWhy()}<p class="note">The one in your ExpressLRS radio, for HDZero goggles.<br>The phrase itself is not saved.</p><div class="both"><button type="button" class="cta ghost" data-tie="land">Skip</button><button class="cta go" disabled>Save</button></div>`;
  p.querySelector(".words").replaceWith(f);
  const pic = p.querySelector(".pic"); old.remove(); pic.innerHTML = `<svg class="goggle" viewBox="24 6 220 153" aria-hidden="true">${GOGGLES.map(([, , c, d]) => `<path pathLength="1" class="${c}" d="${d}"/>`).join("")}</svg>`;
  const chip = Object.assign(document.createElement("div"), {className: "pchip", innerHTML: `${timerPic()}<span>${esc(ties.owner)}</span>`}); p.append(chip);
  const mk = chip.querySelector(".tim"), to = mk.getBoundingClientRect(), box = p.getBoundingClientRect(); fadeIn(chip.lastElementChild, 540);
  if (to.width && !calm.matches) {   // the large one goes there itself, so it stays sharp on the way; the small one then takes its place
    p.append(old); Object.assign(old.style, {inset: "auto", margin: 0, left: `${from.x - box.x}px`, top: `${from.y - box.y}px`, width: `${from.width}px`}); mk.style.visibility = "hidden";
    slide(old, [{transform: "none"}, {transform: flip(to, from, old)}], {fill: "forwards"}); pause(PAIR_MOVE).then(() => { mk.style.visibility = ""; old.remove(); });
  }
  pic.querySelectorAll("path").forEach((e, i) => {
    const [at, duration] = GOGGLES[i], delay = 260 + at; if (calm.matches) return fadeIn(e);
    slide(e, [{strokeDasharray: "1 2", strokeDashoffset: 1}, {strokeDasharray: "1 2", strokeDashoffset: 0}], {delay, duration, easing: "ease-in-out"}); e.animate({opacity: [0, 0]}, delay);   // unseen until then: a round end is a dot
  });
  [...f.children].forEach((e, i) => riseIn(e, 200 + i * 80));
}
async function pairPhrase(f) {
  const uid = uidOf(f.querySelector("input").value), r = ++pairRun, b = f.querySelector(".go"); if (!uid) return; b.disabled = true; b.classList.add("busy");
  const good = await pairDo(async () => { const good = await setGog({pilot: f.pilot, uid}, "", f, READ_MS); if (good === null && pairLive(r)) sayPhrase(f, ""); return good; }, async () => { await askGog(); return !!gog && gog.pilots.includes(f.pilot); });
  if (good === null) return; if (good) return pairLand(); b.disabled = false; b.classList.remove("busy");
}
async function toTimers() {   // the timers in Settings
  tieSub = ""; tieSure = tieEdit = null; if (view !== "settings") { gotoSec = "pair"; location.hash = "#settings"; await pause(60); } else fromList(() => openPage("link"));
  drawTies();
}
async function pairLand() {   // the plate becomes the timer's card in Settings
  const r = ++pairRun, o = $("pair"); document.activeElement?.blur(); landing = true; await toTimers(); landing = false; if (!pairLive(r)) return;
  o.style.background = "none"; o.querySelector(".pfl").remove(); const p = o.querySelector(".plate"), box = p.getBoundingClientRect(), c = document.querySelector("#mytimers .card")?.getBoundingClientRect();
  if (c && !calm.matches) {
    p.querySelectorAll(":scope > *").forEach(e => e.animate([{opacity: 1}, {opacity: 0}], {duration: PAIR_FADE, fill: "forwards"}));
    slide(p, [{clipPath: "inset(0px 0px 0px 0px round 22px)"}, {clipPath: `inset(${c.y - box.y}px ${box.right - c.right}px ${box.bottom - c.bottom}px ${c.x - box.x}px round 14px)`}], {fill: "forwards"}); p.animate([{opacity: 1}, {opacity: 0}], {duration: PAIR_FADE, delay: PAIR_MOVE - 120, fill: "forwards"}); await pause(PAIR_MOVE + 100);
  }
  o.remove();
}
let landing = false;   // the page behind it changes, and it stays
const TIE = {
  first: () => openPair(), blink: id => { const f = tieFound().find(x => x.id === id); $("pair") ? pairBlink() : openPair(id, f?.state === "borrow" ? f.owner || "somebody" : ""); }, seek: () => { if ($("pair").from === undefined) return pairSeek(); closePair(); toTimers().then(seekTimers); },   // from the list: back to it
  add: pairAdd, no: () => pairNo(), giveup: () => $("pair") ? pairNo(true) : tieGo("giveup", ""), shut: closePair, land: pairLand,
  search: seekTimers, home: endSeek, aside: async () => { setAsideUp(null); if (await tieDo("do=aside")) { tieSub = ""; drawTies(); } }, how: id => { tieHow = tieHow === id ? "" : id; drawTies(); }, again: () => tieDo("do=add"), stop: () => tieDo("do=cancel"),
  row: id => { tieOpen = tieOpen === id ? null : id; tieEdit = null; if (tieSure?.act === "extra") tieSure = null; drawTies(); }, use: id => tieGo("use", id), take: id => tieGo("take", id), forget: id => tieGo("forget", id), damaged: () => tieGo("damaged", ""), anew: id => tieGo("anew", id), renew: tieAnew,
  later: id => { keepWrite("keepLater", ties.timers.map(t => t.id).filter(x => x === id || keptLater().includes(x)).join(), true); drawTies(); }, edit: id => { tieEdit = tieEdit === id ? null : id; ownNew = ownClub = false; if (tieSure?.act === "extra") tieSure = null; drawTies(); document.querySelector("#tieform input, #ownform input")?.focus(); },
  own: id => { const v = tieText(profile(id).name); $("pairown") ? pairOwned(v) : ownChange(v); }, ownnew: () => { ownNew = true; if ($("pairown")) return pairForm(pairOwnForm()); drawTies(); $("ownform").querySelector("input").focus(); },
  kind: id => { ownClub = id === "club"; document.querySelectorAll("[data-tie=kind]").forEach(e => e.setAttribute("aria-pressed", (e.dataset.id === "club") === ownClub)); },
  unsure: () => { tieSure = null; drawTies(); }, yes: () => { const {act, id} = tieSure; if (act === "extra") return ownDrop(); if (!direct()) return tieGo(act, id); tieSure = null; tieDo(`do=${act}`); },
  ask: act => { tieSure = {act, id: ""}; drawTies(); }, open: () => tieDo("do=open"), close: () => tieDo("do=close")};

