// ---------- settings ----------
let draft = null;   // the seats being edited: [{on, mhz, t}]
let slotsWas = null;   // the timer's seats last heard, to tell an edit from a change made elsewhere
const seatEdited = i => !!draft && !!slotsWas && (draft[i].on !== slotsWas[i].on || draft[i].mhz !== slotsWas[i].mhz);
const seatClash = i => !!draft?.[i].on && draft.some((d, j) => j !== i && d.on && d.mhz === draft[i].mhz);   // two pilots on one frequency
const unsent = () => !!draft && draft.some((d, i) => seatEdited(i));
let chSending = false;   // the changes are on their way: they stay in the draft until the timer has them
let tmr = null, tmrBusy = false;   // GET /api/timer (the timer's own page)
let stn = null, stnBusy = false;   // GET /api/station (the base station)
// Settings that belong together, in one card.
const group = (...rows) => `<div class="card">${rows.join("")}</div>`;
const srow = (title, note, ctl, id = "") => `<div class="srow"><span><b>${title}</b>${note != null ? `<small ${id ? `id="${id}"` : ""}>${note}</small>` : ""}</span>${ctl}</div>`;
const sw = (on, attrs, what) => `<button class="sw" role="switch" aria-checked="${!!on}" aria-label="${what}" ${attrs}></button>`;
let pilotOpen = null, gogOpen = false;   // the pilot whose recording and goggles are unfolded, and the field for the goggles
function renderPilots() {
  const box = $("profiles"); if (!box) return;
  morph(box, offerSay() + people().map(p => {
    const id = esc(p.id), name = esc(p.name), open = pilotOpen === p.id, has = clips.has(p.id);
    return `<div class="whor" data-pilot="${id}">
      <span class="inp"><input value="${name}" data-field="name" maxlength="20" aria-label="Pilot name" autocomplete="off"></span>
      <button class="x" data-pmore="${id}" aria-expanded="${open}" aria-label="More for ${name}">⋯</button>
      ${open ? `<div class="who-more btns" data-more>
        <label class="field">The voice says<span class="inp"><input value="${esc(p.say || "")}" data-field="say" maxlength="40" placeholder="${name}" autocomplete="off"></span></label>
        <input type="file" accept="audio/*" hidden><button class="btn" data-clip="pick">${has ? "Replace recording" : "Add recording"}</button>
        ${has ? `<button class="btn" data-clip="play">Play</button><button class="btn" data-clip="clear">Delete recording</button>` : ""}
        ${!gog ? "" : gog.pilots.includes(p.id) ? gog.show ? "" : `<button class="btn" data-gog="test">Test goggles</button><button class="btn" data-gog="forget">Remove goggles</button>`
          : `<button class="btn" data-gog="add" aria-expanded="${gogOpen}">Laps in goggles</button>`}
        <button class="btn danger" data-clip="remove">Delete pilot</button>
        ${gog && gogOpen && !gog.pilots.includes(p.id) ? `<form id="gogform">${phraseBox("inp", "UID or binding phrase")}<button class="btn">Save</button>${phraseWhy()}</form>
          <p>HDZero goggles show each lap. Type the six UID numbers from their Connections page, or the ExpressLRS binding phrase. Only the UID is saved, in the dongle.</p>` : ""}
        <p>A recording of up to 16 KB is played instead of the name in the callouts.</p>${!gog || !gog.pilots.includes(p.id) ? "" : gog.show ? gogCard(p) : gogSilent(p.id)}</div>` : ""}</div>`;
  }).join(""));
  morph($("gogbox"), !gogMine().length ? "" : `<div class="card xp">${srow("Lap times in goggles", "The line they are shown on, for every pilot.", stepper("data-gogrow", gog.row + 1, "line", gog.row < 1, gog.row > 16))}</div>${gog.radio.error ? `<p class="note bad" role="alert">${esc(cap(gog.radio.error))}</p>` : ""}`);
  renderChannels();
  for (const i of document.querySelectorAll("#profiles [data-field]")) if (i !== document.activeElement) i.value = i.defaultValue;
}
