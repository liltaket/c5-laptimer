// A pack report. The laps are in the address after the #, so they never reach a server.
import { COLORS, onColor, packStats, plus, readPack, sec } from "./laps.js";
/** @typedef {import("./laps.js").Pack} Pack */

const main = /** @type {HTMLElement} */ (document.getElementById("main"));
/** @param {string} tag @param {string} [cls] @param {(Node|string)[]} kids */
function el(tag, cls = "", ...kids) { const e = document.createElement(tag); if (cls) e.className = cls; e.append(...kids); return e; }
/** @param {string} tag @param {Record<string, string|number>} at @param {string} [text] */
function svg(tag, at, text) { const e = document.createElementNS("http://www.w3.org/2000/svg", tag); for (const [k, v] of Object.entries(at)) e.setAttribute(k, String(v)); if (text !== undefined) e.textContent = text; return e; }
const day = (/** @type {number} */ t) => t ? new Date(t).toLocaleString([], {day: "numeric", month: "short", hour: "2-digit", minute: "2-digit"}) : "";
const within = (/** @type {number|null} */ ms) => ms === null ? "–" : `±${sec(ms || 1)}`;

/** Where the bars go: shared by the page's chart and the picture's.
 * @param {number[]} lost @param {number} w @param {number} h @param {number} widest */
function bars(lost, w, h, widest) {
  const top = Math.max(...lost) || 1, step = w / lost.length, wide = Math.min(widest, step - 2);
  return lost.map((ms, i) => ({x: step * i + (step - wide) / 2, w: wide, h: ms / top * h, mid: step * (i + .5), step}));
}

/** @param {Pack} p @param {number} W as wide as it is shown, so that its text keeps its size */
function chart(p, W) {
  const s = packStats(p.laps), H = 230, base = 256, box = svg("svg", {class: "chart", viewBox: `0 0 ${W} 284`, role: "img", "aria-label": `Time lost to the best lap, lap by lap. ${s.n} laps.`});
  const list = bars(s.lost, W, H - 24, 24);
  box.append(svg("line", {class: "z", x1: 0, x2: W, y1: base, y2: base}));
  list.forEach((b, i) => {
    const g = svg("g", {tabindex: 0}), r = Math.min(4, b.h, b.w / 2), y = base - b.h, best = i === s.bestAt, say = best ? `best ${sec(p.laps[i])}` : plus(s.lost[i]);
    const x = Math.min(Math.max(b.mid, 30), W - 30);
    g.append(svg("rect", {class: "hot", x: b.mid - b.step / 2, y: 0, width: b.step, height: 284}));
    if (best) g.append(svg("circle", {class: "f", cx: b.mid, cy: base, r: Math.min(5, b.w / 2 + 1)}));
    else g.append(svg("path", {class: i === s.worst ? "w" : "b", d: `M${b.x} ${base}V${y + r}q0 ${-r} ${r} ${-r}H${b.x + b.w - r}q${r} 0 ${r} ${r}V${base}z`}));
    g.append(svg("text", {class: "v tip", x, y: y - 9, "text-anchor": "middle"}, say));
    if (i === s.worst && s.lost[i]) g.append(svg("text", {class: "v fix", x, y: y - 9, "text-anchor": "middle"}, say));
    const every = Math.ceil(s.n / Math.min(16, W / 26));
    if (i % every === 0) g.append(svg("text", {x: b.mid, y: 278, "text-anchor": "middle"}, String(i + 1)));
    box.append(g);
  });
  return box;
}

/** The picture to share: 1080 x 1350, in the colours the page has now. @param {Pack} p @returns {Promise<Blob>} */
export async function picture(p) {
  await Promise.all(["400 40px Geist", "600 40px Geist"].map(f => document.fonts.load(f)));
  const W = 1080, H = 1350, M = 84, c = document.createElement("canvas"), g = /** @type {CanvasRenderingContext2D} */ (c.getContext("2d")), s = packStats(p.laps);
  c.width = W; c.height = H;
  const probe = document.createElement("i"); document.body.append(probe);
  const color = (/** @type {string} */ v) => { probe.style.color = `var(--${v})`; return getComputedStyle(probe).color; };
  const [bg, ink, ink2, ink3, line, fast] = ["bg", "ink", "ink-2", "ink-3", "line", "fast"].map(color); probe.remove();
  /** @param {string} t @param {number} x @param {number} y @param {number} size @param {{w?: number, f?: string, a?: CanvasTextAlign, max?: number, sp?: number}} [o] */
  const text = (t, x, y, size, {w = 400, f = ink, a = "left", max, sp = 0} = {}) => {
    g.font = `${w} ${size}px Geist, system-ui, sans-serif`; g.letterSpacing = `${sp * size}px`; g.fillStyle = f; g.textAlign = a;
    if (max) while (t && g.measureText(t).width > max) t = `${[...t.replace(/…$/, "")].slice(0, -1).join("")}…`;
    g.fillText(t, x, y); return g.measureText(t).width;
  };
  g.fillStyle = bg; g.fillRect(0, 0, W, H);
  // who
  let x = M;
  if (p.ch) { g.fillStyle = COLORS[p.c]; g.beginPath(); g.roundRect(M, 88, 96, 60, 17); g.fill(); text(p.ch, M + 48, 130, 34, {w: 650, f: onColor(p.c), a: "center"}); x += 120; }
  text(p.name, x, 134, 48, {w: 600, sp: -.02, max: W - M - x - 300}); text(day(p.at), W - M, 131, 30, {f: ink3, a: "right"});
  // the best lap
  let size = 330; g.font = `600 ${size}px Geist`; g.letterSpacing = `${-.06 * size}px`; size = Math.min(size, size * (W - 2 * M) / g.measureText(sec(s.best)).width);
  text(sec(s.best), M - size * .05, 450, size, {w: 600, sp: -.06}); text("Best lap", M, 528, 42, {w: 600, f: fast, sp: -.01});
  // the pack in numbers
  g.fillStyle = line; g.fillRect(M, 588, W - 2 * M, 2);
  [["Laps", String(s.n)], ["Average", sec(s.avg)], ["Varies", within(s.even)], ["Time lost", sec(s.lostAll) === "–" ? "0.00" : sec(s.lostAll)]].forEach(([t, v], i) => { const at = M + (W - 2 * M) / 4 * i; text(t, at, 650, 30, {f: ink3}); text(v, at, 712, 54, {w: 550, sp: -.035}); });
  // where it was lost
  g.fillStyle = line; g.fillRect(M, 768, W - 2 * M, 2);
  text("Time lost to the best lap", M, 836, 34, {w: 600, sp: -.01});
  const base = 1168, list = bars(s.lost, W - 2 * M, 236, 42);
  g.fillStyle = line; g.fillRect(M, base, W - 2 * M, 2);
  list.forEach((b, i) => {
    if (i === s.bestAt) { g.fillStyle = fast; g.beginPath(); g.arc(M + b.mid, base + 1, 10, 0, 7); g.fill(); }
    else if (b.h > 0) { g.fillStyle = i === s.worst ? ink : ink3; g.beginPath(); g.roundRect(M + b.x, base - b.h, b.w, b.h, [Math.min(7, b.h, b.w / 2), Math.min(7, b.h, b.w / 2), 0, 0]); g.fill(); }
    if (i === s.worst && s.lost[i]) text(plus(s.lost[i]), Math.min(Math.max(M + b.mid, M + 50), W - M - 50), base - b.h - 16, 32, {w: 550, a: "center"});
    if (i % Math.ceil(s.n / 16) === 0) text(String(i + 1), M + b.mid, base + 46, 26, {f: ink3, a: "center"});
  });
  const mark = new Path2D(document.querySelector(".mark path")?.getAttribute("d") ?? ""); g.save(); g.translate(W - M - 52, H - 96); g.scale(.065, .065); g.fillStyle = ink2; g.fill(mark); g.restore();
  return new Promise((ok, no) => c.toBlob(b => b ? ok(b) : no(new Error("no picture")), "image/png"));
}

let redraw = () => {};
function draw() {
  const p = readPack(location.hash);
  if (!p) { main.className = "blank"; main.replaceChildren(el("h1", "", "No laps in this link"), el("p", "", "Open the report from the timer's page.")); return; }
  const s = packStats(p.laps), chip = el("span", "chip", p.ch); chip.style.setProperty("--c", COLORS[p.c]); chip.style.setProperty("--on", onColor(p.c));
  const share = /** @type {HTMLButtonElement} */ (el("button", "act")), name = `pack-${p.at ? new Date(p.at).toISOString().slice(0, 10) : "report"}.png`;
  const canShare = !!navigator.canShare?.({files: [new File([""], name, {type: "image/png"})]});
  share.textContent = canShare ? "Share picture" : "Save picture";
  share.onclick = async () => {
    const file = new File([await picture(p)], name, {type: "image/png"});
    if (canShare) try { return await navigator.share({files: [file]}); } catch (e) { if (/** @type {Error} */ (e).name === "AbortError") return; console.warn(e); }   // refused: saved instead
    const a = document.createElement("a"); a.href = URL.createObjectURL(file); a.download = name; a.click(); setTimeout(() => URL.revokeObjectURL(a.href), 10000);
  };
  const facts = [["Laps", String(s.n)], ["Average", sec(s.avg)], ["Varies", within(s.even)], ["Time lost", (s.lostAll / 1000).toFixed(2)]].map(([t, v]) => el("span", "", t, el("b", "", v)));
  const left = el("section", "", el("div", "who", ...(p.ch ? [chip] : []), p.name, el("time", "", day(p.at))), el("b", "big", sec(s.best)), el("span", "cap", "Best lap"), el("div", "facts", ...facts), share);
  const all = el("details", "all", el("summary", "", "Every lap"), el("ol", "laps", ...p.laps.map((ms, i) => el("li", i === s.bestAt ? "best" : "", el("span", "", `Lap ${i + 1}`), el("em", "", i === s.bestAt ? "best" : plus(s.lost[i])), el("b", "", sec(ms))))));
  const plot = el("div");
  const right = el("section", "", el("div", "card", el("h2", "", "Time lost to your best lap"), el("p", "", s.lost[s.worst] ? `Lap ${s.worst + 1} cost the most.` : ""), plot), all);
  main.className = ""; main.replaceChildren(el("div", "report", left, right));
  redraw = () => plot.replaceChildren(chart(p, plot.clientWidth)); redraw();
}
addEventListener("hashchange", draw); addEventListener("resize", () => redraw()); draw();
