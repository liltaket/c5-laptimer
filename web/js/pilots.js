// ---------- pilots, channels and heats ----------
// There is one list of people (prefs.profiles: id, name, say: how the voice says it, mhz: the channel flown last in
// Practice, at: when; gone: deleted, kept for the laps' sake). In Practice a person sits on a channel of the timer for now
// (prefs.seated), put there by the choice of who flies there and nothing else: a channel somebody is heard on without a name goes by
// itself, and its laps go to whoever it turns out to be (prefs.flew). A race picks from the same list. One heat nobody has
// touched follows Practice; once there are more, one was changed by hand or a round is flown (prefs.heatsSet) only a press
// on the Race page changes them, but for somebody new in Practice, who gets a free place. Each round keeps a copy of who
// flew it (LINEUPS). Laps go by the person's id, and the name is looked up when it is shown.
const LINEUPS = "c5lineups";
const isLineup = r => isObj(r?.s) && Object.values(r.s).every(isObj);
const keptLineups = () => { const all = keepJson(LINEUPS, null); return all && Object.fromEntries(Object.entries(all).filter(([, L]) => isObj(L?.r)).map(([k, L]) => [k, {...L, r: Object.fromEntries(Object.entries(L.r).filter(([, r]) => isLineup(r)))}])); };
let lineups = keptLineups() || {};   // "boot:session": {at, plan: the round this browser asked for, {n, at, a final's laps and s}, r: {round n: {start, end, f: a final, h, l, ran, s: {seat: {id, name, mhz}}}}}
let lineupsWas = copy(lineups);        // as last read or written here
let roundSeen = null;   // {key, n}: the newest round when this page last looked
const heatsOn = () => prefs.heats?.length > 1;
const heatName = h => String.fromCharCode(65 + h);
const slotsNow = () => st?.slots || [], seatsOn = () => slotsNow().flatMap((s, i) => s.on ? [i] : []);
const people = () => prefs.profiles.filter(p => !p.gone), alive = id => { const p = profile(id); return p && !p.gone ? p : null; };
const nameOf = id => profile(id)?.name || "";
const sameName = (a, b) => a.trim().toLowerCase() === b.trim().toLowerCase();
const placeOf = id => { for (const [h, seats] of (prefs.heats || []).entries()) for (const s in seats) if (seats[s] === id) return {h, s: +s}; return null; };
const placed = () => (prefs.heats || []).flatMap(x => Object.values(x)), sitting = () => prefs.seated.filter(Boolean);
// Those somebody flies on there: with a name, or heard.
const practiceSeats = () => slotsNow().flatMap((_, i) => prefs.seated[i] || heardNow(i) ? [i] : []);
// The ones a race has room on: those chosen by hand (prefs.raceUse), else any.
const raceSeats = () => prefs.raceUse?.filter(i => slotsNow()[i]) || slotsNow().map((_, i) => i);
// Not a channel of a friend's timer that is only its owner's: whoever flies there is not in the race.
const ours = i => !hostSeats()?.includes(i) || !!prefs.seated[i] || !!prefs.heats?.some(h => h[i]);
// The ones it is flown on, and that the timer gets at Start: Practice's while the heats follow it. With one heat a channel without a name flies too.
function raceNeeds() {
  if (prefs.raceUse) return raceSeats();
  if (!prefs.heatsSet) { const now = practiceSeats().filter(ours); return now.length ? now : seatsOn().filter(ours); }
  const need = new Set([...prefs.heats.flatMap(x => Object.keys(x).map(Number)), ...heatsOn() ? [] : practiceSeats().filter(i => !prefs.seated[i])]), use = raceSeats().filter(i => need.has(i));
  return use.length ? use : seatsOn().filter(ours);
}
// Where somebody would fly by choice: where they sit, else the channel they flew last.
const ownSeat = id => { const i = prefs.seated.indexOf(id), mhz = profile(id)?.mhz; return i >= 0 ? i : mhz ? slotsNow().findIndex(s => plain(s.mhz) === plain(mhz)) : -1; };
// The frequency each of these channels has: the timer's, but where two are the same, the later one gets the first in Raceband that is free.
function mhzFor(seats) {
  const slots = slotsNow(), out = {}, used = new Set();
  for (const i of [...seats].sort((a, b) => slots[b].on - slots[a].on || a - b)) {
    const mhz = slots[i].on ? slots[i].mhz : plain(slots[i].mhz);
    used.add(out[i] = used.has(mhz) ? BANDS.R.find(f => !used.has(f) && !seats.some(j => slots[j].mhz === f)) ?? mhz : mhz);
  }
  return out;
}

