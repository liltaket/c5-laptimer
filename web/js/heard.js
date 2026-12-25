// ---------- who is heard ----------
// The timer listens on every channel beside the timing, and tells of each video transmitter near it: st.air.heard,
// [{mhz, also: channels that sound the same, db, ago, since}]. Whoever is heard on a channel without a seat gets one, so
// that the laps count before anybody has said who it is. An older timer has no st.air: every channel that is on is shown then.
const AIR_MS = 90000, emptied = {};   // emptied: {seat: the timer's ms when somebody said that nobody flies there}
const sameAir = (h, mhz) => Math.abs(h.mhz - mhz) <= 10 || !!h.also?.includes(mhz);   // a seat has its frequency by hand, also between the channels
const WAKE_MS = 10000;   // a timer that rests hears the dongle every other second
const listens = () => !!st?.air?.on, airOf = i => st?.air?.heard?.find(h => sameAir(h, slotsNow()[i].mhz));
const lastPass = i => passes.findLast(x => x.seat === i && x.boot === boot() && x.ms >= sessionFrom());
const isHere = i => !!airOf(i) || timerNow() - (lastPass(i)?.ms ?? -Infinity) < AIR_MS;
// Without a name: somebody is heard there, or has flown a lap. Never for a pass alone: a strong drone also sets off the
// channels beside its own. Told that nobody flies there, it takes somebody who comes, or a pass of whoever is heard.
function heardNow(i) {
  if (!slotsNow()[i]?.on) return false; if (!listens()) return true;
  const from = emptied[i] ?? -Infinity, h = airOf(i);
  return !!h && (h.since > from || lastPass(i)?.ms > from) || !!flown().get(`s${i}`)?.some(x => x.lap);
}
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
  all.forEach((x, k) => { if (!came.some(c => c.boot === x.boot && c.seat === x.seat && x.ms >= c.since - 2000 && x.ms <= Math.max(c.to, airOf(x.seat)?.since === c.since ? Infinity : 0)) && !who(x)) seats[x.seat].push(k); });
  const beside = k => { const x = all[k], other = o => o.seat !== x.seat && (airOf(o.seat) || who(o) || x.peak && o.peak > x.peak);
    for (const d of [-1, 1]) for (let j = k + d; all[j] && Math.abs(all[j].ms - x.ms) < 700; j += d) if (other(all[j])) return true;
    return false; };
  for (const own of seats) if (own.filter(beside).length * 3 >= own.length * 2) for (const k of own) out.add(all[k]);
  return out;
}

