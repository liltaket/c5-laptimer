// ---------- the dongle's number ----------
// Two dongles in one computer need an address each: every dongle has a number, and says which address goes with which (/api/address).
// One from before that answers 404, and has no row.
let addr = null, addrAsked = false, addrPick = null, addrSay = "";   // addrPick: the number chosen, before the press
let addrGone = null;   // {to, from, at, sure}: it was told to move, and this page is left at the old address. sure: it said that it would
const addrLinks = a => `<a href="http://${esc(a.name)}">${esc(a.name)}</a> or <a href="http://${esc(a.address)}">${esc(a.address)}</a>`;
async function askAddress() {
  if (addrAsked || direct() || !reachable) return; addrAsked = true;
  try {
    const a = addr = await api("/api/address");
    if (addrGone && (a.refused || a.number !== addrGone.to.number && performance.now() - addrGone.at > 3000)) { addrSay = a.refused ? `${cap(a.refused)}.` : "The number did not change."; addrGone = null; }   // it answers here still
  } catch (e) { if (e.status !== 404) addrAsked = false; }
  drawAddress();
}
function drawAddress() {
  const el = $("s-address"); if (!el) return; if (!addr && !addrAsked) askAddress();
  el.hidden = !addr || !!tieSub; if (el.hidden) return morph(el, "");
  if (addrGone) return morph(el, `<h2>Dongle number</h2><div class="card"><div class="sure" role="status"><p><b>${addrGone.sure ? `The dongle is number ${addrGone.to.number} now` : "The dongle did not answer"}</b>${addrGone.sure ? `Open ${addrLinks(addrGone.to)}` : `It is at ${addrLinks(addrGone.to)}, or still at ${addrLinks(addrGone.from)}`}.</p></div></div>`);
  const to = addr.choices.find(c => c.number === addrPick);
  morph(el, `<h2>Dongle number</h2><div class="card">${srow("Number", "Two dongles in one computer need one each.", `<span class="inp"><select data-addr aria-label="Dongle number">${addr.choices.map(c => `<option ${c.number === (addrPick ?? addr.number) ? "selected" : ""}>${c.number}</option>`).join("")}</select></span>`)}
    ${to ? `<div class="sure" role="alert"><p><b>Change to number ${to.number}?</b>Its address will be ${addrLinks(to)}. Plug in only this dongle. What this browser has saved stays at the old address.</p><div><button type="button" class="btn" data-act="addrno">No</button><button type="button" class="btn dark" data-act="addrgo">Change</button></div></div>` : ""}
    ${addrSay ? `<p class="note bad" role="alert" style="margin:0;padding:0 18px 14px">${esc(addrSay)}</p>` : ""}</div>`);
  el.querySelector("select").value = addrPick ?? addr.number;   // the browser's own choice stands otherwise
}
function pickAddress(n) { addrSay = ""; addrPick = n === addr.number ? null : n; drawAddress(); }
async function moveAddress() {
  const of = n => addr.choices.find(c => c.number === n), gone = {to: of(addrPick), from: of(addr.number), at: performance.now()}; addrPick = null;
  try {
    const r = await api("/api/address", `number=${gone.to.number}`, AbortSignal.timeout(LOST_MS));
    if (r.restarting) addrGone = {...gone, sure: true}; else addr.number = r.number;
  } catch (e) { if (unheard(e)) addrGone = gone; else addrSay = `${cap(e.message)}.`; }
  drawAddress(); renderLink();
}
// Something answers at the old address after all: what became of it is asked.
function tendAddress() { if (addrGone && reachable && performance.now() - addrGone.at > 1500 && performance.now() - gotAt < 1000) { addrGone.at += 1500; addrAsked = false; askAddress(); } }
