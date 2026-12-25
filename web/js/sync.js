// ---------- sync: what one timer has, onto others ----------
// Once, at a press: the timers are not tied together afterwards. From the timer shown in Signal, onto those chosen. What goes over is
// the channels, how passes are found, and the triggers, if they are wanted: as dB over each timer's own quiet level, as the page says them.
let sync = null;   // open: {from, skip: the ids left out, to: null, or what was written to each by id: {name, items, has: how many it has, say, was: all it had before, state: "wait", "on", "good", "bad", "back" or "undone"}}
const TRIG_ALIKE = 1.5 * DB, QUIET_MS = 4000;   // a quiet level moves by itself; and a channel just changed has none at first
const syncName = id => tieName(tieOf(id), true);
// Whether the triggers go along between two timers: as chosen for the pair before, else when both are of a kind.
const pairOf = (a, b) => [a, b].sort().join(" "), sameKind = (a, b) => { const x = nowOf(a)?.board, y = nowOf(b)?.board; return !x || !y ? null : x === y; };
const withTrig = (a, b) => prefs.syncTrig[pairOf(a, b)] ?? sameKind(a, b) === true;
const overQuiet = (id, i) => within(id, () => { const f = floorOf(i), t = trigOf(i); return f == null || t == null ? null : t - f; });
const arrow = icon(`<path d="M4 12h15M13 6l6 6-6 6"/>`, 14, 2.2, "ar"), oldNew = (a, b) => `<span class="on"><s>${a}</s>${arrow}<b>${b}</b></span>`;
const setSlot = (id, i, to, has) => ({about: "seat", body: () => slotForm(i, {...stateOf(id).slots[i], ...to()}), has});
// What has to change on a timer for it to be as another: [{seat or null, what, show: old and new in HTML, about, body(), has(its state)}], in the
// order it is written, null while one of them is still read. trig: with the triggers; those it cannot tell yet are left as they are.
function syncItems(from, to, trig) {
  const A = stateOf(from), B = stateOf(to); if (!A?.slots || !B?.slots || A.detect === null || B.detect === null) return null;
  const own = tieOf(to).mine, items = [], D = A.detect, E = B.detect, set = (what, k, show) => items.push({seat: null, what, show: oldNew(show(E[k]), show(D[k])), about: "detect", body: () => `cmd=detect&${k}=${+D[k]}`, has: s => s.detect?.[k] === D[k], trig: true});
  if (own && D && E && D.mode !== E.mode) items.push({seat: null, what: "Detection", show: oldNew(MODES[E.mode][0], MODES[D.mode][0]), about: "detect", body: () => `cmd=detect&mode=${D.mode}`, has: s => s.detect?.mode === D.mode});
  const chan = s => s.on ? label(s.mhz) : "Off";
  A.slots.forEach((a, i) => { const b = B.slots[i]; if (onAt(a) !== onAt(b)) items.push({seat: i, what: "ch", show: oldNew(chan(b), chan(a)), ...setSlot(to, i, () => ({on: a.on, mhz: a.on ? a.mhz : b.mhz}), s => onAt(s.slots[i]) === onAt(a))}); });
  if (!trig || !own && (D?.mode ?? "manual") !== (E?.mode ?? "manual")) return items;   // how a friend's timer finds passes is its owner's
  if ((D?.mode ?? "manual") === "manual") A.slots.forEach((a, i) => {
    const over = a.on ? overQuiet(from, i) : null, had = B.slots[i].on && (E?.mode ?? "manual") === "manual" ? overQuiet(to, i) : null; if (over == null || had != null && onAt(a) === onAt(B.slots[i]) && Math.abs(over - had) < TRIG_ALIKE) return;
    let t = null; items.push({seat: i, what: "trig", trig: true, show: oldNew(had == null ? "–" : overDb(had, 0), overDb(over, 0)), ...setSlot(to, i, () => ({t: t = clampT(within(to, () => floorOf(i)) + over)}), s => s.slots[i].t === t), ready: () => within(to, () => floorOf(i)) != null});
  });
  if (!D || !E || !own) return items;
  if (D.mode === "manual" && D.drop !== E.drop) set("Pass end", "drop", dB);
  if (D.mode === "tuned") {
    if (D.sens !== E.sens) set("Weakest pass", "sens", dB);
    if (D.adapt !== E.adapt) set("Follow the passes", "adapt", x => x ? "On" : "Off");
    D.seats.forEach((a, i) => { const b = E.seats[i], own = x => x.own ? dB(x.sens) : "Shared"; if (!A.slots[i].on || a.own === b.own && (!a.own || a.sens === b.sens)) return;
      items.push({seat: i, what: "trig", word: "Weakest pass", trig: true, show: oldNew(own(b), own(a)), about: "detect", body: () => `cmd=detect&seat=${i}&own=${+a.own}${a.own ? `&sens=${a.sens}` : ""}`, has: s => { const x = s.detect?.seats[i]; return x?.own === a.own && (!a.own || x.sens === a.sens); }}); });
  }
  return items;
}
// The way back to all that a timer had (was: its state then).
function undoItems(id, was) {
  const now = stateOf(id), D = was.detect, E = now?.detect, items = [], det = (body, has) => items.push({about: "detect", body: () => body, has}); if (!now?.slots) return null;
  if (D && E) {
    if (D.mode !== E.mode) det(`cmd=detect&mode=${D.mode}`, s => s.detect?.mode === D.mode);
    for (const k of ["drop", "sens", "adapt"]) if (D[k] !== E[k]) det(`cmd=detect&${k}=${+D[k]}`, s => s.detect?.[k] === D[k]);
    D.seats.forEach((a, i) => { const b = E.seats[i]; if (a.own !== b.own || a.own && a.sens !== b.sens) det(`cmd=detect&seat=${i}&own=${+a.own}${a.own ? `&sens=${a.sens}` : ""}`, s => s.detect?.seats[i].own === a.own && (!a.own || s.detect.seats[i].sens === a.sens)); });
  }
  was.slots.forEach((a, i) => { if (!alike([a.on, a.mhz, a.t], [now.slots[i].on, now.slots[i].mhz, now.slots[i].t])) items.push(setSlot(id, i, () => a, s => { const x = s.slots[i]; return x.on === a.on && x.mhz === a.mhz && x.t === a.t; })); });
  return items;
}
const syncBusy = () => !!sync?.to && Object.values(sync.to).some(x => /^(wait|on|back)$/.test(x.state));
// Why nothing can be written now, in a sentence, or "".
const syncNot = () => sync && !hearsNow(sync.from) ? "It is not heard now." : racing() || raceState() || (followed?.timers || []).some(t => t.race) ? "Not during a round." : updating() ? "Not while an update runs." : ties?.aside || tieBusy() ? "Not while a timer is searched for." : "";
const others = from => (crew() || []).filter(t => t.id !== from), hearsNow = id => id === timerId() ? online() : linkUp(tieLink(tieOf(id)));
// Writes one thing after the other, and stops at the first that a timer did not take: "" when it has them all.
async function writeAll(id, items) {
  const start = performance.now(); let moved = -Infinity;
  for (const x of items) {
    const no = syncNot(); if (no) return no;
    if (x.what === "trig") { while (performance.now() - moved < QUIET_MS || x.ready && !x.ready()) { if (performance.now() - Math.max(moved, start) > QUIET_MS + LOST_MS) return "Its quiet level is not known yet."; await new Promise(r => setTimeout(r, 100)); } }
    const why = await tell(id, x.about, x.body(), x.has); if (why) return why;
    if (x.what === "ch") moved = performance.now(); x.got = true; drawSync();
  }
  return "";
}
async function syncWrite(ids) {
  if (syncBusy() || syncNot()) return;
  const {from} = sync, had = sync.to || {}; sync.to ||= {};
  for (const id of ids) { const items = syncItems(from, id, withTrig(from, id)); if (items) sync.to[id] = {name: syncName(id), items, say: "", state: "wait", was: had[id]?.was || copy({slots: stateOf(id).slots, detect: stateOf(id).detect ?? null})}; }
  const job = sync; drawSync();
  for (const id of ids) { const x = job.to[id]; if (!x) continue;
    x.state = "on"; drawSync(); x.say = await writeAll(id, x.items); x.state = x.say ? "bad" : "good"; drawSync(); }
  if (view !== "signal") { const bad = ids.filter(id => job.to[id]?.say); toast(bad.length ? `${bad.map(id => job.to[id].name).join(" and ")} did not get everything` : `${ids.map(id => job.to[id]?.name).join(" and ")} is as ${syncName(from)} now`, {ms: 6000}); }
}
async function syncUndo() {
  if (syncBusy() || syncNot()) return;
  const job = sync, all = Object.entries(job.to); for (const [, x] of all) x.state = "wait";
  for (const [id, x] of all) {
    x.state = "back"; drawSync();
    const items = undoItems(id, x.was); x.say = items ? await writeAll(id, items) : "The timer did not answer."; x.state = x.say ? "stuck" : "undone"; drawSync();
  }
}
const SYNC = {
  open(from) { sync = {from, skip: new Set(), to: null}; },
  close() { sync = null; },
  who(id) { sync.skip.has(id) ? sync.skip.delete(id) : sync.skip.add(id); },
  trig(id) { const k = pairOf(sync.from, id); prefs.syncTrig = {...prefs.syncTrig, [k]: !withTrig(sync.from, id)}; savePrefs(); },
  go: () => void syncWrite(others(sync.from).map(t => t.id).filter(id => !sync.skip.has(id) && hearsNow(id) && syncItems(sync.from, id, withTrig(sync.from, id))?.length)),
  again: id => void syncWrite([id]),
  undo: () => void syncUndo(),
};
function syncPress(act, id) { SYNC[act](id); drawSync(); }
const listed = L => L.length < 2 ? L.join("") : `${L.slice(0, -1).join(", ")} and ${L.at(-1)}`;
// What one of the timers gets, or got: a line for each pilot and each setting that changes.
function syncBox(id) {
  const x = sync.to?.[id], {from} = sync, name = esc(x?.name || syncName(id)), skip = sync.skip.has(id), trig = withTrig(from, id), many = others(from).length > 1, up = hearsNow(id);
  const items = x ? x.items : syncItems(from, id, trig), seats = [...new Set((items || []).filter(i => i.seat != null).map(i => i.seat))].sort((a, b) => a - b), A = stateOf(from).slots;
  const tick = i => !x || x.state === "undone" ? "" : i.got ? `<i class="ok" title="Written">✓</i>` : x.state === "bad" ? `<i class="no" title="Not written">✕</i>` : `<i class="to"></i>`;
  const rows = skip && !x ? "" : seats.map(s => { const of = w => items.find(i => i.seat === s && i.what === w), ch = of("ch"), t = of("trig"), mhz = A[s].on ? A[s].mhz : stateOf(id)?.slots[s].mhz, who = given(within(from, () => seatPilot(s)));
    return `<li style="${hue(s)}">${chip(s, mhz)}<b>${who || `${mhz} MHz`}</b>${ch ? `<span class="cn t">${ch.show}${tick(ch)}</span>` : ""}${t ? `<span class="tr t"><small>${t.word || "Trigger"}</small>${t.show}${tick(t)}</span>` : ""}</li>`; }).join("")
    + (items || []).filter(i => i.seat == null).map(i => `<li class="set"><b>${i.what}</b><span class="tr t">${i.show}${tick(i)}</span></li>`).join("");
  const say = x ? {wait: "Waits", on: "Writing…", good: `Same as ${esc(syncName(from))}`, bad: "Not all of it", back: "Undoing…", undone: "As it was before", stuck: "Not undone"}[x.state] : skip ? "Left as it is" : !up ? "No link" : !items ? "Reading…" : items.length ? "" : "The same already";
  const kind = sameKind(from, id), why = trig || prefs.syncTrig[pairOf(from, id)] === false && kind !== false ? "" : kind === false ? "They are two kinds of timer, and hear differently." : "Two kinds of timer hear differently.";
  const head = many && !x ? `<button class="pickto" data-sync="who" data-id="${id}" role="checkbox" aria-checked="${!skip}"><i></i><b>${name}</b><em>${say}</em></button>` : `<div class="hd"><b>${name}</b><em class="${x?.state || ""}">${say}</em></div>`;
  const fly = !skip && stateOf(from).detect?.mode === "tuned" && (items || []).some(i => i.what === "ch" || i.what === "Detection") && x?.state !== "undone";
  return `<div class="syto ${skip && !x ? "skip" : ""}">${head}${rows ? `<ul>${rows}</ul>` : ""}${fly ? `<p class="syfly">Fly through it once afterwards.</p>` : ""}
    ${x ? (x.say ? `<div class="syno"><p>${/did not confirm/.test(x.say) ? `${name} did not answer.` : esc(x.say)}${x.state === "bad" ? x.items.some(i => i.got) ? " Only what is ticked was written." : " Nothing was written." : ""}</p>${x.state === "bad" && !syncBusy() ? `<button class="btn" data-sync="again" data-id="${id}">Try again</button>` : ""}</div>` : "")
      : skip || !up || !trig && !syncItems(from, id, true)?.some(i => i.trig) ? "" : `<div class="sytr"><span><b>Triggers too</b>${why ? `<small>${why}</small>` : ""}</span>${sw(trig, `data-sync="trig" data-id="${id}"`, `Triggers too, to ${name}`)}</div>`}</div>`;
}
// The strip under the timers: that they are the same, or how they differ and the way to put that right. Opened, all that would be written.
function drawSync() {
  const box = $("sync"); if (!box || view !== "signal" || !crew()) return;
  const shown = sigId() || timerId(), no = syncNot(), chosen = sync && !sync.to ? others(sync.from) : [];
  if (sync && (!tieOf(sync.from) || !sync.to && (sync.from !== shown || !stateOf(sync.from)?.slots))) sync = null;   // another is shown: that one is copied from then
  const names = L => esc(listed(L)), act = (a, t, cls = "", off = "") => `<button class="btn ${cls}" data-sync="${a}" ${off ? "disabled" : ""}>${t}</button>`;
  if (sync?.to && sync.from !== shown) {   // what was written is told, whichever is looked at
    const X = Object.values(sync.to), bad = X.filter(x => x.say), back = X.every(x => x.state === "undone");
    return morph(box, `<div class="differs"><p>${syncBusy() ? `Writing to ${names(X.map(x => x.name))}…` : back ? `${names(X.map(x => x.name))} ${X.length > 1 ? "are" : "is"} as before.` : bad.length ? `${names(bad.map(x => x.name))} did not get everything.` : `Copied from <b>${names([syncName(sync.from)])}</b> to <b>${names(X.map(x => x.name))}</b>.`}</p>${syncBusy() ? "" : `<span class="btns">${back ? "" : act("undo", "Undo", "", no)}${act("close", "Done")}</span>`}</div>`);
  }
  if (sync) {
    const T = others(sync.from), many = T.length > 1, done = !!sync.to, busy = syncBusy(), got = T.filter(t => sync.to?.[t.id]);
    const ready = done ? [] : chosen.filter(t => !sync.skip.has(t.id) && hearsNow(t.id) && syncItems(sync.from, t.id, withTrig(sync.from, t.id))?.length);
    return morph(box, `<section class="syn" aria-label="Sync"><div class="syfrom"><small>From</small>${tieCut(tieOf(sync.from))}</div><div class="syarrow" aria-hidden="true">${icon(`<path d="M3 12h17M14 6l6 6-6 6"/>`, 30, 2)}</div>
      <div class="sytos" role="group" aria-label="To">${(done ? got : T).map(t => syncBox(t.id)).join("")}</div>
      <div class="syend"><p role="status">${no ? no : done ? "" : ready.length ? `${esc(syncName(sync.from))} is not changed.` : ""}</p>${done ? busy ? "" : (got.every(t => sync.to[t.id].state === "undone") ? "" : act("undo", "Undo", "", no)) + act("close", "Done", "dark")
        : act("close", "Cancel") + act("go", ready.length === 1 || !many ? `Write to ${names([syncName((ready[0] || T[0]).id)])}` : ready.length ? `Write to ${ready.length} timers` : "Write", "dark", no || !ready.length)}</div></section>`);
  }
  const T = others(shown).filter(t => hearsNow(t.id)), all = T.map(t => ({t, trig: withTrig(shown, t.id), items: syncItems(shown, t.id, true)})); if (!T.length || !hearsNow(shown) || !stateOf(shown)?.slots || all.some(x => !x.items)) return morph(box, "");
  const off = all.map(x => ({...x, need: x.items.filter(i => x.trig || !i.trig)})).filter(x => x.need.length), what = off.flatMap(x => x.need), has = f => what.some(f), trigs = all.some(x => x.items.some(i => i.trig));
  if (!off.length) return morph(box, `<p class="same">${icon(`<path d="m5 12.5 4.5 4.5L19 7.5"/>`, 16, 2.4)}Same channels${all.every(x => x.trig) ? ", detection and triggers" : " and detection"} on ${T.length > 1 ? `all ${T.length + 1}` : "both"}.${trigs ? `<button class="lnk" data-sync="open" data-id="${shown}">Triggers differ</button>` : ""}</p>`);
  const diff = [has(i => i.what === "ch") && "channels", has(i => i.what === "Detection") && "detection", has(i => i.trig) && "triggers"].filter(Boolean);
  morph(box, `<div class="differs"><p><b>${names(off.map(x => syncName(x.t.id)))}</b> ${off.length > 1 ? "have" : "has"} other ${listed(diff)}.</p><button class="btn dark" data-sync="open" data-id="${shown}">Sync to ${off.length > 1 ? `${off.length} timers` : names([syncName(off[0].t.id)])}</button></div>`);
}
