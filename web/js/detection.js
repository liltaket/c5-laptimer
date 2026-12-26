// ---------- detection: when a pass counts (st.detect from newer firmware, else each trigger by hand) ----------
const detEdit = {};   // "sens", "drop", "3.sens"…: a value set here until the timer reports it
const detUnsent = new Set();   // the keys of detEdit still to send: kept even when the timer's last report has the same value
let detFine = false;   // detFine: its fine tuning is unfolded
const DET_STEP = {sens: DB, drop: DB / 2}, DET_RANGE = {sens: [64, 2560], drop: [16, 2048]};
const detCalibrating = () => st?.detect?.mode === "tuned" && (st.slots || []).some((x, i) => x.on && st.detect.seats[i]?.cal === "fly");
// A shared value (seat null) or a seat's own: the one set here, else the timer's.
function detVal(k, seat) {
  const D = st.detect, key = seat == null ? k : `${seat}.${k}`, have = seat == null ? D[k] : D.seats[seat][k];
  if (detEdit[key] === have && !detUnsent.has(key)) delete detEdit[key];
  return detEdit[key] ?? have;
}
function detStep(k, seat, d) {
  const [lo, hi] = DET_RANGE[k], key = seat == null ? k : `${seat}.${k}`;
  detEdit[key] = Math.min(hi, Math.max(lo, detVal(k, seat) + d * DET_STEP[k]));
  detUnsent.add(key); renderDetect();
  soon("detect", 600, async () => {   // one command for the steps taken in a row
    const of = timerId();
    for (const key2 of [...detUnsent]) {
      const [a, b] = key2.split("."), v = detEdit[key2];
      detUnsent.delete(key2);
      await sendDet(b ? `cmd=detect&seat=${a}&${b}=${v}` : `cmd=detect&${a}=${v}`, key2, v, of);
    }
  });
}
async function sendDet(body, key, v, of) {
  const end = () => { if (detEdit[key] === v && !detUnsent.has(key)) delete detEdit[key]; renderDetect(); }, [a, b] = key.split(".");
  try { await command(body, null, of); } catch (e) { return end(); }
  watch("detect", () => detEdit[key] !== v || (b ? st.detect?.seats[a][b] : st.detect?.[a]) === v, end);
}
function detFlip(k, seat, on) {   // a switch: sent at once, and shown as set until the timer reports it
  const key = seat == null ? k : `${seat}.${k}`; detEdit[key] = on; renderDetect();
  sendDet(`cmd=detect${seat == null ? "" : `&seat=${seat}`}&${k}=${on ? 1 : 0}`, key, on);
}
function calibrate(seats, step) {   // "all" or a list of seats
  const was = JSON.stringify(st.detect?.seats.map(s => [s.cal, s.cal_at]));
  (async () => { for (const s of [].concat(seats)) await command(`cmd=calibrate&seat=${s}&step=${step}`); })().then(() => {
    watch("detect", () => step === "cancel" ? !detCalibrating() : JSON.stringify(st.detect?.seats.map(s => [s.cal, s.cal_at])) !== was, () => renderDetect()); renderDetect();
  }).catch(() => {});
}
const WEAK_FLY = 15 * DB;   // a fly-through whose top is less than this over the quiet level was far from the timer
const CAL_WORD = {fly: "Waiting", done: "Done", failed: "No pass"};
function renderDetect() {
  const box = $("detbox"); if (!box) return;
  if (!st?.slots) return morph(box, `<p class="empty">${noChannelsYet()}</p>`);
  const D = st.detect, on = pilots();
  if (D === null) return morph(box, `<p class="empty">Asking the timer…</p>`);
  const ago = ms => { const m = Math.round((timerNow() - ms) / 60000); return m < 1 ? "just now" : m < 90 ? `${m} min ago` : `${Math.round(m / 60)} h ago`; };
  // One scale for every channel, so their quiet levels, triggers and passes compare at a glance.
  const vals = on.flatMap(p => [floorOf(p.seat), trigOf(p.seat), peakOf(p.seat)]).filter(v => v != null);
  const lo = vals.length ? Math.min(...vals) - 3 * DB : 0, hi = vals.length ? Math.max(...vals) + 2 * DB : 4096;
  const pos = v => `${(100 * Math.min(1, Math.max(0, (v - lo) / Math.max(1, hi - lo)))).toFixed(1)}%`;
  const M = D ? detVal("mode") : "manual", tuned = M === "tuned", cal = detCalibrating(), calSeats = D && tuned ? on.filter(p => D.seats[p.seat].cal !== "idle") : [];   // M: as chosen here, also before the timer has it
  const nOwn = tuned ? on.filter(p => D.seats[p.seat].own).length : 0;
  const lastCal = D ? Math.max(0, ...on.map(p => D.seats[p.seat].cal_at || 0)) : 0;
  const held = racing(), out = !online(), noCal = cal || held || out || D?.mode !== "tuned" ? "disabled" : "";   // new triggers in the middle of a round would change who is counted
  const missed = calSeats.some(p => D.seats[p.seat].cal === "failed");
  const steps = !cal && !missed ? "" : `<div class="calib"><b>Fly through the gate once</b><p>${cal ? "Each pilot, within three minutes, at race speed and height." : "Nobody was seen on some channels."}</p>
      <div class="calseats">${calSeats.map(p => { const c = D.seats[p.seat].cal; return `<span class="${c}" style="${hue(p.seat)}"><i></i>${esc(p.name)}<em>${CAL_WORD[c]}</em></span>`; }).join("")}</div>
      <div class="btns">${cal ? `<button class="btn" data-act="calcancel">Cancel</button>` : `<button class="btn" data-act="calfly" ${noCal}>Try those again</button>`}</div></div>`;
  const modes = !D ? "" : `<div class="card" role="group" aria-label="Pass detection">${Object.entries(MODES).map(([k, [name, note]]) =>
    `<button class="srow pick" data-detmode="${k}" aria-pressed="${M === k}" ${held || out ? "disabled" : ""}><span><b>${name}</b><small>${note}</small></span><i></i></button>`).join("")}</div>${held ? `<p class="note">Change this when the race is over.</p>` : ""}`;
  const calRow = !tuned ? "" : `<div class="card">${steps || srow("Fly-through", held ? "Wait until the race is over." : lastCal ? `Last done ${ago(lastCal)}. Don't carry a drone close to the timer now: it can count as a pass.` : "Each pilot flies through the gate once, so the timer knows their signal at once.", `<button class="btn dark" data-act="calall" ${on.length && !noCal ? "" : "disabled"}>Start</button>`)}
    ${srow("Follow the passes", "Keeps up when a pilot flies higher or a battery runs down.", sw(detVal("adapt"), `data-det="adapt" ${out ? "disabled" : ""}`, "Follow the passes"))}</div>`;
  const fine = !D || M === "auto" ? "" : `<details class="deep" id="detfine" ${detFine ? "open" : ""}><summary>Fine tuning</summary><div class="card" style="margin-top:8px">
    ${tuned ? srow("Weakest pass", "How far under a pilot's usual pass one still counts. More catches wide and high passes, but also flying near the gate.", stepper('data-dstep="sens"', dB(detVal("sens")), "weakest pass"))
      : srow("Pass end", "How far the signal must fall before the next pass can start. More counts a wobbling signal as one pass.", stepper('data-dstep="drop"', dB(detVal("drop")), "pass end"))}</div></details>`;
  const list = !on.length ? `<p class="empty">${noChannels()}</p>` : `<div class="dets ${M}"><div class="dets-head"><b>Channels</b>
      ${nOwn ? `<button class="btn" data-act="shareall">Share all again</button>` : `<small>${M === "manual" ? "Set by hand, 1 dB a step" : ""}</small>`}</div>
    ${on.map(p => { const i = p.seat, ds = D?.seats[i], fl = floorOf(i), pk = peakOf(i), t = trigOf(i), own = tuned && ds.own, v = verdict(i, t), word = ds?.held && ds.state === "learning" ? "One more pass" : v.word;
      return `<div class="det ${own ? "hasown" : ""}" style="${hue(p.seat)}">
        <span class="who">${chip(p.seat, p.mhz)}<b>${given(p) || `${p.mhz} MHz`}</b></span>
        <span class="meter" aria-hidden="true">${fl != null ? `<i class="fl" style="width:${pos(fl)}"></i>` : ""}${t != null ? `<i class="en" style="left:${pos(t)}"></i>` : ""}${pk != null ? `<i class="pk" style="left:${pos(pk)}"></i>` : ""}</span>
        ${M !== "manual" ? `<span class="vw ${v.cls}">${D.mode === M ? word : "…"}</span>` : `<span class="nums t"><span>Passes<b>${overDb(pk, fl)}</b></span></span>
        <span class="acts">${stepper(`data-tstep="${i}"`, overDb(t, fl), "trigger level, 1 dB a step")}</span>`}
        ${tuned ? `<span class="acts"><label class="owntog">Own ${sw(detVal("own", i), `data-own="${i}"`, `${esc(p.name)}: own settings`)}</label></span>` : ""}
        ${tuned && D.mode === M && !held && ds.cal === "done" && ds.peak != null && ds.floor != null && ds.peak - ds.floor < WEAK_FLY ? `<p class="unsure">Weak fly-through. Fly closer and tune again.</p>` : M === "manual" && underNoise(i) ? `<p class="unsure bad">${UNDER_SAY} <button class="lnk" data-fix="${i}" data-val="${quietFix(i)}">Set to ${overDb(quietFix(i), fl)}</button></p>` : ds?.state === "unsure" ? `<p class="unsure">${unsureSay()}</p>` : ""}</div>
        ${own ? `<div class="detown"><span>Weakest pass ${stepper(`data-dstep="sens" data-dseat="${i}"`, dB(detVal("sens", i)), "weakest pass")}</span>
          <button class="btn" data-calseat="${i}" ${noCal}>New fly-through</button></div>` : ""}`; }).join("")}</div>`;
  const rules = !D ? `<p class="note">Newer timer firmware can also find the passes by itself.</p>` : M === "manual" ? "" : `<p class="note">Trigger levels, also LiveTime's, are not used.${tuned ? " A channel moved to another frequency needs a new fly-through." : ""}</p>`;
  const way = onWay.some(w => w.about === "detect") && !direct() ? `<p class="note">${esc(waitSay("detect") || "Sending to the timer…")}</p>` : lostLine("detect") || lostLine("seat");
  morph(box, `${modes}${way}${calRow}${list}${rules}${fine}`);
}
// What a round or a countdown locks in Settings: the race fields, and an update of the timer.
function renderRaceLocks() {
  const off = busyState(session().state);
  document.querySelectorAll("[data-rfmt]").forEach(e => e.disabled = off);
  if ($("racelock")) $("racelock").hidden = !off;
  if ($("racelost")) $("racelost").textContent = lostSay("race");
  renderUpdate();
}
const ownLamps = l => alike(l.pilot?.map(c => c.toUpperCase()), LAMPS);   // the timer flashes this page's colours
function timerSections() {
  const l = tmr?.leds;
  return `<section class="sec xp" id="s-timer"><h2>Network</h2>
      ${!tmr ? `<p class="empty">Asking the timer…</p>` : `
      <div class="card">${srow("Network name", `The timer answers at <b class="t">${esc(tmr.name)}.local</b> on the network.`, `<span class="btns"><span class="inp"><input id="tname" value="${esc(tmr.name)}" maxlength="32" style="width:150px;text-align:left" aria-label="Network name"></span><button class="btn" data-act="savename">Save</button></span>`)}
</div>`}</section>
    <section class="sec xp" id="s-leds"><h2>LEDs and sound</h2><p>The timer flashes the channel's colour on a pass. Saved on the timer at once.</p>
      ${!l ? `<p class="empty">Asking the timer…</p>` : `
      <div class="card">${srow("Brightness", null, `<span class="btns"><input type="range" min="0" max="100" value="${l.brightness}" id="lbr" aria-label="Brightness"><span class="t" id="lbrv" style="width:44px;text-align:right">${l.brightness} %</span></span>`)}
      ${srow("Idle colour", null, `<input type="color" id="lidle" value="${l.idle}" aria-label="Idle colour">`)}
      ${srow("Beep on a pass", "The timer's own buzzer.", sw(l.beep, 'data-act="beep"', "Beep on a pass"))}
      <div class="btns pad"><button class="btn" data-act="testleds">Test flash</button><button class="btn" data-act="lamps" ${ownLamps(l) ? "hidden" : ""}>Use this page's colours</button></div></div>`}</section>`;
}
function restartSection() {   // hidden until the timer is known to take the command
  return `<section class="sec" id="s-restart" hidden><h2>Restart</h2>
      <div class="card">${srow("Restart the timer", "", `<button class="btn" data-act="restart" id="rsgo">Restart…</button>`, "rsnote")}</div>
      <div class="confirm" id="rsconfirm" hidden><p><b>Restart the timer?</b> The passes and rounds in its memory are lost. This browser keeps the finished rounds it has seen.</p>
        <div class="btns"><button class="btn dark" data-act="restartyes">Restart</button><button class="btn" data-act="restartno">Cancel</button></div></div>
      <p class="note" id="rsmsg" role="status"></p></section>`;
}
function systemSection() {
  return `<section class="sec" id="s-system"><h2>System</h2><p data-clock>${clockText()}</p><p id="hwmsg">Loading the hardware report…</p>
      <div class="card"><div class="facts" id="hwsum"></div></div>
      <div class="hwgrid" id="hwgrid" style="margin-top:14px"></div>
    </section>
    ${restartSection()}
    <section class="sec" id="s-tests"><h2>Hardware tests</h2>
      <div class="card"><div class="btns pad"><button class="btn" data-test="buzzer">Sound buzzer</button><button class="btn" data-test="leds">Flash LEDs</button><button class="btn" data-act="loraask" id="t-lora">LoRa transmit test…</button></div></div>
      <div class="confirm" id="loraconfirm" hidden><p><b>Transmit 5 LoRa packets at 2.4 GHz, −18 dBm?</b> Only where 2.4 GHz transmissions are allowed.</p>
        <div class="btns"><button class="btn dark" data-test="lora_tx">Transmit 5 packets</button><button class="btn" data-act="lorano">Cancel</button></div></div>
      <p class="note" id="testmsg" role="status"></p></section>
    <section class="sec" id="s-fw"><h2>Firmware update</h2>
      <p>Pick <b>firmware.bin</b> (not the .elf). The timer restarts when it is written and keeps the new firmware only if it gets back on the network. Running now: <b id="fwnow">unknown</b>.</p>
      <div class="card"><div class="btns pad"><input type="file" id="fwfile" accept=".bin,application/octet-stream"><button class="btn dark" data-act="upload" id="fwgo">Upload and restart</button></div>
      <div class="btns pad" id="fwprog" hidden><progress id="fwbar" max="1" value="0"></progress><span class="t" id="fwpct"></span></div></div>
      <p class="note" id="fwmsg" role="status"></p></section>
    <section class="sec" id="s-diag"><h2>Diagnostics</h2>
      <div class="links"><a href="/status">Status page</a><a href="/log">Log</a><a href="/update">Plain update page</a></div>
      <p class="note">LapRF for LiveTime on TCP port 5403.</p></section>`;
}
