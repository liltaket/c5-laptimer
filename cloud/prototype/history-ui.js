// The history as a pilot could see it, until the timer's page has a place for it: a button at the bottom right and a card. Put at the
// end of the timer's page by run.mjs, in a function of its own.
{
const root = document.body.appendChild(Object.assign(document.createElement("div"), {className: "hst"}));
root.innerHTML = `<div class="fcard" id="hst-p" role="group" aria-label="History" hidden></div><button class="hst-b" id="hst-b" aria-expanded="false" aria-controls="hst-p">History<i></i></button>`;
const panel = $("hst-p");
document.head.append(Object.assign(document.createElement("style"), {textContent: `
.hst{font-size:13px} .hst-b{position:fixed;right:14px;bottom:62px;z-index:60;display:flex;align-items:center;gap:8px;height:40px;padding:0 14px;border:1px dashed var(--ink-3);border-radius:20px;background:var(--bg);font-size:13px;color:var(--ink-2)} .hst-b i{display:none;width:8px;height:8px;border-radius:50%;background:var(--warn)} .hst-b.behind i{display:block} #hst-p{right:14px;bottom:112px;z-index:60;max-height:calc(100svh - 130px)}
.hst-s{line-height:1.4;color:var(--ink-2)} .hst-s b{display:block;font-size:17px;font-weight:600;color:var(--ink)} .hst-s.warn b{color:var(--warn)} .hst-a{display:grid;grid-template-columns:1fr 1fr;gap:6px} .hst-a .btn{padding:0 6px} .hst-a .btn:not(.dark){background:var(--bg)} .hst-a .full{grid-column:1/-1}
.hst form{margin-bottom:12px} .hst-l{margin:10px 0 6px;color:var(--ink-3);font-size:12px} .hst-w{display:flex;flex-wrap:wrap;gap:6px} .hst-w .btn{height:32px;padding:0 10px;font-size:13px;font-weight:500} .hst-w .btn[aria-pressed=true]{background:var(--ink);color:var(--bg);border-color:var(--ink)}
.hst select,.hst input{width:100%;height:36px;padding:0 10px;border:1px solid var(--line);border-radius:9px;background:var(--bg);color:var(--ink);font:inherit} .hst-m{display:flex;align-items:center;width:100%;height:36px;margin-top:2px;font-size:13px;color:var(--ink-2)} .hst-m svg{margin-left:auto;transition:transform .2s} .hst-m[aria-expanded=true] svg{transform:rotate(180deg)} .hst .hst-a{margin:10px 0} .hst form{display:grid;grid-template-columns:1fr auto;gap:6px} .hst form .btn{height:36px;padding:0 12px}
@media (max-width:1099px){.hst-w .btn,.hst select,.hst input,.hst form .btn,.hst-m{height:44px;font-size:15px} .hst-l{font-size:13px}} @media (max-width:720px){.hst-b{bottom:calc(124px + env(safe-area-inset-bottom))} #hst-p{bottom:calc(174px + env(safe-area-inset-bottom));max-height:calc(100svh - 190px)}}`}));

// Whose laps, which tracks: chosen for one history (`of`), and forgotten as soon as it is another.
const MINE = "c5hist-page", kept = {of: "", names: null, tracks: [], leg: null, ...keepJson(MINE, {})}, keepIt = () => keepWrite(MINE, JSON.stringify(kept));
if (location.hash === "#other") { for (const k of ["c5history", MINE]) keepWrite(k, null); Object.assign(kept, {of: "", names: null, tracks: [], leg: null}); history.replaceState(null, "", location.pathname); }
let s = {step: "off"}, there = null, naming = false, more = false, sure = "", wrong = "", starting = kept.starting || null;
function mine() { const {id} = past.keys(); if (kept.of !== id) { Object.assign(kept, {of: id, names: null, tracks: [], leg: null}); keepIt(); } }
const say = x => { s = x; mine(); drawHistory(); }, past = makeShare({base: CLOUD, kind: "history", gap: 60000, beat: 0, read: k => keepRead(k), write: (k, t) => keepWrite(k, t), say});
const dongle = async body => { const r = await fetch("/dongle", body ? {method: "POST", body: JSON.stringify(body)} : {}); if (!r.ok) throw new Error(`the dongle: ${r.status}`); return r.json(); };
const post = async (id, act, body) => { const r = await fetch(`${CLOUD}/api/history/${id}/${act}`, {method: "POST", body: JSON.stringify(body)}), d = await r.json(); if (!r.ok) throw Object.assign(new Error(d.error), {why: d.error}); return d; };
const here = () => past.keys().id && past.keys().id === there?.id;   // this computer has been told to use what the dongle has
/** Laps flown before the first choice of a track count to it; a later choice counts from now. */
function choose(track) { const b = boot(), l = kept.leg; kept.leg = l?.boot === b && (l.track || !track) && l.used ? {boot: b, n: l.n + 1, from: Math.round(timerNow()), track, used: true} : {boot: b, n: l?.boot === b ? l.n : 0, from: l?.boot === b ? l.from : 0, track, used: true}; if (track && !kept.tracks.some(t => t.k === track.k && t.place === track.place)) kept.tracks = [track, ...kept.tracks.filter(t => t.k !== track.k)]; keepIt(); sync(); past.retry(); drawHistory(); }   // what the pilot chooses goes up at once
function sync() { mine(); if (!here() || !kept.names?.length || !st?.slots) return; if (kept.leg?.boot !== boot()) kept.leg = {boot: boot(), n: 0, from: 0, track: null}; const v = historyView(kept.names, kept.leg); if (v?.laps.length) past.sync(v); }
setInterval(sync, 2000);
async function tracksIn() { try { const {id, key} = past.keys(), p = await post(id, "look", {key}); if (past.keys().id !== id) return; mine(); for (const t of p.tracks) { const place = Math.max(1, ...p.sessions.filter(x => x.track === t.k).map(x => x.place)), i = kept.tracks.findIndex(x => x.k === t.k); if (i < 0) kept.tracks.push({...t, place}); else kept.tracks[i] = {...t, place: Math.max(place, kept.tracks[i].place)}; } keepIt(); drawHistory(); } catch (e) { console.warn("The history's tracks:", e); } }

function drawHistory() {
  $("hst-b").classList.toggle("behind", !!(here() && s.step === "live" && s.waiting));
  if (panel.hidden) return;
  const btn = (act, text, cls = "") => `<button class="btn ${cls}" data-h="${act}">${text}</button>`, head = (t, l = "", warn = false) => `<div class="hst-s ${warn ? "warn" : ""}" role="status"><b>${t}</b>${l}</div>`;
  const paste = `<form data-h="link"><input name="link" placeholder="Recovery link" aria-label="Recovery link" autocomplete="off"><button class="btn">Open</button></form>`;
  let html = "";
  if (!there) html = head("The dongle does not answer");
  else if (here() && s.step === "stopped") html = head(s.why === "key" ? "This key no longer works" : s.why === "gone" ? "The history is deleted" : "Not saved", s.why === "full" ? "The history is full" : "", true) + (s.why === "key" ? `<p class="hst-l">Your recovery link opens it again</p>${paste}` : `<div class="hst-a">${s.why === "gone" ? btn("start", "Start a new one", "dark full") : btn("again", "Try again", "full")}</div>`);
  else if (s.step === "opening" || starting) html = head(s.waiting ? "Waiting for coverage" : "Opening", "", s.waiting);
  else if (there.id && !here() || !there.id && past.keys().id && s.left) html = there.id ? head("This dongle has a history", "Open to see it and add laps") + `<div class="hst-a">${btn("use", "Open it here", "dark full")}</div>` : head("Waiting for coverage", `${s.left} laps for your other history`, true);
  else if (!there.id) html = head("Keep laps from day to day") + `<div class="hst-a">${btn("start", "Keep a history", "dark full")}</div><p class="hst-l">Or open one you have</p>${paste}`;
  else {
    const names = [...new Set((shareView()?.pilots ?? []).map(p => p.name))], t = kept.leg?.boot === boot() ? kept.leg.track : null, last = kept.tracks[0];
    const who = `<p class="hst-l">Keep laps for</p><div class="hst-w">${names.map(n => `<button class="btn" data-h="who" data-n="${esc(n)}" aria-pressed="${!!kept.names?.includes(n.toLowerCase())}">${esc(n)}</button>`).join("")}</div>`, chosen = !!kept.names?.length;
    html = head(s.waiting ? s.why === "busy" ? "The server is busy" : "Waiting for coverage" : "Saved", s.left ? `${s.left} lap${s.left > 1 ? "s" : ""} wait here` : chosen || s.url ? "" : "Choose whose laps to keep", s.waiting)
      + (s.url ? `<p class="hst-l">Save this link. It opens your history without the dongle.</p><input readonly value="${esc(s.url)}" id="hst-u" aria-label="Recovery link"><div class="hst-a">${btn("copy", "Copy")}${btn("saved", "I saved it", "dark")}</div>` : "")
      + (s.url || chosen ? "" : who)
      + (s.url ? "" : `<div class="hst-a">${btn("look", "See history", "full")}</div>`)
      + (s.url || !chosen && !last ? "" : `<p class="hst-l">Track</p>` + (naming ? `<form data-h="name"><input name="name" maxlength="40" placeholder="Name" aria-label="The new track's name"><button class="btn">Save</button></form>`
        : `<select id="hst-t" aria-label="Track"><option value="">None</option>${kept.tracks.map(x => `<option value="${esc(x.k)}" ${t?.k === x.k ? "selected" : ""}>${esc(x.name)}</option>`).join("")}<option value="+">New track</option></select>`)
        + (!t && last && !naming ? `<div class="hst-a">${btn("last", `${esc(last.name)}?`, "full")}</div>` : t ? `<div class="hst-a">${btn("moved", sure === "moved" ? "New place from now?" : "Timer moved", "full")}</div>` : ""))
      + `<button class="hst-m" data-h="more" aria-expanded="${more}">More<svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="m6 9 6 6 6-6"/></svg></button>`
      + (more ? (chosen && !s.url ? who : "") + `<div class="hst-a">${btn("key", sure === "key" ? "Change it?" : "New key")}${btn("off", sure === "off" ? s.left ? "Lose what waits?" : "Sure?" : "Stop here")}</div>` : "");
  }
  if (panel.contains(document.activeElement) && ["INPUT", "SELECT"].includes(document.activeElement.tagName) && panel.dataset.is === html.replace(/<b>.*?<\/div>/, "")) return;
  panel.dataset.is = html.replace(/<b>.*?<\/div>/, "");
  morph(panel, html + (wrong ? `<p class="hst-l" style="color:var(--warn)">${wrong}</p>` : ""));
}
async function doIt(act, el) {
  wrong = "";
  if (["key", "off", "moved"].includes(act) && sure !== act) { sure = act; setTimeout(() => { if (sure === act) { sure = ""; drawHistory(); } }, 4000); return drawHistory(); }
  sure = "";
  if (["start", "use"].includes(act) && past.keys().id && s.left && s.why !== "gone") throw Object.assign(new Error("another history has laps to send"), {why: "wait"});   // never thrown away for another dongle
  if (act === "start") { starting = kept.starting = {over: s.why === "gone" ? past.keys().id : ""}; keepIt(); past.forget(); past.start(); }   // over: the deleted one, whose key the dongle may still have
  else if (act === "use") { past.use(there.id, there.key); tracksIn(); }
  else if (act === "again") past.use(past.keys().id, past.keys().key);
  else if (act === "who") { const n = el.dataset.n.toLowerCase(); kept.names = kept.names?.includes(n) ? kept.names.filter(x => x !== n) : [...kept.names ?? [], n]; keepIt(); sync(); past.retry(); }
  else if (act === "more") more = !more;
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
root.addEventListener("change", e => { if (e.target.id !== "hst-t") return; if (e.target.value === "+") { naming = true; e.target.blur(); drawHistory(); panel.querySelector("[name=name]").focus(); } else choose(kept.tracks.find(t => t.k === e.target.value) ?? null); });
root.addEventListener("submit", e => {
  e.preventDefault(); const f = e.target, text = f.elements[0].value.trim(); if (!text) return; document.activeElement.blur();
  if (f.dataset.h === "name") { naming = false; return choose({k: [...crypto.getRandomValues(new Uint8Array(8))].map(b => b.toString(16).padStart(2, "0")).join(""), name: text, place: 1}); }
  const m = /#([\w-]{22})\.([\w-]{43})$/.exec(text); wrong = m ? "" : "That is not a recovery link"; if (!m) return drawHistory();
  post(m[1], "renew", {key: m[2], what: "dongle"}).then(async r => { await dongle({id: m[1], key: r.key}); there = {id: m[1], key: r.key}; past.use(m[1], r.key); tracksIn(); drawHistory(); }).catch(bad);
});
$("hst-b").onclick = () => { panel.hidden = !panel.hidden; $("hst-b").setAttribute("aria-expanded", String(!panel.hidden)); drawHistory(); };
addEventListener("online", () => past.retry());
// A new history: its key goes to the dongle before anything else is done with it.
let saving = false;   // a page left in between goes on with it: see below
setInterval(() => { const k = past.keys(); if (starting && there && k.id && s.step === "live" && !saving) { saving = true; giveKey(k).catch(bad).finally(() => { saving = false; }); } }, 1000);
async function giveKey(k) {
  const d = await dongle(); if (d.id && d.id !== k.id && d.id !== starting.over) { starting = kept.starting = null; keepIt(); there = d; throw new Error("the dongle has another history by now"); }   // another dongle: its key is not ours to write over
  await dongle(k); there = k; starting = kept.starting = null; keepIt(); drawHistory();
}
dongle().then(d => { there = d; const k = past.keys(); if (d.id && d.id === k.id) { past.use(d.id, d.key); tracksIn(); } drawHistory(); }, e => { console.error(e); drawHistory(); });
past.tell();
}
