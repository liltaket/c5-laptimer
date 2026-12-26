// ---------- heats ----------
// Heat pilots on these channels: their own where it is free, else any.
function seatHeat(ids, on) {
  const s = {}, late = [];
  for (const id of ids) { const own = ownSeat(id); if (on.includes(own) && !s[own]) s[own] = id; else late.push(id); }
  for (const id of late) s[on.find(k => !s[k])] = id;
  return s;
}
// A free place in a heat: their own channel, else the first.
const freePlace = (id, h) => { const f = raceSeats().filter(k => !prefs.heats[h][k]), own = ownSeat(id); return f.includes(own) ? own : f[0]; };
const heatsLeast = () => Math.max(1, Math.ceil(placed().length / (raceSeats().length || 1)));
// Somebody new gets one in the smallest heat, their own channel if it is free. Never during a round.
function givePlace(id) {
  if (placeOf(id) || prefs.benched.includes(id) || racing()) return;
  const h = prefs.heats.map((x, h) => [Object.keys(x).length, h]).filter(([, h]) => freePlace(id, h) != null).sort((a, b) => a[0] - b[0])[0]?.[1];
  if (h != null) prefs.heats[h][freePlace(id, h)] = id;
}
const noPlace = () => prefs.heatsSet ? sitting().filter(id => !placeOf(id) && !prefs.benched.includes(id)) : [];
function putInHeat(id, h, s) {   // whoever has the place takes theirs
  const from = placeOf(id), other = prefs.heats[h][s];
  if (from) { if (other) prefs.heats[from.h][from.s] = other; else delete prefs.heats[from.h][from.s]; }
  prefs.heats[h][s] = id; prefs.heatsSet = "hand"; prefs.benched = prefs.benched.filter(x => x !== id); savePrefs(); arrange();
}
const nextHeat = h => { const n = prefs.heats.length; for (let k = 1; k <= n; k++) if (Object.keys(prefs.heats[(h + k) % n]).length) return (h + k) % n; return 0; };
function addHeat() { prefs.heats.push(seatHeat(noPlace().slice(0, raceSeats().length), raceSeats())); prefs.heatsSet = "hand"; savePrefs(); arrange(); }   // for those without a place; nobody else moves
function leaveHeat(id) { const at = placeOf(id); if (at) delete prefs.heats[at.h][at.s]; prefs.benched.push(id); prefs.heatsSet = "hand"; savePrefs(); arrange(); }
// Everybody into n heats, spread evenly. Those who can stay do, but for mixed: then all are dealt anew.
function setHeats(n, mixed) {
  const on = raceSeats(), H = Array.from({length: n}, () => []), ids = [...placed(), ...noPlace()];
  if (mixed) { for (let i = ids.length - 1; i > 0; i--) { const j = Math.floor(Math.random() * (i + 1)); [ids[i], ids[j]] = [ids[j], ids[i]]; } ids.forEach((id, i) => H[i % n].push(id)); }
  else {
    const most = Math.ceil(ids.length / n), late = [];
    for (const id of ids) { const h = placeOf(id)?.h; if (h < n && H[h].length < most) H[h].push(id); else late.push(id); }
    for (const id of late) H.reduce((a, b) => b.length < a.length ? b : a).push(id);
  }
  if (n < prefs.heats.length) for (const r of Object.values(lineups[sessKey()]?.r || {})) if (r.h >= n) r.h = null;   // that heat is no more
  prefs.heats = H.map(x => seatHeat(x, on)); prefs.heatNext = Math.min(prefs.heatNext, n - 1); prefs.heatsSet = n > 1 || prefs.raceUse || ids.some(id => !prefs.seated.includes(id)) ? "hand" : false;
  saveLineups(); savePrefs(); arrange();
}
function flipUse(seat) {   // a channel the race may use, or not. Whoever loses theirs gets another in the same heat, or none
  const use = raceNeeds(), now = use.includes(seat) ? use.filter(i => i !== seat) : [...use, seat].sort((a, b) => a - b);
  if (!now.length) return toast("A race needs at least one channel");
  prefs.raceUse = now; prefs.heatsSet = "hand";
  if (!now.includes(seat)) for (const x of prefs.heats) if (x[seat]) { const f = now.find(k => !x[k]); if (f != null) x[f] = x[seat]; delete x[seat]; }
  savePrefs(); arrange();
}
// What this browser kept before, when a person had `here` and `seat`: once.
function takeOldPilots() {
  const S = slotsNow(), names = prefs.names || [], old = prefs.seatProfiles || [];
  if (!prefs.clipSeats) names.forEach((name, i) => { if (!/^Pilot \d$/.test(name) && !profile(old[i]) && !prefs.profiles.some(p => sameName(p.name, name))) prefs.profiles.push({id: newId(), name, here: S[i].on, seat: i}); });   // older still: a typed name per channel
  prefs.profiles.forEach(p => { if (p.here) p.at = Date.now(); p.seat ??= old.indexOf(p.id) >= 0 ? old.indexOf(p.id) : null; p.here ??= p.seat != null && S[p.seat].on; });
  for (const p of prefs.profiles) { if (p.seat != null) { p.mhz = S[p.seat].mhz; if (p.here && !prefs.seated[p.seat]) prefs.seated[p.seat] = p.id; } delete p.here; delete p.seat; delete p.color; }
  prefs.heatsSet = prefs.heats?.length > 1 || prefs.heatsByHand ? "hand" : false;
  if (prefs.owned?.boot === startNo(boot())) { let was = Array(8).fill(""); noteFlew(...prefs.owned.log.flatMap(o => { const out = (o.s || []).flatMap((id, i) => (id || "") === was[i] ? [] : [[o.at, i, id || ""]]); was = (o.s || was).map(id => id || ""); return out; })); }
  prefs.seated.forEach((id, i) => { if (id && flewLog().findLast(x => x[1] === i)?.[2] !== id) noteFlew([flewLog().findLast(x => x[1] === i)?.[0] ?? 0, i, id]); });
  for (const k of ["names", "seatProfiles", "heatsByHand", "heatsWant", "parked", "owned", "lit", "left"]) delete prefs[k];
}
// Brings the heats in step with who flies. True when it changed something. Whoever has not flown for four hours has gone
// home: their channel is free the next day, for an unknown pilot. It is so from then on, not from when a page finds it out,
// so all passes have to be here first.
const HOME_MS = 4 * 3600000;
function goneHome() {
  if (racing() || behind || st.older_coming) return;
  prefs.seated.forEach((id, i) => {
    const p = profile(id), last = id && lastPass(i); if (!p) return;
    const at = Math.max(p.at || 0, last ? Date.now() - (timerNow() - last.ms) : 0); if (at - (p.at || 0) > HOME_MS / 8) p.at = Math.round(at);
    if (Date.now() - (p.at ??= Date.now()) > HOME_MS && !airOf(i)) { noteFlew([Math.max(Math.round(timerNow()) - HOME_MS, last ? last.ms + 1 : 0, flewLog().findLast(x => x[1] === i)?.[0] ?? 0), i, ""]); prefs.seated[i] = ""; }
  });
}
function arrange() {
  if (!st?.slots) return false;
  const KEYS = ["heats", "heatNext", "heatsSet", "seated", "profiles", "raceUse", "raced", "flew", "benched"], shot = () => JSON.stringify(KEYS.map(k => prefs[k])), was = shot();
  if (prefs.seatProfiles || prefs.names) takeOldPilots();
  delete prefs.clipSeats; const know = listRead(), one = () => [Object.fromEntries(prefs.seated.flatMap((id, i) => id && (!prefs.raceUse || prefs.raceUse.includes(i)) ? [[i, id]] : []))]; if (know) goneHome();
  const S = session(), flownOnce = S.rounds.some(r => r.end_ms != null); prefs.heats ||= one();   // the page's first time here, after a round
  if (!know); else if (!prefs.heatsSet && flownOnce) prefs.heatsSet = "flown"; else if (prefs.heatsSet === "flown" && !S.reading && !flownOnce && !heatsOn()) prefs.heatsSet = false;
  if (!prefs.heatsSet) { prefs.heats = one(); prefs.heatNext = 0; }
  else if (know && heatsOn() && !Object.keys(prefs.heats[prefs.heatNext] || {}).length && !busyState(S.state)) prefs.heatNext = nextHeat(prefs.heatNext);   // an emptied heat is passed over
  if (know) giveClips();
  if (was === shot()) return false;
  flownOf = null; savePrefs(); return true;
}

