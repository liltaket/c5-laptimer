// The history as a pilot could see it: a row below Share. Put inside the timer's page by run.mjs.
{
const root = document.createElement("div"); root.className = "shr hst"; document.querySelector(".shr").after(root);
root.innerHTML = `<button class="shr-b" id="hst-b" aria-expanded="false"><svg width="20" height="20" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M4 5v5h5M4.6 10A8 8 0 1 1 4 13.5M12 8v4.5l3 1.8"/></svg><span>History</span><i></i></button><div class="shr-g"><div class="shr-p" id="hst-p"></div></div>`;
document.head.append(Object.assign(document.createElement("style"), {textContent: `
.hst .shr-b.on i{animation:none} .hst .shr-p{font-size:13px} .hst-l{margin:10px 0 6px;color:var(--ink-3);font-size:12px} .hst-w{display:flex;flex-wrap:wrap;gap:6px} .hst-w .btn{height:32px;padding:0 10px;font-size:13px;font-weight:500} .hst-w .btn[aria-pressed=true]{background:var(--ink);color:var(--bg);border-color:var(--ink)}
.hst select,.hst input{width:100%;height:36px;padding:0 10px;border:1px solid var(--line);border-radius:9px;background:var(--bg);color:var(--ink);font:inherit} .hst form{display:grid;grid-template-columns:1fr auto;gap:6px} .hst form .btn{height:36px;padding:0 12px}
@media (max-width:1099px){.hst-w .btn,.hst select,.hst input,.hst form .btn{height:44px;font-size:15px}} @media (max-width:720px){.hst{margin-left:-8px!important}}`}));

const MINE = "c5hist-page", kept = {names: null, tracks: [], leg: null, ...keepJson(MINE, {})}, keepIt = () => keepWrite(MINE, JSON.stringify(kept));
if (location.hash === "#other") { for (const k of ["c5history", MINE]) keepWrite(k, null); Object.assign(kept, {names: null, tracks: [], leg: null}); history.replaceState(null, "", location.pathname); }
let s = {step: "off"}, there = null, naming = false, sure = "", wrong = "", starting = !!kept.starting;
const say = x => { s = x; drawHistory(); }, past = makeShare({base: CLOUD, kind: "history", gap: 60000, beat: 0, read: k => keepRead(k), write: (k, t) => keepWrite(k, t), say, ask: (...a) => document.querySelector(".cov").textContent.endsWith("off") ? Promise.reject(new TypeError("no coverage")) : fetch(...a)});
const dongle = async body => { const r = await fetch("/dongle", body ? {method: "POST", body: JSON.stringify(body)} : {}); if (!r.ok) throw new Error(`the dongle: ${r.status}`); return r.json(); };
const post = async (id, act, body) => { const r = await fetch(`${CLOUD}/api/history/${id}/${act}`, {method: "POST", body: JSON.stringify(body)}), d = await r.json(); if (!r.ok) throw Object.assign(new Error(d.error), {why: d.error}); return d; };
const here = () => past.keys().id && past.keys().id === there?.id;   // this computer has been told to use what the dongle has
/** Laps flown before the first choice of a track count to it; a later choice counts from now. */
function choose(track) { const b = boot(), l = kept.leg; kept.leg = l?.boot === b && (l.track || !track) && l.used ? {boot: b, n: l.n + 1, from: Math.round(timerNow()), track, used: true} : {boot: b, n: l?.boot === b ? l.n : 0, from: l?.boot === b ? l.from : 0, track, used: true}; if (track && !kept.tracks.some(t => t.k === track.k && t.place === track.place)) kept.tracks = [track, ...kept.tracks.filter(t => t.k !== track.k)]; keepIt(); sync(); past.retry(); drawHistory(); }   // what the pilot chooses goes up at once
function sync() { if (!here() || !kept.names?.length || !st?.slots) return; if (kept.leg?.boot !== boot()) kept.leg = {boot: boot(), n: 0, from: 0, track: null}; const v = historyView(kept.names, kept.leg); if (v?.laps.length) past.sync(v); }
setInterval(sync, 2000);
async function tracksIn() { try { const p = await post(past.keys().id, "look", {key: past.keys().key}); for (const t of p.tracks) { const place = Math.max(1, ...p.sessions.filter(x => x.track === t.k).map(x => x.place)), i = kept.tracks.findIndex(x => x.k === t.k); if (i < 0) kept.tracks.push({...t, place}); else kept.tracks[i] = {...t, place: Math.max(place, kept.tracks[i].place)}; } keepIt(); drawHistory(); } catch (e) { console.warn("The history's tracks:", e); } }

function drawHistory() {
  const b = $("hst-b"), on = here() && s.step === "live"; b.classList.toggle("on", on); b.classList.toggle("wait", !!(on && s.waiting));
  if (!root.classList.contains("open")) return;
  const btn = (act, text, cls = "") => `<button class="btn ${cls}" data-h="${act}">${text}</button>`, head = (t, l = "", warn = false) => `<div class="shr-s ${warn ? "warn" : ""}" role="status"><b>${t}</b>${l}</div>`;
  const paste = `<form data-h="link"><input name="link" placeholder="Recovery link" aria-label="Recovery link" autocomplete="off"><button class="btn">Open</button></form>`;
  let html;
  if (!there) html = head("The dongle does not answer");
  else if (here() && s.step === "stopped") html = head(s.why === "key" ? "This key no longer works" : s.why === "gone" ? "The history is deleted" : "Not saved", s.why === "full" ? "No more room today" : "", true) + (s.why === "key" ? `<p class="hst-l">Your recovery link opens it again</p>${paste}` : `<div class="shr-a">${s.why === "gone" ? btn("start", "Start a new one", "dark full") : btn("again", "Try again", "full")}</div>`);
  else if (s.step === "opening") html = head(s.waiting ? "Waiting for coverage" : "Opening", "", s.waiting);
  else if (there.id && !here() || !there.id && past.keys().id && s.left) html = there.id ? head("This dongle has a history", "Open to see it and add laps") + `<div class="shr-a">${btn("use", "Open it here", "dark full")}</div>` : head("Waiting for coverage", `${s.left} laps for your other history`, true);
  else if (!there.id) html = head("Keep laps from day to day") + `<div class="shr-a">${btn("start", "Keep a history", "dark full")}</div><p class="hst-l">Or open one you have</p>${paste}`;
  else {
    const names = [...new Set((shareView()?.pilots ?? []).map(p => p.name))], t = kept.leg?.boot === boot() ? kept.leg.track : null, last = kept.tracks[0];
    html = head(s.waiting ? "Waiting for coverage" : "Saved", s.left ? `${s.left} lap${s.left > 1 ? "s" : ""} wait here` : kept.names?.length ? "" : "Choose whose laps to keep", s.waiting)
      + (s.url ? `<p class="hst-l">Save this link. It opens your history without the dongle.</p><input readonly value="${esc(s.url)}" id="hst-u" aria-label="Recovery link"><div class="shr-a">${btn("copy", "Copy")}${btn("saved", "I saved it", "dark")}</div>` : "")
      + `<p class="hst-l">Keep laps for</p><div class="hst-w">${names.map(n => `<button class="btn" data-h="who" data-n="${esc(n)}" aria-pressed="${!!kept.names?.includes(n.toLowerCase())}">${esc(n)}</button>`).join("")}</div>`
      + `<p class="hst-l">Track</p>` + (naming ? `<form data-h="name"><input name="name" maxlength="40" placeholder="Name" aria-label="The new track's name"><button class="btn">Save</button></form>`
        : `<select id="hst-t" aria-label="Track"><option value="">None</option>${kept.tracks.map(x => `<option value="${esc(x.k)}" ${t?.k === x.k ? "selected" : ""}>${esc(x.name)}</option>`).join("")}<option value="+">New track</option></select>`)
      + (!t && last && !naming ? `<div class="shr-a">${btn("last", `${esc(last.name)}?`, "full")}</div>` : t ? `<div class="shr-a">${btn("moved", sure === "moved" ? "New place from now?" : "Timer moved", "full")}</div>` : "")
      + `<div class="shr-a">${btn("look", "See history", "dark full")}${btn("key", sure === "key" ? "Change it?" : "New key")}${btn("off", sure === "off" ? s.left ? "Lose what waits?" : "Sure?" : "Stop here")}</div>`;
  }
  if (root.contains(document.activeElement) && ["INPUT", "SELECT"].includes(document.activeElement.tagName) && $("hst-p").dataset.is === html.replace(/<b>.*?<\/div>/, "")) return;
  $("hst-p").dataset.is = html.replace(/<b>.*?<\/div>/, "");
  morph($("hst-p"), html + (wrong ? `<p class="hst-l" style="color:var(--warn)">${wrong}</p>` : ""));
}
async function doIt(act, el) {
  wrong = "";
  if (["key", "off", "moved"].includes(act) && sure !== act) { sure = act; setTimeout(() => { if (sure === act) { sure = ""; drawHistory(); } }, 4000); return drawHistory(); }
  sure = "";
  if (["start", "use"].includes(act) && past.keys().id && s.left) throw Object.assign(new Error("another history has laps to send"), {why: "wait"});   // never thrown away for another dongle
  if (act === "start") { past.forget(); starting = kept.starting = true; keepIt(); past.start(); }
  else if (act === "use") { past.use(there.id, there.key); tracksIn(); }
  else if (act === "again") past.use(past.keys().id, past.keys().key);
  else if (act === "who") { const n = el.dataset.n.toLowerCase(); kept.names = kept.names?.includes(n) ? kept.names.filter(x => x !== n) : [...kept.names ?? [], n]; keepIt(); sync(); past.retry(); }
  else if (act === "last") choose(kept.tracks[0]);
  else if (act === "moved") { const t = kept.leg.track; kept.tracks = kept.tracks.filter(x => x.k !== t.k); choose({...t, place: t.place + 1}); }
  else if (act === "look") window.open(`${CLOUD}/h#${past.keys().id}.${past.keys().key}`, "_blank", "noopener");
  else if (act === "copy") { $("hst-u").select(); toast(document.execCommand("copy") ? "Link copied" : "Copy it by hand"); }
  else if (act === "saved") past.saved();
  else if (act === "off") past.forget();
  else if (act === "key") { const {id, key} = past.keys(), r = await post(id, "renew", {key, what: "dongle"}); await dongle({id, key: r.key}); there = {id, key: r.key}; past.use(id, r.key); await post(id, "look", {key: r.key}); toast("The dongle has a new key"); }   // the old one stops once the new one is used
  drawHistory();
}
const bad = e => { console.error(e); wrong = e.why === "key" ? "That link no longer works" : e.why === "gone" ? "That history is deleted" : e.why === "wait" ? "Laps for your other history wait for coverage" : e.why === "full" ? "It has as many dongles as it can" : "It did not work. Try again."; drawHistory(); };
root.addEventListener("click", e => { const el = e.target.closest("button[data-h]"); if (el) doIt(el.dataset.h, el).catch(bad); });
root.addEventListener("change", e => { if (e.target.id !== "hst-t") return; if (e.target.value === "+") { naming = true; e.target.blur(); drawHistory(); $("hst-p").querySelector("[name=name]").focus(); } else choose(kept.tracks.find(t => t.k === e.target.value) ?? null); });
root.addEventListener("submit", e => {
  e.preventDefault(); const f = e.target, text = f.elements[0].value.trim(); if (!text) return; document.activeElement.blur();
  if (f.dataset.h === "name") { naming = false; return choose({k: [...crypto.getRandomValues(new Uint8Array(8))].map(b => b.toString(16).padStart(2, "0")).join(""), name: text, place: 1}); }
  const m = /#([\w-]{22})\.([\w-]{43})$/.exec(text); wrong = m ? "" : "That is not a recovery link"; if (!m) return drawHistory();
  post(m[1], "renew", {key: m[2], what: "dongle"}).then(async r => { await dongle({id: m[1], key: r.key}); there = {id: m[1], key: r.key}; past.use(m[1], r.key); tracksIn(); drawHistory(); }).catch(bad);
});
$("hst-b").onclick = async () => {
  const open = root.classList.toggle("open"); $("hst-b").setAttribute("aria-expanded", open); if (open) document.querySelector(".shr:not(.hst)").classList.remove("open"); drawHistory();
};
$("shr-b").addEventListener("click", () => root.classList.remove("open"));
document.addEventListener("pointerdown", e => { if (innerWidth < 1100 && !root.contains(e.target)) root.classList.remove("open"); });
// A new history: its key goes to the dongle before anything else is done with it.
let saving = false;   // a page left in between goes on with it: see below
setInterval(() => { const k = past.keys(); if (starting && there && !there.id && k.id && s.step === "live" && !saving) { saving = true; dongle(k).then(() => { there = k; starting = kept.starting = false; keepIt(); drawHistory(); }).catch(bad).finally(() => { saving = false; }); } }, 1000);
dongle().then(d => { there = d; const k = past.keys(); if (d.id && d.id === k.id) { past.use(d.id, d.key); tracksIn(); } drawHistory(); }, e => { console.error(e); drawHistory(); });
past.tell();
}
