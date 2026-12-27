// ---------- practice view ----------
// A session bar, then a tile per pilot on a wide screen, or the latest pass and
// a board on a phone. Nothing jumps when a pass comes in: each tile and row is
// made once and only its numbers change, tiles keep the channel order, and
// board rows slide to a new rank.
const narrow = matchMedia("(max-width:720px)");
narrow.addEventListener?.("change", () => { if (view === "timing" && mode === "practice") renderTiming(); });
let rulesOpen = false, sheetSeat = null;   // the pilot whose laps are open, in a race
let zoomed = null;           // the pilot who is large, in Practice
const pEls = new Map();      // pilot: their tile, small card or board row
const pSeen = new Map();     // pilot: their last pass shown, to flash the pilots who just passed
function practiceStats() {
  const v = practiceView(), t = stoppedAt() ?? timerNow(), part = stops().length >> 1 << 1;
  for (const r of v.rows) {
    r.lastAt = r.at.at(-1)?.ms ?? null;
    r.cur = online() && !r.p.left && r.at.at(-1)?.part === part && t - r.lastAt <= prefs.maxLap ? t - r.lastAt : null;
    lastSays(r, v.fastest);
  }
  return v;
}
function lastSays(r, fastest) {
  const prevBest = bestOf(r.sure.slice(0, -1)); r.unsure = !!r.last && !r.sure.at(-1);
  r.fastLast = !!r.last && !r.unsure && r.last === fastest;
  r.pb = !!r.last && !r.unsure && (!prevBest || r.last < prevBest);
  r.delta = r.last && prevBest ? r.last - prevBest : null;
}
// The last lap against the pilot's best before it: Fastest of all, a personal best, or how far off.
const deltaOf = r => !r.last ? ["", ""] : r.unsure ? ["?", ""] : r.fastLast ? ["Fastest", "fast"] : r.pb ? ["PB", "pb"] : r.delta != null ? [`+${(r.delta / 1000).toFixed(2)}`, ""] : ["", ""];
function sparkBars(r, n = 12) {
  const L = r.laps.slice(-n); if (L.length < 2) return "";
  const hi = Math.max(...L), lo = Math.min(...L);
  const sure = r.sure.slice(-n);
  return L.map((l, i) => `<i class="${!sure[i] ? "unsure" : l === r.best ? (r.isFast ? "fast" : "pb") : i === L.length - 1 ? "last" : ""}" style="height:${25 + 75 * (hi - l) / (hi - lo || 1)}%"></i>`).join("");
}
function renderPractice() { keepFocus(drawPractice); }
function drawPractice() {
  const wide = !narrow.matches;
  $("main").innerHTML = `<div class="prac">
    <div class="sbar" id="psbar">
      <div class="sb-clock"><span class="sb-k"><i class="dot" id="p-dot" hidden></i><span id="p-say">Practice session</span></span><b class="t" id="p-time">0:00</b></div>
      <div class="sb-stat"><span class="sb-k">Laps flown</span><b class="t" id="p-laps">0</b></div>
      <div class="sb-stat fastest"><span class="sb-k">Fastest lap</span><b class="t" id="p-fast">–</b></div>
      <div class="sb-acts">
        <div class="rules"><button class="btn" data-pact="rules" aria-expanded="${rulesOpen}">Laps ${sec1(prefs.minLap)}–${prefs.maxLap / 1000} s</button>
          <div class="rulespop" ${rulesOpen ? "" : "hidden"}>
            ${shortestField('data-cstep="minLap"', prefs.minLap)}
            <div class="field"><span>Longest lap<small>Longer starts a new run</small></span>${stepper('data-cstep="maxLap"', `${prefs.maxLap / 1000} s`, "longest lap")}</div></div></div>
        <button class="btn" data-act="pstop" id="p-stop" hidden>Stop</button>
        <button class="btn dark" data-act="clear" id="p-sessbtn" ${online() && !receiverDown() ? "" : "disabled"}>Start session</button>
      </div>
    </div>
    <div class="rankrow"><div><h1>Leaderboard</h1><p id="p-off" role="status"></p></div>
      <div class="rk">${seg("rankseg", "Rank by", "rank", [["best", "Best lap"], ["best3", "3 in a row"], ["laps", "Laps"]])}${tvButton()}</div></div>
    ${wide ? "" : `<div class="spot" id="spot"><span class="k" data-f="k"></span><span class="tag" data-f="tag"></span>
      <span class="nm"><small class="chip t" data-f="ch"></small><b data-f="nm"></b></span><b class="spot-tm t" data-f="tm"></b><span class="spot-prev" data-f="prev"></span></div>`}
    <div id="p-names"></div><div id="pbody"></div><div class="p-wait" id="p-wait"></div><div id="splits"></div><div id="past"></div></div><div id="psheet"></div>`;
  pEls.clear(); pSeen.clear();
  placeKnob("rankseg", `[data-rank="${rankBy}"]`);
  renderLink(); tickPractice(true); drawNameVoice(); drawSplits(); drawPast();
}
// A channel somebody is heard on without a name has an unknown pilot: whoever flew there last is one tap away. A name opens the same choice, and the small arrow by either says so.
// Whoever sits on another channel and went silent as this one came may have changed channel: asked first.
const moved = seat => { const h = airOf(seat); return !h ? [] : prefs.seated.filter((id, i) => { const o = id && i !== seat && airOf(i); return o && o.ago >= 5 && timerNow() - o.ago * 1000 <= h.since + 3000; }); };
const askNames = p => { const gone = moved(p.seat), all = peopleFor(p.seat).filter(x => gone.includes(x.id) || !prefs.seated.includes(x.id)).sort((a, b) => gone.includes(b.id) - gone.includes(a.id)).slice(0, 3); return all.map(x => `<button class="btn" data-pick="${esc(x.id)}" data-at="${p.seat}" aria-label="This is ${esc(x.name)}">${PLUS}${esc(x.name)}</button>`).join("") + `<button class="btn more" data-who="${p.seat}">${all.length ? "Other…" : "Add a name"}</button>`; };
const UNKNOWN = "Unknown pilot", UNKNOWN_CUT = `Unknown<span class="unk-p"> pilot</span>`;   // the channel stands beside it; UNKNOWN_CUT: in HTML, without its second word where a phone has no room
const given = p => p.id || p.name !== label(p.mhz) ? esc(p.name) : "";   // "" without a name: the channel stands beside it already
const showName = p => given(p) || `<i>${UNKNOWN_CUT}</i>`;
// One pilot as a tile, a small card or a board row, made again only when what is fixed in it changes.
function pilotEl(p, kind) {
  const open = !p.id && !p.left, ask = open && kind === "tile" ? askNames(p) : "", sig = `${kind}|${p.name}|${p.seat}|${p.mhz}|${!!p.left}|${ask}`;
  let el = pEls.get(p.key); if (el && el.dataset.sig === sig) return el;
  const name = open ? UNKNOWN_CUT : showName(p), key = esc(p.key), ch = chip(p.seat, p.mhz), plain = esc(p.name);
  el = document.createElement("div"); el.dataset.sig = sig; el.style.cssText = hue(p.seat);
  el.className = `${kind}${open ? " open" : ""}`;
  const who = (ch, is = `${ch}<b>${name}</b>`) => p.id || p.left ? `<button class="t-ch" data-who="${p.seat}" ${p.left ? `data-of="${key}"` : ""} aria-label="${plain}: ${p.left ? "whose laps they are" : `who flies on ${label(p.mhz)}`}">${is}</button>` : is;
  const over = `<button class="t-open" ${open && kind !== "tile" ? `data-who="${p.seat}" aria-label="${plain}: who flies on ${label(p.mhz)}"` : `data-pseat="${key}"`}></button>`;
  const pace = `<span class="pace" data-f="pace"><i class="fill"></i><i class="past"></i><i class="mark"></i></span>`;
  el.innerHTML = kind === "tile"
    ? `${over}
      <span class="t-head">${who(ch)}<span class="t-pos t" data-f="pos"></span></span>
      <span class="t-main"><span class="t-big"><b class="t" data-f="last"></b><span class="dl t" data-f="dl"></span></span></span>
      ${pace}<span class="legs" data-f="legs"></span>
      ${open ? `<div class="t-ask" role="group" aria-label="Who is on ${label(p.mhz)}?">${ask}</div>` : `<span class="t-foot"><span>Laps<b class="t" data-f="n"></b></span><span class="t-bst">Best<b class="t" data-f="best"></b></span><span class="t-more">Average<b class="t" data-f="avg"></b></span><span class="t-more t-row">3 in a row<b class="t" data-f="best3"></b></span><span class="t-cur">This lap<b class="t run" data-f="cur"></b></span></span>`}
      <ol class="t-laps t" data-f="laps" tabindex="0" aria-label="${plain}'s laps, the latest first"></ol>`
    : kind === "mini" ? `${over}<span class="t-head">${ch}${who("")}<span class="t-pos t" data-f="pos"></span></span><b class="t" data-f="last"></b>${pace}`
    : `${over}<span class="pos t" data-f="pos"></span>
      <span class="pwho">${open ? `<span class="who">${ch}<b>${name}</b></span>` : who(ch)}<span class="spark" data-f="spark"></span></span>
      <span class="n t run" data-f="cur"></span>
      <span class="lst"><b class="t" data-f="last"></b><span class="dl t" data-f="dl"></span></span>`;
  pEls.set(p.key, el); return el;
}
// The setting is worded alike in Practice and beside the race. Each has its own time.
const shortestField = (attrs, ms, least) => `<div class="field"><span>Shortest lap<small>Sooner is not counted</small></span>${stepper(attrs, `${sec1(ms)} s`, "shortest lap", least)}</div>`;
// What a lap in a list offers: it goes with one press, and stands there struck out until it is put back. id: the pass that
// ends it, so its time joins the next lap's. One that the timer doubts can be kept, too.
const CUT = icon('<path d="M7 7l10 10M17 7 7 17"/>', 16), KEEP = icon('<path d="M5 12.5l4.5 4.5L19 7.5"/>', 16), BACK = icon('<path d="M9 7 4.5 11.5 9 16M5 11.5h9a5 5 0 0 1 0 10h-2"/>', 16);
const lapActs = (id, what, doubt) => `<span class="la">${doubt ? `<button data-keep="${id}" aria-label="Keep ${what}" title="Keep">${KEEP}</button>` : ""}<button data-cut="${id}" aria-label="Remove ${what}" title="Remove">${CUT}</button></span>`;
const lapBack = id => `<span class="la"><button data-putback="${id}" aria-label="Put the lap back" title="Put back">${BACK}</button></span>`;
const byTime = (a, b) => a.ms - b.ms;
const lapSay = (ms, best, unsure) => unsure ? "?" : ms === best ? "best" : `+${((ms - best) / 1000).toFixed(2)}`;
// Every lap, the latest first, with the runs apart. The buttons of a lap that begins with a doubted start are for that start.
function lapList(r) {
  let n = 0; const all = [...r.at.slice(1), ...(r.at.out || []).map(x => ({...x, gone: true}))].sort(byTime), before = x => r.at[r.at.findIndex(y => y.ms === x.ms) - 1];
  return all.map(x => {
    if (x.gone) return `<li class="struck"><span class="lx"><span>Removed</span><b>${x.lap ? sec(x.lap) : "start"}</b></span>${lapBack(passId(x))}</li>`;
    if (!x.lap) return `<li class="brk">New run</li>`;
    const was = before(x), on = !x.doubt && was.doubt && !was.lap ? was : x, cls = x.unsure ? `unsure ${on.doubt ? "asks" : ""}` : x.lap === r.best ? (r.isFast ? "fast" : "pb") : "";
    return `<li class="${cls}"><button class="lx" data-lap="${passId(x)}"><span>Lap ${++n}</span><em>${lapSay(x.lap, r.best, x.unsure)}</em><b>${sec(x.lap)}</b></button>${lapActs(passId(on), `lap ${n}`, on.doubt)}</li>`;
  }).reverse().join("");
}
// A pass too many makes two laps of one. A lap in the list opens to be joined with the one before it (the pass it began
// with goes) or after it (the pass it ended with), each with the time it then has.
let lapOpen = null, lapTurnAt = -Infinity;   // the pass its lap ended with; when the choice came or went
function openLap(id) { lapOpen = id; lapTurnAt = Infinity; setTimeout(() => { lapTurnAt = performance.now(); }); renderSheet(); }
// The button that takes it back comes where the finger is: the second tap of a double tap is not for it. Whoever uses keys goes on from there.
let marked = {};
function markLap(el) {
  const {cut, keep, putback} = el.dataset, id = cut || keep || putback, held = el === document.activeElement; if (marked.id === id && (pressAt ?? performance.now()) - marked.at < TURN_MS) return;
  if (keep) keepPass(id); else takeOut([id], !!cut); marked = {id, at: performance.now()};
  if (held) document.querySelector(`[data-${cut ? "putback" : "cut"}="${id}"]`)?.focus({preventScroll: true});
}
function lapChoice(r, i, flying) {
  const at = r.at, end = at[i], n = at.slice(0, i + 1).filter(x => x.lap).length, first = !at[i - 1].lap, last = !at[i + 1]?.lap, over = ms => `${sec(ms)} is over the longest lap: neither counts`;
  const without = (x, k, whole, gone) => {   // k: the lap it joins, and how long they are together; or what becomes of a lap with none beside it
    const l = flown({...takenOut(), [passId(x)]: 1}).get(r.p.key), next = l.find(y => y.ms > x.ms), then = l.find(y => y.ms >= end.ms)?.lap;
    if (next && !at.some(y => y.ms === next.ms)) return then && [x, `${x === end ? "End" : "Start"} at the next pass`, sec(then), `Lap ${n} is now ${sec(then)}`];   // one dropped for coming too soon after x
    return k ? [x, `With lap ${k}`, then ? sec(then) : over(whole), `Lap ${n} joined with lap ${k}`] : gone && [x, ...gone, `Lap ${n} taken out`];
  };
  const all = [first ? without(at[i - 1], 0, 0, last && !flying ? null : ["Take it out", "The run starts after it"]) : without(at[i - 1], n - 1, end.ms - at[i - 2].ms),
    last ? without(end, 0, 0, flying ? ["With the lap flown now", "It ends at the next pass"] : ["Take it out", "The last lap of the run"]) : without(end, n + 1, at[i + 1].ms - at[i - 1].ms)].filter(Boolean);
  return `<div class="sh-head" style="${hue(r.p.seat)}">${chip(r.p.seat, r.p.mhz)}<b>Lap ${n}</b><b class="t">${sec(end.lap)}</b><button class="x" data-pact="close" aria-label="Close">✕</button></div>
    ${legList(splitOf(r.p.seat, end.ms))}<p>One pass too many? Join this lap with the one before or after.</p>
    <div class="joins">${all.map(([x, what, then, say]) => `<button class="btn" data-join="${passId(x)}" data-say="${say}"><b>${what}</b><span class="t">${then}</span></button>`).join("")}</div>`;
}
function fillPilot(el, r, hit) {
  const f = k => el.querySelector(`[data-f=${k}]`), put = (k, txt) => { const e = f(k); if (e) setText(e, txt); };
  const [dl, dlc] = deltaOf(r);
  const off = !r.p.on && (seatWay ? el.classList.contains("prow") ? "…" : "Setting…" : "Off");   // the timer has the channel off
  put("pos", off || (el.classList.contains("prow") ? r.pos || "–" : r.pos ? `P${r.pos}` : "")); el.classList.toggle("off", !!off); el.classList.toggle("away", !off && !!r.p.left || !!r.p.id && listens() && !resting() && !isHere(r.p.seat)); put("n", r.n); put("last", sec(r.last)); f("last").classList.toggle("none", r.last == null); put("dl", dl); const cur = flying() ? null : r.cur; put("cur", cur != null ? sec1(cur) : "–");   // nobody hears the timer then
  put("best", sec(r.best)); put("avg", sec(r.avg)); put("best3", r.best3 ? sec(r.best3) : "–");
  if (f("dl") && f("dl").className !== `dl t ${dlc}`) f("dl").className = `dl t ${dlc}`;
  f("cur")?.classList.toggle("idle", r.cur == null); f("best")?.classList.toggle("fast", !!r.isFast);
  f("pos").classList.toggle("p1", r.pos === 1); if (f("legs")) morph(f("legs"), tileLegs(r));
  const ask = r.at.some(x => x.doubt), sk = `${r.at.map(x => x.doubt ? 1 : 0).join("")}|${r.best}|${r.isFast}|${(r.at.out || []).map(passId)}`; el.classList.toggle("doubt", ask);
  if (el.dataset.sk !== sk) {
    el.dataset.sk = sk;
    if (f("spark")) f("spark").innerHTML = sparkBars(r);
    const list = f("laps");
    if (list) { const down = list.scrollTop, h = list.scrollHeight; keepFocus(() => { list.innerHTML = lapList(r); }); list.scrollTop = down && down + list.scrollHeight - h; }   // whoever has scrolled keeps their place
  }
  // This lap against the best: the bar fills in the pilot's colour and passes the mark when it is slower.
  const pace = f("pace");
  if (pace) {
    const x = r.best && cur != null ? Math.min(cur / (r.best * 1.25), 1) : 0;   // the mark (the best) sits at 80 %
    pace.classList.toggle("has", !!r.best);
    const back = hit || x < +(pace.dataset.x || 0); pace.dataset.x = x;   // a new lap starts empty, it does not slide back
    [[pace.children[0], Math.min(x / .8, 1)], [pace.children[1], Math.max((x - .8) / .2, 0)]].forEach(([el, k]) => {
      const tf = `scaleX(${k.toFixed(4)})`; if (el.style.transform === tf) return;
      if (back) { el.style.transition = "none"; el.style.transform = tf; el.offsetWidth; el.style.transition = ""; } else el.style.transform = tf;
    });
  }
  if (hit) replay(el, "hit");
}
// The latest pass, on a phone: the same lines always, so the board under it stays put.
function fillSpot(v) {
  const box = $("spot"); if (!box) return;
  const recent = v.rows.flatMap(r => r.at.slice(-5).map(x => ({...x, r}))).sort((a, b) => b.ms - a.ms).slice(0, 5), h = recent[0], ids = recent.map(x => `${x.seat}:${x.ms}`), key = `${ids.join()},|${recent.map(x => x.r.p.id && x.r.p.name).join()}`;
  if (box.dataset.key === key) return;
  const f = k => box.querySelector(`[data-f=${k}]`), hit = box.dataset.key !== undefined && h && !box.dataset.key.split(",").includes(ids[0]), r = h?.r;
  box.dataset.key = key;
  f("k").textContent = h?.lap ? `Latest pass · lap ${r.n}` : "Latest pass";
  f("nm").innerHTML = !h ? "Fly through the gate" : r.p.id ? esc(r.p.name) : UNKNOWN_CUT;
  f("ch").textContent = h ? label(slotsNow()[h.seat].mhz) : ""; f("ch").hidden = !h;
  box.style.cssText = h ? hue(h.seat) : "--c:var(--line)";
  f("tm").textContent = h?.lap ? sec(h.lap) : "–";
  const [tag, cls] = !h ? ["Waiting", ""] : !h.lap ? [r.at.length > 1 ? "New run" : "Start", ""]
    : r.unsure ? ["?", ""] : r.fastLast ? ["Fastest lap", "fast"] : r.pb ? ["Personal best", "pb"] : [`+${((h.lap - r.best) / 1000).toFixed(2)} to best`, ""];
  f("tag").textContent = tag; f("tag").className = `tag t ${cls}`;
  f("prev").innerHTML = recent.slice(1).map(x => `<span>${chip(x.seat, slotsNow()[x.seat].mhz)}${x.r.p.id ? esc(x.r.p.name) : ""}<b class="t">${x.lap ? sec(x.lap) : "start"}</b></span>`).join("");
  if (hit) replay(box, "hit");
}
const andList = a => a.length < 2 ? a.join("") : `${a.slice(0, -1).join(", ")} and ${a.at(-1)}`;
// What the timer's channels lack for Practice, and what does something about it.
function offSay() {
  const off = practicePilots().filter(p => p.id && !p.on); if (!off.length || seatWay) return esc(waitSay("seat") || lostSay("seat"));
  const who = esc(andList(off.map(p => p.name))), are = off.length > 1 ? "are" : "is";
  return racing() ? `The race has the channels: ${who} ${are} not timed here until it is over.`
    : `${esc(waitSay("seat") || lostSay("seat"))} ${andList(off.map(p => label(p.mhz)))} ${are} off on the timer, so ${who} ${are} not timed. <button class="lnk" data-act="seatson" ${online() ? "" : "disabled"}>Turn on</button>`;
}
// Two channels on that are heard as one, and what turns one of them off: the one nobody is heard on, where only one is heard.
function nearOffer() {
  if (racing() || seatWay || st.timer?.laprf?.client) return "";
  const host = hostSeats() || [], two = nearTwo(slotsNow().flatMap(({on, mhz}, i) => on ? [{i, mhz}] : [])); if (!two) return "";
  const silent = two.filter(x => !hereNow(x.i)), can = (silent.length === 1 ? silent : two).filter(x => !host.includes(x.i));
  return `${nearSay(two)} ${can.map(x => `<button class="lnk" data-chanoff="${x.i}" ${online() ? "" : "disabled"}>Turn ${label(x.mhz)} off</button>`).join(" ")}`;
}
// One pilot large, with all their laps, and the others small below; the same pilot again: everyone alike.
function zoomPilot(key) {
  const box = $("pbody"), was = zoomed; zoomed = was === key ? null : key; tickPractice(true);
  motion(box.querySelector(".pgrid,.prows"), [{opacity: .3, transform: "scale(.98)"}, {opacity: 1, transform: "none"}], 240);
  document.querySelector(`[data-pseat="${CSS.escape(zoomed || was)}"]`)?.focus({preventScroll: true});
  if (box.getBoundingClientRect().top < 0) box.scrollIntoView();
}
// Ten times a second: the session numbers and running laps; tiles, rows and the latest pass when a pass came in.
function tickPractice(fresh) {
  const box = $("pbody"); if (view !== "timing" || mode !== "practice" || !box) return;
  const v = practiceStats(), stopped = stoppedAt() != null;
  const away = awayNow(); setText($("p-time"), away ? "–" : clockParts(v.time)[0]); setText($("p-laps"), v.total);
  morph($("p-fast"), v.fastest ? `<span class="fast">${sec(v.fastest)}</span><small>${esc(v.fast.name)}</small>` : "–");
  const dot = $("p-dot"); if (dot) { dot.hidden = !v.active || away; dot.classList.toggle("still", stopped || !online() || receiverDown()); }
  morph($("p-say"), away ? "Not counting" : stopped ? "Practice stopped" : v.active && st && !online() && !flying() ? noLink() : "Practice session");
  const btn = $("p-sessbtn"), stop = $("p-stop"); stop.hidden = !v.active; stop.disabled = !online(); morph(stop, stopped ? "Resume" : "Stop");
  if (btn) {
    btn.disabled = !online() || receiverDown();
    setText(btn, v.active ? "New session" : "Start session");
  }
  morph($("p-off"), st?.slots ? offSay() || nearOffer() : ""); $("p-off").classList.toggle("bad", !!st?.slots && !!lostSay("seat"));
  const out = v.rows.length ? "" : outSay();
  morph($("p-wait"), st?.slots && !out ? findSay() : "");
  const msg = out ? out : !st?.slots ? noChannelsYet()
    : !v.rows.length ? listens() && resting() ? `<b class="em">The timer rests</b>A drone that is turned on wakes it. <button class="lnk" data-act="wake">Wake it now</button>`
    : listens() ? `<b class="em">Nobody in the air</b>Turn a drone on and it shows up here.` : noChannels() : "";
  $("spot")?.toggleAttribute("hidden", !!msg);   // no passes can come: no empty latest-pass card
  if (msg) { if (box.dataset.msg !== msg) { box.innerHTML = `<p class="empty">${msg}</p>`; box.dataset.msg = msg; delete box.dataset.lay; pEls.clear(); } return; }
  // Tiles on a wide screen, and on a phone too for one or two pilots; a board for more. One can be large, the others small below.
  box.dataset.rank = rankBy; const small = narrow.matches, one = v.rows.length > 1 && v.rows.find(r => r.p.key === zoomed), tile = !small || v.rows.length <= 2, seats = v.rows.toSorted((a, b) => a.p.seat - b.p.seat);
  if (!one) zoomed = null;
  const parts = one ? [["pgrid", "tile", [one]], small ? ["prows", "prow", v.rows.filter(r => r !== one)] : ["minis", "mini", seats.filter(r => r !== one)]] : [tile ? ["pgrid", "tile", seats] : ["prows", "prow", v.rows]];
  $("spot")?.toggleAttribute("hidden", tile || !!one);
  const lay = parts.map(x => x[0]).join();
  if (box.dataset.lay !== lay) {
    box.dataset.msg = ""; box.dataset.lay = lay;
    box.innerHTML = parts.map(([cls]) => (cls === "prows" ? `<div class="pcols"><span></span><span>Pilot</span><span>This lap</span><span>Last</span></div>` : "") + `<div class="${cls}"></div>`).join("");
  }
  slideRows(pEls, `${lay},${zoomed},${v.rows.map(r => `${r.p.key}:${r.pos}:${r.at.length}`)}`, 450, () => fillParts(parts, v, box, fresh));
  if (!tile && !one) fillSpot(v);
  if (pick) drawPick(); else if (lapOpen) drawLap(v);
}
function fillParts(parts, v, box, fresh) {
  for (const [cls, kind, list] of parts) {
    const ct = box.querySelector(`.${cls}`), els = list.map(r => pilotEl(r.p, kind)), order = els.map(el => el.dataset.sig).join();
    if (ct.dataset.order !== order || ct.childElementCount !== els.length) { ct.replaceChildren(...els); ct.dataset.order = order; ct.dataset.n = els.length; }
    for (const r of list) {
      const was = pSeen.get(r.p.key), el = pEls.get(r.p.key), open = el.querySelector(".t-open"); pSeen.set(r.p.key, r.lastAt);
      fillPilot(el, r, !fresh && was !== undefined && was !== r.lastAt);
      const large = kind === "tile" && !!zoomed; if (open && (kind === "tile" || !el.classList.contains("open"))) { open.hidden = v.rows.length === 1 || el.classList.contains("open"); open.setAttribute("aria-expanded", large); open.setAttribute("aria-label", `${r.p.name}: ${large ? "show everyone" : "enlarge"}`); }
    }
  }
}
// One pilot's laps in the race, opened from their row, each with the place it was finished in.
function renderSheet() { keepFocus(pick ? drawPick : mode === "practice" ? () => drawLap(practiceStats()) : drawSheet); }
function closeSheets() { if (lapOpen) openLap(null); else { sheetSeat = pick = null; renderSheet(); } }
function showSheet(who, title, html) {
  const box = $("psheet"), fresh = !box.firstElementChild, scroll = box.querySelector(".sh")?.scrollTop || 0;
  box.innerHTML = `<div class="psheet ${fresh ? "in" : ""}"><div class="sh" role="dialog" aria-modal="true" aria-label="${title}"><div class="sh-grab"></div>${html}</div></div>`;
  box.querySelector(".sh").scrollTop = scroll; box.dataset.who = who;
  for (const el of document.querySelectorAll("header,.prac")) el.inert = true;   // the page behind it is out of reach
  if (fresh) box.querySelector(".x").focus({preventScroll: true});
}
function drawLap(v) {
  const box = $("psheet"), r = lapOpen && v.rows.find(r => r.at.some(x => x.lap && passId(x) === lapOpen)); if (!box) return;
  if (!r) return closeSheet();   // or taken out in another tab
  const i = r.at.findIndex(x => passId(x) === lapOpen), flying = i === r.at.length - 1 && stoppedAt() == null && r.cur != null && r.cur + r.at[i].lap <= prefs.maxLap, is = [r.at.map(passId), lapOpen, flying, legList(splitOf(r.p.seat, r.at[i].ms))].join(); if (box.firstElementChild && box.dataset.is === is) return;
  if (box.firstElementChild) lapTurnAt = performance.now();   // the choices may have moved from under a finger
  box.dataset.is = is; showSheet(r.p.key, `${esc(r.p.name)}'s lap`, lapChoice(r, i, flying));
}
function closeSheet() {
  const box = $("psheet"), who = box.dataset.who, open = !!box.firstElementChild;
  sheetSeat = lapOpen = pick = null; box.innerHTML = ""; delete box.dataset.is;
  for (const el of document.querySelectorAll("header,.prac")) el.inert = false;
  if (open) document.querySelector(`[data-pseat="${CSS.escape(who)}"],[data-who="${CSS.escape(who)}"],[data-spotadd="${CSS.escape(who)}"]`)?.focus({preventScroll: true});   // back to the pilot it was opened from
}
function drawSheet() {
  const box = $("psheet"); if (!box) return;
  box.dataset.n = lastN;
  if (sheetSeat == null) return closeSheet();
  const got = raceLaps(sheetSeat);
  if (!got) return closeSheet();
  const {r, items} = got;
  const L = items.filter(x => x.n).map(x => x.l), hi = Math.max(...L, 1), lo = Math.min(...L, hi);
  showSheet(sheetSeat, `${esc(r.p.name)}'s laps`, `<div class="sh-head" style="${hue(r.p.seat)}">${chip(r.p.seat, r.p.mhz)}<b>${esc(r.p.name)}</b><small class="t">${r.p.mhz} MHz</small><button class="x" data-pact="close" aria-label="Close">✕</button></div>
    <div class="sh-stats"><span>Laps<b class="t">${r.n}</b></span><span>Best<b class="t ${r.isFast ? "fast" : ""}">${sec(r.best)}</b></span><span>Average<b class="t">${sec(r.avg)}</b></span><span>${r.any ? "Best 3" : "3 in a row"}<b class="t">${r.best3 ? sec(r.best3) : "–"}</b></span></div>
    <ul class="lapl">${items.length ? items.slice().reverse().map(x => x.brk ? `<li class="brk">${x.brk}</li>`
      : x.gone ? `<li class="struck"><span class="ln">Removed</span><span class="t">${sec(x.l)}</span>${lapBack(x.id)}</li>`
      : !x.n ? `<li class="${x.doubt ? "unsure asks" : ""}"><span class="ln two">Holeshot</span><span class="t">${sec(x.l)}</span><span></span><span class="d">${x.doubt ? "?" : ""}</span>${lapActs(x.id, "the holeshot", x.doubt)}</li>`
      : `<li class="${x.unsure ? `unsure ${x.doubt ? "asks" : ""}` : ""}"><span class="ln t">Lap ${x.n}</span><span class="ln t">P${x.pos}</span><span class="t">${sec(x.l)}</span><span class="bar ${x.unsure ? "" : x.l === r.best ? (r.isFast ? "fast" : "pb") : ""}" style="width:${20 + 80 * (x.l - lo) / (hi - lo || 1)}%"></span><span class="d t">${lapSay(x.l, r.best, x.unsure)}</span>${lapActs(x.id, `lap ${x.n}`, x.doubt)}</li>${x.legs}`).join("")
      : `<li class="brk">No laps yet.</li>`}</ul>`);
}
