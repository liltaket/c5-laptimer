// The Share button as a pilot could see it: a row in the sidebar that grows, with the live link, the history (history-ui.js)
// and the pack reports in one panel. Put inside the timer's page by run.mjs.
{
const root = document.createElement("div"); root.className = "shr"; document.querySelector(".tabs").after(root);
const I = d => `<svg width="20" height="20" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">${d}</svg>`;
root.innerHTML = `<button class="shr-b" id="shr-b" aria-expanded="false">${I('<path d="M12 15V4M8 7.5 12 3.5l4 4M5 12v6.5A1.5 1.5 0 0 0 6.5 20h11a1.5 1.5 0 0 0 1.5-1.5V12"/>')}<span>Share</span><i></i></button><div class="shr-g"><div class="shr-p"><section id="shr-p"></section><section id="hst-p" class="hst"></section><section id="shr-k" class="shr-k"></section></div></div>`;
document.head.append(Object.assign(document.createElement("style"), {textContent: `
.shr{margin-top:10px;border:1px solid transparent;border-radius:12px;transition:border-color .3s,background .3s}
.shr-b{display:flex;align-items:center;gap:11px;width:100%;height:40px;padding:0 10px;border-radius:9px;font-size:14px;color:var(--ink-2)} .shr-b i{margin-left:auto;width:8px;height:8px;border-radius:50%} .shr-b.on i{background:var(--go);animation:beat 1.6s ease-in-out infinite} .shr-b.on{color:var(--ink);font-weight:500} .shr-b:is(.late,.behind) i{background:var(--warn);animation:none}
.shr-g{display:grid;grid-template-rows:0fr;visibility:hidden;transition:grid-template-rows .36s var(--ease),visibility .36s} .shr-p{min-height:0;overflow:hidden;padding:0 10px}
.shr.open{display:flex;flex:0 1 auto;flex-direction:column;min-height:0;border-color:var(--line);background:var(--raise)} .shr-b{flex:none} .open .shr-g{grid-template-rows:minmax(0,1fr);min-height:0;visibility:visible} .open .shr-p{overflow:hidden auto;scrollbar-width:thin}
.shr-qr{display:block;width:100%;aspect-ratio:1;margin:2px 0 10px;border-radius:10px;background:#fff;padding:8%} .shr-qr.none{background:var(--line-2)}
.shr-s{min-height:38px;font-size:13px;line-height:1.4;color:var(--ink-2)} .shr-s b{display:block;font-weight:600;color:var(--ink)} .shr-s.warn b{color:var(--warn)}
.shr-a{display:grid;grid-template-columns:1fr 1fr;gap:6px;margin:10px 0 12px} .shr-a .btn{padding:0 6px} .shr-a .btn:not(.dark){background:var(--bg)} .shr-a .full{grid-column:1/-1}
.shr-p section + section:not(:empty){margin:0 -10px;padding:10px 10px 0;border-top:1px solid var(--line)} .shr-h{margin:0 0 4px;font-size:12px;font-weight:500;color:var(--ink-3)}
.shr-o{display:flex;align-items:center;justify-content:space-between;gap:8px;margin:-4px 0 10px;font-size:12px;color:var(--ink-3)} .shr-o button{padding:6px 0;color:var(--ink-2);text-decoration:underline;text-underline-offset:3px}
.shr-k:not(:empty){padding-bottom:6px!important} .shr-k a{display:grid;grid-template-columns:auto 1fr auto;gap:8px;align-items:center;height:36px;font-size:13px;color:var(--ink);text-decoration:none} .shr-k a span:last-child{color:var(--ink-3)}
@media (max-width:1099px){.shr{margin:0;border:0!important;background:none!important} .shr-b{width:44px;height:44px;justify-content:center;padding:0;position:relative} .shr-b span{display:none} .shr-b i{position:absolute;right:7px;top:7px} .shr-g{position:fixed;z-index:40;display:block;opacity:0;transform:translateY(-8px);transition:opacity .2s,transform .28s var(--ease),visibility .2s;border:1px solid var(--line);border-radius:16px;background:var(--bg);box-shadow:0 16px 48px rgba(0,0,0,.18)} .shr.open{display:block} .open .shr-g{opacity:1;transform:none} .shr-p,.open .shr-p{padding:14px;overflow:visible} .shr-p section + section:not(:empty){margin:0 -14px;padding:12px 14px 0} .shr-k:not(:empty){margin-bottom:-14px!important} .shr-o{font-size:14px} .shr-o button{padding:12px 0} .shr-h{font-size:13px} .shr-a .btn{height:44px} .shr-k a{height:44px}}
@media (min-width:721px) and (max-width:1099px){.shr-g{left:calc(var(--nav-w) + 10px);top:14px;width:320px}}
@media (max-width:720px){.shr{margin-left:auto} .shr + *{margin-left:0} .snd{order:0;margin:0 -8px 0 auto!important} .shr{margin-left:0!important} .shr-g{left:12px;right:12px;top:calc(62px + env(safe-area-inset-top));max-height:calc(100svh - 210px);overflow:auto} .shr-qr{width:min(100%,300px);margin:4px auto 14px} .shr-s{font-size:15px} .shr-a .btn{font-size:15px}}
.cov{position:fixed;right:14px;bottom:14px;z-index:60;display:flex;align-items:center;gap:10px;height:40px;padding:0 14px;border:1px dashed var(--ink-3);border-radius:20px;background:var(--bg);font-size:13px;color:var(--ink-2)} @media (max-width:720px){.cov{bottom:calc(76px + env(safe-area-inset-bottom))}}`}));
const cov = document.body.appendChild(document.createElement("button")); cov.className = "cov"; let coverage = true;
const covSay = () => { cov.textContent = `Prototype: coverage ${coverage ? "on" : "off"}`; }; covSay();

let s = {step: "off", old: []}, sure = "";
const share = makeShare({base: CLOUD, read: k => keepRead(k), write: (k, t) => keepWrite(k, t), say: x => { s = x; drawShare(); },
  ask: (...a) => coverage ? fetch(...a) : Promise.reject(new TypeError("no coverage"))});
cov.onclick = () => { coverage = !coverage; covSay(); if (coverage) share.retry(); };
function sync() { const v = shareView(); if (v) share.sync(v); drawPacks(); }
setInterval(sync, 500);

function drawShare() {
  const b = $("shr-b"), on = ["opening", "live", "ending", "erasing"].includes(s.step), n = s.left, old = s.old.filter(o => !o.erasing);
  b.classList.toggle("on", on); b.classList.toggle("late", !!s.waiting);
  const kept = n ? `${n} lap${n > 1 ? "s" : ""} kept here` : "Laps are kept here";
  const [head, line] = s.waiting ? [s.why === "busy" ? "The server is busy" : "Waiting for coverage", kept] : s.step === "opening" ? ["Opening", ""] : s.step === "live" ? ["Live", `${s.watching} watching`] : s.step === "ending" ? ["Ending", ""] : s.step === "ended" ? ["Ended", `${{time: "12 hours are over. ", full: "The link is full. ", room: "No more room today. "}[s.why] ?? ""}${s.lost ? `${s.lost} lap${s.lost > 1 ? "s" : ""} did not get there. ` : ""}${s.why === "time" || s.why === "full" ? "Share again for a new one" : "Friends can read it for 7 days"}`]
    : s.step === "erasing" ? ["Deleting", ""] : s.step === "stopped" ? ["Stopped", `The server refused it. ${n ? `${n} lap${n > 1 ? "s" : ""} did not get there. ` : ""}Share again.`] : ["Friends see everyone on the timer by name", ""];
  morph($("shr-p"), `<p class="shr-h">Live link</p>${s.qr ? `<svg class="shr-qr" viewBox="0 0 ${s.qr.n} ${s.qr.n}" role="img" aria-label="Code to scan" shape-rendering="crispEdges"><path d="${qrPath(s.qr)}"/></svg>` : `<div class="shr-qr none" ${s.step === "off" ? "hidden" : ""}></div>`}
    <div class="shr-s ${s.waiting || s.lost || s.step === "stopped" ? "warn" : ""}" role="status"><b>${head}</b>${line || (s.step === "off" ? "" : "&nbsp;")}</div>
    <div class="shr-a">${s.url ? `<button class="btn full" data-shr="copy">Copy link</button>` : ""}${s.step === "live" ? `<button class="btn" data-shr="end">End</button>` : `<button class="btn dark ${s.step === "off" ? "full" : ""}" data-shr="start" ${on ? "disabled" : ""}>${s.step === "off" ? "Share" : "Share again"}</button>`}<button class="btn danger" ${s.step === "off" ? "hidden" : ""} data-shr="erase" ${s.url && s.step !== "erasing" ? "" : "disabled"}>${sure === "erase" ? "Sure?" : "Delete"}</button></div>
    ${old.length ? `<div class="shr-o"><span>${old.length} earlier link${old.length > 1 ? "s" : ""}, gone ${new Date(Math.max(...old.map(o => o.gone))).toLocaleDateString([], {day: "numeric", month: "short"})}</span><button data-shr="old">${sure === "old" ? "Sure?" : "Delete"}</button></div>` : ""}`);
  drawPacks();
}
// The latest pack of each pilot: from their last landing on.
function drawPacks() {
  if (!root.classList.contains("open") || !st?.slots) return;
  const rows = mode !== "practice" ? [] : practiceView().rows.flatMap(r => { const at = r.at, from = at.findLastIndex(x => !x.lap), laps = at.slice(from + 1).map(x => x.lap); return laps.length > 2 ? [{p: r.p, laps, end: at.at(-1).ms}] : []; }).sort((a, b) => a.p.seat - b.p.seat);
  morph($("shr-k"), rows.length ? `<p class="shr-h">Pack report</p>${rows.map(({p, laps, end}) => `<a target="_blank" rel="noopener" href="${CLOUD}/r#${esc(new URLSearchParams({n: p.name, h: label(p.mhz), c: p.seat, t: Math.round((Date.now() - timerNow() + end) / 1000).toString(36), l: laps.map(l => l.toString(36)).join(".")}))}">${chip(p.seat, p.mhz)}<span>${esc(p.name)}</span><span class="t">${laps.length} laps</span></a>`).join("")}` : "");
}
$("shr-b").onclick = () => { const open = root.classList.toggle("open"); $("shr-b").setAttribute("aria-expanded", open); sure = ""; drawShare(); };
root.addEventListener("click", e => {
  const act = e.target.closest("[data-shr]")?.dataset.shr; if (!act) return;
  if (["erase", "old"].includes(act) && sure !== act) { sure = act; setTimeout(() => { if (sure === act) { sure = ""; drawShare(); } }, 4000); return drawShare(); }
  sure = "";
  if (act === "copy") {   // no clipboard API on a plain http page
    const t = Object.assign(document.createElement("textarea"), {value: s.url}); document.body.append(t); t.select(); const ok = document.execCommand("copy"); t.remove(); return toast(ok ? "Link copied" : s.url);
  }
  if (act === "erase") { root.classList.remove("open"); share.erase(); } else if (act === "old") for (const o of s.old) share.erase(o.id); else if (act === "end") share.end(); else share.start();
});
document.addEventListener("pointerdown", e => { if (innerWidth < 1100 && !root.contains(e.target) && !cov.contains(e.target)) root.classList.remove("open"); });
addEventListener("online", () => share.retry());
share.tell();
}
