// ---------- who flies here ----------
// The one place a name is chosen, for a channel in Practice ({seat}) and for a free place in a heat ({h}). With laps on
// the card already, another name first asks whose they are (id).
let pick = null;
function openPick(p) { pick = p; renderSheet(); }
const pickList = () => { const {seat, h} = pick; return h == null ? peopleFor(seat).filter(p => p.id !== prefs.seated[seat]) : people().sort((a, b) => (b.at || 0) - (a.at || 0)).filter(p => placeOf(p.id)?.h !== h); };
const lapsOn = seat => (flown().get(prefs.seated[seat]) || []).filter(x => x.seat === seat && x.lap).length;
function drawPick() {
  const box = $("psheet"), {seat, h, id} = pick; if (!box) return void (pick = null);
  if (!slotsNow().length) return closeSheet();   // now a timer that is not heard: it has no channels yet
  const race = h != null, now = race ? "" : prefs.seated[seat], ch = race ? "" : chip(seat, slotsNow()[seat].mhz), where = p => { const i = prefs.seated.indexOf(p.id), at = race && placeOf(p.id); return race ? at && heatsOn() ? `<small>Heat ${heatName(at.h)}</small>` : "" : i >= 0 ? chip(i, slotsNow()[i].mhz) : ""; };
  const head = race ? heatsOn() ? `Add to heat ${heatName(h)}` : "Add a pilot" : now ? nameOf(now) : UNKNOWN, n = id && lapsOn(seat);
  const html = id ? `<p>${esc(nameOf(id))} flies here now. ${esc(nameOf(now))} has ${lapsSay(n)} on ${label(slotsNow()[seat].mhz)}.</p>
      <div class="joins"><button class="btn" data-pickhow="now"><b>From now</b><span>${esc(nameOf(now))} keeps them</span></button><button class="btn" data-pickhow="back"><b>These laps too</b><span>All become ${esc(nameOf(id))}'s</span></button></div>`
    : `${now ? `<p>Who flies here now?</p>` : ""}<div class="picks">${pickList().map(p => `<button class="btn" data-pick="${esc(p.id)}"><span>${esc(p.name)}</span>${where(p)}</button>`).join("")}</div>
      <form class="who-add" id="pickform"><span class="inp"><input required maxlength="20" placeholder="New name" aria-label="New name" autocomplete="off" autocapitalize="words" enterkeyhint="done"></span><button class="btn">Add</button></form>
      ${now ? `<button class="btn wide" data-pick="">Not flying</button>` : ""}`;
  if (box.dataset.is === head + html && box.firstElementChild) return;
  const typed = box.querySelector("#pickform input")?.value || "";
  box.dataset.is = head + html; showSheet(race ? h : seat, esc(head), `<div class="sh-head" ${race ? "" : `style="${hue(seat)}"`}>${ch}<b>${esc(head)}</b><button class="x" data-pact="close" aria-label="Close">✕</button></div>${html}`);
  if (typed && !id) box.querySelector("#pickform input").value = typed;
}
function choose(id, back = null) {   // back: true for these laps too, false from now, null not asked yet
  const {seat, h} = pick;
  if (h != null) { closeSheet(); const s = freePlace(id, h); if (s == null) toast("No free channel in that heat"); else putInHeat(id, h, s); return renderTiming(); }
  if (id && back == null && lapsOn(seat)) { pick.id = id; return renderSheet(); }
  closeSheet(); sit(id, seat, back ?? true); if (mode === "race") renderTiming(); else tickPractice(true);
}
function closeRules() { rulesOpen = false; const p = document.querySelector(".rulespop"); if (p) p.hidden = true; document.querySelector("[data-pact=rules]")?.setAttribute("aria-expanded", "false"); }

