// ---------- music ----------
// What Spotify plays, in the corner above the status button, or in the status panel where the screen is narrow. And the music
// a little softer while a race is started: from Start until the tone has sounded. Never for a lap.
const MUS_WHEN = {start: true, how: "lower", by: 30, fade: "soft", early: false};
const musSet = {on: spotIn(), ...MUS_WHEN, ...keepJson("c5spot.set", {})};
const musSave = () => spot.set("set", JSON.stringify(musSet));
const musReady = () => musSet.on && spotIn();

// The player. One thing at a time: Spotify does not promise the order of commands. What was pressed shows at once, and until
// Spotify's state agrees an older answer does not draw over it.
let musNow = null, musLast = null, musPending = 0, musLine = Promise.resolve();
const musQueue = job => { const p = musLine.then(job); musLine = p.catch(() => {}); return p; };
const musRead = async () => musLast = await spotApi("GET", "?additional_types=track,episode");
function musShow(s) { if (!musPending) { musNow = s && structuredClone(s); drawMusic(); } }
function musPress(method, path, seen, guess) {
  if (guess && musNow) { guess(musNow); drawMusic(); }
  musPending++;
  return musQueue(async () => {
    try {
      const was = musLast; await spotApi(method, path);
      for (let i = 0; i < 8; i++) { if (i) await LATER(200); if (seen(await musRead(), was)) break; }
      musFail("");
    } catch (e) { musFail(e.message); await musRead().catch(() => {}); throw e; }
    finally { musPending--; musShow(musLast); }
  });
}
const musNear = (a, b) => a != null && Math.abs(a - b) <= 3;   // some speakers round the volume
const musPause = () => musPress("PUT", "/pause", s => s && !s.is_playing, s => { s.is_playing = false; });
const musPlay = () => musPress("PUT", "/play", s => s?.is_playing, s => { s.is_playing = true; });
const musSkip = path => musPress("POST", path, (s, was) => s && (s.item?.uri !== was?.item?.uri || s.progress_ms < was?.progress_ms));
// A key held down on the slider gives a value a moment: only the last one is sent. Whoever turns it has the say: nothing is put back after that.
let musWant, musAsking = null, musSliding = false;
function musVolume(v) {
  musDuck = null; musKeep(); musWant = v;
  return musAsking ??= LATER(200).then(() => { const to = musWant; musAsking = null; return musPress("PUT", `/volume?volume_percent=${to}`, s => musNear(s?.device?.volume_percent, to) && !!(s.device.volume_percent = to), s => { s.device.volume_percent = to; }); });
}

// ---------- softer at a race start ----------
// A slide down and one back up, twice as long, in small steps, also when Spotify answers slowly. Only what we changed is put back, and only if nobody has touched it since.
const MUS_FADES = {quick: 600, soft: 1200, slow: 2500}, MUS_STEP_MS = 300;
const MUS_TAIL_MS = 1500;      // after the start: the tone has sounded
const MUS_LEAD_MS = 4000, MUS_CALL_MS = 11000;   // before auto-start stages a round: its call, and the one ten seconds before
const MUS_MOST_MS = 30000;     // never held longer, whatever the race does
let musDuck = null;            // {down, there, tired} and {id, from, to, at, sent} or {paused}
let musDucking = null, musWas = false, musSince = 0, musTryTo = 0;
const MUS_TAB = keepRead("musTab", true) || TAB; keepWrite("musTab", MUS_TAB, true);   // the same after a reload
// Kept from the first moment, so that another tab leaves it to this one: own is this load of the page.
const musKept = () => JSON.parse(spot.get("duck") || "null");
function musKeep() { if (musDuck) spot.set("duck", JSON.stringify({...musDuck, tab: MUS_TAB, own: TAB, t: Date.now()})); else if (musKept()?.own === TAB) spot.del("duck"); }
// Whether a start is on now, from what the page knows of the race.
function musStarting() {
  if (mode !== "race" || !st) return false;
  if (startWait || raceSent?.act === "start") return true;
  const S = session(), cur = S.rounds.at(-1), now = timerNow();
  if (S.state === "waiting") return S.next != null && S.next - now < (musSet.early ? MUS_CALL_MS : MUS_LEAD_MS) && S.next - now > -MUS_LEAD_MS;
  if (raceSent) return false;   // on its way to be stopped
  return S.state === "staged" || S.state === "running" && now < cur?.start + MUS_TAIL_MS;
}
function tendMusic() {
  if (!spotIn() || !musSet.on && !musDuck) return;   // turned off meanwhile: put back first
  const now = performance.now(), start = musSet.on && musSet.start && musStarting() && (!!musDuck || !elsewhere()), due = now < musTryTo || start;   // one tab does it: the one that speaks
  if (due && !musWas) musSince = now;
  const down = due && now - musSince < MUS_MOST_MS;
  if (down && !musWas) {
    const was = musKept(), mine = !was || was.tab === MUS_TAB || Date.now() - was.t > MUS_MOST_MS;   // not mine: another tab does it
    if (musDuck) Object.assign(musDuck, {down: true, there: false}); else if (mine) { musDuck = {...was, down: true, there: false, tired: false}; musKeep(); }   // was: down already when the page was loaded again
  } else if (!down && musDuck?.down) musDuck.down = musDuck.there = false;
  else if (!due && !musDuck) {   // a page that was closed or loaded again meanwhile left it down
    const left = musKept();
    if (left && (left.tab === MUS_TAB || Date.now() - left.t > MUS_MOST_MS)) { if (left.sent == null && !left.paused) spot.del("duck"); else { musDuck = {...left, down: false, there: false, tired: false}; musKeep(); } }
  }
  musWas = down;
  if (musDuck && !musDuck.tired && !(musDuck.down && musDuck.there)) musRide();
}
const musRide = () => musDucking ??= musRiding(musDuck).finally(() => musDucking = null);
async function musRiding(d) {
  if (!d) return;
  try {
    if (d.sent == null && !d.paused && !await musBegin(d)) { if (musDuck === d) { musDuck = null; musKeep(); } return; }
    if (d.paused) {
      if (d.down) { d.there = true; return; }
      const s = await musQueue(musRead); musDuck = null; musKeep(); if (s && !s.is_playing) await musPlay(); return;
    }
    let looked = false, was = performance.now() - MUS_STEP_MS;
    while (musDuck === d) {
      if (d.down) looked = false;
      else if (!looked) {
        looked = true; let s = null, same = false;
        for (let i = 0; i < 6 && !same; i++) { if (i) await LATER(200); s = await musQueue(musRead); same = s?.device?.id === d.id && musNear(s.device.volume_percent, d.sent); }
        if (!same) { if (musDuck === d) { musDuck = null; musKeep(); } return musShow(s); }   // turned by somebody, or played somewhere else
        was = performance.now() - MUS_STEP_MS; continue;
      }
      const t = performance.now(), goal = d.down ? d.to : d.from, step = Math.abs(d.from - d.to) * Math.min(t - was, 2 * MUS_STEP_MS) / ((MUS_FADES[musSet.fade] ?? MUS_FADES.soft) * (d.down ? 1 : 2)); was = t;
      d.at = d.at < goal ? Math.min(goal, d.at + step) : Math.max(goal, d.at - step);
      const v = Math.round(d.at);
      if (v !== d.sent) { await musQueue(() => musDuck === d ? spotApi("PUT", `/volume?volume_percent=${v}`) : null); if (musDuck !== d) return; d.sent = v; musKeep(); if (musNow?.device) { musNow.device.volume_percent = v; drawMusic(); } }
      if (d.at === goal && goal === (d.down ? d.to : d.from)) { if (d.down) { d.there = true; return; } musDuck = null; musKeep(); musFail(""); return; }
      await LATER(Math.max(0, MUS_STEP_MS - (performance.now() - t)));
    }
  } catch (e) {
    if (musDuck === d && d.sent == null && !d.paused) { musDuck = null; musKeep(); }
    musFail(d.sent != null && !d.down ? `The music is still turned down. ${e.message}` : e.message); d.tired = true;   // tried again after the next look that is answered
  }
}
// What there is to turn down. False: nothing plays, so nothing is done.
async function musBegin(d) {
  const mine = () => musKept()?.own === TAB;   // two tabs may have begun at the same moment: the last to say so goes on
  if (musSet.how === "pause") {
    await LATER(30); if (!mine()) return false;
    if (!musLast?.is_playing && !(await musQueue(musRead))?.is_playing) return false;   // normally known already, so that no time is lost
    try { await musPause(); } catch (e) { if (e.status === 403 && musLast && !musLast.is_playing) { musFail(""); return false; } throw e; }   // somebody paused it first
    if (musDuck === d) { d.paused = true; musKeep(); } return true;
  }
  const s = await musQueue(musRead), v = s?.device?.volume_percent; if (!s?.is_playing || !mine()) return false;
  if (!s.device.supports_volume || v == null) throw Error("The volume of this speaker cannot be changed from here.");
  Object.assign(d, {id: s.device.id, from: v, to: Math.round(v * (1 - musSet.by / 100)), at: v, sent: v}); return true;
}
async function musTry() {
  if (performance.now() < musTryTo) return;
  if (!(await musQueue(musRead).catch(e => { musFail(e.message); }))?.is_playing) return musSays || toast("Play something in Spotify first");
  musTryTo = performance.now() + 4000; tendMusic(); drawMusicSet(); setTimeout(drawMusicSet, 4050);
}

// ---------- drawing it ----------
const MUS = {play: `<svg viewBox="0 0 24 24"><path d="M7 4l13 8-13 8z"/></svg>`, pause: `<svg viewBox="0 0 24 24"><path d="M6 5h4v14H6zM14 5h4v14h-4z"/></svg>`};
let musSays = "", musSaidAt = 0;
function musFail(text) { if (text) musSaidAt = performance.now(); if (text !== musSays) { musSays = text; drawMusic(); drawMusicSet(); } }
// Beside the sidebar's status button on a computer. A narrower screen has no corner to spare: there it is in the panel that the button opens.
function placeMusic() { const box = $("music"); if (docked.matches) $("dock").before(box); else $("popbox").insertBefore(box, $("simsec")); }
docked.addEventListener("change", placeMusic);
function drawMusic() {
  const box = $("music"), s = musNow, item = s?.item, can = s?.actions?.disallows || {}; box.hidden = !musReady(); if (box.hidden) return;
  box.classList.toggle("none", !item); $("musvol").hidden = !item || !s.device?.supports_volume;
  $("mussay").hidden = !!item && !musSays; setText($("mussay"), musSays || (item ? "" : "Play something in Spotify."));
  $("musagain").hidden = !spot.get("quota");
  const url = item?.external_urls?.spotify, to = /^https:/.test(url) ? url : "https://open.spotify.com"; $("musmark").href = to;
  if (!item) return;
  const images = item.album?.images || item.images || [], art = images.at(-1)?.url;
  if (art) { if ($("musart").src !== art) $("musart").src = art; } else $("musart").removeAttribute("src");
  setText($("mustitle"), item.name); $("mustitle").title = item.name; $("mustitle").href = to;
  setText($("muswho"), item.artists ? item.artists.map(a => a.name).join(", ") : item.show?.name || "");
  const is = s.is_playing ? "pause" : "play"; if ($("musplay").dataset.is !== is) { $("musplay").dataset.is = is; $("musplay").innerHTML = MUS[is]; $("musplay").setAttribute("aria-label", cap(is)); }
  $("musprev").disabled = !!can.skipping_prev; $("musnext").disabled = !!can.skipping_next;
  if (!musSliding && !musAsking) $("muslevel").value = s.device.volume_percent;
}
const musTold = () => {};   // musPress() has said what went wrong
$("muslevel").oninput = () => musSliding = true;
$("muslevel").onchange = () => { musSliding = false; musVolume(+$("muslevel").value).catch(musTold); };
$("musplay").onclick = () => { if (musDuck?.paused) { musDuck = null; musKeep(); } (musNow.is_playing ? musPause() : musPlay()).catch(musTold); };
$("musnext").onclick = () => musSkip("/next").catch(musTold); $("musprev").onclick = () => musSkip("/previous").catch(musTold);
$("musagain").onclick = () => { spot.del("quota"); musFail(""); musWake(); };

// Settings, Music.
let musId = spotOwn(), musOwn = !SPOT_APP || !!musId && !spotOurs();   // the app of one's own, as it is typed: Settings can be drawn anew meanwhile. And whether it is asked for
document.addEventListener("input", e => { if (e.target.id === "muscid") musId = e.target.value.trim(); });
const musSum = () => !musSet.on ? "Off" : !spotIn() ? "Not connected" : "Spotify";
function drawMusicSet() {
  const box = $("musbox"); if (!box) return;
  const on = musSet.on, isIn = spotIn(), dep = musSet.start ? "" : " dep off", busy = performance.now() < musTryTo;
  morph(box, `<div class="card">${srow("Spotify", "What you play there, on this page. The sound comes from where Spotify is.", sw(on, 'data-mus="on"', "Spotify"))}
    ${on && isIn ? srow("Softer at a race start", "Down before the call and back after the tone. Laps never touch the music.", `<span class="btns"><button class="btn" data-mus="try" ${busy ? "disabled" : ""}>${busy ? "Trying" : "Try"}</button>${sw(musSet.start, 'data-mus="start"', "Softer at a race start")}</span>`) : ""}</div>
    <p class="note bad" role="alert" ${musSays && on ? "" : "hidden"}>${esc(musSays)}</p>
    ${on && !isIn && !spotCan() ? `<p class="note">To connect, open this page at <a href="${spotWhere()}/#settings">${spotWhere()}</a>.</p>` : ""}
    ${on && !isIn && spotCan() && !musOwn ? `<div class="card">${srow("Your Spotify account", "Needs Premium. It must first be added by whoever gave you the timer.", `<button class="btn dark" data-mus="connect">Connect</button>`)}</div>` : ""}
    ${on && !isIn && spotCan() && musOwn ? `<div class="card musgo"><ol><li>Open <a href="https://developer.spotify.com/dashboard" target="_blank" rel="noopener">Spotify's dashboard</a> and create an app. Its name may not have Spotify in it. Tick Web API.</li>
      <li>Redirect URI: <code id="musuri">${SPOT_BACK}</code></li><li>Paste the app's Client ID here, not the client secret.</li></ol>
      <form id="musform"><span class="inp"><input id="muscid" value="${esc(musId)}" placeholder="Client ID" aria-label="Client ID" autocomplete="off" spellcheck="false"></span><button class="btn dark">Connect</button></form></div>` : ""}
    ${on && !isIn && spotCan() ? `<p class="note mustells">${SPOT_TELLS}</p>${SPOT_APP ? `<button class="mother" data-mus="own">${musOwn ? "Without an app of your own" : "Use an app of your own"}</button>` : ""}` : ""}
    ${on && isIn ? `<div class="card xp${dep}">${srow("At the start", "Pause is for a speaker whose volume cannot be changed.", seg("mushow", "At the start", "mus-how", [["lower", "Lower"], ["pause", "Pause"]]))}
      ${musSet.how === "lower" ? srow("Turn down by", null, seg("musby", "Turn down by", "mus-by", [[15, "15 %"], [30, "30 %"], [50, "50 %"]])) + srow("Fade", null, seg("musfade", "Fade", "mus-fade", [["quick", "Quick"], ["soft", "Soft"], ["slow", "Slow"]])) : ""}
      ${srow("From the ten-second call", "With auto-start: already when the next round is called.", sw(musSet.early, 'data-mus="early"', "From the ten-second call"))}</div>
      <div class="card">${srow("Connected", `This browser only.<span class="xp"> Questions to Spotify today: ${spotAsked()}.</span>`, `<button class="btn" data-mus="out">Disconnect</button>`)}</div>` : ""}`);
  placeKnob("mushow", `[data-mus-how="${musSet.how}"]`); placeKnob("musby", `[data-mus-by="${musSet.by}"]`); placeKnob("musfade", `[data-mus-fade="${musSet.fade}"]`);
}
function musPut(x) { Object.assign(musSet, x); musSave(); drawMusic(); drawMusicSet(); musWake(); }
function musConnect(id) { musFail(""); try { spotConnect(id); } catch (e) { musFail(e.message); } }
const MUS_DO = {on: () => { musFail(""); musPut({on: !musSet.on}); }, start: () => musPut({start: !musSet.start}), early: () => musPut({early: !musSet.early}), try: () => musTry(), connect: () => musConnect(SPOT_APP), own: () => { musOwn = !musOwn; musFail(""); drawMusicSet(); },
  async out() { if (musDuck) { musDuck.down = false; await musRide(); } spotOut(); musNow = musLast = musDuck = null; musKeep(); musFail(""); musPut({}); }};
document.addEventListener("submit", e => { if (e.target.id !== "musform") return; e.preventDefault(); musConnect(musId); });

// A look every 10 s while music plays and when the track ends, every 20 s otherwise, less often after faults, none in a hidden tab or when it is off.
let musWake = () => {}, musFaults = 0;
const musNap = ms => new Promise(r => { const t = setTimeout(r, ms); musWake = () => { clearTimeout(t); r(); }; });
document.addEventListener("visibilitychange", () => { if (!document.hidden) musWake(); });
async function startMusic() {
  placeMusic();
  if (spotCame) {
    const got = spotArrive().then(spotTried).then(() => { if (!musSet.on) musPut({on: true}); });
    if (setupCame) openSetup(got.then(() => "", e => e.message), setupCame === "again" ? ["spotify"] : null); else await got.catch(e => musFail(e.message));
  }
  drawMusic(); drawMusicSet(); setInterval(tendMusic, 200);
  for (;;) {
    if (musReady() && spot.get("quota")) musFail("No more questions to Spotify for now.");
    else if (musReady() && !document.hidden) try {
      const s = await musQueue(musRead); if (!musDucking) musShow(s); musFaults = 0; if (musDuck) musDuck.tired = false; if (performance.now() - musSaidAt > 6000) musFail("");
    } catch (e) { musFaults++; musFail(e.message); if (!spotIn()) { musNow = musLast = null; drawMusic(); drawMusicSet(); } }
    const left = musNow?.is_playing && musNow.item?.duration_ms ? musNow.item.duration_ms - musNow.progress_ms + 700 : 1e9;
    await musNap(musFaults ? Math.min(10000 * 2 ** musFaults, 120000) : musNow?.is_playing ? Math.max(1500, Math.min(10000, left)) : 20000);
  }
}
