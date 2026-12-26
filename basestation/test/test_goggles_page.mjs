// Lap number, last lap, gap, best and 3 in a row in the goggles are the page's own: random flights go through the page's
// functions (web/js, as they stand there) and through the base station (common/goggles.cpp, test_goggles_page.cpp), and
// after every pass the line that the goggles got must have the page's numbers. With passes the timer doubts, laps taken away
// and put back, stops, new sessions, moves, names given late and rounds. What the page corrects goes the way it sends it.
//
//     node --expose-internals basestation/test/test_goggles_page.mjs <the built test_goggles_page> [flights, 60] [first, 1]
import {spawn} from "node:child_process";
import {readFileSync} from "node:fs";
import {createRequire} from "node:module";
import {availableParallelism} from "node:os";
import {join} from "node:path";
import vm from "node:vm";

const {parse} = createRequire(import.meta.url)("internal/deps/acorn/acorn/dist/acorn");
const JS = join(import.meta.dirname, "../../web/js");
// The page's functions by name, with what little they need around them.
const NAMES = {"numbers.js": ["sec", "bestOf", "best3Of", "avgOf"], "lineups.js": ["countLaps"], "session.js": ["passId", "numbersOf", "lapNumbers"], "race.js": ["makeView"], "state.js": ["passesFrom"], "goggles.js": ["soFarOf", "soFar", "soFarRound"]};
const taken = Object.entries(NAMES).map(([file, names]) => {
  const text = readFileSync(join(JS, file), "utf8"), left = new Set(names);
  const out = parse(text, {ecmaVersion: "latest", sourceType: "script"}).body.flatMap(n => (n.declarations || [n]).flatMap(d => left.delete(d.id?.name) ? n.declarations ? `${n.kind} ${text.slice(d.start, d.end)};` : text.slice(n.start, n.end) : []));
  if (left.size) throw new Error(`web/js/${file} has no ${[...left].join(", ")} any more`); return out.join("\n");
}).join("\n");
const page = vm.runInNewContext(`const boot = () => 7; let passes = [];\n${taken}\n({sec, countLaps, lapNumbers, makeView, passId, soFar, soFarRound})`);

// The same flight each time for the same number.
const dice = seed => () => { seed = seed + 0x6D2B79F5 | 0; let t = Math.imul(seed ^ seed >>> 15, 1 | seed); t = t + Math.imul(t ^ t >>> 7, 61 | t) ^ t; return ((t ^ t >>> 14) >>> 0) / 4294967296; };
const MIN = 1500, MAX = 9000, PEOPLE = ["anna", "bo"];

// The line of the contract, from the page's numbers.
function lineOf(show, x) {
  const parts = [show & 1 && `LAP ${x.n}`, show & 2 && page.sec(x.last), show & 4 && x.sure && x.before && gapOf(x.last, x.before), show & 8 && x.best && `BEST ${page.sec(x.best)}`, show & 16 && x.best3 && `3 IN ROW ${page.sec(x.best3)}`].filter(Boolean);
  return parts.join(show === 6 ? " " : "  ");
}
function gapOf(lap, before) { const d = Math.round(page.sec(lap) * 100) - Math.round(page.sec(before) * 100); return `${d < 0 ? "-" : "+"}${(Math.abs(d) / 100).toFixed(2)}`; }

function flight(seed) {
  const rnd = dice(seed), pick = list => list[Math.floor(rnd() * list.length)], between = (a, b) => a + Math.floor(rnd() * (b - a)), orders = [];
  let now = 51500, from = 0, cuts = [], out = {}, ok = {}, round = null, passes = [], log = [];   // log: [[from ms, seat, who]]
  const seated = Array(8).fill(""), show = PEOPLE.map(() => pick([6, 6, 7, 3, 14, 28, 25, 19, 31 & 21, 16, 4, 8])), last = PEOPLE.map(() => null);   // last: the line sent last
  const tell = (what, ...rest) => orders.push([what, ...rest].join(" ")), run = ms => { tell("run", ms); now += ms; };
  const ownerOf = x => { let who = ""; for (const [ms, seat, id] of log) if (ms <= x.ms && seat === x.seat) who = id; return who; };
  const stopped = () => cuts.length % 2 === 1;
  const lists = () => page.countLaps(passes.filter(x => x.ms >= from), {cuts, out, ok, min: MIN, max: MAX}, ownerOf);
  const seats = () => tell("api", `seats=${seated.map(id => stopped() ? "" : id).join()}`);
  const view = () => page.makeView(round, {passes, boot: 7, now, out, ok, pilots: seated.flatMap((id, seat) => id ? [{seat, id, key: id}] : [])}).rows;
  // What the page hands over when a pilot's past has become another.
  function correct() {
    const by = lists(), upto = passes.at(-1)?.ms || 0;
    for (const id of PEOPLE) {
      const seat = seated.indexOf(id);
      tell("api", `pilot=${id}&so_far=${[7, upto, ...page.soFar(by.get(id) || [], stopped() ? -1 : seat, cuts.length)].join()}`);
      const row = round && seat >= 0 && view().find(r => r.p.id === id); if (row) tell("api", `pilot=${id}&round=${round.start}&so_far=${[7, upto, ...page.soFarRound(row)].join()}`);
    }
  }
  function sit(id, seat, at) { const old = seated.indexOf(id); if (old >= 0) { log.push([now, old, ""]); seated[old] = ""; } log.push([at, seat, id]); log.sort((a, b) => a[0] - b[0]); seated[seat] = id; seats(); correct(); }
  function pass(seat) {
    const id = stopped() ? "" : seated[seat], k = PEOPLE.indexOf(id), numbers = () => { if (!id) return null;
      if (round) { const r = view().find(r => r.p.id === id); return r && {n: r.n, last: r.last, best: r.best, best3: r.best3, sure: !r.lapAt.at(-1)?.unsure, of: r.lapAt.at(-1)?.at}; }
      const at = lists().get(id) || [], x = at.at(-1), n = page.lapNumbers(at); return {n: n.n, last: x?.lap || 0, best: n.best, best3: n.best3, sure: !x?.unsure, of: x?.lap ? x.ms : 0}; };
    const before = numbers()?.best || 0, doubt = rnd() < .15; tell("pass", seat, +doubt); passes.push({seat, ms: now, boot: 7, doubt: doubt ? 1 : 0}); const x = numbers(), lap = x && x.of === now;
    run(700); if (!lap) { if (k >= 0 && last[k]) tell("line", k, last[k]); return; }
    const text = lineOf(show[k], {...x, before}); if (text) { last[k] = text; tell("seen", k + 1, text); } if (last[k]) tell("line", k, last[k]);
  }
  PEOPLE.forEach((id, k) => { tell("api", `pilot=${id}&uid=2,0,0,0,0,${k + 1}`); tell("api", `pilot=${id}&show=${show[k]}`); });
  tell("api", `min_lap=${MIN}&max_lap=${MAX}`); if (rnd() < .7) sit("anna", 0, 0);
  const wait = () => run(rnd() < .12 ? between(100, MIN - 750) : rnd() < .1 ? between(MAX, MAX + 1500) : between(MIN, 6500));
  for (let step = 0; step < 45; step++) {
    const what = rnd(), mine = passes.filter(x => x.ms >= from), some = () => pick(mine.slice(-6));
    if (what < .66 || !mine.length) { pass(rnd() < .75 ? 0 : 1); wait(); }
    else if (what < .74) { out[page.passId(some())] = 1; correct(); }
    else if (what < .77) { const back = pick(Object.keys(out)); if (back) { delete out[back]; correct(); } }
    else if (what < .81) { const x = mine.findLast(x => x.doubt); if (x) { ok[page.passId(x)] = 1; correct(); } }
    else if (round) continue;
    else if (what < .84) { cuts.push(now); if (stopped()) seats(); else { seats(); correct(); } run(300); }
    else if (what < .86) { const were = [from, cuts]; from = now; cuts = []; tell("api", `fresh=${PEOPLE.join()}`); seats(); correct(); run(200); if (rnd() < .3) { [from, cuts] = were; seats(); correct(); } }
    else if (stopped()) continue;
    else if (what < .92) { const id = pick(PEOPLE), free = [0, 1, 2].filter(i => !seated[i]), seat = pick(free); if (seat === undefined) continue; const x = lists().get(id)?.at(-1); sit(id, seat, Math.max(from, x ? x.ms + 1 : 0, ...log.filter(r => r[1] === seat).map(r => r[0]))); run(300); }
    else if (seated[0]) {
      const timed = rnd() < .2; round = {n: 1, start: now, end_by: timed ? "mins" : "laps", laps: between(2, 6), mins: timed ? 1 : 30, holeshot: rnd() < .5, min_lap_ms: 1000 * between(1, 4), end_ms: null};
      tell("round", round.laps, round.mins, +timed, +round.holeshot, round.min_lap_ms / 100); run(4200); const until = now + (timed ? 75000 : 45000); pass(1); run(2000);   // the other channel is in and flies no more, so the timer goes on
      while (now < until) { pass(0); wait(); if (rnd() < .15) { out[page.passId(passes.at(-1))] = 1; correct(); } }
      tell("stop"); round = null; run(300); correct();
    }
  }
  return `${orders.join("\n")}\n`;
}

const [program, many = 60, first = 1] = process.argv.slice(2), todo = Array.from({length: +many}, (_, i) => +first + i); let failed = 0, checks = 0;
const one = seed => new Promise(done => {
  const orders = flight(seed), p = spawn(program, {stdio: ["pipe", "pipe", "inherit"]}); let said = ""; p.stdout.on("data", d => said += d); p.stdin.on("error", () => {}); p.stdin.end(orders);
  p.on("close", code => { checks += +/(\d+) checks/.exec(said)?.[1] || 0; if (code || !/, 0 failed/.test(said)) { failed++; const at = +/at line (\d+)/.exec(said)?.[1]; console.log(`FAIL flight ${seed}\n${said}${orders.split("\n").slice(Math.max(0, at - 12), at).join("\n")}`); } done(); });
});
await Promise.all(Array.from({length: Math.min(3, availableParallelism())}, async () => { while (todo.length && failed < 5) await one(todo.shift()); }));
console.log(`goggles against the page: ${many} flights, ${checks} checks, ${failed} failed`); process.exit(failed ? 1 : 0);
