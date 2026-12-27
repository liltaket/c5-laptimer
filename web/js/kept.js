// ---------- what the dongle keeps, for every page open on it ----------
// Pilots, who sits where, the heats and what a race and a callout are like come with the dongle (/api/kept), as items of a
// key and a text; light or dark, sound and voice stay with the screen. prefs is what the page works with; here, and only
// here, it is turned into items and back. An item changed here goes there; all others are the dongle's. Every answer of the
// dongle tells the tag of its list, and another one than the last means that somebody wrote. An older dongle, and the
// timer's own page, have none: then prefs is this browser's alone, as it also is until a dongle is met (no prefs.store).
const KEPT_COPY = "c5kept", KEPT_ITEM = 2000, CALL_KEYS = ["name", "time", "diff", "best", "speed", "chime"];   // KEPT_COPY: {store: {at, tag, rev, items, as, mine}}, the lists this browser has seen
const isMine = k => /^(p\/|seat\/|clip\/|round\/|call\/(name|time|diff|best|speed|chime)$|(flew|session)(\/[0-9A-F]{8})?$|(heats|next|raced|lap|race|sim|expert|mph|link)$)/.test(k);
let kept = null;        // {store, tag, rev, items: {key: [rev, text]}, as: {key: the text as this page would write it}} as last read or written
let keptTag = null, keptAt = 0, keptBusy = false, keptAgain = false, keptLate = false, keptRest = 0, keptNo = {}, keptRounds = 32, keptOthers = true, othersMost = KEPT_ITEM - 100, keptOffer = null, roundsTold = {};   // keptLate: something has not gone in; keptRest: performance.now() until which that waits; keptNo: what the dongle refused, and at which tag; keptOffer: another list that can be put back
// Whether the list here is the one the dongle has now, or there is none. Nothing that the page does by itself is worked out
// before: a phone that was away for hours would judge its old copy, and send what came of it as a change.
let listFails = 0, listAgain = -Infinity;   // since it was last read, and when it is asked for again
const listRead = () => keptTag == null || kept?.tag === keptTag && Date.now() - keptAt < 5000;
let tooLong = "";   // what the dongle has no room for in one item, told once
function itemsNow(as = kept?.as) {   // as: what the dongle has, for what is too long to go there
  const out = {}, put = (k, x) => {
    const t = JSON.stringify(x); if (new TextEncoder().encode(t).length <= KEPT_ITEM) return void (out[k] = t);
    if (as?.[k] !== undefined) out[k] = as[k];   // left as it was: without it here, it would be deleted there
    if (tooLong !== k) { tooLong = k; console.warn(`${k} is too long to keep on the dongle`); toast("The dongle has no room for the last change. Other pages do not see it.", {ms: 8000}); }
  };
  const D = DEFAULTS, set = (k, x, was) => { if (!alike(x, was)) put(k, x); };
  for (const {id, ...p} of prefs.profiles) put(`p/${id}`, p);   // with what a newer page keeps in it
  prefs.seated.forEach((id, i) => { if (id) put(`seat/${i}`, id); });
  prefs.clipAt.forEach((x, i) => { if (x) put(`clip/${i}`, x); });
  // Of the timers that the dongle has, and of those not in use only while there is room. What it holds of one goes only when its
  // list of them, whole, is without that one.
  const all = timerId() && ties?.timers && !ties.damaged, goes = (b, k) => +b === boot() || keptOthers && b >= STARTS && (!!ties?.timers?.some(t => ofStart(b) === `/${t.id}`) || as?.[k] !== undefined && !all);
  for (const [b, log] of Object.entries(prefs.flew)) { const k = `flew${ofStart(b)}`; if (goes(b, k)) put(k, {boot: +b, log: shortFlew(log, l => JSON.stringify(l).length <= (+b === boot() ? KEPT_ITEM - 100 : othersMost))}); }
  for (const [b, {out, ok, ...x}] of Object.entries(prefs.session)) { const k = `session${ofStart(b)}`; if (goes(b, k)) put(k, {boot: +b, ...x, ...(out && {out: packOut(out)}), ...(ok && {ok: packOut(ok)})}); }
  // What names no timer, of an older page or of one that is not paired, stays as it is until the timer it is of is here at that start.
  if (keptOthers) for (const what of ["flew", "session"]) for (const k of [what, `${what}/00000000`]) if (out[k] === undefined && as?.[k] !== undefined) {
    const n = +/"boot":(\d+)/.exec(as[k])?.[1]; if (!Object.keys(prefs[what]).some(b => startNo(b) === n && (b >= STARTS || +b === boot()))) out[k] = as[k];
  }
  if (prefs.heatsSet || prefs.raceUse) put("heats", {h: prefs.heats, set: prefs.heatsSet, use: prefs.raceUse, out: prefs.benched});
  set("next", prefs.heatNext, 0); set("raced", !!prefs.raced, false);
  set("lap", {min: prefs.minLap, max: prefs.maxLap}, {min: D.minLap, max: D.maxLap}); set("race", prefs.race, D.race);
  for (const k of CALL_KEYS) set(`call/${k}`, prefs.callouts[k], D.callouts[k]);
  set("sim", prefs.simPilot || "", ""); set("expert", prefs.expert, false); set("mph", prefs.mph, false); set("link", prefs.link, "");
  const S = session(), L = lineups[sessKey(S)]; if (L) for (const [n, r] of Object.entries(L.r).filter((_, i, all) => i >= all.length - keptRounds)) put(roundKey(S.session ?? 0, n), {b: boot(), t: r.start, h: r.h,   // from its start: "next" moves on then, and the two go in one write
     s: Object.fromEntries(Object.entries(r.s).map(([s, p]) => [s, p.id])), f: r.f || undefined, off: L.off?.[n] || undefined});
  return out;
}
// The passes taken out, or kept though doubted, {"seat:ms": 1}, as {seat: "ms.ms"} with each ms from the one before, in base 36: a third as long.
function packOut(out) {
  const by = {}; for (const id of Object.keys(out)) { const [s, ms] = id.split(":"); (by[s] ||= []).push(+ms); }
  return Object.fromEntries(Object.keys(by).sort().map(s => [s, by[s].sort((a, b) => a - b).map((ms, i, all) => (ms - (all[i - 1] || 0)).toString(36)).join(".")]));
}
const unpackOut = by => Object.fromEntries(Object.entries(by).flatMap(([s, list]) => { let ms = 0; return list.split(".").map(d => [`${s}:${ms += parseInt(d, 36)}`, 1]); }));
const roundKey = (s, n, b = boot()) => `round${ofStart(b)}/${s}.${n}`, roundNo = k => k.slice(k.lastIndexOf("/") + 1).split(".").map(Number);   // [session, round]
// Without the rounds of the timers not in use, and those with an older page's key: this page says nothing of them, so they stay as they are there.
const ofUse = as => Object.fromEntries(Object.entries(as).filter(([k]) => !k.startsWith("round/") || k.startsWith(`round${ofStart(boot())}/`)));
function roundOn(k, text) {   // the key of a round with whose it is, which an older page left out
  if (k.split("/").length > 2) return k;
  const b = +/"b":(\d+)/.exec(text)?.[1] || 0; return roundKey(...roundNo(k), b === startNo(boot()) ? boot() : b);
}
const ofStart = b => `/${Math.floor(b / STARTS).toString(16).toUpperCase().padStart(8, "0")}`;   // the end of an item's key: whose it is, 00000000 for one that is not paired
function takeItems(I, same) {   // {key: text}: what is not there is as on the first day. same: of the dongle that this list is of already
  const D = copy(DEFAULTS), get = (k, or) => { try { return I[k] === undefined ? or : JSON.parse(I[k]); } catch (e) { console.warn(e); return or; } };
  const each = name => Object.fromEntries(Object.keys(I).filter(k => k.split("/")[0] === name).map(k => get(k, null)).filter(x => x?.boot).map(({boot, ...x}) => [boot, x]));
  const ids = Object.keys(I).filter(k => k.startsWith("p/")).map(k => k.slice(2)), order = prefs.profiles.map(p => p.id);
  prefs.profiles = [...order.filter(id => ids.includes(id)), ...ids.filter(id => !order.includes(id))].map(id => ({id, ...get(`p/${id}`, {name: "?"})}));
  prefs.seated = D.seated.map((_, i) => get(`seat/${i}`, "")); prefs.clipAt = D.clipAt.map((_, i) => get(`clip/${i}`, "")); const was = same ? prefs.flew : {}; prefs.flew = {...was, ...Object.fromEntries(Object.entries(each("flew")).map(([b, {log}]) => [b, joinFlew(log || [], was[b] || [])]))};
  const H = get("heats", null); prefs.heatsSet = H?.set || false; prefs.raceUse = H?.use || null; prefs.benched = H?.out || []; if (H?.h) prefs.heats = H.h;
  prefs.heatNext = get("next", 0); prefs.session = {...(same ? prefs.session : {}), ...Object.fromEntries(Object.entries(each("session")).map(([b, x]) => [b, {...x, ...(x.out && {out: unpackOut(x.out)}), ...(x.ok && {ok: unpackOut(x.ok)})}]))}; adopted = null; prefs.raced = get("raced", false); prefs.race = {...D.race, ...get("race", {})};
  ({min: prefs.minLap, max: prefs.maxLap} = get("lap", {min: D.minLap, max: D.maxLap}));
  for (const k of CALL_KEYS) prefs.callouts[k] = get(`call/${k}`, D.callouts[k]);
  prefs.simPilot = get("sim", "") || undefined; prefs.expert = get("expert", false); prefs.mph = get("mph", false); prefs.link = get("link", "");
  roundsTold = Object.fromEntries(Object.keys(I).filter(k => k.startsWith("round/")).sort((a, b) => a.split("/").length - b.split("/").length).map(k => [roundOn(k, I[k]), get(k, null)])); for (const r of Object.values(roundsTold)) if (r?.b === startNo(boot())) r.b = boot(); takeRounds();
}
// Who flew a round is as the dongle has it, also in one this page noted itself: from an older list, or before a name was given.
function takeRounds() {
  const S = session(), L = lineups[sessKey(S)]; if (!L) return;
  for (const [k, told] of Object.entries(roundsTold)) {
    const [s, n] = roundNo(k), r = L.r[n]; if (told?.b !== boot() || s !== (S.session ?? 0) || !r || Math.abs(told.t - r.start) > 1500) continue;
    const now = {...r, ...roundOf(told, r)}; if (!alike(now, r)) L.r[n] = now;
  }
  saveLineups();
}
const roundOf = (told, had) => ({f: !!told.f, h: told.h, l: told.h == null ? null : heatName(told.h),
  s: Object.fromEntries(Object.entries(told.s).map(([s, id]) => { const was = had?.s[s], mhz = was?.mhz ?? slotsNow()[s].mhz; return [s, was?.id === id ? was : {id, name: nameOf(id) || label(mhz), mhz}]; }))});
// On every answer that tells the tag, and when something changed here. One at a time.
async function syncKept(tag, at) {   // at: when that was asked, for a phone can sleep with the answer on its way
  if (tag !== undefined) keptTag = tag, keptAt = at;
  if (keptBusy) return void (keptAgain = true);
  if (keptTag == null || !st?.slots || !prefs.heats || prefs.names || prefs.seatProfiles) return void (keptAgain ||= !!kept && tag === undefined);   // no dongle's list, or prefs is not ready: a change goes in when there is one
  if (tag !== undefined && kept?.tag === tag && !keptLate && !keptAgain || keptLate && performance.now() < keptRest) return;   // a change made while it waits goes with the rest
  if (kept?.tag !== keptTag && performance.now() < listAgain) return void (keptLate = true);
  keptBusy = true;
  try { do { keptAgain = false; if (kept?.tag !== keptTag) { listAgain = performance.now() + Math.min(5000, 500 * 2 ** listFails++); await readKept(); } await sendKept(); } while (keptAgain && keptTag != null); }
  catch (e) { console.warn(e); keptLate = true; }   // again with the next answer
  keptBusy = false;
}
async function readKept() {
  const r = await fetch("/api/kept", {cache: "no-store", signal: AbortSignal.timeout(READ_MS)}); if (!r.ok) throw new Error(`The dongle's list: HTTP ${r.status}`);
  const [head, ...lines] = (await r.text()).split("\n"); const G = {...JSON.parse(head), items: {}};
  for (const l of lines) { const [k, rev, v] = l.split("\t"); if (v !== undefined && isMine(k)) G.items[k] = [+rev, v]; else if (k === "course") G.course = v; }
  const seats = {}; for (const [k, [rev, v]] of Object.entries(G.items)) if (k.startsWith("seat/")) { const o = seats[v]; if (o && G.items[o][0] > rev) delete G.items[k]; else { if (o) delete G.items[o]; seats[v] = k; } }   // two pages put one pilot on two channels at once: the last one
  meetKept(G); keptTag = G.tag; listFails = 0; listAgain = -Infinity;
  if (course?.no_room) drawCourse();   // its card asks the list whether the course is still there
}
const clipless = items => Object.fromEntries(Object.entries(items).filter(([k]) => !k.startsWith("clip/")));   // for another dongle: the recordings are not on it
const ofNow = round => round.includes(`"b":${boot()},`) || round.includes(`"b":${startNo(boot())},`);   // a round as it is kept: of this start of the timer
function meetKept(G) {
  const copies = keepJson(KEPT_COPY, {}), had = copies[G.store], theirs = Object.keys(G.items).length, ours = kept?.store === G.store ? kept : had; let mine, was = {};
  if (prefs.store === G.store && ours) { was = ours; mine = itemsNow(ours.as); }
  else if (prefs.store === undefined || prefs.store === G.store) mine = theirs ? joinByName(G) : clipless(itemsNow());   // the browser's own list, that no dongle has had: once
  else {   // another dongle's list was shown until now: a friend's, or this one's before it was erased
    if (copies[prefs.store]) Object.assign(copies[prefs.store], {mine: itemsNow(), at: Date.now()});
    was = had || {}; mine = had?.mine || {};
  }
  const items = was.items || {}, as = ofUse(was.as || {}), again = was.tag && was.tag.split("-")[0] !== G.tag.split("-")[0], next = {}, changed = new Set();
  for (const k of new Set([...Object.keys(G.items), ...Object.keys(mine), ...Object.keys(as)])) {
    const now = G.items[k], lost = again && was.rev > G.from && !(now?.[0] > G.from) && (items[k] ? items[k][0] > G.from : !!now);   // written, or deleted, after what the dongle saved before it lost its power
    if (mine[k] !== as[k] || lost) { changed.add(k); if (mine[k] !== undefined) next[k] = mine[k]; } else if (now) next[k] = now[1];
  }
  // A round that somebody else wrote first, while this page worked it out from an older "next": theirs, unless it was started here, or theirs is from before the timer's start.
  for (const k of changed) if (k.startsWith("round/") && as[k] === undefined && G.items[k] && ofNow(G.items[k][1]) && !(k === roundKey(session().session ?? 0, roundNo(k)[1]) && askedFor(roundNo(k)[1]))) for (const x of [k, "next"]) { changed.delete(x); if (G.items[x]) next[x] = G.items[x][1]; else delete next[x]; }
  const same = prefs.store === G.store, shown = ![undefined, G.store].includes(prefs.store) || JSON.stringify(mine) !== JSON.stringify(next);
  prefs.store = G.store; if (shown) takeItems(next, same);
  const now = itemsNow(next); for (const k in now) if (k.startsWith("flew") && now[k] !== next[k]) changed.add(k); kept = {store: G.store, tag: G.tag, rev: G.rev, course: G.course, items: G.items, as: Object.fromEntries(Object.entries(shown ? now : next).filter(([k]) => !changed.has(k)))};
  for (const k of changed) if (G.items[k]) kept.as[k] = G.items[k][1];
  for (const k of ["flew", "session"].flatMap(x => [x, `${x}/00000000`])) if (G.items[k] && !(k in now)) kept.as[k] = G.items[k][1];   // it has gone to its timer: deleted there too
  if (G.error && G.error !== was.error) toast(`The dongle cannot save its list: ${G.error}.`, {ms: 8000});
  copies[G.store] = {no: had?.no}; storeCopy(copies);
  // Without a pilot on it, and with a list from another dongle here, or from this one before it was erased.
  const offered = keptOffer; keptOffer = people().length || Object.keys(next).some(k => k.startsWith("p/")) || had?.no ? null : Object.keys(copies).filter(k => k !== G.store && keptCount(k, copies)).sort((a, b) => copies[b].at - copies[a].at)[0] || null;
  prefsWas = copy(prefs); keepList("c5gate", JSON.stringify(prefs)); if (shown || keptOffer !== offered) keptShown();
}

// c5gate and the list it came from are right only together: a page opened on a new one and an old one takes what others
// wrote for changes of its own, and undoes them on the dongle. When the browser refuses either, the list is not kept.
function keepList(key, text) {
  keepWrite(key, text); if (!mem.has("c5gate") && !mem.has(KEPT_COPY)) return;
  const list = keepRead(KEPT_COPY); keepWrite(KEPT_COPY, null); mem.set(KEPT_COPY, list);   // its room goes to c5gate first
  if (mem.has("c5gate")) keepWrite("c5gate", mem.get("c5gate"));
  if (!mem.has("c5gate")) keepWrite(KEPT_COPY, list);
}
function storeCopy(copies = keepJson(KEPT_COPY, {})) {   // no: its pilots of before are not wanted back
  copies[kept.store] = {...kept, no: copies[kept.store]?.no, at: Date.now()};
  keepList(KEPT_COPY, JSON.stringify(Object.fromEntries(Object.entries(copies).sort((a, b) => b[1].at - a[1].at).slice(0, 4))));
}
function keptShown() {   // another page's change is shown here
  flownOf = null; orderLaps(); arrange(); if ($("pair")) return;
  if (view === "timing") renderTiming(); else if (view === "settings" && !document.activeElement?.matches("input,select,textarea")) render(true); else if (view === "settings") renderPilots();
}
// Two lists meet for the first time, or the browser had no room for the last one: the same name is the same pilot, with the dongle's id; names only this browser has are
// added, and everything else is the dongle's.
function joinByName(G) {
  const theirs = Object.entries(G.items).flatMap(([k, [, v]]) => { try { const p = k.startsWith("p/") && JSON.parse(v); return p && !p.gone ? [[k.slice(2), p.name]] : []; } catch (e) { return []; } }), out = {}, all = itemsNow();
  for (const p of people()) if (!G.items[`p/${p.id}`]) {   // one that the dongle knows is as it is there
    const to = theirs.find(([, name]) => sameName(name, p.name))?.[0];
    if (!to) out[`p/${p.id}`] = all[`p/${p.id}`]; else if (to !== p.id) sameAs(p.id, to);
  }
  return out;
}
function sameAs(from, to) {   // the laps, recording and goggles of one go to the other
  for (const L of Object.values(lineups)) for (const r of Object.values(L.r)) for (const x of Object.values(r.s)) if (x.id === from) x.id = to;
  saveLineups();
  const clip = clips.get(from); if (clip) { if (!clips.has(to)) { clips.set(to, clip); voiceData(to, clip.bytes).catch(voiceError); } clips.delete(from); voiceData(from, null).catch(voiceError); }
  if (gog?.pilots?.includes(from)) setGog({pilot: from, ...(gog.pilots.includes(to) ? {forget: 1} : {to})});   // both have goggles: those the dongle knew that pilot by stay
}
async function sendKept() {
  keptLate = false; if (keptOffer && !people().length) return;   // nothing goes into an erased dongle before it is said what
  kept.as = ofUse(kept.as);
  for (;;) {
    const now = itemsNow(), keys = [...new Set([...Object.keys(now), ...Object.keys(kept.as)])].filter(k => now[k] !== kept.as[k]), body = keys.map(k => `${k}\t${now[k] ?? ""}`).join("\n");
    if (!keys.length || body === keptNo.body && kept.tag === keptNo.tag) return;
    const r = await fetch(`/api/kept?store=${kept.store}&read=${kept.tag}`, {method: "POST", body, headers: {"Content-Type": "text/plain"}, signal: AbortSignal.timeout(LOST_MS)}), j = await r.json().catch(() => ({}));
    if (r.status === 413 && keptTrim(now)) continue;
    if (r.status === 409 && j.tag) { keptTag = j.tag; keptAgain = true; return; }   // somebody else wrote since it was read: read again, and what still differs is sent
    if (r.status === 409) { kept.tag = null; keptTag = ""; keptAgain = true; return; }
    if (!r.ok) { const again = body === keptNo.body, later = r.status === 503, told = again || later && keptNo.later; keptNo = {body, tag: later ? null : kept.tag, later}; if (later) keptLate = true, keptAgain = false, keptRest = performance.now() + 3000;   /* no memory just now */ if (!told) toast(r.status === 413 ? "The dongle has no room for more. Delete pilots you no longer need." : `The dongle did not take the change: ${j.error || `HTTP ${r.status}`}.`, {ms: 8000}); return; }
    keptNo = {};
    for (const k of keys) if (now[k] === undefined) { delete kept.as[k]; delete kept.items[k]; } else { kept.as[k] = now[k]; kept.items[k] = [j.rev, now[k]]; }
    if (j.was === kept.tag) { kept.tag = keptTag = j.tag; kept.rev = j.rev; } else { keptTag = j.tag; keptAgain = true; }   // else somebody else wrote in between, or the dongle has been off
    return storeCopy();
  }
}
// Room on a full dongle: rounds from before the timer's start, half of those of the timers not in use, then their Practice (the oldest first), the oldest rounds, then deleted pilots without a lap here.
function keptTrim(now) {
  const own = ofStart(boot()), past = Object.entries(kept.items).filter(([k, [, v]]) => k.startsWith("round/") && !(k in now) && !(k in kept.as) && !ofNow(v)).map(([k, [, v]]) => [k, v, roundOn(k, v).startsWith(`round${own}/`)]);
  const old = past.filter(x => x[2]), go = old.length ? old : past.sort(([a], [b]) => { const [s, n] = roundNo(a), [z, m] = roundNo(b); return s - z || n - m; }).slice(0, Math.ceil(past.length / 2));
  if (go.length) { for (const [k, v] of go) kept.as[k] = v; return true; }
  const others = Object.keys(now).filter(k => /^(flew|session)/.test(k) && k.replace(/^\w+/, "") !== own), rounds = Object.keys(now).filter(k => k.startsWith("round/")).length;
  if (othersMost > 600 && others.some(k => k.startsWith("flew") && now[k].length > 600)) { othersMost = 600; return true; }
  if (keptOthers && others.length) { keptOthers = false; return true; }
  if (rounds) { keptRounds = rounds >> 1; return true; }
  const n = prefs.profiles.length; prefs.profiles = prefs.profiles.filter(p => !p.gone || flown().has(p.id)); return prefs.profiles.length < n;
}
const keptCount = (store, copies = keepJson(KEPT_COPY, {})) => Object.keys(copies[store]?.mine || {}).filter(k => k.startsWith("p/")).length;
function offerSay() { const n = keptOffer && keptCount(keptOffer); return n ? `<div class="offer" role="status"><b>Put back ${n} pilot${n > 1 ? "s" : ""} and your settings?</b><p>This dongle's list is empty. This browser has one from before.</p><div class="btns"><button class="btn dark" data-act="putback">Put back</button><button class="btn" data-act="putbackno">Start anew</button></div></div>` : ""; }
function putBack(yes) {
  const copies = keepJson(KEPT_COPY, {}), {mine: old, course: way} = copies[keptOffer] || {}; keptOffer = null;
  if (!yes && copies[kept.store]) { copies[kept.store].no = true; keepList(KEPT_COPY, JSON.stringify(copies)); }
  if (yes && way && course && !course.timers.length) sendCourse(JSON.parse(way));
  if (yes && old) { takeItems({...clipless(old), ...itemsNow()}); keptShown(); savePrefs(); } else { syncKept(); if (view === "timing") tickPractice(true); else renderPilots(); }
}

