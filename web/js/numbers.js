// ---------- numbers ----------
const sec = ms => ms ? (ms / 1000).toFixed(2) : "–";
const sec1 = ms => (ms / 1000).toFixed(1);
function clockParts(ms) { ms = Math.max(0, ms); const m = Math.floor(ms / 60000), s = Math.floor(ms % 60000 / 1000), d = Math.floor(ms % 1000 / 100); return [`${m}:${String(s).padStart(2, "0")}`, `.${d}`]; }
const mmss = ms => clockParts(ms).join("");
const fast3 = laps => laps.length < 3 ? 0 : laps.slice().sort((a, b) => a - b).slice(0, 3).reduce((a, b) => a + b);
const best3Of = laps => { let b = 0; for (let i = 2; i < laps.length; i++) { const l = laps.slice(i - 2, i + 1), s = l[0] + l[1] + l[2]; if (l.every(Boolean) && (!b || s < b)) b = s; } return b; };   // in a row: a 0 is the start of a new run
const bestOf = laps => laps.reduce((b, l) => l && (!b || l < b) ? l : b, 0);   // a 0 is none, here and above: also a lap that the timer doubts
const avgOf = laps => laps.length ? laps.reduce((a, b) => a + b, 0) / laps.length : 0;
