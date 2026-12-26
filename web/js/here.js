// ---------- who flies here ----------
// The one place a name is chosen, for a channel in Practice ({seat}), for the laps of somebody who has left it ({seat, key}) and for
// a free place in a heat ({h}). With laps on the card, how says what the name is for: "now" who flies from now on, "laps" whose the
// laps so far are, while the pilot flies on, "all" both.
let pick = null;
function openPick(p) { pick = p; renderSheet(); }
const pickOf = () => pick.key ?? prefs.seated[pick.seat];   // whose card it was opened from, "" for nobody known
const pickList = () => { const {seat, h} = pick, now = h == null && pickOf(); return h == null ? peopleFor(seat).filter(p => p.id !== now) : people().sort((a, b) => (b.at || 0) - (a.at || 0)).filter(p => placeOf(p.id)?.h !== h); };
const theLaps = n => n === 1 ? "the lap" : `the ${n} laps`;
function drawPick() {
  const box = $("psheet"), {seat, h, key} = pick; if (!box) return void (pick = null);
  if (!slotsNow().length) return closeSheet();   // now a timer that is not heard: it has no channels yet
  const race = h != null, now = race ? "" : pickOf(), n = now ? ownLaps(now).filter(x => x.lap && !x.gone).length : 0; if (key && !n) return closeSheet();   // given to somebody on another page
  const how = key ? "laps" : n ? pick.how || "now" : "now", ch = race ? "" : chip(seat, slotsNow()[seat].mhz), name = nameOf(now), one = n === 1;
  const head = race ? heatsOn() ? `Add to heat ${heatName(h)}` : "Add a pilot" : now ? name || label(slotsNow()[seat].mhz) : UNKNOWN;
  const say = race ? "" : key ? `Whose ${one ? "is" : "are"} ${theLaps(n)}?` : how === "laps" ? `${name} stays on ${label(slotsNow()[seat].mhz)} and starts over. Whose ${one ? "is it" : "are they"}?` : how === "all" ? "Who was it?" : now ? `${n ? `${name} keeps ${theLaps(n)}. ` : ""}Who flies here now?` : "";
  const of = p => {   // what stands by a name
    if (race) { const at = placeOf(p.id); return at && heatsOn() ? `<small>Heat ${heatName(at.h)}</small>` : ""; }
    const i = prefs.seated.indexOf(p.id); return i >= 0 ? chip(i, slotsNow()[i].mhz) : "";
  };
  const html = `${n && !key ? `<div class="seg sm whow" role="group" aria-label="What to change">${[["now", "From now on"], ["laps", cap(theLaps(n))], ["all", "Both"]].map(([v, text]) => `<button data-pickhow="${v}" aria-pressed="${v === how}">${text}</button>`).join("")}</div>` : ""}${say ? `<p>${esc(say)}</p>` : ""}
      <div class="picks">${pickList().map(p => { const busy = !race && how !== "now" && flewThen(p.id, now); return `<button class="btn" data-pick="${esc(p.id)}" ${busy ? "disabled" : ""}><span>${esc(p.name)}</span>${busy ? "<small>flew then</small>" : of(p)}</button>`; }).join("")}</div>
      <form class="who-add" id="pickform"><span class="inp"><input required maxlength="20" placeholder="New name" aria-label="New name" autocomplete="off" autocapitalize="words" enterkeyhint="done"></span><button class="btn">Add</button></form>
      ${now && how === "now" ? `<button class="btn wide" data-pick="">Not flying</button>` : ""}`;
  if (box.dataset.is === head + html && box.firstElementChild) return;
  const typed = box.querySelector("#pickform input")?.value || "";
  box.dataset.is = head + html; showSheet(race ? h : seat, esc(head), `<div class="sh-head" ${race ? "" : `style="${hue(seat)}"`}>${ch}<b>${esc(head)}</b><button class="x" data-pact="close" aria-label="Close">✕</button></div>${html}`);
  if (typed) box.querySelector("#pickform input").value = typed;
}
function choose(id) {
  const {seat, h, key} = pick;
  if (h != null) { closeSheet(); const s = freePlace(id, h); if (s == null) toast("No free channel in that heat"); else putInHeat(id, h, s); return renderTiming(); }
  const was = pickOf(), n = was ? ownLaps(was).filter(x => x.lap && !x.gone).length : 0, how = key ? "laps" : n ? pick.how || "now" : "now";
  if (how !== "now" && id !== was && flewThen(id, was)) return toast(`${nameOf(id)} flew at the same time`);   // typed
  closeSheet(); if (id === was) return;
  const back = undoable(() => { if (how !== "now") giveLaps(was, id); if (how !== "laps") sit(id, seat, how === "all" || !n); });
  const say = how === "laps" ? `${cap(theLaps(n))} ${n === 1 ? "is" : "are"} ${nameOf(id)}'s` : how === "all" ? `${nameOf(id)} has ${label(slotsNow()[seat].mhz)} and ${theLaps(n)}` : id ? `${nameOf(id)} flies on ${label(slotsNow()[seat].mhz)}` : `${nameOf(was)} is not flying`;
  const draw = () => { if (mode === "race") renderTiming(); else tickPractice(true); }; draw();
  if (was) toast(say, {act: "Undo", ms: 10000, run: () => { if (!back()) toast("Changed since, so it stays"); draw(); }});
}
function closeRules() { rulesOpen = false; const p = document.querySelector(".rulespop"); if (p) p.hidden = true; document.querySelector("[data-pact=rules]")?.setAttribute("aria-expanded", "false"); }

