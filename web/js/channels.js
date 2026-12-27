// ---------- the timer's channels for Practice and for a race ----------
// Practice has those with a pilot on, and gives one to whoever else is heard; a race only its own, which the timer gets
// at Start, and Start waits until it has them. None goes out while a round is on, here or in LiveTime, nor by itself
// while LiveTime is connected: the channels are its own then.
let startWait = null;        // {at, say}: Start was pressed, and the format or the race's channels are on their way
let seatWay = null, seatLine = Promise.resolve();   // the channels being sent: one set at a time
const inRound = () => busyState(session().state) || !!st?.timer?.laprf?.race;   // a round here, or LiveTime's
const racing = () => inRound() || session().state === "waiting";
// What differs from these channels on and the others off.
const jobsFor = seats => { const f = mhzFor(seats), host = hostSeats() || []; return slotsNow().flatMap((s, i) => { if (host.includes(i) && !seats.includes(i)) return [];   // its owner's laps go on
  const on = seats.includes(i); return on !== s.on || seats.includes(i) && f[i] !== s.mhz ? [{i, on, mhz: on ? f[i] : s.mhz}] : []; }); };
// Sends channels, [{i, on, mhz}], once those before are through, until a round starts. True when the timer has them all.
function sendSeats(jobsNow) {
  return seatLine = seatLine.then(async () => { try {
    const jobs = jobsNow().sort((a, b) => a.on - b.on), has = ({i, on, mhz}) => { const x = slotsNow()[i]; return !!x && x.on === on && (!on || x.mhz === mhz); };
    if (!jobs.length) return true;
    seatWay = jobs; seatsMoved();
    const good = await (async () => {
      try { for (const {i, on, mhz} of jobs) { if (inRound()) return false; await command(`cmd=slot&seat=${i}&on=${+on}&mhz=${mhz}&t=${st.slots[i].t}`); } } catch (e) { return false; }   // command() says why
      return new Promise(end => watch("seat", () => jobs.every(has), end, jobs.map(j => j.i)));
    })();
    seatWay = null; seatsMoved(); return good;
  } catch (e) { console.error(e); seatWay = null; return false; } });   // such as a timer that came back in safe mode: the next set still goes
}
function seatsMoved() { if (view === "timing") { if (mode === "race") renderPanel(); else tickPractice(); } else if (view === "settings") renderPilots(); }
// One that is heard as one with another: whoever is heard on it does not turn it on again.
async function chanOff(i) {
  if (racing() || !slotsNow()[i]?.on) return;
  if (prefs.seated[i]) sit("", i); else { noteFlew([Math.round(timerNow()), i, "", 0]); savePrefs(); }   // so that listen() leaves it off, on every page
  await sendSeats(() => [{i, on: false, mhz: slotsNow()[i].mhz}]);
}
// Practice's: those with a pilot on, the rest as they are.
async function toPractice() {
  if (!st?.slots || !online() || racing() || ties?.aside || seatsWait()) return;
  const good = await sendSeats(() => jobsFor([...new Set([...seatsOn(), ...prefs.seated.flatMap((id, i) => id ? [i] : [])])]));
  if (good && (prefs.raced || raceOwns())) { prefs.raced = false; if (raceOwns()) noteFlew([Math.round(timerNow()), -1, 0]); savePrefs(); seatsMoved(); }
}
// Off, and the one heard there is no news: its pilot has moved, or it was turned off beside another that is heard as one with it.
const staysOff = (h, i) => !heardSince(h, leftAt(i)) || h.since <= leftAt(i) && slotsNow().some(s => s.on && Math.abs(s.mhz - slotsNow()[i].mhz) < NEAR_MHZ);
// On every answer: the timer listens, and in Practice whoever it hears gets a seat. A page only opened leaves a race's channels alone between two rounds.
let listenAt = -Infinity, noSeat = [];   // when this page last asked for something; who is heard when all eight are taken
function listen() {
  const S = session(), last = S.rounds.at(-1), a = st?.air; noSeat = []; noteAir();
  if (view !== "timing" && !setupHears() || !a || !st.slots || !online() || racing() || S.reading || ties?.aside || tieBusy() || seatsWait() || resting() || st.timer?.laprf?.client) return;
  const wait = seatWay || performance.now() - listenAt < 5000;
  if (!a.on) { if (!wait) { listenAt = performance.now(); command("cmd=listen&on=1").catch(() => {}); } return; }
  if (!listRead()) return;   // whoever sits there may not be the one in this page's old copy
  if (mode === "race" && !setupHears() || prefs.raced && last && timerNow() - (last.end_ms ?? 0) < 10 * 60000) return;
  const slots = slotsNow(), taken = new Set(slots.flatMap((s, i) => prefs.seated[i] || s.on && heardNow(i) ? [i] : [])), jobs = [];
  for (const h of a.heard) {   // as long as it is on the list: that counts the time the timer listened, and h.ago also a round
    if (slots.some((s, i) => sameAir(h, s.mhz) && (s.on || staysOff(h, i)))) continue;
    const host = hostSeats() || [], own = plain(people().map(p => p.mhz).find(x => sameAir(h, x)) || h.mhz), all = slots.map((_, i) => i);   // of channels that sound the same, one somebody has flown on
    const i = all.find(i => slots[i].mhz === own) ?? all.filter(i => !taken.has(i)).sort((x, y) => host.includes(x) - host.includes(y) || slots[x].on - slots[y].on || y - x)[0];
    if (i == null) noSeat.push(own); else { taken.add(i); jobs.push({i, on: true, mhz: own}); }
  }
  if (jobs.length && !wait) { listenAt = performance.now(); sendSeats(() => jobs); }
}
// The race's. True when the timer has them. Where somebody else than in Practice flies on one, what passes there
// outside the rounds is nobody's.
async function toRace() {
  const use = raceNeeds(), others = prefs.heats.some(x => Object.entries(x).some(([s, id]) => prefs.seated[s] !== id));
  if (others !== raceOwns()) noteFlew([Math.round(timerNow()), -1, +others]);
  prefs.raced = others || !alike(use, seatsOn()); savePrefs();
  return sendSeats(() => jobsFor(use));
}

