// ---------- a drone's channel, found by its signal ----------
// Held near the timer, a drone is the strongest signal there. For one the timer has not told of by itself: too weak, or
// beside a stronger one. The timer only proposes; it cannot tell channels a few MHz apart from each other.
let hunt = null;   // {n: the search before this one}
function findSay() {
  if (hunt) return huntBox();
  const offer = offerSay(); if (offer) return offer;
  return `${noSeat.length ? `<b>${andList(noSeat.map(label))}</b> ${noSeat.length > 1 ? "have" : "has"} no room: the timer hears 8 at a time. ` : ""}${st.find && !racing() && !resting() ? `<button class="lnk" data-hunt="start" ${online() ? "" : "disabled"}>${practiceSeats().length ? "Not here? Find my channel" : "Find my channel"}</button>` : ""}`;
}
function huntBox() {
  const F = st.find, state = F?.n !== hunt.n ? F?.state : "searching", use = (mhz, dark) => `<button class="btn ${dark ? "dark" : ""}" data-hunt="${mhz}" ${racing() ? "disabled" : ""}>Use ${label(mhz)}</button>`;
  const say = (head, text, btns, end = "Cancel") => `<div id="huntbox"><b role="status">${head}</b><p>${text}</p><div class="btns">${btns}<button class="btn" data-hunt="end">${end}</button></div></div>`;
  if (state === "found") {
    const s = F.signals[0], i = slotsNow().findIndex((x, i) => x.on && prefs.seated[i] && sameAir(s, x.mhz)), mhz = i >= 0 ? slotsNow()[i].mhz : plain(s.mhz), like = [...new Set([s.mhz, ...s.also].map(plain))].filter(x => x !== mhz);
    const alike = like.length ? ` ${like.map(label).join(", ")} look${like.length > 1 ? "" : "s"} the same to the timer.` : "";
    return i >= 0 ? say(`Found ${label(mhz)}`, `${esc(nameOf(prefs.seated[i]))} has that channel already.${alike}`, like.map(x => use(x)).join(""), "Done")
      : say(`Found ${label(mhz)}, ${mhz} MHz`, alike.trim(), use(mhz, true) + like.map(x => use(x)).join(""));
  }
  if (state === "close") return say("Two drones heard", "Hold yours closer to the timer, or turn the other one's video off.", [...new Set(F.signals.map(s => plain(s.mhz)))].map(x => use(x)).join(""));
  if (state === "searching") return say("Looking for your drone…", `Turn its video on and hold it close to the timer, the other drones off or far away.${F?.left ? ` <span class="t">${F.left} s</span>` : ""}`, "");
  return say("No drone found", "Is its video on? Hold it closer to the timer.", `<button class="btn dark" data-hunt="start" ${racing() ? "disabled" : ""}>Try again</button>`, "Close");
}
async function startHunt() {
  const h = hunt = {n: st.find.n}, lost = () => { if (hunt === h) { hunt = null; tickPractice(); } }; tickPractice();
  try { await command("cmd=find&on=1"); } catch (e) { return lost(); }   // command() said why
  watch("find", () => hunt !== h || st.find?.n !== h.n, good => { if (!good) lost(); });
}
function endHunt() { hunt = null; command("cmd=find&on=0").catch(() => {}); tickPractice(); }
// The channel goes on, on a seat nobody has, and the choice of who flies there opens.
async function takeFound(mhz) {
  endHunt(); const slots = slotsNow(), at = slots.findIndex(s => s.mhz === mhz), i = at >= 0 ? at : slots.map((_, i) => i).filter(i => !prefs.seated[i] && !(slots[i].on && heardNow(i))).pop();
  if (i == null) return toast("All eight channels are taken: someone has to leave first");
  if (await sendSeats(() => [{i, on: true, mhz}]) && !prefs.seated[i] && view === "timing" && mode === "practice") openPick({seat: i});
}
function renderChannels() {
  const box = $("chbox");
  if (!draft) return morph(box, `<p class="empty">${noChannelsYet()}</p>`);
  // The trigger is Detection's: a channel is changed here when it is turned on or off, or moves.
  const dirty = draft.map((d, i) => seatEdited(i)), any = unsent() && !chSending ? "" : "disabled";
  const same = [...new Set(draft.filter((d, i) => seatClash(i)).map(d => label(d.mhz)))];
  const near = nearTwo(draft.filter(d => d.on));
  // The first band that has the frequency is the one shown (5880 MHz is R7 and F8).
  const opts = mhz => Object.entries(BANDS).map(([b, f]) => `<optgroup label="${BAND_NAMES[b]}">${f.map((x, i) => plain(x) !== x && x !== mhz ? "" : `<option value="${x}" ${`${b}${i + 1}` === label(mhz) ? "selected" : ""} ${x > MAX_MHZ || x < MIN_MHZ ? "disabled" : ""}>${b}${i + 1}  ${x}</option>`).join("")}</optgroup>`).join("")
    + (label(mhz) === `${mhz}` && mhz ? `<option value="${mhz}" selected>${mhz} MHz</option>` : "");
  morph(box, `<div class="chs"><div class="chs-head"><b><span class="t">${draft.filter(d => d.on).length}</span> of 8<span class="long"> channels</span> on</b>
    <div class="btns"><button class="btn" data-act="discard" ${any}>Discard</button><button class="btn dark ${chSending ? "busy" : ""}" data-act="savech" ${same.length ? "disabled" : any}>${chSending ? "Sending…" : "Send to timer"}</button></div></div>
    <div>${chSending ? "" : lostLine("seat")}
    ${same.length ? `<p class="clashnote" role="alert">${same.join(" and ")} ${same.length > 1 ? "are" : "is"} on more than once. The timer cannot tell those pilots apart: move one of them.</p>` : near ? `<p class="clashnote near" role="status">${nearSay(near)} Turn one off.</p>` : ""}</div>
    <div class="ch colh" aria-hidden="true"><span></span><span></span><span></span><span>Channel, MHz</span></div>
    ${draft.map((d, i) => `<div class="ch ${d.on ? "" : "off"} ${seatClash(i) ? "clash" : dirty[i] ? "dirty" : ""}">
      ${sw(d.on, `data-chon="${i}"`, `Channel ${i + 1} on`)}
      ${chip(i, d.mhz)}
      <span class="ch-who">${esc(nameOf(prefs.seated[i]))}</span>
      <span class="inp band"><select data-mhz="${i}" aria-label="Video channel ${i + 1}">${opts(d.mhz)}</select></span></div>`).join("")}</div>`);
  draft.forEach((d, i) => { box.querySelector(`[data-mhz="${i}"]`).value = d.mhz; });
}
async function clipAction(el) {
  const id = pilotOpen, row = el.closest("[data-more]"), p = profile(id);
  switch (el.dataset.clip) {
    case "pick": row.querySelector("input[type=file]").click(); break;
    case "play": {
      const buf = clips.get(id).buffer;
      await audio().resume();
      await playAudio([[buf, 0, buf.duration, 0]]);
      break;
    }
    case "clear": await changeClip(id, null); break;
    case "remove":
      if (!confirm(`Delete ${p.name}${clips.has(id) ? " and their clip" : ""}? Laps already flown keep the name.`)) return;
      if (gog?.pilots?.includes(id)) setGog({pilot: id, forget: 1});
      dropPerson(id);
  }
}
function renderPack() {
  const el = $("packStatus"); if (!el) return;
  el.textContent = loadingPack ? "Loading…" : pack ?
    `${pack.meta.name || "Voice pack"} · ${pack.size} KB${pack.meta.credit ? ` · ${pack.meta.credit}` : ""}` :
    "Not downloaded yet: it needs internet once";
  $("testBackup").disabled = !pack;
  if (!canSpeak) $("callmore").open = true;
  $("packControls").hidden = browserSpeaks(); $("callmore").classList.toggle("xp", browserSpeaks());   // where the browser cannot speak it is the voice
  renderVoices(); drawNameVoice();
}
// The voice that says the pilots' names, where this browser has none that can: asked once in Practice, and always there on Callouts.
const megs = n => Math.floor(n / 1e6);
function namesAsk(v) {
  const b = (act, text, cls = "") => `<button class="btn ${cls}" data-names="${act}">${text}</button>`, line = (head, more, ...bs) => `<div class="nameask"><span><b>${head}</b>${more}</span>${bs.join("")}</div>`, H = "Hear your pilots' names";
  if (askNameVoice()) return line(H, `<small>A natural voice. ${megs(v.size)} MB, once.</small>`, b("no", "Not now"), b("fetch", "Download", "dark"));
  if (nameAnswer()) return "";   // the rest is for who pressed Download here
  return v.state === "fetching" ? line(H, `<small class="t">${megs(v.got)} of ${megs(v.size)} MB. Keep this page open.</small>${nameGot(v)}`, b("cancel", "Cancel"))
    : v.state === "failed" ? line(H, `<small>${esc(v.why)}.</small>`, b("no", v.again ? "Not now" : "Close"), v.again ? b("fetch", "Try again", "dark") : "") : "";
}
// The first thing on Callouts for as long as the voice is not there, and once more to say that it is.
function namesCard(v) {
  const b = (act, text) => `<button class="cta" data-names="${act}">${text}</button>`, card = (head, ...more) => `<div class="card namecard"><b>${head}</b>${more.join("")}</div>`, H = "Hear your pilots' names", size = `${megs(v.size)} MB`;
  return v.state === "none" ? card(H, "<p>A natural voice says who it was.</p>", `<div class="ngo">${b("fetch", "Download")}<small>${size}, once. Needs internet.</small></div>`)
    : v.state === "fetching" ? card(H, nameGot(v), `<div class="gotsay"><span class="t">${megs(v.got)} of ${size}. Keep this page open.</span><button class="btn" data-names="cancel">Cancel</button></div>`)
    : v.state === "failed" ? card(H, `<p role="alert">${esc(v.why)}. Nothing was kept.</p>`, v.again ? `<div class="ngo">${b("fetch", "Try again")}</div>` : "")
    : !maker.fresh ? "" : v.state === "making" ? card(H, `<p>Making the names${SEEK}</p>`) : card("Ready", v.p ? `<p>${esc(nameSays(v.p))}</p><div class="ngo">${b("listen", "Listen")}</div>` : "");
}
const namesRow = v => maker.state !== "here" ? "" : `<p class="note">Voice for names: ${megs(v.size)} MB, kept in this browser. <button class="lnk" data-names="drop">Remove</button></p>`;
// nameVoice() with what it means for the names: "making" until the first is made, then "ready", and p who can be heard. No p: none could be made.
function nameOffer() {
  const v = nameVoice(); if (v?.state !== "here") return v;
  const id = [...sitting(), ...placed(), ...flyers().map(p => p.id)].find(id => madeName({id}));
  return id ? {...v, state: "ready", p: profile(id)} : {...v, state: maker.worker || namesToMake().length ? "making" : "ready"};
}
// What Listen says, and how it is written: a lap of 24.3 s.
const nameJob = p => passJob({seat: 0, id: p?.id || "", name: p ? calledAs(p) : "Anna"}, {ms: 24300, diff: null, best: null});
const nameSays = p => `\u201c${passWords(nameJob(p)).join(", ").replace(/(\d) (?=\d)/g, "$1.")}\u201d`;
function drawNameVoice() {
  setupVoice(); const ask = $("p-names"), card = $("namecard"); if (maker.fresh === "seen" && !card?.offsetParent) maker.fresh = false; if (!ask && !card) return;
  const v = nameOffer(); if (ask) morph(ask, v ? namesAsk(v) : ""); if (!card) return;
  if (maker.fresh && v?.state === "ready" && card.offsetParent) maker.fresh = "seen";
  morph(card, v ? namesCard(v) : ""); morph($("namerow"), v ? namesRow(v) : ""); $("browserVoice").hidden = !canSpeak || !!v;   // its list is empty then
}
const NAMES_DO = {fetch: fetchNameVoice, cancel: cancelNameVoice, drop: dropNameVoice, no: noNameVoice, listen: () => callout({...nameJob(nameOffer()?.p), test: true})};
let namesAt = -Infinity;   // a button here becomes its opposite: the second press of a double one is not for that
function namesPress(act) { const t = performance.now(), twice = t - namesAt < 600; namesAt = t; if (!twice) NAMES_DO[act](); }
