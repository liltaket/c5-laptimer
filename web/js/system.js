// ---------- system (the timer's own page) ----------
let hw = null, hwAt = 0, hwErr = "", hwT = 0, hwAsked = 0, uploading = false, awaitingRestart = false;
const volts = mv => (mv / 1000).toFixed(mv >= 10000 ? 1 : 2) + " V";
const msAgo = ms => ms < 1000 ? ms + " ms ago" : (ms / 1000).toFixed(1) + " s ago";
const kb = b => (b / 1024).toFixed(1) + " KB";
const yesNo = b => b ? "yes" : "no";
const fmtDur = s => { const h = Math.floor(s / 3600), m = Math.floor(s / 60) % 60; return h ? `${h} h ${m} min` : `${m} min ${s % 60} s`; };
const SOURCE = {poe: "PoE", usb: "USB-C", battery: "Battery"};
const GNSS = {gps: "GPS", gal: "Galileo", bds: "BeiDou", qzss: "QZSS", glo: "GLONASS"};
const GPS_SETUP = {pending: "in progress", ok: "configured", rejected: "refused by the receiver", no_answer: "no answer", no_data: "no data"};
const bySystem = o => Object.entries(o).filter(([, n]) => n !== null).map(([k, n]) => `${GNSS[k] || k} ${n}`).join(", ") || "unknown";
// [label, field, format, class, text for null]
const HW = {
  power: ["Power", [["Source", "source", s => SOURCE[s] || s], ["PoE", "poe_mv", volts], ["Charger input", "vbus_mv", volts], ["System rail", "sys_mv", volts],
          ["Battery fitted", "battery", yesNo, null, "full, or not fitted: they look the same"], ["Battery", "bat_mv", volts], ["Battery charge", "bat_pct", p => p + " %"], ["Charging", "charge"],
          ["Inside the timer", "temp_c", c => c.toFixed(1) + " °C"], ["Too cold to charge", "cold", yesNo, b => b ? "warn" : ""], ["Too hot to charge", "hot", yesNo, b => b ? "warn" : ""],
          ["Charger slowed: warm", "throttled", yesNo, b => b ? "warn" : ""], ["Thermistor pin", "ts_pct", t => t.toFixed(1) + " %"],
          ["Charger faults", "faults", f => f ? "0x" + f.toString(16).toUpperCase().padStart(2, "0") : "none", f => f ? "bad" : ""], ["Battery low", "low", yesNo, b => b ? "bad" : ""]]],
  gps: ["GPS", [["Fix", "fix", yesNo, f => f ? "ok" : "warn"], ["Satellites used", "sats"], ["In view", "in_view"], ["In view by system", "in_view_by", bySystem], ["UTC", "utc"], ["Time pulses", "pps"],
        ["Last pulse", "pps_age_ms", msAgo], ["Clock error", "ppm", p => (p >= 0 ? "+" : "") + p.toFixed(2) + " ppm"], ["Last data", "nmea_age_ms", msAgo, a => a > 3000 ? "bad" : ""],
        ["Receiver setup", "setup", s => GPS_SETUP[s] || s, s => s === "ok" ? "ok" : s === "pending" ? "warn" : "bad"], ["Link", "baud", b => b ? b + " baud" : "off"],
        ["Bad sentences", "bad_sentences", String, n => n ? "warn" : ""]]],
  eth: ["Ethernet", [["Link", "speed", s => s ? s + " Mbit" : "no link", null, "no link"], ["Address", "ip"], ["Name", "name", n => n + ".local"], ["Direct cable", "direct", yesNo], ["Link drops", "link_drops", String, d => d ? "warn" : ""]]],
  lora: ["LoRa 2.4 GHz", [["Radio", "present", p => p ? "found" : "not found", p => p ? "" : "bad"], ["State", "state"], ["Frequency", "freq_mhz", f => f + " MHz"],
         ["Noise floor", "noise_dbm", d => d.toFixed(1) + " dBm"], ["Packets received", "rx_packets"], ["Packets garbled", "bad_packets"], ["Last packet", "last_rssi_dbm", d => d.toFixed(1) + " dBm"], ["Last packet SNR", "last_snr_db", d => d.toFixed(1) + " dB"],
         ["Dongle polls", "gate_polls"], ["Transmit test", "tx_enabled", b => b ? "allowed" : "not in this build"], ["Error", "error", String, () => "bad", "none"]]],
  sys: ["Firmware and memory", [["Uptime", "up_s", fmtDur], ["Free heap", "heap", kb], ["Lowest free heap", "heap_min", kb], ["Largest DMA block", "heap_dma_largest", kb],
        ["Firmware", "fw"], ["Built", "built"], ["Image", "image"], ["Running slot", "slot"], ["Last reset", "reset"], ["Signal readings", "scan_per_s", n => n + " /s"]]],
};
function renderHw() {
  const box = $("hwgrid"); if (!box) return;
  box.innerHTML = Object.entries(HW).map(([group, [title, rows]]) => {
    const off = safeMode() && (group === "gps" || group === "lora"), g = off ? null : hw?.[group];   // not started in safe mode
    return `<div class="hwc"><h3>${title}</h3><dl>${rows.map(([lbl, key, fmt, cls, nullText]) => {
      const v = g ? g[key] : null, known = v !== null && v !== undefined;
      return `<dt>${lbl}</dt><dd class="${known ? (cls ? cls(v) : "") : "unk"}">${esc(known ? (fmt ? fmt(v) : String(v)) : (off ? "off" : nullText || "unknown"))}</dd>`;
    }).join("")}</dl></div>`;
  }).join("");
  const P = hw?.power, G = hw?.gps, E = hw?.eth, R = hw?.lora;
  morph($("hwsum"), !hw ? stFact("Hardware", "unk", "Loading…") : [
    stFact("5.8 GHz receiver", receiverDown() ? "bad" : "", receiverWord(), receiverDown() ? safeMode() ? "safe mode" : esc(st.scan) : hw.sys?.scan_per_s != null ? `${hw.sys.scan_per_s} readings/s` : ""),
    stFact("Power", P?.faults || P?.low ? "bad" : P?.cold || P?.hot ? "warn" : P ? "" : "unk", P?.source ? SOURCE[P.source] || P.source : "Unknown",
      P?.faults ? "charger fault" : P?.low ? "battery low" : P?.cold ? "too cold to charge" : P?.hot ? "too hot to charge" : P?.battery && P.bat_pct != null ? `battery ${P.bat_pct} %` : ""),
    safeMode() ? stFact("GPS", "unk", "Off", "safe mode") : stFact("GPS", !G ? "unk" : G.nmea_age_ms == null || G.nmea_age_ms > 3000 ? "bad" : G.fix ? "" : "warn",
      !G ? "Unknown" : G.nmea_age_ms == null || G.nmea_age_ms > 3000 ? "Silent" : G.fix ? "Fix" : "No fix", G?.fix ? `${G.sats} satellites` : G?.in_view != null ? `${G.in_view} in view` : ""),
    stFact("Ethernet", E?.speed ? "" : E ? "warn" : "unk", E?.speed ? `${E.speed} Mbit` : E ? "No link" : "Unknown", E?.ip || ""),
    safeMode() ? stFact("LoRa 2.4 GHz", "unk", "Off", "safe mode") : stFact("LoRa 2.4 GHz", !R ? "unk" : !R.present || R.error ? "bad" : "", !R ? "Unknown" : !R.present ? "Not found" : R.error ? "Error" : "Found",
      R?.error ? esc(R.error) : R?.present ? (R.gate_polls ? "dongle heard" : "no dongle yet") : "")].join(""));
  const age = performance.now() - hwAt;
  $("hwmsg").textContent = hwErr ? `The hardware report failed (${hwErr})${hw ? `; these values are ${Math.round(age / 1000)} s old` : ""}.` : hw ? "" : "Loading the hardware report…";
  $("hwmsg").className = hwErr ? "note bad" : "";
  box.style.opacity = hwErr || age > 5000 ? .55 : "";
  $("fwnow").textContent = hw?.sys?.fw ? hw.sys.fw + (hw.sys.slot ? ` (${hw.sys.slot})` : "") : "unknown";
  $("t-lora").disabled = hw?.lora?.tx_enabled !== true;
}
async function pollHw() {
  clearTimeout(hwT);
  if (view !== "settings" || !direct()) return;
  if (!uploading && !document.hidden) {
    const asked = ++hwAsked; let got = null, err = "";
    try { got = await api("/api/hw"); } catch (e) { err = e.message; }
    if (asked !== hwAsked) return;   // asked again since: that answer is the newer one, and goes on from here
    if (got) { hw = got; hwAt = performance.now(); } hwErr = err;
    renderHw(); renderSaving();
  }
  clearTimeout(hwT); hwT = setTimeout(pollHw, 2000);
}
async function hwTest(what) {
  const msg = $("testmsg"), name = {buzzer: "Buzzer test", leds: "LED test", lora_tx: "LoRa transmit test"}[what];
  msg.className = "note"; msg.textContent = `${name}…`; $("loraconfirm").hidden = true;
  try {
    const r = await fetch("/api/hw/test", {method: "POST", headers: {"Content-Type": "application/json"}, body: JSON.stringify({what})});
    const t = await r.text(); let j = null; try { j = JSON.parse(t); } catch (e) {}
    if (!r.ok) throw new Error(j?.error || t.trim() || `HTTP ${r.status}`);
    if (j?.ok !== true) throw new Error(j?.error || "the timer did not confirm");
    msg.className = "note ok";
    msg.textContent = what === "lora_tx" ? `LoRa transmit test: ${j.sent ?? "?"} packets sent, ${j.tx_done ?? "?"} confirmed done by the radio.`
      : what === "buzzer" ? "Buzzer test sent. You should hear it now." : "LED test sent. The LEDs should flash now.";
  } catch (e) { msg.className = "note bad"; msg.textContent = `${name} failed: ${e.message}`; }
}
// Why the timer refuses an update now, or null: it restarts after one, and a round or a countdown keeps it busy.
function updateBlock() {
  const s = session().state;
  return st?.timer?.laprf?.race ? "LiveTime is running a race. Stop it there to update." : s === "waiting" ? "Auto-start is counting down to the next round. Stop it to update."
    : s !== "idle" || raceState() ? "A race is running. Stop it to update." : null;
}
async function upload() {
  const f = $("fwfile").files[0], out = $("fwmsg"), say = (t, cls = "") => { out.textContent = t; out.className = `note ${cls}`; };
  if (!f) return say("Pick firmware.bin first.", "bad");
  const busy = updateBlock(); if (busy) return say(busy, "bad");
  if (new Uint8Array(await f.slice(0, 1).arrayBuffer())[0] !== 0xE9) return say("This is not an ESP32 app image. Send firmware.bin, not the .elf or a partition file.", "bad");
  uploading = true; $("fwgo").disabled = true; $("fwprog").hidden = false; $("fwbar").value = 0;
  say(`Uploading ${(f.size / 1024).toFixed(0)} KB…`);
  const x = new XMLHttpRequest();
  x.open("POST", "/update");
  x.setRequestHeader("Content-Type", "application/octet-stream");
  x.upload.onprogress = e => { if (e.lengthComputable) { $("fwbar").value = e.loaded / e.total; $("fwpct").textContent = `${Math.round(e.loaded / e.total * 100)} %`; } };
  const done = (ok, text) => {
    uploading = false;
    if (ok) { awaitingRestart = true; say(`${text.trim()}\nWaiting for the timer to come back…`); }
    else { $("fwgo").disabled = false; $("fwprog").hidden = true; say(text, "bad"); }
  };
  x.onload = () => { const t = x.responseText || ""; x.status >= 200 && x.status < 300 && /^OK/.test(t) ? done(true, t) : done(false, `Update refused (HTTP ${x.status}): ${t.trim() || x.statusText}. The timer keeps its current firmware.`); };
  x.onerror = () => done(false, "Upload failed: the connection dropped. Check the log before trying again.");
  x.send(f);
}
// A restart asked for here: back when the timer answers with a new run.
// Over the gate link the base station goes on, so there it is the timer's boot that changes.
const RESTART_MS = () => direct() ? 30000 : 45000;
const canRestart = () => direct() || !theirs() && st?.timer?.resting != null;   // over the gate link once the timer's state is read

const startIs = () => direct() ? run : boot();
let restarting = null, restartSay = {text: "", cls: ""};   // {was, at, failed}
async function restartTimer() {
  const say = (text, cls = "") => { restartSay = {text, cls}; renderRestart(); };
  keepSession(true);
  restarting = {was: startIs(), at: performance.now(), failed: st.cmd?.failed || 0}; say("Restarting the timer…");
  try { await command("cmd=restart"); } catch (e) { restarting = null; say(`The timer did not restart: ${e.message}.`, "bad"); }
}
function checkRestart() {
  if (!restarting) return;
  const refused = (st?.cmd?.failed || 0) > restarting.failed ? lostError("restart") : "";
  if (startIs() && startIs() !== restarting.was) {
    restarting = null; hw = null;
    restartSay = safeMode() ? {text: "The timer is back, but still in safe mode. The log says why.", cls: "bad"} : {text: "The timer is back.", cls: "ok"};
    toast(restartSay.text, {ms: 5000});
  } else if (/refused/.test(refused)) {
    restarting = null; restartSay = {text: refused, cls: "bad"};
  } else if (performance.now() - restarting.at > RESTART_MS()) {   // a restart it did not confirm may still have happened: waited for until now
    restarting = null;
    restartSay = {text: direct() ? "The timer has not come back. Check its power and its cable." : refused ? `${refused} Check the link and try again.`
      : "The timer has not come back. If its start failed, LoRa stays off and it tries again after 10 minutes. With a network cable it can be reached before that.", cls: "bad"};
  } else return;
  renderRestart();
}
function renderRestart() {
  if (!$("rsmsg")) return;
  $("s-restart").hidden = !canRestart();
  $("rsmsg").textContent = restartSay.text; $("rsmsg").className = `note ${restartSay.cls}`;
  $("rsnote").textContent = racing() ? "Wait until the race is over."
    : safeMode() ? "Its last start failed; the log below says why. It tries again by itself after 10 minutes." : "It is away for a few seconds. Its settings stay.";
  $("rsgo").disabled = !!restarting || !online() || racing();
}
// The timer started again after an update: a new run.
function restarted() {
  if (!awaitingRestart) return;
  awaitingRestart = false; tmr = null; hw = null; backAt = performance.now();
  if (view === "settings") { renderSettings(); const m = $("fwmsg"); if (m) { m.textContent = "The timer is back after the update. Check the running firmware above."; m.className = "note ok"; } pollHw(); }
}

