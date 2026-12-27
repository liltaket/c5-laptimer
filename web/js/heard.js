// ---------- who is heard ----------
// The timer listens on every channel beside the timing, and tells of each video transmitter near it: st.air.heard,
// [{mhz, also: channels that sound the same, db, ago, since}]. Whoever is heard on a channel without a seat gets one, so
// that the laps count before anybody has said who it is. An older timer has no st.air: every channel that is on is shown then.
const AIR_MS = 90000, emptied = {};   // emptied: {seat: the timer's ms when somebody said that nobody flies there}
const sameAir = (h, mhz) => Math.abs(h.mhz - mhz) <= 10 || plain(h.mhz) === mhz || !!h.also?.includes(mhz);   // a seat has its frequency by hand, also between the channels
const NEAR_MHZ = 20;   // channels nearer than this are heard as one: a guess, from one drone on 5769 MHz that gave passes on 5780 too
const WAKE_MS = 10000;   // a timer that rests hears the dongle every other second
const listens = () => !!st?.air?.on, airOf = i => st?.air?.heard?.find(h => sameAir(h, slotsNow()[i].mhz));
const lastPass = i => passes.findLast(x => x.seat === i && x.boot === boot() && x.ms >= sessionFrom());
const isHere = i => !!airOf(i) || timerNow() - (lastPass(i)?.ms ?? -Infinity) < AIR_MS;
// Without a name: somebody is heard there, or has flown a lap. Never for a pass alone: a strong drone also sets off the
// channels beside its own. Told that nobody flies there, it takes somebody who comes, or a pass of whoever is heard. Whoever
// sat there and moved took what was heard until then along: the timer lists that for AIR_MS more. One who has a new channel
// from that same moment may have moved before the drone did.
const LEAVE_MS = 8000;   // so long the drone may take: a guess, until a real change was measured
function leftAt(i) {   // when the last one there left, in the timer's ms
  const log = flewLog(), x = log.findLast(x => x[1] === i); if (!x || x[2]) return -Infinity;
  return x[0] + (log.some(y => y[0] === x[0] && y[1] >= 0 && y[2]) ? LEAVE_MS : 0);
}
const heardSince = (h, ms) => st.timer.now - h.ago * 1000 - 2000 > ms;   // for certain: ago is in whole seconds, cut twice on the way
const hereNow = i => { const h = airOf(i); return h && heardSince(h, leftAt(i)) ? h : null; };   // whoever is heard there, not one who has left
function heardNow(i) {
  if (!slotsNow()[i]?.on) return false; if (!listens()) return true;
  const from = emptied[i] ?? -Infinity, h = hereNow(i);
  return !!h && (h.since > from || lastPass(i)?.ms > from) || !!flown().get(`s${i}`)?.some(x => x.lap);
}
// The first two of these channels, [{i, mhz}], that are heard as one, or null. The same one twice is another fault.
function nearTwo(on) {
  const all = on.toSorted((a, b) => a.mhz - b.mhz), k = all.findIndex((x, k) => k && x.mhz !== all[k - 1].mhz && x.mhz - all[k - 1].mhz < NEAR_MHZ);
  return k < 0 ? null : [all[k - 1], all[k]];
}
const nearSay = two => `<b>${two.map(x => label(x.mhz)).join(" and ")}</b> are heard as one.`;
// The passes a strong drone set off beside its own channel, on seats without a name: nearly all of a seat's come at the
// moment of somebody else's, within 0.7 s: each seat finds the middle of a broad pass by itself. Those while somebody was
// heard there are real.
let came = [];   // who this page has heard: {boot, seat, since, to}, in the timer's ms
function noteAir() {
  if (!listens()) return;
  slotsNow().forEach((s, seat) => { const h = s.on && airOf(seat); if (!h) return;
    let c = came.find(c => c.seat === seat && c.since === h.since && c.boot === boot()); if (!c) came = [...came.slice(-60), c = {boot: boot(), seat, since: h.since}];
    c.to = timerNow() - h.ago * 1000 + 2000; });
}
function strays(rounds) {
  const out = new Set(); if (!listens()) return out; noteAir();
  const all = passesFrom(sessionFrom()), who = x => flownBy(x, rounds), seats = Array.from({length: 8}, () => []);
  all.forEach((x, k) => { if (!came.some(c => c.boot === x.boot && c.seat === x.seat && x.ms >= c.since - 2000 && x.ms <= Math.max(c.to, hereNow(x.seat)?.since === c.since ? Infinity : 0)) && !who(x)) seats[x.seat].push(k); });
  const beside = k => { const x = all[k], other = o => o.seat !== x.seat && (airOf(o.seat) || who(o) || x.peak && o.peak > x.peak);
    for (const d of [-1, 1]) for (let j = k + d; all[j] && Math.abs(all[j].ms - x.ms) < 700; j += d) if (other(all[j])) return true;
    return false; };
  for (const own of seats) if (own.filter(beside).length * 3 >= own.length * 2) for (const k of own) out.add(all[k]);
  return out;
}

