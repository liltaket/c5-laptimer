// The friends' page: listens to a link and draws its laps. Everything it is sent is text, and is only ever set as text.
import { COLORS, clock, lapList, onColor, plus, roundName, roundSay, sec, standing, verdict } from "./laps.js";
/** @typedef {import("../worker/wire").News} News */
/** @typedef {import("../worker/wire").Lap} Lap */
/** @typedef {import("../worker/wire").Session} Session */
/** @typedef {import("./laps.js").Row} Row */

const PING_MS = 30000, DEAD_MS = 45000, QUIET_MS = 150000;   // the pilot's page is heard at least once a minute
const WAITS = [1, 2, 4, 8, 15, 30];
const main = /** @type {HTMLElement} */ (document.getElementById("main")), status = /** @type {HTMLElement} */ (document.getElementById("status"));

/** @type {{set: Session|null, laps: Map<string, Lap>, off: number, seen: number, ended: number|null}} */
const got = {set: null, laps: new Map(), off: 0, seen: 0, ended: null};
/** @type {"connecting"|"on"|"lost"|"gone"|"full"} */ let link = "connecting";
let ahead = 0;                                   // the server's clock minus this one
let pick = "", zoom = "", hits = new Set();      // the round and the pilot chosen, and who has just passed
/** @type {WebSocket|null} */ let ws = null;
let heard = 0, tries = 0, timer = 0;
const now = () => Date.now() + ahead;

// ---------- the connection ----------
function connect() {
  clearTimeout(timer);
  const id = location.hash.slice(1);
  if (!/^[\w-]{22}$/.test(id)) { link = "gone"; return draw(); }
  const me = ws = new WebSocket(`${location.origin.replace(/^http/, "ws")}/api/links/${id}/live`);
  heard = Date.now();
  me.onmessage = e => { if (me !== ws) return; heard = Date.now(); if (e.data !== "pong") take(JSON.parse(e.data)); };
  me.onclose = e => {
    if (me !== ws) return;
    ws = null;
    if (e.code === 4404) { link = "gone"; got.set = null; }
    else if (e.code !== 4410) { link = e.code === 4429 ? "full" : link === "connecting" && !got.set ? "connecting" : "lost"; timer = setTimeout(connect, e.code === 4429 ? 30000 : WAITS[Math.min(tries++, WAITS.length - 1)] * 1000 * (.8 + Math.random() * .4)); }
    draw();
  };
}
setInterval(() => {
  if (!ws) return;
  if (Date.now() - heard > DEAD_MS) { const old = ws; ws = null; link = "lost"; old.close(); connect(); draw(); }
  else if (ws.readyState === WebSocket.OPEN) ws.send("ping");
}, PING_MS);
const wake = () => { if (document.hidden || link === "gone" || got.ended) return; if (!ws) { tries = 0; connect(); } else if (Date.now() - heard > PING_MS) { const old = ws; ws = null; old.close(); connect(); } awake(); };
document.addEventListener("visibilitychange", wake); addEventListener("online", wake);
addEventListener("hashchange", () => location.reload());

/** The screen stays on while there is something to follow, where the browser allows it. */
let lock = /** @type {WakeLockSentinel|null} */ (null);
async function awake() { if (got.ended || document.hidden || lock && !lock.released) return; try { lock = await navigator.wakeLock?.request("screen") ?? null; } catch { /* low battery, say: the screen goes off as usual */ } }

/** @param {News} m */
function take(m) {
  link = "on"; tries = 0;
  if (m.t === "end") { got.ended = m.ended; lock?.release(); return draw(); }
  // The answer took some time to get here: the smallest difference seen is the truest.
  const d = m.now - Date.now(); ahead = m.t === "all" || d > ahead ? d : ahead;
  got.off = m.off; got.seen = m.seen;
  if (m.t === "all") { got.laps.clear(); got.ended = m.ended; got.set = m.set; for (const l of m.laps) got.laps.set(l.id, l); awake(); }
  else {
    if (m.set) { const n = m.set.rounds.length; if (n > (got.set?.rounds.length ?? 0)) pick = ""; got.set = m.set; }
    for (const id of m.del ?? []) got.laps.delete(id);
    for (const l of m.put ?? []) { if (!got.laps.has(l.id)) hits.add(l.p); got.laps.set(l.id, l); }
  }
  draw();
}

// ---------- drawing ----------
/** @param {string} tag @param {string} [cls] @param {(Node|string)[]} kids */
function el(tag, cls = "", ...kids) { const e = document.createElement(tag); if (cls) e.className = cls; e.append(...kids); return e; }
/** @param {Element} e @param {string} text */
const put = (e, text) => { if (e.textContent !== text) e.textContent = text; };
/** @param {HTMLElement} e @param {{c: number}} p */
const paint = (e, p) => { e.style.setProperty("--c", COLORS[p.c]); e.style.setProperty("--on", onColor(p.c)); };
const hhmm = (/** @type {number} */ t) => new Date(t).toLocaleTimeString([], {hour: "2-digit", minute: "2-digit"});

/** @type {Map<string, HTMLElement>} */ const rowEls = new Map();
let shape = "";   // what the page is built for now; its numbers change in place
/** @param {string} is @param {() => Node[]} build */
function built(is, build) { if (shape === is) return; shape = is; rowEls.clear(); main.className = ""; main.replaceChildren(...build()); }
const $ = (/** @type {string} */ q) => /** @type {HTMLElement} */ (main.querySelector(q));

function roundNow() { const all = got.set?.rounds ?? []; return all.find(r => r.k === pick) ?? all.at(-1) ?? null; }

function draw() {
  drawStatus();
  if (!got.set || !got.set.pilots.length) {
    const [a, b] = link === "gone" ? ["This link is gone", "Ask the pilot for a new one."] : link === "full" ? ["Many are watching", "Waiting for a place."] : link === "on" ? got.ended ? ["No laps were flown", ""] : ["No laps yet", ""] : ["", ""];
    built(`blank ${a}`, () => a ? [el("h1", "", a), el("p", "", b)] : []); main.className = "blank"; return;
  }
  const set = got.set, round = set.kind === "race" ? roundNow() : null, rows = standing(set, [...got.laps.values()], round);
  const one = rows.find(r => r.pilot.k === zoom) ?? (rows.length === 1 ? rows[0] : null);
  if (one) drawSolo(one, rows.length > 1); else drawBoard(set, round, rows);
  hits.clear(); tick();
}

function drawStatus() {
  const quiet = now() - got.seen > QUIET_MS;
  const [cls, text] = got.ended ? ["", `Ended ${hhmm(got.ended - ahead)}`] : link === "gone" ? ["", "Ended"] : link === "connecting" ? ["", "Connecting"] : link === "lost" ? ["warn", "Reconnecting"] : link === "full" ? ["warn", "Full"]
    : quiet ? ["warn", `No signal since ${hhmm(got.seen - ahead)}`] : ["live", "Live"];
  status.className = `status ${cls}`; put(status.lastElementChild ?? status, text);
}

/** @param {Row} r @param {boolean} back */
function drawSolo(r, back) {
  const p = r.pilot;
  built(`solo ${p.k} ${p.name} ${p.ch} ${p.c} ${back}`, () => {
    const x = el("button", "x", "✕"); x.setAttribute("aria-label", "Show everyone"); x.onclick = () => { zoom = ""; draw(); };
    const left = el("section", "", el("div", "who", el("span", "chip", p.ch), el("b", "", p.name), ...(back ? [x] : [])), el("b", "big"), el("span", "say"), el("div", "bar", el("i")), el("div", "now", el("span", "", "This lap"), el("b", "run")),
      el("div", "facts", ...[["best", "Best"], ["three", "Best 3"], ["avg", "Average"], ["n", "Laps"]].map(([k, t]) => el("span", "", t, el("b", k)))));
    const box = el("div", "solo", left, el("ol", "laps")); paint(box, p); return [box];
  });
  const [say, cls] = verdict(r), big = $(".big");
  put(big, sec(r.last)); put($(".say"), say); $(".say").className = `say ${cls}`;
  put($(".best"), sec(r.best)); $(".best").classList.toggle("fast", r.isFast); put($(".three"), sec(r.three)); put($(".avg"), sec(r.avg)); put($(".n"), String(r.n));
  const key = r.laps.map(l => l.id + l.ms).join(), list = $(".laps");
  if (list.dataset.key !== key) {
    list.dataset.key = key; list.hidden = !r.n;
    list.replaceChildren(...lapList(r.laps).map(l => l ? el("li", l.ms === r.best ? "best" : "", el("span", "", `Lap ${l.n}`), el("em", "", l.ms === r.best ? "best" : plus(l.ms - r.best)), el("b", "", sec(l.ms))) : el("li", "brk", "New run")));
  }
  if (hits.has(p.k)) big.animate?.([{color: COLORS[p.c]}, {color: "inherit"}], {duration: 1200, easing: "ease-out"});
}

/** @param {Session} set @param {import("../worker/wire").Round|null} round @param {Row[]} rows */
function drawBoard(set, round, rows) {
  const race = set.kind === "race";
  built(`board ${set.s} ${race}`, () => [el("div", "top", el("div", "", el("h1"), el("p")), el("b", "time")), el("div", "rounds"), el("div", "board",
    el("div", "cols", ...["", "Pilot", "Last lap", "", "Best", "Average", race ? "Gap" : "Laps"].map(t => el("span", "", t))), el("div", "rows"))]);
  put($("h1"), round ? roundName(round) : race ? "Race" : "Practice"); put($(".top p"), round ? roundSay(round) : "");
  const tabs = $(".rounds"), key = set.rounds.map(r => r.k).join();
  tabs.hidden = set.rounds.length < 2;
  if (tabs.dataset.key !== key) { tabs.dataset.key = key; tabs.replaceChildren(...set.rounds.map(r => { const b = el("button", "", r.final ? "Final" : String(r.n)); b.dataset.k = r.k; b.onclick = () => { pick = r.k === set.rounds.at(-1)?.k ? "" : r.k; draw(); }; return b; })); tabs.scrollLeft = tabs.scrollWidth; }
  for (const b of /** @type {Iterable<HTMLElement>} */ (tabs.children)) b.setAttribute("aria-pressed", String(b.dataset.k === round?.k));

  const box = $(".rows"), was = new Map([...rowEls].map(([k, e]) => [k, e.getBoundingClientRect().top]));
  for (const [k, e] of rowEls) if (!rows.some(r => r.pilot.k === k)) { e.remove(); rowEls.delete(k); }
  rows.forEach((r, i) => {
    const p = r.pilot, is = `${p.name} ${p.ch} ${p.c}`; let e = rowEls.get(p.k);
    if (!e || e.dataset.is !== is) {
      e?.remove(); e = el("button", "row", el("span", "pos"), el("span", "who", el("span", "chip", p.ch), el("b", "", p.name)), el("span", "last"), el("span", "say"),
        el("span", "under", el("span", "n best"), el("span", "n avg"), el("span", "n end")), el("span", "pace", el("i")));
      e.dataset.is = is; paint(e, p); e.onclick = () => { zoom = p.k; draw(); scrollTo(0, 0); }; rowEls.set(p.k, e);
    }
    const q = (/** @type {string} */ s) => /** @type {HTMLElement} */ (/** @type {HTMLElement} */ (e).querySelector(s)), [say, cls] = verdict(r);
    put(q(".pos"), String(r.pos || "–")); put(q(".last"), sec(r.last)); put(q(".say"), say); q(".say").className = `say ${cls}`;
    const part = (/** @type {HTMLElement} */ n, /** @type {string} */ t, /** @type {string} */ v) => { const is = `${t} ${v}`; if (n.dataset.v !== is) { n.dataset.v = is; n.classList.toggle("none", v === "–"); n.replaceChildren(el("small", "", t), v); } };
    part(q(".best"), "Best", sec(r.best)); q(".best").classList.toggle("fast", r.isFast); part(q(".avg"), "Average", sec(r.avg));
    const lead = race && r.pos === 1 && round, done = lead && (round.end !== null || round.by === "laps" && r.n >= round.laps);
    part(q(".end"), race ? lead ? "" : "Gap" : "Laps", race ? lead ? done ? "Winner" : "Leader" : r.gap || "–" : String(r.n));
    if (box.children[i] !== e) box.insertBefore(e, box.children[i] ?? null);
    if (hits.has(p.k)) { e.classList.remove("hit"); void e.offsetWidth; e.classList.add("hit"); }
  });
  if (!matchMedia("(prefers-reduced-motion:reduce)").matches) for (const [k, e] of rowEls) { const dy = (was.get(k) ?? 0) - e.getBoundingClientRect().top; if (was.has(k) && Math.abs(dy) > 1) e.animate?.([{transform: `translateY(${dy}px)`, zIndex: 1}, {transform: "none", zIndex: 1}], {duration: 400, easing: "cubic-bezier(.3,.7,.2,1)"}); }
}

/** What moves between two laps: the clocks. */
function tick() {
  const set = got.set; if (!set || document.hidden) return;
  const t = now() - got.off, fresh = !got.ended && link !== "gone" && now() - got.seen < QUIET_MS, round = set.kind === "race" ? roundNow() : null;
  const laps = [...got.laps.values()].filter(l => l.r === (round?.k ?? ""));
  main.classList.toggle("old", !fresh && !got.ended);
  const top = main.querySelector(".time"); if (top) {
    const first = Math.min(...laps.map(l => l.at - l.ms)), end = got.ended ? Math.max(...laps.map(l => l.at)) : t;
    put(top, round ? clock((round.end ?? (fresh ? t : got.seen - got.off)) - round.start) : laps.length ? clock((fresh ? t : end) - first) : "0:00");
  }
  // Since the last pass of each pilot, until it is longer than any lap; in a round from its start, until it ends.
  const since = (/** @type {string} */ k) => {
    if (!fresh || round && round.end !== null) return null;
    const own = laps.filter(l => l.p === k), n = own.length;
    if (round && round.by === "laps" && n >= round.laps) return null;
    const from = n ? Math.max(...own.map(l => l.at)) : round?.start ?? Infinity, ms = t - from;
    return ms >= 0 && ms <= set.max ? {ms, best: n ? Math.min(...own.map(l => l.ms)) : 0} : null;
  };
  for (const [k, e] of rowEls) { const s = since(k), i = /** @type {HTMLElement} */ (e.querySelector(".pace i")); i.style.transform = `scaleX(${s?.best ? Math.min(1, s.ms / s.best).toFixed(3) : 0})`; }
  const run = main.querySelector(".run"); if (run) {
    const k = zoom && got.set?.pilots.some(p => p.k === zoom) ? zoom : standing(set, [...got.laps.values()], round)[0]?.pilot.k ?? "", s = since(k), bar = $(".bar");
    put(run, s ? (s.ms / 1000).toFixed(1) : "–"); bar.classList.toggle("no", !s?.best);
    /** @type {HTMLElement} */ (bar.firstElementChild).style.clipPath = `inset(0 ${s?.best ? (100 - Math.min(100, s.ms / s.best * 80)).toFixed(1) : 100}% 0 0 round 5px)`;
  }
}
setInterval(() => { tick(); }, 100);
setInterval(drawStatus, 2000);
drawStatus(); connect();
