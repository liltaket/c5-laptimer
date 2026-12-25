// ---------- the timer's battery (timer.power: the same on the timer and over the gate link) ----------
const power = () => st?.timer?.power || null;
const CHARGE = {none: "Not charging", pre: "Pre-charging", fast: "Charging", done: "Charged"};
const CURRENTS = [512, 768, 1024], FULLS = [[4096, "4.10 V"], [4208, "4.20 V"]];
// Settings sent and not reported back yet, shown as if they were (over LoRa it takes a couple of seconds).
const setOn = {power: {}, saving: {}};
const heard = {power: () => power()?.settings, saving: () => st?.timer?.saving ?? hw?.saving};
const drawSet = {power: () => renderBattery(), saving: () => renderSaving()};
const setNow = about => heard[about]() ? {...heard[about](), ...setOn[about]} : null;
async function sendSet(about, v) {
  const on = setOn[about], end = () => { for (const k in v) if (on[k] === v[k]) delete on[k]; drawSet[about](); };
  Object.assign(on, v); drawSet[about]();
  try { await command(`cmd=${about}&${form(v)}`); } catch (e) { return end(); }
  watch(about, () => { const h = heard[about](); return !!h && Object.entries(v).every(([k, x]) => h[k] === x); }, end);
  drawSet[about](); if (about === "saving" && direct()) pollHw();
}
const volt2 = mv => (mv / 1000).toFixed(2) + " V";
// Off is what follows from silence after it said that it turns off on battery. A cut-off for a flat battery is not told of: then it is just not heard.
const OFF_MS = 20000; let offSaid = -Infinity;   // when it last said so: one answer without it in between does not count
const silentMs = () => (direct() ? 0 : st?.link?.age ?? 0) + (reachable ? 0 : performance.now() - gotAt);
const timerOff = (p = power()) => !!st && (reachable || direct()) && !online() && !flying() && p?.source === "battery" && silentMs() > OFF_MS && (p.turning_off || performance.now() - silentMs() - offSaid < 10000);
// Which power mode the timer is in, as far as it has said: "cable", "awake", "rest" or "off"; "" is not known, and never looks awake.
// It does not rest with a network cable in, so on battery its own page has it awake.
const powerMode = p => "up" in p ? !p.up ? "" : p.source === "poe" || p.source === "usb" ? "cable" : p.source !== "battery" ? "" : p.resting ? "rest" : p.resting === false ? "awake" : "batt"   // batt: whether it rests is not told
  : !online() ? timerOff(p) ? "off" : "" : p.source === "poe" || p.source === "usb" ? "cable" : p.source !== "battery" ? ""
  : resting() ? "rest" : direct() || st.timer.resting === false ? "awake" : "";
const modeLow = p => p.low && ["awake", "rest", "batt"].includes(powerMode(p)), modeFull = p => powerMode(p) === "cable" && p.charge === "done" && !tempHeld(p), modeFills = p => powerMode(p) === "cable" && charging(p) && !tempHeld(p);
const modeCls = p => `${powerMode(p) || "unk"}${modeLow(p) ? " low" : online() && tempHeld(p) ? " held" : modeFills(p) || modeFull(p) ? " chg" : ""}`;
// The mark of each mode, drawn round 0,0: told apart by form, not only by colour.
const MODE_MARK = {awake: `<circle class="sol" r="2.8"/><path class="mv1" d="M-5.200 5.200a7.400 7.400 0 0 1 0-10.400M5.200-5.200a7.400 7.400 0 0 1 0 10.400"/>`, rest: `<path class="sol mv2" transform="translate(0 1) scale(.86)" d="M7.600 3A8.700 8.700 0 0 1-3-7.600 8.700 8.700 0 1 0 7.600 3Z"/>`,
  cable: `<path class="sol" d="M1.600-8.500-6 1.700h5.200L-1.600 8.500 6-1.700H.8z"/>`, batt: "", full: `<path d="M-6.500.5-2 5 6.500-4.500"/>`, low: `<path d="M0-7.500V1M0 6.800v.1"/>`, off: `<path d="M0-7.500v7M-4.800-4.500a6.700 6.700 0 1 0 9.600 0"/>`, unk: `<path d="M-3.600-3.400a3.700 3.700 0 1 1 5.300 3.300C.6.6 0 1.300 0 2.400M0 7v.1"/>`};
// The open ring: as full as the battery, the per cent in it and the mark in the opening. While it charges a gap runs along it; not known, it is broken.
const RING_R = 18, RING_C = 2 * Math.PI * RING_R, RING_LEN = RING_C * .74;
function modeRing(p) {
  const m = powerMode(p) || "unk", n = battShown(p) ? Math.max(0, Math.min(100, p.bat_pct)) : null, k = modeFull(p) ? "full" : modeLow(p) ? "low" : m, on = m === "unk" || m === "off" ? 0 : RING_LEN * (n ?? 0) / 100, part = RING_LEN / 13;
  const arc = (cls, dash, more = "") => `<circle class="${cls}" cx="20" cy="20" r="${RING_R}" stroke-width="3.500" stroke-dasharray="${dash}" transform="rotate(136.800 20 20)" ${more}/>`, r1 = x => +x.toFixed(2);
  return `<svg class="gg" viewBox="0 0 40 44" role="img" aria-label="${n == null ? "" : `${n} %, `}${battWords(p).word}" data-mark="${k}">${arc("bk", m === "unk" ? `${Array(13).fill(`${r1(part * .5)} ${r1(part * .5)}`).join(" ")} 0 ${r1(RING_C)}` : `${r1(RING_LEN)} ${r1(RING_C)}`)}${on ? arc("", `${r1(on)} ${r1(RING_C)}`) : ""}${modeFills(p) && n > 12 ? arc("flow", `${r1(RING_C * .06)} ${r1(RING_C)}`, `style="--to:${r1(136.8 + (on - RING_C * .06) / RING_C * 360)}deg"`) : ""}`
    + `<text x="20" y="19.500" text-anchor="middle" dominant-baseline="central" font-size="${n > 99 ? 14.500 : 17.500}">${n ?? "–"}</text><g transform="translate(20 35.400) scale(.8)" stroke-width="3.400">${MODE_MARK[k]}</g></svg>`;
}
// The battery in words: the level, what it is doing, and that in one word for the status button.
function battWords(p) {
  const src = SOURCE[p.source] || "outside power";
  const head = battShown(p) ? `${p.bat_pct}%` : "Full, or not fitted";
  const m = powerMode(p), doing = m === "off" ? "Turned off. Plugging in power turns it on" : p.source === "battery" ? (p.low ? "Low: it turns itself off at 3.3 V" : m === "rest" ? "Resting, on battery" : m === "awake" ? "Awake, on battery" : "On battery")
    : p.cold ? `Too cold to charge. On ${src}` : p.hot ? `Too hot to charge. On ${src}`
    : charging(p) ? `Charging from ${src}${p.charge_ma ? ` at ${(p.charge_ma / 1000).toFixed(1)} A` : ""}${p.throttled ? ", slowed: the charger is warm" : ""}` : p.charge === "done" ? `Full, on ${src}` : `Not charging, on ${src}`;
  const word = m === "off" ? "Off" : !(p.up ?? online()) ? "Last known" : p.source === "battery" ? (p.turning_off ? "Turning off" : p.low ? "Low" : m === "rest" ? "Resting" : m === "awake" ? "Awake" : "On battery") : tempHeld(p) ? (p.cold ? "Cold" : "Hot") : charging(p) ? "Charging" : modeFull(p) ? "Full" : m === "cable" ? "On cable" : "Not known";
  return {head, doing, word, more: m === "rest" ? "A video transmitter, a command, a race or power wakes it." : m === "awake" ? "It measures at full speed." : ""};
}
function renderBattery() {
  const p = power();
  if (view !== "settings" || !$("bstat")) return;
  $("s-battery").hidden = !p && (unread() || theirs() || !!inUse()?.guest) || !!tieSub;
  const ps = setNow("power"), live = online() && !!p, bare = noBatt(p);
  if (direct() && !allPages().some(([x]) => x === "power") === !!document.querySelector(".snav [data-goto=power]")) return renderSettings();   // its page is all about the battery
  if (!direct()) morph($("s-battery").querySelector("h2"), (bare ? "Power" : "Battery") + (crew() ? `<em>${esc(tieName(inUse()))}</em>` : ""));
  $("s-off").hidden = !p || bare || theirs() || !!tieSub; for (const id of ["s-power", "s-saving"]) if ($(id)) $(id).hidden = bare;
  // The ring, what the charger is doing beside it, and a line only when there is something to do or to know.
  const off = !!p && timerOff(), note = !p ? "" : p.faults ? `Charger fault: ${chargerFaults(p.faults).join("; ")}.` : off ? "Plug in power to turn it on." : !live ? "" : p.battery == null ? "On outside power a full battery and none look the same, until the timer sees one charge or run." : p.low && p.source === "battery" ? "It turns itself off at 3.3 V." : tempHeld(p) ? `Too ${p.cold ? "cold" : "hot"} to charge.` : "";
  morph($("bstat"), !p ? `<p class="faint" style="margin:0;padding:16px 18px">${!st?.timer ? flying() ? noChannelsYet() : "Waiting for the timer…" : "The timer does not report its battery (older firmware)."}</p>`
    : `${live || off ? "" : `<p class="stalenote">Values from ${heardAgo()}.</p>`}<div class="pmcard ${bare ? "bare" : ""}">${bare ? "" : `<div class="hero"><div class="pmbig pm ${modeCls(p)}">${modeRing(p)}<b>${battWords(p).word}</b></div></div>`}
      <div class="facts">${fact(bare ? "Runs on" : "Power", p.source ? SOURCE[p.source] || p.source : "Unknown", "")}
        ${p.bat_mv != null ? fact("Battery", volt2(p.bat_mv), "") : ""}
        ${bare ? "" : fact("Charger", CHARGE[p.charge] || "Unknown", p.faults ? "bad" : "", p.faults ? "fault" : p.charge_ma ? `${p.charge_ma} mA` : "")}
        ${p.temp_c != null ? fact("Inside the timer", `${p.temp_c.toFixed(1)} °C`, !bare && (p.cold || p.hot) ? "warn" : "", bare ? "" : p.cold ? "too cold to charge" : p.hot ? "too hot to charge" : p.throttled ? "the charger is warm" : "") : ""}
        ${expert() && !bare && p.poe_mv != null ? fact("System rail", volts(p.sys_mv), "", `PoE ${volts(p.poe_mv)}, USB ${volts(p.vbus_mv)}`) : ""}</div>${note ? `<p class="pmnote">${note}</p>` : ""}</div>`);
  $("bstat").classList.toggle("stale", !!p && !live && !off); seeDay();
  const chg = document.querySelector("[data-pwr=charge]");
  if (chg) { chg.setAttribute("aria-checked", !!ps?.charge); chg.hidden = !ps; chg.disabled = !live; }
  document.querySelectorAll("[data-ma],[data-full]").forEach(b => b.disabled = !live || !ps);
  if (ps) { segKnob("maseg", `[data-ma="${ps.max_ma}"]`); segKnob("fullseg", `[data-full="${ps.full_mv}"]`); }
  $("manote").textContent = ps && !CURRENTS.includes(ps.max_ma) ? `Now ${ps.max_ma} mA, set elsewhere.` : "Lower is gentler on the cells.";
  $("fullnote").textContent = ps && !FULLS.some(([v]) => v === ps.full_mv) ? `Now ${volt2(ps.full_mv)}, set elsewhere.` : "4.10 V: a little less time, a longer battery life.";
  sayWay("pwsending", "power");
  const offBtn = document.querySelector("[data-act=poweroff]"), onBatt = live && p.source === "battery" && !p.turning_off;
  if (offBtn) offBtn.disabled = !onBatt;
  setText($("s-off").querySelector("b"), crew() ? `Turn off ${tieName(inUse())}` : "Turn off the timer");
  $("offnote").textContent = p?.turning_off ? "Turning off: the timer goes dark in 10–15 s." : p?.source === "battery" ? "Plugging in power turns it on again." : "Only on battery: it stays on while power is plugged in.";
  if (!onBatt) $("offconfirm").hidden = true;
}
// A value none of the buttons has (set by another page or an older one) leaves them all unpressed.
function segKnob(id, sel) {
  if (document.querySelector(`#${id} ${sel}`)) return placeKnob(id, sel);
  $(id).querySelector("i").style.width = "0px"; $(id).querySelectorAll("button").forEach(b => b.setAttribute("aria-pressed", "false"));
}

