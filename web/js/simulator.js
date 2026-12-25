// ---------- flying a simulator ----------
// The dongle as a game controller (basestation/common/sim_mode.h): it follows the pilot's own handset, and has no radio
// left for the timer, which goes on counting by itself. So while flying() nothing here is a fault: no warnings, no voice.
const SIM_FIND_MS = 3000, SIM_BACK_MS = 15000, SIM_AWAY_MS = 20000, SIM_FLOWN_MS = 600000;
let sim = null, simBusy = false, simT = 0;   // sim: what /api/sim said; null not asked yet, false: none (older firmware, or the timer's own page)
let simAsk = "", simHere = false, simSaid = "";               // simAsk: "sure" (laps are being flown), "phrase" or "mac" (simNewToMac); simHere: asked on its page in Settings, where Start was pressed, and not in the panel; simSaid: why it did not start
let simWait = null, simGone = -Infinity;     // simWait: {at, on}, the dongle restarts to become a controller, or to be none; simGone: when it was turned off
let simWas = "", simSince = 0, simAt = 0;    // the state it is in, and since when; simAt: when it was last asked
const flying = () => !!sim?.on || !!simWait;
const simBack = () => performance.now() - simGone < SIM_BACK_MS;   // the timer is not heard at once
// The dongle's radio board has said what it runs, and that cannot follow a handset. The page's update does not have the board's firmware.
const simOld = () => !!sim?.receiver?.firmware && !sim.receiver.can_follow;
// st: how it goes, in shape as well as colour. "" an outline, "look" a broken one, "fly" filled with sticks that move, "warn" and "bad" with a mark in place of the sticks.
// What is wrong, as an icon in the handset's place: it is off, lost, has another phrase or another rate, or it is the dongle.
const SIM_MARK = {link: `<path d="M9 17H7A5 5 0 0 1 6 7.100M15 7h2a5 5 0 0 1 3.500 8.500M9 12h3M3.500 3.500l17 17"/>`, key: `<circle cx="8" cy="15.500" r="4.700"/><path d="M11.500 12 20 3.500M16 7.500l3.500 3.500"/>`,
  rate: `<path d="M4.500 19a9.500 9.500 0 1 1 15 0M12 14l4.500-5"/>`, plug: `<path d="M8.500 3v5M15.500 3v5M5.500 8h13v3.500a6.500 6.500 0 0 1-13 0zM12 18v4"/>`};
const simIcon = (st = "", mark = "") => `<span class="simi ${st}">${mark ? icon(SIM_MARK[mark], 22, 1.9)
  : `<svg width="22" height="15.200" viewBox="0 0 26 18" fill="none" stroke="currentColor" stroke-width="1.700" stroke-linejoin="round" aria-hidden="true"><path class="hs" d="M6.200 2H19.800C22.800 2 24.300 4.400 24.800 8C25.300 11.800 24.900 15.900 22.700 16C20.700 16 20.300 12.200 17 12.200H9C5.700 12.200 5.300 16 3.300 16C1.100 15.900.7 11.800 1.200 8C1.700 4.400 3.200 2 6.200 2Z"/><circle cx="8.200" cy="7.200" r="1.700" fill="currentColor" stroke="none"/><circle cx="17.800" cy="7.200" r="1.700" fill="currentColor" stroke="none"/></svg>`}</span>`;
const simNow = () => { const [, , st, , mark] = simSays(); return simIcon(st, mark); };
// The sticks: throttle, yaw, pitch and roll.
const simLive = () => `<span class="simlv ${simSays()[2]}" aria-hidden="true">${[1, 0, 3, 2].map(i => `<i style="--b:var(--s${i})"></i>`).join("")}</span>`;
// Its one button: the ring turns while a handset is looked for, and closes when one is followed.
const simBtn = () => { const on = flying(), t = on ? "Stop simulator" : "Start simulator"; return `<button class="simb ${simSays()[2] || ""}" data-sim="turn" title="${t}" aria-label="${t}" ${simWait ? "disabled" : ""}><svg class="tr rg0" width="28" height="28" viewBox="0 0 28 28" aria-hidden="true"><circle cx="14" cy="14" r="13"/></svg><svg class="rg" width="28" height="28" viewBox="0 0 28 28" aria-hidden="true"><circle cx="14" cy="14" r="13"/></svg><svg width="12" height="12" viewBox="0 0 12 12" fill="currentColor" aria-hidden="true"><path d="${on ? "M3 2h6a1 1 0 0 1 1 1v6a1 1 0 0 1-1 1H3a1 1 0 0 1-1-1V3a1 1 0 0 1 1-1z" : "M3.200 1.900v8.200a.6.6 0 0 0 .9.5l6.700-4.100a.6.6 0 0 0 0-1L4.100 1.400a.6.6 0 0 0-.9.5z"}"/></svg></button>`; };
const simTodo = () => { const [, , st, todo] = simSays(); return !todo ? "" : `<span class="do ${st}">${todo.replace("change phrase", `<button class="lnk" data-sim="phrase">$&</button>`).replace("change pilot", toSettings("sim", "$&"))}</span>`; };
async function askSim() {
  simBusy = true; simAt = performance.now();
  try {
    const s = await api("/api/sim"), was = !!sim?.on;
    if (simWait && !s.restarting && (s.on || s.refused || performance.now() - simWait.at > 1500)) { simSaid = s.refused ? simWhy(s.refused) : ""; simWait = null; }
    sim = s; if (s.on && !was) simAsk = simSaid = ""; else if (was && !s.on) { simGone = performance.now(); pokeRefresh(); if (s.refused) { simSaid = simWhy(s.refused); openPop(true); } }   // it gave up by itself
    if (simOld()) simAsk = simSaid = "";
    const now = s.on ? s.state : "off"; if (now !== simWas) { simWas = now; simSince = performance.now(); }
  } catch (e) { if (!sim && !unheard(e)) sim = false; }   // else what it said last stands
  simBusy = false; drawSim();
}
const simTold = () => { if (!sim?.on && !simBusy) askSim().then(() => { simLoop(); if (view === "settings" && !stn && !stnBusy) loadStation(); }); };   // turned on by another page
// While it is on: often enough for the sticks to be alive here, and seldom once the game is in front of the page.
async function simLoop() {
  clearTimeout(simT); if (!flying()) return;
  if (!simBusy) await askSim();
  if (simWait && performance.now() - simWait.at > SIM_AWAY_MS) { simWait = null; simSaid = `The dongle has not come back. ${MAC ? "Unlock the Mac, press Allow if it asks, and plug the dongle in again." : "Unplug it and plug it in again."}`; drawSim(); }
  simT = setTimeout(simLoop, document.hidden ? 1000 : !sim?.on || sim.state !== "following" || !document.hasFocus() ? 250 : 50);
}
async function simSend(form) {
  simSaid = ""; const r = await api("/api/sim", new URLSearchParams(form).toString(), AbortSignal.timeout(LOST_MS));
  if (r.restarting) simWait = {at: performance.now()};
  await askSim(); simLoop();
}
// Who flies: a pilot whose binding phrase the dongle has. "sim" when this browser has no pilots at all.
// A Mac that is locked, or has not seen the controller before, holds the whole dongle back, this page with it: said before the restart that makes it one.
const MAC = /Macintosh/.test(navigator.userAgent), simNewToMac = () => MAC && !sim?.controller;
const SIM_MAC = "Keep the Mac unlocked, and press Allow if it asks about the dongle. If this page then loses it, plug the dongle in again.";
const simPilots = () => !gog ? [] : gog.pilots.some(profile) ? gog.pilots.filter(profile) : gog.pilots.filter(x => x === "sim");
const simPilot = () => { const all = simPilots(); return all.includes(prefs.simPilot) ? prefs.simPilot : all[0]; };
const flownJust = () => online() && stoppedAt() == null && passes.at(-1)?.boot === boot() && timerNow() - passes.at(-1).ms < SIM_FLOWN_MS;
async function simOn(sure, told) {
  if (gog === null) await askGog();
  simSaid = gogSaid = ""; simAsk = !sure && flownJust() ? "sure" : !simPilot() ? "phrase" : simNewToMac() && !told ? "mac" : ""; drawSim();
  if (simAsk && !simHere) openPop(true);
  if (simAsk) return document.querySelector(simAsk === "phrase" ? "#simform input" : "[data-sim=sure]")?.focus();
  await simSend({on: 1, pilot: simPilot()}).catch(simFail);
}
const simWhy = said => `${cap(said)}.`;
const simFail = e => { simSaid = simWhy(e.message); drawSim(); };
const SIM = {
  turn: el => { if (flying()) return simWait || simSend({on: 0}).catch(simFail); const here = !!el.closest("#s-sim"); if (simAsk && here === simHere) return SIM.no(); simHere = here; simOn(); },
  sure: () => simOn(true, simAsk === "mac"), no: () => { simAsk = ""; drawSim(); }, phrase: () => { simAsk = "phrase"; simHere = false; gogSaid = ""; drawSim(); openPop(true); document.querySelector("#simform input")?.focus(); },
  key: () => { simKey = !simKey; gogSaid = ""; if (!simKey) $("simkey")?.remove(); drawSimSet(); $("simkey")?.querySelector("input").focus(); },
  controller: () => simSend({controller: sim.controller ? 0 : 1}).catch(simFail)};
async function simPhrase(f) {
  const uid = uidOf(f.querySelector("input").value), pilot = f.querySelector("select")?.value || simPilot() || prefs.profiles[0]?.id || "sim"; if (!uid) return;
  f.querySelector(".go").disabled = true; if (!await setGog({pilot, uid}, "", f)) { f.querySelector(".go").disabled = false; return; }
  prefs.simPilot = pilot; savePrefs(); simAsk = ""; await simSend({on: 1, pilot}).catch(simFail);
}
async function simNewKey(f) {   // from Settings
  const uid = uidOf(f.querySelector("input").value), pilot = simPilot() || prefs.profiles[0]?.id || "sim"; if (!uid) return;
  f.querySelector(".go").disabled = true; if (!await setGog({pilot, uid}, "Phrase saved", f)) { f.querySelector(".go").disabled = false; return; }
  simKey = false; f.remove(); drawSimSet();
  if (sim?.on) await simSend({on: 1, pilot}).catch(simFail);
}
// Its state in a word or two, and what to do about it once it has lasted.
// [in words, more, how it goes, what the pilot is to do]. The words are on its page in Settings and in the icon's hint; the row has only what is to be done.
function simSays() {
  if (simWait) return ["The dongle restarts once", "", "look"];
  if (!sim?.on) return ["Off", simSaid, simSaid && "bad"];
  if (!reachable) return ["The dongle does not answer", "", "look"];   // it restarts, and goes on by itself
  const late = performance.now() - simSince > SIM_FIND_MS, look = ["Looking for your handset", "", "look"], replug = "Unplug the dongle and plug it in again.";
  switch (sim.state) {
  case "following": return !sim.usb && late ? ["Handset found", `The computer does not see the controller. ${replug}`, "warn", "Replug the dongle", "plug"] : ["Ready to fly", "", "fly"];
  case "nothing": return late ? ["No handset heard", "Set it to 500 Hz first, then check the binding phrase. It must be on and disarmed, with the quad off.", "warn", `Handset to 500\u00a0Hz, or change ${simPilots().length > 1 ? "pilot" : "phrase"}`, "rate"] : look;   // another rate is not heard at all, nor is another phrase, half the time
  case "unmatched": return late ? ["Handset does not match", "Disarm it, or change the phrase.", "warn", `Disarm, or change ${simPilots().length > 1 ? "pilot" : "phrase"}`, "key"] : look;
  case "other_rate": { const n = /^lora(\d+)$/.exec(sim.handset?.other_rate_name)?.[1]; return ["Set the handset to 500 Hz", n ? `It sends at ${n} Hz.` : "It sends at another packet rate.", "warn", "Handset to 500\u00a0Hz", "rate"]; }
  case "lost": return ["Handset lost", late ? "It goes on by itself when the handset is back." : "", "warn", late ? "Check the handset" : "", "link"];
  case "no_receiver": case "no_radio": if (late) return ["The dongle's radio does not answer", replug, "bad", "Replug the dongle", "plug"];
  }
  return ["Starting", "", "look"];
}
const simPick = (all, who, of) => `<label class="simwho"><select ${of} aria-label="Pilot">${all.map(([id, name]) => `<option value="${esc(id)}" ${id === who ? "selected" : ""}>${esc(name)}</option>`).join("")}</select></label>`;
// The question before it starts, or the binding phrase the first time.
function simQuestion() {
  const btns = go => `<div><button type="button" class="btn" data-sim="no">Cancel</button>${go}</div>`;
  if (simAsk === "sure") return `<div class="simq"><p><b>Laps are being flown</b>They show here when you stop.</p>${btns(`<button class="btn dark" data-sim="sure">Start</button>`)}</div>`;
  if (simAsk === "mac") return `<div class="simq"><p><b>The dongle restarts as a game controller</b>${SIM_MAC}</p>${btns(`<button class="btn dark" data-sim="sure">Start</button>`)}</div>`;
  const all = prefs.profiles, who = simPilot() || all[0]?.id;
  return `<form class="simq" id="simform" novalidate><p><b>Your binding phrase</b>The one in your ExpressLRS handset, which must be set to <strong>500 Hz</strong>. The phrase itself is not saved.</p>${all.length > 1 ? simPick(all.map(p => [p.id, p.name]), who, "") : ""}
    ${phraseBox("inp", "Binding phrase")}${phraseWhy()}${simNewToMac() ? `<p>${SIM_MAC}</p>` : ""}${btns(`<button class="btn dark go">Start</button>`)}</form>`;
}
// What waits meanwhile, and why, over each view.
const SIM_ON = "The simulator is on";   // the answer to all that waits for the timer meanwhile
const SIM_WAITS = {practice: "New laps wait for the simulator", race: "Races wait for the simulator", signal: "Signals wait for the simulator", settings: "Timer settings wait for the simulator"};
const simWaits = () => { const v = view === "timing" ? mode : view; if (v === "settings" && setPage === "sim" && !(setList && setNarrow.matches)) return "";   // its own page says it
  return `<div><svg width="20" height="20" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" aria-hidden="true"><circle cx="12" cy="12" r="9"/><path d="M10 9v6M14 9v6"/></svg>${simTodo()}<p>${SIM_WAITS[v] || SIM_WAITS.settings}</p>${simBtn()}</div>`; };
const simWord = () => simWait ? "Starting" : {following: "Flying", lost: "Lost"}[reachable && sim.state] || "Looking";
const simPage = () => !!sim || sim == null && !direct() && !document.documentElement.classList.contains("touch");   // whether it has a page in Settings: until the dongle has said, a computer has
let simDrawn = "";
function drawSim() {
  const go = $("simgo"), hid = go.hidden;
  document.documentElement.classList.toggle("simming", flying());
  go.hidden = !flying(); if (hid !== go.hidden) renderLink();
  if (flying()) { morph(go, simNow() + (simSays()[4] ? "" : simLive())); go.title = simHint(); go.setAttribute("aria-label", simHint()); }
  morph($("simbar"), flying() ? simWaits() : "");
  drawSimSec();
  if (view === "settings") { if (simPage() !== !!document.querySelector(".snav [data-goto=sim]")) renderSettings(); else drawSimSet(); }
  const now = `${flying()} ${reachable && sim?.state}`; if (now !== simDrawn) { simDrawn = now; renderLink(); if (flying() && !simAsk) leavePop();   // the notice over the page has it all, and the panel would cover it
    if (!st) ({timing: renderTiming, signal: renderSignal}[view] || renderSettings)(); else if (view === "timing") tickPractice(); }
  if (!stickRun && flying()) { stickRun = true; requestAnimationFrame(stickFrame); }
}
// Its row in the status panel, with what it asks or what is to be done under it. Alone there while it is on, and in a wide window's corner too.
const simFacts = () => { const us = sim?.on && sim.state === "following" && sim.by_rate?.slot_us; return [sim?.on && profile(sim.pilot)?.name, us && `${Math.round(1e6 / us)} Hz`, sim?.on && sim.came_back && `back after ${sim.came_back} ${sim.came_back === 1 ? "restart" : "restarts"}`].filter(Boolean).join(", "); };
const simHint = () => { const [word, more] = simSays(); return `Simulator: ${[word, more.replace(/\.$/, "") || simFacts()].filter(Boolean).join(". ")}`; };
function drawSimSec() {

  const el = $("simsec"), on = flying(), asks = simAsk && !simHere; el.hidden = !on && (!sim || simOld()); if (el.hidden) return;
  if (asks && simAsk === "phrase" && $("simform")) return;   // it is being filled in
  morph(el, asks ? simQuestion() : `<div class="pr simr"><span class="ic" ${tipped(esc(simHint()))}>${simNow()}</span>${!on ? "<span>Simulator</span>" : simTodo() || simLive()}${simBtn()}</div><p role="status">${on ? "" : esc(simSaid)}</p>`);
}
function simLeft() { if (simHere) { simHere = false; simAsk = ""; drawSimSet(); } }   // the page that it asked on is not the one shown any more
// Its page in Settings.
let simKey = false;   // the field for another phrase is open
function drawSimSet() {
  const el = $("s-sim"); if (!el) return;
  if (sim == null) return morph(el, `<h2>Simulator</h2><p>Asking the dongle…</p>`);
  if (simOld() && !flying()) return morph(el, `<h2>Simulator</h2><p>The dongle's radio needs newer firmware to fly a simulator. The update on this page does not include it yet.</p>`);
  const asks = simAsk && simHere; if (simKey && $("simkey") || asks && el.querySelector("#simform")) return;
  const all = simPilots(), who = simPilot(), name = who && profile(who)?.name, on = flying(), off = simWait ? "disabled" : "";
  morph(el, `<h2>Simulator</h2><p>Fly a simulator on this computer with your own ExpressLRS handset. The dongle is the game controller, so it cannot reach the timer meanwhile.</p>
    <div class="card">${srow(on ? simSays()[0] : "Fly", on ? simSays()[1] || esc(simFacts()) : simSaid || "Handset on at 500 Hz and disarmed, quad off.", asks ? "" : `<button class="btn ${on ? "" : "dark"}" data-sim="turn" ${off}>${on ? "Stop simulator" : "Start"}</button>`)}${asks ? simQuestion() : ""}</div>
    <div class="card">${all.length > 1 ? srow("Pilot", "Whose handset the dongle follows.", simPick(all.map(id => [id, profile(id).name]), who, "data-simwho")) : ""}
      ${srow("Binding phrase", who ? `Saved${name ? ` for ${esc(name)}` : ""}, and used for lap times in the goggles too.` : "Not set. The one in your handset.", `<button class="btn" data-sim="key" aria-expanded="${simKey}" ${off}>${simKey ? "Cancel" : who ? "Change" : "Set"}</button>`)}
      ${simKey ? `<form id="simkey" novalidate>${phraseBox("inp", "Binding phrase")}<button class="btn dark go">Save</button>${phraseWhy()}</form>` : ""}
      ${srow("Packet rate", "Set the handset to this. The dongle cannot follow another.", "<b>500 Hz</b>")}
      ${srow("Game controller", "The computer sees the dongle as one, also when nobody flies. A change restarts the dongle." + (simNewToMac() ? ` ${SIM_MAC}` : ""), `<button class="sw" role="switch" aria-checked="${!!sim?.controller}" aria-label="Game controller" data-sim="controller" ${off}></button>`)}</div>`);
}
// A button that waits for the timer is dead meanwhile, and a press on it says why.
function simDead(e) {
  const at = b => { const q = b.getBoundingClientRect(); return e.clientX >= q.left && e.clientX <= q.right && e.clientY >= q.top && e.clientY <= q.bottom; };
  if (!flying() || !e.target.closest("main") || ![...document.querySelectorAll("main :disabled,main .sigs")].some(b => b.offsetParent && at(b))) return false;
  toast(SIM_ON); return true;
}
// The sticks, as the handset's packets have them: they glide between two answers. Channels 1 to 4 are roll, pitch,
// throttle and yaw; throttle and yaw are on the left stick.
const stickAt = [0, -1, 0, 0]; let stickRun = false, stickT = 0;   // left x and y, right x and y, -1 to 1
const placeSticks = () => stickAt.forEach((v, i) => $("dock").style.setProperty(`--s${i}`, `${Math.round(50 + 50 * v)}%`));
function stickFrame(t) {
  const c = sim?.on && reachable && sim.channels, to = c ? [3, 2, 0, 1].map(i => Math.max(-1, Math.min(1, (c[i] - 991.5) / 819.5))) : [0, -1, 0, 0];
  const k = calm.matches ? 1 : 1 - Math.exp(-Math.min(100, t - stickT) / 38); stickT = t;
  to.forEach((v, i) => { stickAt[i] += (v - stickAt[i]) * k; }); placeSticks();
  if (flying() || to.some((v, i) => Math.abs(v - stickAt[i]) >= .002)) requestAnimationFrame(stickFrame); else stickRun = false;
}

