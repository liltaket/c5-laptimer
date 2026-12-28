// ---------- the first setup ----------
// What is still to do once a timer has been added, on the same plate: who else flies, whose drone is on which channel, the
// phrase for the goggles, the voice for the names, and Spotify. Each is asked once in a browser, and not at all when it is there
// already. What is left when the page is closed half way stands in Settings.
// Set up again goes through all of it once more ($("pair").again: the steps left): each step shows what is there, and only what is
// typed or picked in it changes anything.
const SETUP = {who: "pilots", channel: "channel", goggles: "goggles", voice: "voice", spotify: "Spotify"};
const ownPilot = () => pilotNamed(ties?.owner || " ");
const SETUP_LACKS = {   // null: not known yet
  who: () => !people().some(p => p !== ownPilot()),
  channel: () => people().length > 0 && !prefs.raced && !prefs.seated.some(Boolean) && !(st?.slots && !st.air),   // older timers do not tell who is on the air
  goggles: () => people().length > 0 && (gog === null ? null : !!gog && !gog.pilots.length),
  voice: () => !prefs.callouts.on || !prefs.callouts.name || onPhone || !!nameAnswer() || voices.length > 0 ? false : performance.now() <= NAMES_LATER_MS ? null : maker.state === "none",
  spotify: () => !spotIn(),
};
const setupKept = () => (keepRead("c5setup") || "").split(",").filter(s => SETUP[s]);
const setupLeft = () => setupKept().filter(s => SETUP_LACKS[s]() !== false);
const setupAsks = () => $("pair")?.again || setupLeft().filter(s => s !== "voice" && s !== "spotify" || navigator.onLine);   // without internet these are left for another time
function setupBegin() { if (keepRead("c5setup") == null || !ties.owner) keepWrite("c5setup", Object.keys(SETUP).join()); }
const setupHears = () => $("pair")?.step === "channel" && $("pair").hears;
function drawFinish() {
  if ($("pair")?.again && racing()) { closePair(); toast("The setup is closed: a round has started."); }
  const box = $("finish"); if (!box) return;
  morph($("again"), direct() || !inUse() ? "" : `<button class="xprow" data-su="again"${racing() ? " disabled" : ""}><span><b>Set up again</b><small>${racing() ? "Not while a race is on" : "Pilots, channel, goggles, voice, Spotify"}</small></span>${CHEV}</button>`);
  const left = direct() || !ties || $("pair") ? [] : setupLeft().map(s => SETUP[s]);
  morph(box, left.length ? `<button data-su="open"><span><b>Finish setup</b><small>${cap(left.join(", "))}</small></span>${CHEV}</button>` : "");
}
async function openSetup(came, again) {   // came: back from Spotify, with what went wrong there
  if (came) while (!ties) await pause(100);
  const r = ++pairRun; if (!looks) await Promise.race([askLooks(), pause(500)]); if (!pairLive(r)) return;
  $("pair")?.remove(); const o = document.body.appendChild(Object.assign(document.createElement("div"), {id: "pair", innerHTML: `<div class="plate"><div class="pbg"></div><div class="pic"></div><form class="words"></form></div>`}));
  o.setAttribute("role", "region"); o.setAttribute("aria-label", "Setup"); Object.assign(o, {timer: inUse()?.id, looks, again}); pairTend(o); fadeIn(o); if (came) spotBack(came); else setupNext();
}
async function setupNext() {
  const r = ++pairRun, o = $("pair"); o.step = ""; o.did ??= 0;
  for (;; await pause(300)) {
    if (!pairLive(r)) return; const [s] = setupAsks();
    if (!s) return o.did ? setupOver() : o.querySelector(".pfl") ? pairLand() : closePair();
    if (SETUP_LACKS[s]() !== null) return setupShow(s);
    pairWaits(); if (s === "goggles") await askGog();
  }
}
const pairWaits = () => { const b = document.querySelector("#pair .words .go"); if (b) { b.disabled = true; b.classList.add("busy"); } };
function setupAnswered() { const o = $("pair"); if (o.again) o.again = o.again.filter(s => s !== o.step); else keepWrite("c5setup", setupKept().filter(s => s !== o.step).join()); ++o.did; document.activeElement?.blur(); return setupNext(); }
function setupShow(s) {
  const o = $("pair"), n = setupAsks().length + o.did; o.step = s; o.querySelector(".howfar")?.remove();
  if (n > 1) o.querySelector(".plate").insertAdjacentHTML("beforeend", `<div class="howfar" role="img" aria-label="Step ${o.did + 1} of ${n}">${Array.from({length: n}, (_, i) => `<i class="${i <= o.did ? "was" : ""}"></i>`).join("")}</div>`);
  SETUP_SHOW[s]();
}
async function setupOver() {   // ready to fly, or back in Settings
  const o = $("pair"); if (!o.again) { landing = true; tieSub = ""; goTo("practice"); landing = false; }
  o.animate([{opacity: 1}, {opacity: 0}], {duration: PAIR_FADE, fill: "forwards"}); await pause(PAIR_FADE); o.remove();   // by the clock: a fade stands still in a tab that is not seen
}
const both = (no, go) => `<div class="both">${no}${go}</div>`, suButton = (act, text, cls = "go") => `<button type="button" class="cta ${cls}" data-su="${act}">${text}</button>`;
// The picture on the left: the timer, which stays, or another in its place.
function setupPic(kind, html) {
  const p = document.querySelector("#pair .pic"); if (kind === "timer" ? p.querySelector(".tim") : p.dataset.is === kind) return p;
  p.dataset.is = kind; p.className = "pic"; p.innerHTML = kind === "timer" ? timerPic() : html;
  if (kind === "timer") $("pair").looks?.shows(p.querySelector(".tim"));
  return p;
}
const setupLine = (title, text) => pairForm(`<form class="words"><h1>${title}</h1><p class="sub">${text}</p>${suButton("skip", "Next")}</form>`);
const setupThere = (title, sub, crew, change) => pairForm(`<form class="words"><h1>${title}</h1>${sub}<div class="crew">${crew.map(x => `<span>${x}</span>`).join("")}</div>${change ? both(change, suButton("skip", "Next")) : suButton("skip", "Next")}</form>`);
const SETUP_SHOW = {
  who() { $("pair").had = people().map(p => p.id); setupPic("timer"); pairForm(crewForm()); },
  channel() {
    const o = $("pair"), on = prefs.seated.flatMap((id, i) => id ? [`${chip(i, slotsNow()[i]?.mhz)}<b>${esc(nameOf(id))}</b>`] : []), deaf = st?.slots && !st.air; o.hears = false; if (!o.again) return setupHear();
    setupPic("timer").classList.remove("dim", "tinted");
    if (on.length) setupThere(on.length > 1 ? "Channels" : "Channel", "", on, deaf ? "" : suButton("hear", "Change", "ghost"));
    else if (deaf || !people().length) setupLine("Channel", deaf ? "This timer does not tell who is on the air." : "Add a pilot first."); else setupHear();
  },
  goggles() {
    const all = flyers(), has = all.filter(p => gog?.pilots?.includes(p.id)), H = "Lap times in your goggles"; drawGoggles(setupPic("goggles", GOGGLES_PIC));
    if (!all.length || !gog) setupLine(H, all.length ? "This dongle sends nothing to goggles." : "Add a pilot first.");
    else if ($("pair").again && has.length) setupThere(H, `<p class="sub">The phrase is saved.</p>`, has.map(p => `<b>${esc(p.name)}</b><i>✓</i>`), `<button type="button" class="cta ghost" data-su="phrase" data-id="${has[0].id}">Change</button>`);
    else phraseFor(all[0].id);
  },
  voice() { setupPic("voice", ""); $("pair").voiceIs = ""; setupVoice(); },
  spotify() { setupPic("music", MUSIC_PIC); if (spotIn()) spotThere(); else if (navigator.onLine) spotAsk(); else setupLine("Connect Spotify?", "Needs internet."); },
};
// Who flies. The owner, asked for a moment ago, stands there already.
const flyers = () => { const me = ownPilot(); return people().sort((a, b) => (b === me) - (a === me) || (b.at || 0) - (a.at || 0)); };
function crewForm() {
  const all = flyers(), me = ownPilot(), {again, had} = $("pair"), stays = p => p === me || again && had.includes(p.id);
  return `<form class="words" id="setwho" novalidate><h1>${me && !again ? "Who else flies?" : "Who flies?"}</h1><div class="crew">${all.map(p => `<span><b>${esc(p.name)}</b>${stays(p) ? "" : `<button type="button" data-su="drop" data-id="${p.id}" aria-label="Remove ${esc(p.name)}">✕</button>`}</span>`).join("")}</div>
    <span class="fld"><input maxlength="20" autocomplete="off" autocapitalize="words" spellcheck="false" enterkeyhint="done" aria-label="A pilot's name" placeholder="Name"><button type="button" class="plus" data-su="add">Add</button></span>${suButton("crewed", again ? "Next" : !all.length ? "Skip" : all.length === 1 && me ? "Only me" : "Next")}</form>`;
}
function crewAdd() { const i = document.querySelector("#setwho input"), v = i.value.trim(); if (v) { addPerson(v); i.value = ""; crewDrawn(); } i.focus(); }
function crewDrawn() { const f = $("setwho"), e = document.createElement("div"); e.innerHTML = crewForm(); for (const s of [".crew", ".go"]) { f.querySelector(s).innerHTML = e.querySelector(s).innerHTML; } f.querySelector(".crew").scrollTop = 1e6; }
// Whose drone is heard. The timer finds the channel, and nobody has to know which. The strongest first; one that is nobody's here
// is not asked for again.
async function setupHear() {
  const r = ++pairRun, o = $("pair"), pic = setupPic("timer"); let is = null; o.not ??= new Set(); o.hears = true;
  for (;; await pause(250)) {
    if (!pairLive(r)) return; if (!o.again && prefs.seated.some(Boolean)) return setupNext();   // said on another page
    const up = online() && !!st.slots, all = !up || !listens() ? [] : slotsNow().map((s, i) => ({i, mhz: s.mhz, db: heardNow(i) && airOf(i)?.db})).filter(x => x.db && !o.not.has(x.mhz)).sort((a, b) => b.db - a.db);
    const one = all.find(x => x.mhz === is) ?? all[0], now = one?.mhz ?? (up ? "nobody" : "silent"); if (now === is) continue;
    is = now; o.heard = one; pic.classList.toggle("dim", !one); pic.classList.toggle("tinted", !!one); if (one) pic.style.setProperty("--hue", COLORS[one.i]);
    const who = flyers(), skip = suButton("skip", "Skip", "ghost");
    pairForm(`<form class="words">${!one ? `<h1>Turn on your drone</h1><p class="sub" role="status">${up ? "The timer finds its channel." : "The timer is not heard yet."}${SEEK}</p>${skip}`
      : `<div class="heardon">${chip(one.i, one.mhz)}</div>${who.length === 1 ? `<h1 role="status">Is this ${esc(who[0].name)}?</h1>${both(suButton("nobody", "No", "ghost"), `<button type="button" class="cta go" data-su="seat" data-id="${who[0].id}">Yes</button>`)}`
      : `<h1 role="status">Who is this?</h1><div class="own">${who.map(p => `<button type="button" data-su="seat" data-id="${p.id}">${esc(p.name)}</button>`).join("")}<button type="button" class="nw" data-su="nobody">Somebody else</button></div>`}`}</form>`);
  }
}
function setupSeat(id) { const {i, mhz} = $("pair").heard; if (slotsNow()[i]?.mhz !== mhz) return; sit(id, i, true); setupAnswered(); }
// The phrase, for one pilot at a time: it tells whose goggles and whose radio they are.
const crewPick = id => { const all = flyers(); return all.length < 2 ? "" : `<div class="crew" role="group" aria-label="Whose goggles">${all.map(p => `<button type="button" data-su="phrase" data-id="${p.id}" aria-pressed="${p.id === id}">${esc(p.name)}${gog.pilots.includes(p.id) ? `<i aria-label="saved">✓</i>` : ""}</button>`).join("")}</div>`; };
function phraseFor(id) {
  ++pairRun; phraseSeen = false; gogSaid = "";
  pairForm(`<form class="words" id="pairgog" novalidate><h1>Lap times in your goggles</h1>${crewPick(id)}${phraseBox("fld", "Binding phrase", RADIO)}${phraseWhy()}<p class="note">The one in your ExpressLRS radio, for HDZero goggles.<br>The phrase itself is not saved.</p>${both(suButton("skip", gog.pilots.length ? "Next" : "Skip", "ghost"), `<button class="cta go" disabled>Save</button>`)}</form>`);
  $("pairgog").pilot = id;
}
function phraseSaved(id) {
  ++pairRun; pairForm(`<form class="words"><h1>Saved for ${esc(nameOf(id))}</h1>${crewPick(id)}<p class="sub">Turn your goggles on, then test.</p>${both(`<button type="button" class="cta ghost" data-su="test" data-id="${id}">Test goggles</button>`, suButton("skip", "Next"))}</form>`);
}
// The voice for names, as far as it has come. Drawn with every answer, and anew only when something else is to be said.
const nameGot = v => `<div class="got" role="progressbar" aria-label="Downloaded" aria-valuenow="${Math.floor(v.got / v.size * 100)}"><i style="width:${(v.got / v.size * 100).toFixed(1)}%"></i></div>`;
function setupVoice() {
  const o = $("pair"), v = nameOffer(); if (o?.step !== "voice") return;
  if (!v && !o.again) return void setupAnswered();   // a good voice after all
  if (!v) { if (o.voiceIs !== "own") { o.voiceIs = "own"; o.querySelector(".pic").innerHTML = `<div class="spoken">${WAVES}</div>`; setupLine("Your pilots' names", `${onPhone ? "This phone" : "This browser"} has a good voice of its own for them.`); } return; }
  const H = "<h1>Hear your pilots' names</h1>", said = nameSays(v.p || flyers()[0]), pic = o.querySelector(".pic");
  if (pic.dataset.said !== said) { pic.dataset.said = said; pic.innerHTML = `<div class="spoken">${WAVES}<b>${esc(said)}</b></div>`; if (!o.voiceIs) fadeIn(pic.firstElementChild); }
  const html = {
    none: () => `${H}<p class="sub">A natural voice says who it was. ${megs(v.size)} MB, once. Needs internet.</p>${both(suButton("novoice", "Not now", "ghost"), suButton("fetch", "Download"))}`,
    fetching: () => `${H}${nameGot(v)}<p class="gotsay"><span class="t">${megs(v.got)} of ${megs(v.size)} MB</span><span>Keep this page open</span></p>${both(suButton("cancel", "Cancel", "ghost"), suButton("skip", "Next"))}`,
    failed: () => `${H}<p class="sub" role="alert">${esc(v.why)}.</p>${v.again ? both(suButton("novoice", "Not now", "ghost"), suButton("fetch", "Try again")) : suButton("novoice", "Next")}`,
    making: () => `${H}<p class="sub">Making the names${SEEK}</p>${suButton("skip", "Next")}`,
    ready: () => `<h1>Ready</h1>${v.p ? both(suButton("listen", "Listen", "ghost"), suButton("skip", "Next")) : suButton("skip", "Next")}`,
  }[v.state](), w = o.querySelector(".words");
  if (o.voiceIs !== v.state) { o.voiceIs = v.state; pairForm(`<form class="words">${html}</form>`); } else morph(w, html);
}
const WAVES = `<div class="wave" aria-hidden="true">${[12, 26, 48, 78, 100, 70, 40, 22, 14, 34, 62, 88, 58, 30, 52, 74, 44, 20, 10].map(h => `<i style="height:${h}%"></i>`).join("")}</div>`;
// Spotify: straight to its page with our app there (SPOT_APP), or first an app of one's own, and back to this step.
const MUSIC_PIC = `<div class="spoken"><div class="mcard" aria-hidden="true"><i></i><span><b></b><b></b></span><u>${[`<path d="M6 5h2v14H6zM20 5v14L9 12z"/>`, `<path d="M6 5h4v14H6zM14 5h4v14h-4z"/>`, `<path d="M16 5h2v14h-2zM4 5l11 7L4 19z"/>`].map(d => `<svg viewBox="0 0 24 24">${d}</svg>`).join("")}</u></div></div>`;
const notSpot = suButton("skip", "Not now", "ghost");
function spotAsk(said = "") {
  const at = spotWhere(), ours = SPOT_APP && spotCan(), needs = ours ? "See and control what you play, on this page. Needs Spotify Premium, and your account added by whoever gave you the timer." : `Shows what you play, on this page. ${spotCan() ? "Needs Spotify Premium and an app of your own there, four short steps." : `It can only be connected at ${at.slice(7)}.`}`;
  pairForm(`<form class="words"><h1>Connect Spotify?</h1><p class="sub"${said ? ` role="alert"` : ""}>${said ? esc(said) : needs}</p>${both(notSpot, spotCan() ? suButton("spot", said ? "Try again" : "Connect") : `<a class="cta go" href="${at}/#settings">Open it</a>`)}${ours ? `<div class="other"><button type="button" data-su="spotown">Use an app of your own</button>${SPOT_PRIVACY}</div>` : ""}</form>`);
}
function spotSteps(said = "") {
  pairForm(`<form class="words" id="setspot" novalidate><h1>Connect Spotify</h1><p class="sub" role="alert"${said ? "" : " hidden"}>${esc(said)}</p>
    <ol class="spsteps"><li><span>Open <a href="https://developer.spotify.com/dashboard" target="_blank" rel="noopener">Spotify's dashboard</a></span></li><li><span>Create an app for Web API<small>Its name may not have Spotify in it.</small></span></li>
    <li><span>Paste our address there <button type="button" data-su="copy">Copy</button><small>${SPOT_BACK}</small></span></li><li><span>Paste its Client ID here</span></li></ol>
    <span class="fld"><input value="${esc(musId)}" autocomplete="off" autocapitalize="off" spellcheck="false" enterkeyhint="go" aria-label="Client ID" placeholder="Client ID"></span>
    <p class="note">${SPOT_TELLS}</p>${both(SPOT_APP ? suButton("spotask", "Back", "ghost") : notSpot, `<button class="cta go">Connect</button>`)}</form>`);
}
const spotGoes = id => { spotConnect(id, $("pair").again ? "again" : true); pairWaits(); };
function spotGo() {
  const f = $("setspot"), say = f.querySelector("[role=alert]"); musId = f.querySelector("input").value.trim();
  try { spotGoes(musId); } catch (e) { say.hidden = false; setText(say, e.message); say.scrollIntoView({block: "center"}); }
}
async function spotBack(came) {
  const r = pairRun; $("pair").step = "spotify"; $("pair").did = 0; setupPic("music", MUSIC_PIC); pairForm(`<form class="words"><h1>Connecting</h1><p class="sub" role="status">Asking Spotify${SEEK}</p></form>`);
  const said = await came; if (!pairLive(r)) return; if (!said) spotThere(); else if (spotOurs()) spotAsk(said); else spotSteps(said);
}
const spotThere = () => setupLine("Spotify is connected", docked.matches ? "What you play shows in the corner." : "Press the battery to see what you play.");
const SETUP_DO = {
  open: () => openSetup(), again: () => openSetup(null, Object.keys(SETUP)), hear: setupHear, skip: setupAnswered, add: crewAdd, drop: id => { dropPerson(id); crewDrawn(); }, crewed: () => { const v = document.querySelector("#setwho input").value.trim(); if (v) addPerson(v); setupAnswered(); },
  seat: setupSeat, nobody: () => { const o = $("pair"); o.not.add(o.heard.mhz); }, phrase: phraseFor, test: pilot => setGog({pilot, test: 1}, "Sent. The goggles should show LAP TIMES HERE."),
  fetch: () => namesPress("fetch"), cancel: () => { namesPress("cancel"); setupAnswered(); }, novoice: () => { if (!$("pair").again) noNameVoice(); setupAnswered(); }, listen: () => namesPress("listen"),
  spot: () => { if (!SPOT_APP) return spotSteps(); try { spotGoes(SPOT_APP); } catch (e) { spotAsk(e.message); } }, spotown: () => spotSteps(), spotask: () => spotAsk(), copy() {   // where the browser copies nothing, the address is marked instead
    const b = document.querySelector("#setspot [data-su=copy]"), ok = copyText(SPOT_BACK); b.focus({preventScroll: true}); if (ok) setText(b, "Copied"); else getSelection().selectAllChildren(b.parentNode.querySelector("small"));
  },
};
