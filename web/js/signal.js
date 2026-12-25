// ---------- signal (5.8 GHz) ----------
const DB = 64;                       // LapRF signal units per dB
const HIST_MS = 30000;
const noHist = () => Array.from({length: 8}, () => []);
let hist = noHist();   // [{at, v}] per seat, performance.now() times
function record() {
  const L = st?.timer?.levels; if (!L) return;
  const at = performance.now();
  L.forEach((v, i) => { const h = hist[i]; if (!st.slots?.[i]?.on) return void (h.length = 0); h.push({at, v}); while (h.length && at - h[0].at > HIST_MS) h.shift(); });
}
// The level with nothing flying through: the low tenth of the last 30 s.
function roomLevel(i, least = 20) {
  const h = hist[i]; if (h.length < least) return null;
  const v = h.map(x => x.v).sort((a, b) => a - b); return v[Math.floor(v.length / 10)];
}
// The highest of this seat's last three passes in the last five minutes.
function passPeak(i) {
  const mine = passesFrom(timerNow() - 300000).filter(p => p.seat === i && p.peak).slice(-3);
  return mine.length ? Math.max(...mine.map(p => p.peak)) : null;
}
const dB = x => `${(x / DB).toFixed(1)} dB`;
// Levels as the page says them: dB over the channel's quiet level, the same on Signal and in Settings.
const overDb = (v, floor) => v == null || floor == null ? "–" : `${v < floor ? "−" : "+"}${dB(Math.abs(v - floor))}`;
const floorOf = i => st.detect?.seats[i].floor ?? roomLevel(i), peakOf = i => st.detect?.seats[i].peak ?? passPeak(i);
// How the timer finds passes, one mode for every channel. Older firmware has only the level set by hand.
const MODES = {manual: ["Manual", "You set the trigger level."], auto: ["Auto (beta)", "Nothing to set. It learns from each pilot's first passes."], tuned: ["Auto with tuning", "One fly-through first, then adjust."]};
const detMode = () => st.detect?.mode ?? "manual";
const byHand = () => detMode() === "manual";   // else the timer sets each level
const trigOf = i => byHand() ? sigEdit[i] ?? st.slots[i].t : st.detect.seats[i].enter;   // null: not learned yet
// The quiet level to go by for a level set by hand: a drone beside the timer when it started can hold the timer's own far too high.
const quietOf = i => Math.min(st.detect?.seats[i].floor ?? Infinity, roomLevel(i, 1) ?? Infinity);
// A pass set to end below the noise never ends, so no lap is counted. t: the trigger, also one on its way.
const underNoise = (i, t = trigOf(i)) => { const s = st.detect?.seats[i]; return byHand() && s?.exit != null && s.floor != null && s.exit + t - st.slots[i].t < quietOf(i); };
const quietFix = i => clampT(quietOf(i) + Math.max(6 * DB, st.slots[i].t - st.detect.seats[i].exit + 2 * DB)), UNDER_SAY = "Below the noise: no laps are counted.";
const underSeats = () => pilots().filter(p => underNoise(p.seat));
async function setLevels() {   // every channel that counts no laps, one after the other
  const seats = underSeats().map(p => p.seat); for (const i of seats) setTrigger(i, quietFix(i));
  renderDetect(); renderLink(); for (const i of seats) await sendTrigger(i);
}
const unsureSeats = () => pilots().filter(p => st.detect?.seats[p.seat].state === "unsure" && !underNoise(p.seat) && sigEdit[p.seat] == null);   // what it says is about the level it had
const UNSURE = {cls: "check", word: "Unsure"}, unsureSay = () => ({manual: "Laps may be missed or counted twice. Check the trigger.", auto: "Laps may be missed. If this stays, use Manual.", tuned: "Laps may be missed or counted twice. Try a new fly-through."})[detMode()];
// Is this trigger level good, and what to change if not.
function verdict(i, t) {
  const s = st.detect?.seats[i], v = byHand() ? levelVerdict(i, t) : {cls: "good", word: "Ready", say: ""};
  if (s?.state === "unsure" && v.fix == null) return {...UNSURE, say: unsureSay()};   // a level to change to says more
  if (byHand() || s.state === "ok") return s?.held ? {...v, say: "A weak pass was seen. It may still count."} : v;
  return s.state !== "learning" ? {cls: "wait", word: "Measuring", say: ""}
    : {cls: "wait", word: "Learning", say: s.held ? "Pass seen. It counts once the next one confirms it." : "Fly through the gate to teach it."};
}
function levelVerdict(i, t) {
  const floor = floorOf(i), pk = peakOf(i);
  if (floor == null) return {cls: "wait", word: "Measuring", say: "Measuring the quiet level…"};
  if (underNoise(i, t)) return {cls: "bad", word: "No laps", fix: quietFix(i), say: UNDER_SAY};
  if (t - floor < 2 * DB) return {cls: "bad", word: "Too low", fix: Math.round(floor + 6 * DB), say: "Too close to the quiet level: it may count passes nobody flew."};
  if (pk == null) return {cls: "wait", word: "No pass yet", say: "Fly through the gate once to check the passes."};
  if (pk - floor < 4 * DB) return {cls: "bad", word: "Faint", say: "Passes barely rise. Check the video transmitter, its antenna and its channel."};
  if (pk - t < 3 * DB) return {cls: "check", word: "Weak passes", fix: Math.round(floor + (pk - floor) * 0.55), say: "Passes barely clear the trigger, so some may be missed."};
  return {cls: "good", word: "Ready", say: ""};
}
const sigSeen = new Map();          // seat -> its last pass shown, to light the card on a new one
let sigEdit = {};                    // seat -> trigger level set here, until the timer reports it
let sigLost = {};                    // seat -> when a trigger set here was lost on the way, until it is set again
let sigAt = null;                    // of several timers, the one shown when it is not the one in use
const sigId = () => view === "signal" && sigAt !== timerId() && crew()?.some(t => t.id === sigAt) ? sigAt : null;   // whose levels these are: null for the one in use, as in Settings
let sigDrag = null;                  // {i, lo, hi}: the trigger line being dragged, on a frozen scale
const clampT = t => Math.max(0, Math.min(4096, Math.round(t)));
function setTrigger(i, t, wait) {
  const of = sigId(), key = `t${of || ""}${i}`;
  within(of, () => { sigEdit[i] = clampT(t); delete sigLost[i]; });
  if (wait != null) soon(key, wait, () => sendTrigger(i, of)); else notSoon(key);
  tickSignal();
}
// One press of a stepper, from where the line stands now.
function stepTrigger(i, by) { const t = within(sigId(), () => sigEdit[i] ?? slotsNow()[i]?.t); if (t != null) setTrigger(i, t + by, 700); }
async function sendTrigger(i, of = sigId()) {
  if (of) {
    const o = mates.get(of), slot = o?.st?.slots[i], t = o?.edit[i]; if (!slot || t == null) return;
    const why = t === slot.t ? "" : await tell(of, "seat", slotForm(i, {...slot, t}), s => s.slots[i].t === t);
    if (o.edit[i] !== t || !why && sigDrag?.i === i) return;   // moved again meanwhile
    delete o.edit[i]; if (why) { o.lost[i] = true; toast(why, {ms: 6000}); } return tickSignal();
  }
  const slot = st?.slots?.[i], t = sigEdit[i]; if (!slot || t == null) return;
  if (t === slot.t) { delete sigEdit[i]; return tickSignal(); }
  try { await command(slotForm(i, {...slot, t})); }
  catch (e) { if (sigEdit[i] === t) delete sigEdit[i]; return tickSignal(); }   // command() said why; the line goes back to the timer's level, unless it was moved again meanwhile
  watch("seat", () => sigEdit[i] !== t || st.slots?.[i].t === t, good => { if (sigEdit[i] !== t || good && sigDrag?.i === i) return; delete sigEdit[i]; if (!good) sigLost[i] = true; tickSignal(); }, [i]);
}
function renderSignal() {
  sigSeen.clear();
  const T = crew(), of = sigId();
  $("main").innerHTML = `<div class="sig">
    <div class="sig-head"><div><h1>Signal</h1><p id="sigp"></p></div>
      ${T ? "" : `<span class="sig-sum" id="sigsum"></span>`}</div>
    ${T ? `<div class="tsw" id="tsw" role="group" aria-label="Timer"></div><div id="sync"></div>` : ""}
    ${within(of, () => sigCards(T && of !== null, T && esc(tieName(tieOf(of || timerId()), true))))}</div>`;
  renderLink(); tickSignal();
}
// other: not the timer in use; name: with several timers, whose triggers these are.
function sigCards(other, name) {
  const on = !st?.slots ? [] : other ? seatsOn().map(i => seatPilot(i)) : pilots();
  return !st?.slots ? `<p class="empty">${other ? "Reading its signal…" : noChannelsYet()}</p>` : !on.length ? `<p class="empty">${other ? "No channels are on." : noChannels()}</p>`
      : `<div class="sigs">${on.map(p => `<div class="sc" data-sc="${p.seat}" style="${hue(p.seat)}">
        <div class="sc-top">${chip(p.seat, p.mhz)}${given(p) && `<b>${given(p)}</b>`}<small class="mhz t">${p.mhz} MHz</small><span class="vw wait" data-k="pill">…</span></div>
        <div class="scope" data-scope="${p.seat}"><canvas></canvas><span class="tl t" data-k="tl" role="slider" aria-label="${esc(p.name)} trigger level" tabindex="0"></span></div>
        <div class="sc-facts"><p class="sc-say" data-k="say"></p><span>Passes<b class="t" data-k="peak"></b></span><span>Margin<b class="t" data-k="clear"></b></span>
          <span class="sc-trig">${name ? `<small class="whose" data-k="whose">Trigger at <b>${name}</b></small>` : ""}<button class="btn" data-k="fix" data-fix="${p.seat}" hidden></button><span data-k="hand">${stepper(`data-tstep="${p.seat}"`, "", "trigger level, 1 dB a step")}</span></span></div>
      </div>`).join("")}</div>`;
}
// The scale of one scope: the trace, the room, the passes and the trigger, with room around them.
function scopeScale(i, t) {
  if (sigDrag?.i === i) return sigDrag;
  const vals = hist[i].map(x => x.v).concat([t, peakOf(i), floorOf(i)].filter(v => v != null));
  return {lo: Math.max(0, Math.min(...vals) - 3 * DB), hi: Math.min(4096, Math.max(...vals) + 3 * DB)};
}
// Why none of a timer's channels is ready now, [a word, its colour], or null.
const sigOut = of => flying() || resting() ? null : receiverDown() ? ["Stopped", "bad"] : online() ? null : [of ? tieLink(tieOf(of)).word || "Connecting" : noLink(), "wait"];
const cardVerdict = (i, t, out) => sigLost[i] ? {...verdict(i, t), cls: "bad", word: "Not saved", say: "The new trigger did not reach the timer. It still uses this one: set it again."} : out ? {cls: "wait", word: "", say: ""} : verdict(i, t);
// A timer in a word: whether all of its channels are ready.
function sigSum(of) {
  const S = stateOf(of); if (!S?.slots) return [of ? tieLink(tieOf(of)).word === "Connected" ? "Reading" : tieLink(tieOf(of)).word : "", "wait"];
  return within(of, () => {
    const out = sigOut(of); if (resting()) return ["Resting", "wait"]; if (out) return out;
    const all = (of ? seatsOn() : pilots().map(p => p.seat)).filter(i => st.slots[i]).map(i => cardVerdict(i, trigOf(i)).cls), good = all.filter(c => c === "good").length;
    return !all.length ? ["", ""] : good === all.length ? [good > 1 ? `All ${good} ready` : "Ready", "good"] : [`${good} of ${all.length} ready`, all.includes("bad") ? "bad" : all.includes("check") ? "check" : ""];
  });
}
function tickSignal() {
  if (view !== "signal") return;
  const of = sigId(), T = crew();
  if (!!T !== !!$("tsw") || $("tsw") && ($("tsw").dataset.of ??= `${of}`) !== `${of}`) return renderSignal();   // another timer was added, or is in use
  if (T) {
    morph($("tsw"), T.map(t => { const id = t.use ? null : t.id, [say, cls] = sigSum(id); return `<button data-sigof="${t.id}" aria-pressed="${id === of}"><span>${tieCut(t)}<small>${tieRole(t)}</small></span><em class="${cls}">${say}</em></button>`; }).join(""));
    drawSync();
  } else if (st?.slots) { const [say, cls] = sigSum(null); $("sigsum").className = `sig-sum ${cls}`; $("sigsum").textContent = say; }
  if (stateOf(of)?.slots) within(of, () => tickCards(of));
}
function tickCards(of) {
  // The canvas needs plain colours, not light-dark(): let the browser resolve them.
  const probe = $("probe") || document.body.appendChild(Object.assign(document.createElement("i"), {id: "probe", hidden: true})), had = {}, color = n => had[n] ||= (probe.style.color = `var(${n})`, getComputedStyle(probe).color);
  const auto = !byHand(), out = sigOut(of);
  for (const el of document.querySelectorAll("[data-sc]")) {
    const i = +el.dataset.sc, slot = st?.slots?.[i]; if (!slot) continue;
    if (sigEdit[i] === slot.t && sigDrag?.i !== i) delete sigEdit[i];   // the timer has it now
    const t = trigOf(i), h = hist[i], room = floorOf(i), pk = peakOf(i), v = cardVerdict(i, t, out), lvl = overDb(t, room);
    const k = n => el.querySelector(`[data-k=${n}]`);
    k("pill").className = `vw ${v.cls}`; k("pill").textContent = sigEdit[i] != null && sigDrag?.i !== i ? "Sending…" : v.word; el.dataset.v = v.cls;
    const last = passes.findLast(x => x.boot === boot() && x.seat === i)?.ms ?? null;   // a pass: the card lights in its colour
    if (sigSeen.has(i) && last !== sigSeen.get(i)) replay(el, "hit");
    sigSeen.set(i, last);
    setText(k("say"), v.say); setText(el.querySelector(".step span"), lvl);
    k("hand").hidden = auto; if (k("whose")) k("whose").hidden = auto; setText(k("peak"), pk != null ? overDb(pk, room) : "–");
    setText(k("clear"), t == null ? "–" : pk != null ? (pk > t ? dB(pk - t) : "Below it") : "No pass yet");
    const fix = k("fix"); fix.hidden = auto || v.fix == null || v.fix === t; if (v.fix != null) { setText(fix, `Set to ${overDb(v.fix, room)}`); fix.dataset.val = v.fix; }
    // the scope
    const sc = el.querySelector(".scope"), cv = sc.querySelector("canvas");
    const w = cv.clientWidth, hgt = cv.clientHeight, dpr = devicePixelRatio || 1;
    if (cv.width !== Math.round(w * dpr) || cv.height !== Math.round(hgt * dpr)) { cv.width = Math.round(w * dpr); cv.height = Math.round(hgt * dpr); }
    const {lo, hi} = scopeScale(i, t), now = performance.now();
    const x = at => w - (now - at) / HIST_MS * w, y = val => hgt - 6 - (val - lo) / Math.max(1, hi - lo) * (hgt - 12);
    sc.dataset.lo = lo; sc.dataset.hi = hi; sc.classList.toggle("edit", !auto && sigEdit[i] != null); sc.classList.toggle("auto", auto);
    k("tl").hidden = t == null; k("tl").style.top = `${y(t)}px`; k("tl").textContent = lvl; k("tl").setAttribute("aria-valuenow", t); k("tl").setAttribute("aria-valuetext", lvl); k("tl").setAttribute("aria-disabled", auto);
    const g = cv.getContext("2d"), c = el.style.getPropertyValue("--c");
    g.setTransform(dpr, 0, 0, dpr, 0, 0); g.clearRect(0, 0, w, hgt);
    const x0 = h.length ? Math.max(0, x(h[0].at)) : w;   // nothing drawn before the page started listening
    if (room != null) { g.fillStyle = color("--line-2"); g.fillRect(x0, y(room), w - x0, hgt - y(room)); }
    if (h.length > 1) {
      const line = () => { g.beginPath(); h.forEach((p, n) => n ? g.lineTo(x(p.at), y(p.v)) : g.moveTo(x(p.at), y(p.v))); }; line();
      g.lineTo(x(h.at(-1).at), hgt); g.lineTo(x(h[0].at), hgt); g.closePath();
      g.globalAlpha = .14; g.fillStyle = c; g.fill(); g.globalAlpha = 1;
      line();
      g.strokeStyle = c; g.lineWidth = 1.8; g.lineJoin = "round"; g.stroke();
    }
    if (t != null) {
      g.strokeStyle = sigEdit[i] != null ? color("--fast") : color("--ink"); g.lineWidth = 1.5;
      g.beginPath(); g.moveTo(0, Math.round(y(t)) + .5); g.lineTo(w, Math.round(y(t)) + .5); g.stroke();
    }
    for (const p of passesFrom(timerNow() - HIST_MS)) if (p.seat === i && p.peak) {
      const at = gotAt + (p.ms - st.timer.now); if (now - at >= HIST_MS || x(at) < x0) continue;
      g.beginPath(); g.arc(x(at), y(p.peak), 4.5, 0, 7); g.fillStyle = c; g.fill(); g.lineWidth = 2; g.strokeStyle = color("--bg"); g.stroke();
    }
  }
  if ($("sigp")) morph($("sigp"), resting() ? `The timer rests to save power, so the levels stand still. A video transmitter turned on at the gate wakes it.${theirs() ? "" : ` <a href="#settings" data-sec="saving">Power saving</a>`}` : `Each pilot's video signal at the gate, in dB over its quiet level. A pass counts when it rises above the line. ${auto ? `The timer sets the line.${of || theirs() ? "" : ` Change that in ${toSettings("detect", "Detection")}.`}` : "Drag the line to set the trigger."}`);
}
// Drag the trigger line: anywhere on the scope with a mouse, by its handle with a finger (so the page still scrolls).
document.addEventListener("pointerdown", e => {
  const sc = e.target.closest?.("[data-scope]"); if (!sc || (e.pointerType !== "mouse" && !e.target.closest(".tl"))) return;
  const i = +sc.dataset.scope; if (!within(sigId(), byHand)) return;
  e.preventDefault();
  sigDrag = {i, lo: +sc.dataset.lo, hi: +sc.dataset.hi, sc, id: e.pointerId}; sc.setPointerCapture(e.pointerId);
  const move = ev => { const r = sc.getBoundingClientRect(), hgt = r.height;
    setTrigger(i, sigDrag.lo + (hgt - 6 - (ev.clientY - r.top)) / (hgt - 12) * (sigDrag.hi - sigDrag.lo)); };
  move(e);
  const up = () => { sc.removeEventListener("pointermove", move); sigDrag = null; sendTrigger(i); };
  sc.addEventListener("pointermove", move); sc.addEventListener("pointerup", up, {once: true}); sc.addEventListener("pointercancel", up, {once: true});
});
document.addEventListener("keydown", e => {   // the handle as a slider: arrows move it 1 dB
  const tl = e.target.closest?.(".tl"); if (!tl || !["ArrowUp", "ArrowDown"].includes(e.key)) return;
  e.preventDefault(); const i = +tl.closest("[data-scope]").dataset.scope; if (within(sigId(), byHand)) stepTrigger(i, e.key === "ArrowUp" ? DB : -DB);
});

