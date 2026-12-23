// A pilot's history: laps on each track, day by day. The address holds the key; it is taken out of the address at once.
import { el, svg } from "./dom.js";
import { daysOf, namesIn, packStats, placeAt, sec } from "./laps.js";
/** @typedef {import("../worker/wire").Past} Past */
/** @typedef {import("./laps.js").Day} Day */

const main = /** @type {HTMLElement} */ (document.getElementById("main")), KEPT = "c5h";
const link = /^#([\w-]{22})\.([\w-]{43})$/.exec(location.hash);
if (link) { sessionStorage.setItem(KEPT, JSON.stringify({id: link[1], key: link[2]})); history.replaceState(null, "", location.pathname); }
/** @type {{id: string, key: string}|null} */ let own = JSON.parse(sessionStorage.getItem(KEPT) ?? "null");
/** @type {Past|null} */ let past = null;
/** @type {string|null} the one chosen; null until then: the latest */ let track = null;
let name = "", place = 0, open = "", keys = false, fresh = "", failed = "", armed = "";

/** @param {string} act @param {object} [body] */
async function ask(act, body = {}) {
  const r = await fetch(`/api/history/${own?.id}/${act}`, {method: "POST", body: JSON.stringify({key: own?.key, ...body}), signal: AbortSignal.timeout(20000)});
  const data = await r.json(); if (!r.ok) throw Object.assign(new Error(data.error), {why: data.error}); return data;
}
/** What the pilot does, then the page as the server has it. @param {() => Promise<unknown>} f */
async function act(f) {
  failed = ""; armed = "";
  try { await f(); if (own) past = await ask("look"); } catch (e) { const why = /** @type {any} */ (e).why; if (why === "key" || why === "gone") return blank(why); console.error(e); failed = why === "full today" ? "No more room today. Try again tomorrow." : why === "full" ? "The history is full" : why === "busy" ? "Too often. Wait a minute." : "Not saved. Try again."; }
  draw();
}
/** @param {string} why */
function blank(why) {
  past = null; sessionStorage.removeItem(KEPT); own = null; main.className = "blank";
  const [a, b] = why === "gone" ? ["This history is deleted", ""] : why === "key" ? ["This key no longer works", "Use the recovery link."] : ["No history here", "Open it from the timer's page, or with the recovery link."];
  main.replaceChildren(el("h1", "", a), el("p", "", b));
}
/** @param {string} text @param {string} cls @param {() => void} f */
function button(text, cls, f) { const b = el("button", cls, text); b.onclick = f; return b; }
/** Asks once more before it does what cannot be undone. @param {string} id @param {string} text @param {string} sure @param {() => void} f */
const twice = (id, text, sure, f) => button(armed === id ? sure : text, "quiet danger", () => { if (armed === id) return f(); armed = id; draw(); });
/** @param {[string, string][]} all @param {string} now @param {(k: string) => void} f */
const tabs = (all, now, f) => el("div", "rounds", ...all.map(([k, t]) => { const b = button(t, "", () => { f(k); draw(); }); b.setAttribute("aria-pressed", String(k === now)); return b; }));
const date = (/** @type {number} */ t, year = false) => new Date(t).toLocaleDateString([], {day: "numeric", month: "short", ...(year || new Date(t).getFullYear() !== new Date().getFullYear() ? {year: "numeric"} : {})});

/** Best lap for each day flown, the first to the left. @param {Day[]} days @param {number} W */
function chart(days, W) {
  const list = [...days].reverse(), H = 240, T = 34, B = 170, best = Math.min(...list.map(d => d.best)), worst = Math.max(...list.map(d => d.best)), span = worst - best || 1;
  const x = (/** @type {number} */ i) => list.length === 1 ? W / 2 : 14 + i * (W - 28) / (list.length - 1), y = (/** @type {number} */ ms) => T + (worst - ms) / span * (B - T);
  const box = svg("svg", {class: "chart line", viewBox: `0 0 ${W} ${H}`, role: "img", "aria-label": `Best lap each day. ${list.length} days, from ${sec(list[0].best)} to ${sec(list[list.length - 1].best)}.`});
  box.append(svg("line", {class: "z", x1: 0, x2: W, y1: 206, y2: 206}), svg("path", {class: "l", d: list.map((d, i) => `${i ? "L" : "M"}${x(i).toFixed(1)} ${y(d.best).toFixed(1)}`).join("")}));
  const at = list.findIndex(d => d.best === best), step = list.length > 1 ? x(1) - x(0) : W;
  list.forEach((d, i) => {
    const g = svg("g", {tabindex: 0}), tx = Math.min(Math.max(x(i), 52), W - 52);
    g.append(svg("rect", {class: "hot", x: x(i) - step / 2, y: 0, width: step, height: H}), svg("circle", {class: i === at ? "f" : "d", cx: x(i), cy: y(d.best), r: i === at ? 6 : 4}));
    g.append(svg("text", {class: "v tip", x: tx, y: Math.max(16, y(d.best) - 14), "text-anchor": "middle"}, `${date(d.at)}  ${sec(d.best)}`));
    if (i === at) g.append(svg("text", {class: "v fix", x: Math.min(Math.max(x(i), 22), W - 22), y: y(d.best) + 24, "text-anchor": "middle"}, sec(d.best)));
    box.append(g);
  });
  box.append(svg("text", {x: 0, y: H - 8}, date(list[0].at)));
  if (list.length > 1) box.append(svg("text", {x: W, y: H - 8, "text-anchor": "end"}, date(list[list.length - 1].at)));
  return box;
}

/** Which track a day was flown on. @param {Day} d */
function trackOf(d) {
  const all = /** @type {Past} */ (past).tracks, pick = /** @type {HTMLSelectElement} */ (el("select")); pick.setAttribute("aria-label", "Track");
  for (const [v, t] of [["", "No track"], ...all.map(t => [t.k, t.name]), ["+", "New track"]]) { const o = /** @type {HTMLOptionElement} */ (el("option", "", t)); o.value = v; o.selected = v === d.track; pick.append(o); }
  const to = (/** @type {string} */ k) => ({move: d.s.map(s => ({s, track: k, place: k ? placeAt(daysAll(), k, d.at) : 1}))});
  pick.onchange = () => {
    if (pick.value !== "+") return void act(() => ask("change", to(pick.value)));
    const input = /** @type {HTMLInputElement} */ (el("input")); input.placeholder = "Name"; input.maxLength = 40; input.setAttribute("aria-label", "The new track's name");
    const k = [...crypto.getRandomValues(new Uint8Array(8))].map(b => b.toString(16).padStart(2, "0")).join("");
    const form = el("form", "new", input, el("button", "quiet", "Save")); form.onsubmit = e => { e.preventDefault(); if (input.value.trim()) act(() => ask("change", {track: {k, name: input.value}, ...to(k)})); };
    pick.replaceWith(form); input.focus();
  };
  return pick;
}
const daysAll = () => past ? namesIn(past).flatMap(n => daysOf(/** @type {Past} */ (past), n)) : [];

/** @param {string} n */ const called = n => n || "No name";
let redraw = () => {};
function draw() {
  if (!past) return;
  const names = namesIn(past); main.className = "";
  const foot = footer(names);
  if (!names.length) { redraw = () => {}; return main.replaceChildren(el("div", "blank", el("h1", "", "No laps yet")), foot); }
  if (!names.includes(name)) name = names[0];
  const all = daysOf(past, name), here = past.tracks.filter(t => all.some(d => d.track === t.k)).sort((a, b) => all.findIndex(d => d.track === a.k) - all.findIndex(d => d.track === b.k)), none = all.some(d => !d.track);
  if (track === null || !(track ? here.some(t => t.k === track) : none)) { track = here[0]?.k ?? ""; place = 0; }
  const on = all.filter(d => d.track === track), places = track ? [...new Set(on.map(d => d.place))].sort((a, b) => b - a) : [];
  if (track && !places.includes(place)) place = places[0];
  const days = track ? on.filter(d => d.place === place) : on, laps = days.flatMap(d => d.laps), s = packStats(laps), record = days.findLast(d => d.best === s.best);
  /** @type {Node[]} */ const top = [];
  if (names.length > 1) top.push(tabs(names.map(n => [n, called(n)]), name, k => { name = k; open = ""; }));
  top.push(tabs([...here.map(t => /** @type {[string, string]} */ ([t.k, t.name])), .../** @type {[string, string][]} */ (none ? [["", "No track"]] : [])], track, k => { track = k; place = 0; open = ""; }));
  // Laps are compared only where they can be: on one track, with the timer in one place.
  if (places.length > 1) top.push(tabs(places.map(p => [String(p), p === places[0] ? `Since ${date(/** @type {Day} */ (on.findLast(d => d.place === p)).at)}` : `Before ${date(/** @type {Day} */ (on.findLast(d => d.place === p + 1) ?? on[0]).at)}`]), String(place), k => { place = +k; open = ""; }));
  const facts = [["Days", String(days.length)], ["Laps", String(s.n)], ["Average", sec(s.avg)], ["Latest", sec(days[0].best)]].map(([t, v]) => el("span", "", t, el("b", "", v)));
  const plot = el("div"), list = el("ol", "days", el("li", "heads", ...["Day", "Laps", "Average", "Best"].map(t => el("span", "", t))), ...days.map(row));
  /** @param {Day} d */ function row(d) {
    const p = packStats(d.laps), id = `${d.date} ${d.track} ${d.place}`, li = el("li");
    const b = button("", "", () => { open = open === id ? "" : id; draw(); }); b.setAttribute("aria-expanded", String(open === id));
    b.append(el("span", "when", date(d.at)), el("span", "", String(p.n)), el("span", "avg", sec(p.avg)), el("b", track && d === record ? "fast" : "", sec(d.best))); li.append(b);
    if (open === id) li.append(el("div", "day", ...d.runs.map(r => { const best = Math.min(...r); return el("p", "", ...r.map(ms => el("span", ms === d.best ? "fast" : ms === best ? "peak" : "", sec(ms)))); }),
      el("div", "do", trackOf(d), twice(`day ${id}`, "Delete", `Delete ${called(name)}'s laps this day?`, () => act(() => ask("change", {drop: d.s.map(s => ({s, name, from: d.from, to: d.to}))}))))));
    return li;
  }
  const big = track ? [el("b", "big", sec(s.best)), el("span", "cap", `Best lap, ${date(/** @type {Day} */ (record).at)}`), el("div", "facts", ...facts)] : [el("h1", "", "No track"), el("p", "", "Pick a track for each day to compare them.")];
  main.replaceChildren(...top, el("div", "report", el("section", "", ...big, ...(track ? [el("div", "card", el("h2", "", "Best lap each day"), plot)] : [])), el("section", "", list)), foot);
  redraw = track ? () => { if (plot.clientWidth) plot.replaceChildren(chart(days, plot.clientWidth)); } : () => {}; redraw();
}
/** @param {string[]} names */
function footer(names) {
  const p = /** @type {Past} */ (past), box = el("footer", "", ...(failed ? [el("p", "warn", failed)] : [])), more = button("Keys and deleting", "quiet", () => { keys = !keys; armed = ""; draw(); }); more.setAttribute("aria-expanded", String(keys)); box.append(more);
  if (!keys) return box;
  if (fresh) {
    const input = /** @type {HTMLInputElement} */ (el("input")); input.value = fresh; input.readOnly = true; input.setAttribute("aria-label", "Recovery link"); input.onfocus = () => input.select();
    box.append(el("div", "do", el("span", "", "Save this link"), input, button("Copy", "quiet", () => { input.select(); navigator.clipboard?.writeText(fresh).catch(e => console.warn(e)); })));
  }
  const renew = (/** @type {string} */ what) => act(async () => { const r = await ask("renew", {what}); if (what === "all") { own = {id: /** @type {any} */ (own).id, key: r.url.split(".").pop()}; sessionStorage.setItem(KEPT, JSON.stringify(own)); } fresh = r.url; });
  box.append(el("div", "do", ...(p.you === "recovery" ? [button("New recovery link", "quiet", () => renew("recovery")), twice("all", "Shut out all other keys", "Dongles must be linked again. Go on?", () => renew("all"))] : []),
    ...(names.length > 1 ? [twice("forget", `Delete ${called(name)}'s laps`, "Delete them for good?", () => act(() => ask("change", {forget: name})))] : []),
    twice("erase", "Delete the history", "Delete everything for good?", async () => { try { await ask("erase"); blank("gone"); } catch (e) { console.error(e); failed = "Not deleted. Try again."; draw(); } })));
  return box;
}
addEventListener("resize", () => redraw()); addEventListener("hashchange", () => location.reload());

if (!own) blank(""); else ask("look").then(p => { past = p; draw(); }, e => { if (e.why === "key" || e.why === "gone") return blank(e.why); console.error(e); main.className = "blank"; main.replaceChildren(el("h1", "", "No answer"), button("Try again", "act", () => location.reload())); });
