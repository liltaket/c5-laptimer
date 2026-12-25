const $ = id => document.getElementById(id);
// The tab and home-screen icons: the brand mark, white on black, drawn from the one in the sidebar so its
// shape lives in one place. The tab takes the SVG; iOS wants a PNG for the home screen, made here once.
{ const d = document.querySelector(".brand svg path")?.getAttribute("d");
  const mark = (pad, rx) => `<svg xmlns="http://www.w3.org/2000/svg" viewBox="${-pad} ${-pad} ${800 + 2 * pad} ${800 + 2 * pad}">`
    + `<rect x="${-pad}" y="${-pad}" width="${800 + 2 * pad}" height="${800 + 2 * pad}" rx="${rx}" fill="#000"/><path fill="#fff" d="${d}"/></svg>`;
  const link = (rel, href, type) => document.head.appendChild(Object.assign(document.createElement("link"), {rel, href, ...(type ? {type} : {})}));
  if (d) {
    link("icon", "data:image/svg+xml," + encodeURIComponent(mark(40, 190)), "image/svg+xml");
    const img = new Image();   // iOS rounds the corners itself: a full square with room around the mark
    img.onload = () => { const c = Object.assign(document.createElement("canvas"), {width: 180, height: 180}); c.getContext("2d").drawImage(img, 0, 0, 180, 180); link("apple-touch-icon", c.toDataURL("image/png")); };
    img.src = "data:image/svg+xml," + encodeURIComponent(mark(150, 0));
  } }
const cap = s => s && s[0].toUpperCase() + s.slice(1);
const icon = (d, n = 20, line = 1.7, cls = "") => `<svg ${cls && `class="${cls}" `}width="${n}" height="${n}" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="${line}" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">${d}</svg>`;
// Buttons side by side, one of them chosen (placeKnob). list: [value, text].
const seg = (id, what, key, list, attrs = "") => `<div class="seg sm" id="${id}" role="group" aria-label="${what}"><i></i>${list.map(([v, t]) => `<button data-${key}="${v}"${attrs}>${t}</button>`).join("")}</div>`;
const replay = (el, cls) => { el.classList.remove(cls); void el.offsetWidth; el.classList.add(cls); };   // a style's animation, from its start
const soundIcon = (on, here = true) => icon(`<path d="M11 5 6.5 9H3v6h3.5L11 19z"/>${!on ? `<path d="m15.5 9.5 5 5M20.5 9.5l-5 5"/>` : here ? `<path d="M15 9.2a4 4 0 0 1 0 5.6M17.8 6.5a8 8 0 0 1 0 11"/>` : ""}`);
let soundBlocked = false;   // the browser plays nothing before a tap
const TAB = Math.random().toString(36).slice(2);
let speaker = null;         // the tab that speaks: {id, at: when it took over}, as far as this tab knows
// Put new HTML into an element, changing only the text and attributes that differ: a panel that
// updates several times a second then keeps its nodes, its scroll position and the tap under a finger.
const drawn = new WeakMap();   // element: {html it was given last, is: how that then read}
function morph(el, html) {
  const d = drawn.get(el); if (d?.html === html && d.is === el.innerHTML) return;   // it stands there as it was left
  const t = document.createElement("template"); t.innerHTML = html;
  (function sync(a, b) {
    const an = [...a.childNodes], bn = [...b.childNodes];
    bn.forEach((y, i) => {
      const x = an[i];
      if (!x) a.appendChild(y.cloneNode(true));
      else if (x.nodeType !== y.nodeType || x.nodeName !== y.nodeName) a.replaceChild(y.cloneNode(true), x);
      else if (x.nodeType === 3) { if (x.nodeValue !== y.nodeValue) x.nodeValue = y.nodeValue; }
      else if (x.nodeType === 1) {
        for (const {name, value} of [...y.attributes]) if (x.getAttribute(name) !== value) x.setAttribute(name, value);
        for (const {name} of [...x.attributes]) if (!y.hasAttribute(name)) x.removeAttribute(name);
        sync(x, y);
      }
    });
    for (let i = an.length - 1; i >= bn.length; i--) an[i].remove();
  })(el, t.content);
  drawn.set(el, {html, is: el.innerHTML});
}
const setText = (el, t) => { if (el && el.textContent !== String(t)) el.textContent = t; };
// Parts drawn anew lose the focused control: give focus to the one that took its place.
function keepFocus(draw) {
  const a = document.activeElement, data = a ? [...a.attributes].filter(x => x.name.startsWith("data-")) : [];
  draw();
  if (!a || a.isConnected || (!a.id && !data.length)) return;
  const at = document.querySelector(a.id ? `#${CSS.escape(a.id)}` : a.localName + data.map(x => `[${x.name}="${CSS.escape(x.value)}"]`).join(""));
  at?.focus({preventScroll: true});
}
// Motion: one helper, so "reduce motion" in the system settings stops all of it.
const calm = matchMedia("(prefers-reduced-motion: reduce)");
const motion = (el, frames, ms = 220) => calm.matches || !el?.animate ? null : el.animate(frames, {duration: ms, easing: "cubic-bezier(.3,.7,.2,1)"});
// Where there is nothing to show because no channel is on: a way straight to the channels.
// Before the timer's channels arrive: say only what is known.
const READING = "Reading the race from the timer…";
const noChannelsYet = () => flying() ? "Shown when the simulator is off." : !reachable ? `${cap(server())} does not answer.` : unread() ? "The timer cannot be read." : reading ? READING : !st ? "Connecting…"
  : safeMode() ? `The timer is in safe mode, so nothing is timed. <a href="#settings" data-sec="restart">Restart it</a>.` : "Waiting for the timer's channels.";
const noChannels = () => `No channels are on. <a href="#settings" data-sec="channels">Turn some on</a>.`;
const esc = s => String(s).replace(/[&<>"']/g, c => ({"&":"&amp;","<":"&lt;",">":"&gt;",'"':"&quot;","'":"&#39;"}[c]));

