// ---------- the start call ----------
// "In less than 5.", and then the tone. The start is drawn between the format's earliest and latest delay. The call must be
// over before the earliest start, and what it says must hold for the latest; and its words and its moment never depend on
// the draw, so nobody learns the start from it. "Zero" is when the draw counts from:
// - this page's own start: it adds to the delay it sends what the call needs, so that it ends before the earliest start.
//   An earliest delay of 0 is drawn from 1 s, as zero is a little before the call ends;
// - auto-start: the time the timer has told of, so the call can begin before it. The timer draws: with an earliest delay
//   of 0 the call must end before zero, and the latest start is then further away than its number, so there is no call;
// - a start from elsewhere: when the timer staged it, seen a poll later. The call is said if it still fits.
// With a latest delay of 0 there is nothing to say.
const SEE_MS = 400, SEE_GATE_MS = 1500;   // until this page sees its own start staged, also over the gate link
const VOICE_LAG_MS = 250, CALL_GAP_MS = 200, OWN_MIN_S = 1;
const TRIED_MS = 500;   // Start is the first tap: the voice is tried first, which took Chrome 0.4 to 1.2 s
let startPlan = null, startCallT = 0;
let autoCalled = null;   // {next}: the automatic start that was called
let idleAt = 0;          // the timer's clock when it was last seen without a staged round
const paces = new Map(), paceKey = v => `${voiceKey(v)}|${prefs.callouts.rate}`;   // how slow a voice is against the guess, once it has said a call
const guessMs = text => 450 + 57 * text.length;
const speechMs = (text, v) => VOICE_LAG_MS + guessMs(text) / prefs.callouts.rate * (paces.get(paceKey(v)) ?? 1);
// The length of the pack's clips for these parts, or null when it lacks one: an older pack has no start call.
function packMs(parts) {
  const items = parts.flatMap(p => partClips(p, pack.meta.clips)).map(([k, gap]) => [pack.meta.clips[k], gap]);
  return items.every(([span]) => span) ? items.reduce((ms, [[a, b], gap]) => ms + (b - a) * 1000 / prefs.callouts.rate + gap, 50) : null;
}
const callMs = ({text, parts}, v) => v ? speechMs(text, v) : packMs(parts);
// The call should end here, counted from zero: after it, so that "less than" the latest delay is true, and with SLACK_MS to
// spare before the earliest start when that is 2 s or more. Chrome's voice was seen to stall, and the page to see the
// staged round, a second late.
const SLACK_MS = 1200, callEnd = (min, soonest = 1000) => Math.min(Math.max(500, min * 1000 - CALL_GAP_MS - SLACK_MS), soonest);
// The calls that would do, the best first. The last is for an older voice pack.
function startCalls(final, heat, {delay_max: max}) {
  if (!max) return [];
  const call = {start: true, text: `In less than ${max}.`, parts: [["in_less", max]]};
  const who = final ? {text: "Final.", parts: ["final"]} : heat ? {text: `Heat ${heat}.`, parts: []} : null;
  return [...who ? [{start: true, text: `${who.text} ${call.text}`, parts: [...who.parts, ...call.parts]}] : [], call,
    {...call, parts: [final ? "final_pilots_ready" : "pilots_ready"]}];
}
const canCall = () => prefs.callouts.on && (browserSpeaks() || !!pack);
// How long the best call takes with the voice in use.
function bestCallMs(calls) {
  const v = canSpeak ? voice() : null;
  for (const c of calls) { const ms = callMs(c, v); if (ms != null) return ms; }
  return 0;
}
// Says the first call that is over by `end` (the timer's clock), or none. It does not wait for what is being said, which
// the tone would cut off anyway.
function callStart(calls, end, key) {
  if (!calls.length) return;
  queue.length = 0; if (calling) hush();
  callout({key: `${key}:start`, pick: v => calls.find(c => { const ms = callMs(c, v); return ms != null && timerNow() + ms <= end; })});
}
const drawDelay = (min, max) => Math.round((min + Math.random() * (max - min)) * 1000);
// Before this page's start is sent: its delay in ms, with room for the call before the draw. Null: no call.
function planStartCall(final, f) {
  startPlan = null;
  if (!canCall()) return null;
  const min = Math.max(OWN_MIN_S, f.delay_min), draw = drawDelay(min, Math.max(min, f.delay_max));
  const heat = heatsOn() && !final ? heatName(prefs.heatNext) : null, ms = bestCallMs(startCalls(final, heat, f));
  if (!ms) return null;
  const soonest = (direct() ? SEE_MS : SEE_GATE_MS) + (trying ? TRIED_MS : 0) + ms, end = callEnd(min, soonest);
  startPlan = {draw, min, end, at: performance.now()};
  return draw + Math.round(soonest - end);
}
const callHeat = l => l && l !== calledHeat ? l : null;
const lastEnd = (zero, min) => zero + min * 1000 - CALL_GAP_MS;
// A round is staged: its call, unless auto-start has called it already.
function callStaged(rd) {
  const f = fmtNow(), plan = startPlan, heat = callHeat(lineupOf(rd)?.l), key = roundKeyOf(session(), rd);
  const called = autoCalled && rd.start >= autoCalled.next && rd.start - autoCalled.next < (f.delay_max + 3) * 1000;
  startPlan = autoCalled = calledHeat = null; clearTimeout(startCallT);
  if (called) return;
  if (plan && performance.now() - plan.at < RACE_SENT_MS) {
    const calls = startCalls(rd.final, heat, f), zero = rd.start - plan.draw, begin = zero + plan.end - bestCallMs(calls);
    startCallT = setTimeout(callStart, Math.max(0, begin - timerNow()), calls, lastEnd(zero, plan.min), key);
  } else callStart(startCalls(rd.final, heat, f), lastEnd(idleAt, f.delay_min), key);
}
// Auto-start counts down to the time it stages a round: the call is timed to it. Set anew on every answer.
function cueAutoCall(S) {
  clearTimeout(startCallT);
  const f = fmtNow();
  if (S.next == null || autoCalled?.next === S.next || !f.delay_min) return;
  const next = S.next, calls = () => startCalls(false, heatsOn() ? callHeat(heatName(prefs.heatNext)) : null, f);
  startCallT = setTimeout(() => {
    if (mode !== "race" || !canCall()) return;
    autoCalled = {next}; callStart(calls(), lastEnd(next, f.delay_min), `${boot()}:${next}`);
  }, Math.max(0, next + callEnd(f.delay_min) - bestCallMs(calls()) - timerNow()));
}
// Ten seconds before an automatic start: with heats which one, and who flies while that is quick to say.
const MAX_NAMES_SAID = 4;
function nextRoundText() {
  if (!heatsOn()) return "Next round in 10 seconds";
  const names = whoList(heatWho(prefs.heatNext)).map(p => p.name);
  return `In 10 seconds, heat ${heatName(prefs.heatNext)}${names.length <= MAX_NAMES_SAID ? `: ${names.join(", ")}` : ""}`;
}
// The switches for what is said of each lap, in the order it is said.
const LAP_SAYS = [["name", "Name"], ["time", "Lap time"], ["diff", "Gap to best"], ["best", "New best"]];
const lapSample = () => { const c = prefs.callouts, p = prefs.profiles[0]; return passJob({seat: p?.seat ?? 0, id: p?.id || "", name: p ? calledAs(p) : "Anna"}, {ms: c.time ? 12400 : null, diff: c.diff ? ["minus", 300] : null, best: c.best ? "fastest_lap" : null}); };
const rateText = () => `${(+prefs.callouts.rate).toFixed(1)}×`;
const sampleNote = () => passWords(lapSample()).join(", ").replace(/(\d) (?=\d)/g, "$1.") || (prefs.callouts.chime ? "Only the chime" : "Nothing");
const testCallout = backup => callout({...lapSample(), test: true, backup});

// A lap time as the voice reads it: "12 4", never "12 point 4".
const spoken = ms => timeWords(ms).map(w => w === "oh" && /^sv/i.test(voice()?.lang || "") ? "noll" : w).join(" ");
// [whose, the pass as Practice counts it, the laps before it], or [] for one it drops.
function passAt(p) { for (const [who, list] of flown()) { const i = list.findLastIndex(x => x.ms === p.ms && x.seat === p.seat); if (i >= 0) return [who, list[i], list.slice(0, i).map(x => x.unsure ? 0 : x.lap)]; } return []; }
// What is said of a lap, by the switches. The difference is to the pilot's best before it, between the times as they are
// said: ["plus" | "minus", ms]. The first lap has none: then the time is said, to compare the next with. Nor has a lap
// with a stop in it. One that the timer doubts gets its time only.
const MAX_DIFF_MS = 10000;
function lapSays(ms, before, fastest, unsure) {
  const c = prefs.callouts; if (unsure) return {ms: c.time || c.diff ? ms : null};
  const was = Math.min(...before.filter(Boolean)), first = was === Infinity, tenths = ms => Math.round(ms / 100) * 100;
  const off = Math.abs(tenths(ms) - tenths(was));
  return {ms: c.time || c.diff && first ? ms : null, diff: c.diff && off < MAX_DIFF_MS ? [ms < was ? "minus" : "plus", off] : null,
    best: !c.best ? null : fastest ? "fastest_lap" : !first && ms < was ? "personal_best" : null};
}
// The callout of a pass. With nothing to say of a lap there is only the chime, no name either, unless the name is all that
// is wanted. All switches off: only the chime, whatever the pass.
function passJob(who, says) {
  const {name, ...rest} = Object.fromEntries(LAP_SAYS.map(([k]) => [k, prefs.callouts[k]])), more = Object.values(rest).some(Boolean);
  if (!name && !more) return {named: true};
  return {...who, ...says, named: !name || more && !Object.values(says).some(x => x != null && x !== false)};
}
// New passes: the pilot's name and lap, as the leaderboard counts it.
function announce(list) {
  const c = prefs.callouts; if (!c.on || (!canSpeak && !pack && !loadingPack)) return;
  const now = timerNow(), S = session(), views = new Map();
  const viewFor = rd => views.get(rd) || views.set(rd, roundView(rd)).get(rd);
  const fastest = mode === "practice" && c.best ? practiceView().fastest : 0;
  for (const p of list) {
    const age = now - p.ms, seat = p.seat;
    if (p.boot !== boot() || age > MAX_AGE_MS || age > performance.now() - hears || !st?.slots?.[seat]?.on) continue;   // or flown before this page was opened and heard the other tabs
    const key = `${p.boot}:${seat}:${p.ms}`;
    if (mode === "race") {
      // Match the pass to its round even if this pass just ended the round.
      const rd = S.rounds.findLast(r => p.ms >= r.start && (r.end_ms == null || p.ms <= r.end_ms));
      if (!rd) continue;
      const r = viewFor(rd).rows.find(x => x.p.seat === seat); if (!r) continue;
      const {id} = r.p, name = calledAs(r.p);   // who flies this channel in this round
      const lapIdx = r.lapAt.findIndex(l => l.at === p.ms);
      if (lapIdx >= 0) {
        const ms = r.lapAt[lapIdx].ms, lapNum = lapIdx + 1;
        const last = r.done && lapNum === r.n, finished = last && !viewFor(rd).rows.every(x => x.done || !x.in);   // the one that ends the race: "Race finished" says it
        const lastLap = !last && rd.end_by === "laps" && rd.laps >= 2 && lapNum === rd.laps - 1;
        const says = lapSays(ms, r.sure.slice(0, lapIdx), r.isFast && r.best === ms, r.lapAt[lapIdx].unsure);
        callout({key, ...passJob({seat, id, name}, {lap: c.time ? lapNum : null, ...says, finished, lastLap})}, age);
      } else if (r.holeshotAt === p.ms) callout({key, ...passJob({seat, id, name}, {holeshot: true})}, age);
    } else {
      const [who, x, before] = passAt(p); if (!x) continue;
      const lap = x.lap, id = profile(who) ? who : "", name = calledAs({id});
      callout({key, ...passJob({seat, id, name}, lap ? lapSays(lap, before, lap === fastest, x.unsure) : {start: true})}, age);
    }
  }
}
// The speed on a stretch of the course, as soon as the timer at its end has been heard: only one that is sure, and once,
// also when it is corrected. One heard late is not said, nor one from before this page was opened.
const SPEED_AGE_MS = 8000, spedSaid = new Map();   // spedSaid: when each was said, until it is too old to be said again
function announceSpeeds(laps) {
  const c = prefs.callouts, S = session(), now = timerNow(), rounds = flownRounds(); if (!c.on || !c.speed || !canSpeak) return;
  for (const l of laps) for (const [i, g] of (l.legs || []).entries()) {
    const key = `${boot()}:${l.seat}:${l.start}:${i}`, upTo = l.legs.slice(0, i + 1), age = now - upTo.reduce((t, g) => t + g.ms, l.start);
    if (!g.mps_sure || !upTo.every(g => g.ms) || age > SPEED_AGE_MS || spedSaid.has(key)) continue;
    for (const [k, at] of spedSaid) if (performance.now() - at > SPEED_AGE_MS) spedSaid.delete(k);
    spedSaid.set(key, performance.now());
    if (age > performance.now() - hears || !st?.slots?.[l.seat]?.on || isStray({seat: l.seat, ms: l.start})) continue;
    if (mode === "practice" ? stoppedAt() != null || l.start < sessionFrom() : !S.rounds.some(r => l.start >= r.start && l.start <= (r.end_ms ?? Infinity))) continue;
    const id = flownBy({seat: l.seat, ms: l.start}, rounds);
    callout({key: `${key}:speed`, seat: l.seat, id, name: calledAs({id}), named: !c.name, rung: true, speed: perHour(g.mps)});
  }
}

