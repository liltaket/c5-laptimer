// ---------- the timers beside the one in use ----------
// The dongle follows them all, and Signal can show any of them and write to it. st is the one in use, which counts the laps, and so it
// stays: what another tells of itself is kept here, and what reads a timer reads that one within within().
const mates = new Map();   // id: {st, gotAt, hist, edit, lost, passes, run, next, asked: when, telling: how many changes are on their way to it}
const MATE_MS = 500, MATE_REST_MS = 2000;   // how often the one that is shown or written to is asked, and the rest
let mateBusy = false;
const mateOf = id => { if (!mates.has(id)) mates.set(id, {st: null, gotAt: -Infinity, hist: noHist(), edit: {}, lost: {}, passes: [], run: null, next: null, asked: -Infinity, telling: 0}); return mates.get(id); };
const stateOf = id => !id || id === timerId() ? st : mates.get(id)?.st || null;
const heardAt = id => !id || id === timerId() ? gotAt : mates.get(id)?.gotAt ?? -Infinity;
// What f gives, or draws, of that timer. Nothing in it may wait: st is the one in use again when it is done.
function within(id, f) {
  const o = id && id !== timerId() && mates.get(id); if (!o) return f();
  const was = {st, gotAt, hist, sigEdit, sigLost, passes};
  ({st, gotAt, hist, edit: sigEdit, lost: sigLost, passes} = o);
  try { return f(); } finally { ({st, gotAt, hist, sigEdit, sigLost, passes} = was); }
}
// One question at a time, to whoever has waited longest; none unless Signal is open or one of them is written to.
async function askMates() {
  const T = (crew() || []).filter(t => !t.use);
  for (const [id, o] of mates) if (!o.telling && !T.some(t => t.id === id)) mates.delete(id);
  if (mateBusy || uploading) return;
  const open = view === "signal" && !document.hidden, late = t => { const o = mates.get(t.id); return performance.now() - (o?.asked ?? -Infinity) - (o?.telling || t.id === sigAt ? MATE_MS : MATE_REST_MS); };
  const t = T.filter(t => open || mates.get(t.id)?.telling).map(t => [late(t), t]).sort((a, b) => b[0] - a[0])[0]; if (!t || t[0] < 0) return;
  const id = t[1].id, o = mateOf(id); mateBusy = true; o.asked = performance.now();
  o.next ??= Math.max(0, (nowOf(id)?.next ?? 1) - 32);   // of the passes before, only those that can still be seen
  const s = await api(`/api/state?timer=${id}&since=${o.next}`).catch(e => { if (!unheard(e)) console.warn(e); return null; });
  mateBusy = false; if (s && mates.get(id) === o && id !== timerId()) takeMate(id, o, ofTimer(s));
}
function takeMate(id, o, s) {
  const before = o.st;
  if (o.run !== s.run || o.st && s.timer && o.st.timer.boot !== s.timer.boot) { if (o.run !== null) o.next = 0; o.run = s.run; o.passes = []; o.hist = noHist(); }
  else o.next = s.next;
  if (s.timer?.now == null || !s.slots) o.st &&= {...o.st, link: s.link, cmd: s.cmd};   // the dongle has not read all of it yet
  else {
    before?.slots.forEach((x, i) => { if (onAt(x) !== onAt(s.slots[i])) o.hist[i].length = 0; });
    o.st = s; o.gotAt = performance.now(); o.passes = [...o.passes, ...s.passes.filter(p => p.boot === s.timer.boot)].slice(-64);
    if (s.link?.up) within(id, record);
  }
  if (view === "signal" && sigAt === id && !alike(before?.slots.map(onAt), o.st?.slots.map(onAt))) renderSignal(); else tickSignal();
}
const onAt = s => s.on && s.mhz;
// Tells one timer something, and waits until the timer says that it has it: "" then, else why not. about: a key of ABOUT.
async function tell(id, about, body, has) {
  const o = id !== timerId() && mateOf(id), failed = stateOf(id)?.cmd?.failed || 0; let at = performance.now(); if (o) o.telling++;
  try {
    await toTimer(body, id, AbortSignal.timeout(LOST_MS));
    for (;;) {
      const s = stateOf(id), c = s?.cmd, fresh = performance.now() - heardAt(id) < 3000;
      if (s?.slots && has(s)) return "";
      if (c?.failed > failed && ABOUT[about].test((c.error || "").split(":")[0])) return `${cap(inPageWords(c.error))}.`;
      if (fresh && c?.waiting) at = performance.now();   // the dongle still tries
      if (performance.now() - at > LOST_MS) return "The timer did not confirm the change.";
      await new Promise(r => setTimeout(r, 100));
    }
  } catch (e) { return `${cap(e.message)}.`; } finally { if (o) o.telling--; }
}
const slotForm = (i, s) => `cmd=slot&seat=${i}&on=${+s.on}&mhz=${s.mhz}&t=${s.t}`;
