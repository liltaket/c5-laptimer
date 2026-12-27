// ---------- the start ----------
let lastSlots = "", lastVia = null, loopT = 0, refreshing = false, loopSaid = "";
async function loop() {
  clearTimeout(loopT);
  if (refreshing) return;
  refreshing = true; askNow = false;
  const asked = performance.now(), from = next;
  try {
    if (!uploading) await refresh();
    tendShare();
    if ((st || flying()) && performance.now() - tiesAt > tiesEvery()) askTies();
    // Asked again until the radio board has said what it runs, which takes some seconds after a start.
    if ((sim === null || sim && !flying() && !sim.receiver?.firmware && performance.now() - simAt > 2000) && st && !direct() && !simBusy) askSim();
    if (tieSub && !$("mytimers")?.offsetParent && !$("pair")) endSeek();   // left: the link need not wait any more
    const slots = JSON.stringify(st?.slots || null);
    if (slots !== lastSlots || (st?.via ?? null) !== lastVia) {
      lastSlots = slots; lastVia = st?.via ?? null;
      if (view === "timing") renderTiming(); else if (view === "signal") renderSignal(); else if (!draft || !st?.slots) { renderSettings(); pollHw(); } else renderPilots();
    }
    prefetchClip();
    tendPack(); tendNames(); drawNameVoice(); drawFinish();
    tendAside(); tendPast();
    tendScreen();
    askFollowed(); askMates(); tendAddress(); seatGuests();
    tickSignal();
    tickSetNav();
    if (view === "settings" && setPage === "detect") renderDetect();
    if (hunt) { if ($("huntbox")?.offsetParent) renderPilots(); else endHunt(); }   // left: the timer need not look any more
    loopSaid = "";
  } catch (e) {   // a fault in drawing ends no polling; the same one is logged once
    if (loopSaid !== `${e}`) console.error(e);
    loopSaid = `${e}`;
  } finally { refreshing = false; }
  // More passes wait there than one answer holds: the rest at once, while each answer brings some.
  const rest = behind && next !== from ? 0 : askNow && !fault ? asked + 40 - performance.now() : raceSent ? 100 : 250;
  if (rest > 0) loopT = setTimeout(loop, rest); else loop();   // no timer: in a hidden tab the shortest is a second
}
const pokeRefresh = () => { clearTimeout(loopT); loopT = setTimeout(loop, 40); };
{ const q = new URLSearchParams(location.search), is = q.get("tv"); if (is !== null) showTv(is === "light" ? "light" : "dark", q.get("pilot")); }
loop(); startMusic();
setInterval(() => { drawTv(); if (view !== "timing") return; if (mode === "practice") tv === null && tickPractice(); else { tickPanel(); if (tv === null && (raceState() || busyState(session().state))) renderBoard(); } }, 100);
