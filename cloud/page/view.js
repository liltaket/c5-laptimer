// What the timer's page shows now, for share.sync(). It belongs inside the page's own script and uses its
// functions. null: not all is read yet, and nothing may be compared with it.
function shareView() {
  if (!st?.slots || reading || behind) return null;
  // Heard through the gate link the timer may be silent though the base station answers.
  const age = Math.round((direct() ? 0 : st.link?.age ?? 0) + performance.now() - gotAt);
  const b = boot(), first = passes.find(x => x.boot === b)?.ms ?? timerNow(), holes = [[0, first], ...gaps(b)], pilot = p => ({k: p.key, name: p.name, ch: label(p.mhz), c: p.seat});
  if (mode === "practice") {
    const {rows} = practiceView();
    return {s: `p${b}.${sessionFrom()}`, boot: b, now: timerNow(), age, kind: "practice", max: prefs.maxLap, holes, rounds: [], pilots: rows.map(r => pilot(r.p)).sort((x, y) => x.c - y.c),
      laps: rows.flatMap(r => r.at.filter(x => x.lap).map(x => ({id: `${b}.${passId(x)}`, p: r.p.key, ms: x.lap, at: x.ms, unsure: x.unsure})))};
  }
  const S = session(), views = S.rounds.filter(r => Number.isFinite(r.start) && !r.pending && !discarded(r)).map(rd => roundView(rd)), who = new Map(racePilots().map(p => [p.key, p]));
  if (S.rounds[0]?.n > 1) holes.push([0, S.rounds[0].start]);   // the timer keeps the last 32 rounds
  for (const v of views) for (const r of v.rows) who.set(r.p.key, r.p);
  return {s: `r${b}.${S.session ?? 0}`, boot: b, now: timerNow(), age, kind: "race", max: 600000, holes, pilots: [...who.values()].map(pilot),
    rounds: views.map(({rd, rows}) => ({k: `${rd.n}`, n: rd.n, final: !!rd.final, by: rd.end_by, laps: rd.laps, mins: rd.mins, heat: lineupOf(rd)?.l || "", start: rd.start, end: rd.end_ms ?? null, who: rows.map(r => r.p.key)})),
    laps: views.flatMap(({rd, rows}) => rows.flatMap(r => r.lapAt.map(l => ({id: `${b}.${rd.n}.${r.p.seat}:${l.at}`, p: r.p.key, ms: l.ms, at: l.at, r: `${rd.n}`, unsure: l.unsure}))))};
}

// The same for the pilot's history: only the pilots who are kept (lower case), and the laps since the track was chosen.
// leg: {n, from, track}: the track, when on the timer's clock it was chosen, and how many were before it since the timer started.
function historyView(names, leg) {
  const v = shareView(); if (!v) return null;
  const pilots = v.pilots.filter(p => names.includes(p.name.toLowerCase())), who = new Set(pilots.map(p => p.k)), laps = v.laps.filter(l => who.has(l.p) && l.at - l.ms >= leg.from);
  return {...v, s: `${v.s}.${leg.n}`, track: leg.track, pilots, rounds: [], laps};
}
