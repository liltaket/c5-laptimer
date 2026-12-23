// The little the pages share for drawing. Text is only ever set as text.
import { COLORS, onColor } from "./laps.js";
/** @param {string} tag @param {string} [cls] @param {(Node|string)[]} kids */
export function el(tag, cls = "", ...kids) { const e = document.createElement(tag); if (cls) e.className = cls; e.append(...kids); return e; }
/** @param {string} tag @param {Record<string, string|number>} at @param {string} [text] */
export function svg(tag, at, text) { const e = document.createElementNS("http://www.w3.org/2000/svg", tag); for (const [k, v] of Object.entries(at)) e.setAttribute(k, String(v)); if (text !== undefined) e.textContent = text; return e; }
/** @param {HTMLElement} e @param {{c: number}} p */
export const paint = (e, p) => { e.style.setProperty("--c", COLORS[p.c]); e.style.setProperty("--on", onColor(p.c)); };
