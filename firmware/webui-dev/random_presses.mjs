// Random presses against the whole page, for test_callouts.mjs: press, type, go back, reload, change size, in one to five tabs,
// while answers come late, broken, in the wrong order or not at all, the dongle and the timer restart, the clock jumps and
// what the browser has stored is damaged or comes from an older page. After each step the page is looked at (LOOK), and now and then all is
// left alone until it should be at rest (calm), and what it shows is held against what the mock has.
//
//     node firmware/webui-dev/test_callouts.mjs web/index.html random                 the short run kept as a test
//     SEEDS=100-139 STEPS=400 LANES=4 node … random                                   more
//     TRACE=dir …                                                                     where a run that found something leaves its steps
//     REPLAY=dir/random-104.json …                                                    those steps again;  SHRINK=1: as few of them as still find it
//
// The same seed draws the same steps. What a press meets also depends on the time, so a run that finds something writes down what it pressed.
import {mkdirSync, readFileSync, writeFileSync} from "node:fs";
import {join} from "node:path";

const mulberry = a => () => { a |= 0; a = a + 0x6D2B79F5 | 0; let t = Math.imul(a ^ a >>> 15, 1 | a); t = t + Math.imul(t ^ t >>> 7, 61 | t) ^ t; return ((t ^ t >>> 14) >>> 0) / 4294967296; };

// Before the page's own script: a clock, a disk and an eye that can be turned, and nothing that opens a window of the system.
const FIRST = tab => `{
  window.TABNO = ${tab}; window.FAULTS = []; window.WORDS = []; window.PWNED = 0; window.OFF = 0; window.HIDE = false; window.DISK = "";
  const error = console.error; console.error = (...a) => { FAULTS.push(a.map(x => x?.stack || String(x)).join(" ")); error(...a); };
  const D = Date, now = D.now; window.Date = class extends D { constructor(...a) { if (a.length) super(...a); else super(now() + OFF); } static now() { return now() + OFF; } };
  const put = Storage.prototype.setItem, get = Storage.prototype.getItem, no = (n) => { throw new DOMException("refused by the test", n); };
  Storage.prototype.setItem = function(...a) { if (DISK === "full") no("QuotaExceededError"); if (DISK === "blocked") no("SecurityError"); return put.apply(this, a); };
  Storage.prototype.getItem = function(...a) { if (DISK === "blocked") no("SecurityError"); return get.apply(this, a); };
  for (const [k, v] of [["hidden", () => HIDE], ["visibilityState", () => HIDE ? "hidden" : "visible"]]) Object.defineProperty(document, k, {get: v, configurable: true});
  const ask = fetch; window.fetch = (u, o = {}) => ask(u, {...o, headers: {...o.headers, "X-Tab": TABNO}});
  window.confirm = () => true; window.alert = () => {}; window.prompt = () => null; window.print = () => {}; window.open = () => null;
  const click = HTMLElement.prototype.click; HTMLElement.prototype.click = function() { if (this.download || this.type === "file" && !this.TEST) return; return click.call(this); };
  addEventListener("click", e => { const a = e.target.closest?.("a[href]"); if (a && !a.getAttribute("href").startsWith("#")) e.preventDefault(); if (e.target.closest?.("[data-mus=connect],[data-su=spot]")) { e.preventDefault(); e.stopImmediatePropagation(); } }, true);   // no way out of the page, nor to the real Spotify
}`;

// In the page. presses(): what a finger could press now, each with a name to find it by again.
const TOOLS = `{
  const seen = e => { const r = e.getBoundingClientRect(); if (r.width < 2 || r.height < 2) return false; if (!e.checkVisibility({visibilityProperty: true, opacityProperty: false})) return false; return true; };
  const attr = e => ["id", "name", "type", "href", "value", ...Object.keys(e.dataset).filter(k => k !== "sk" && k !== "sig").map(k => "data-" + k.replace(/[A-Z]/g, c => "-" + c.toLowerCase()))].filter(k => k !== "value" || e.tagName === "BUTTON").map(k => [k, e.getAttribute(k)]).filter(([, v]) => v != null && v.length < 60).map(([k, v]) => "[" + k + "=" + JSON.stringify(v) + "]").join("");
  const words = e => (e.getAttribute("aria-label") || e.innerText || e.placeholder || "").replace(/[\\d:.,]+/g, "#").replace(/\\s+/g, " ").trim().slice(0, 30);
  window.presses = () => {
    const all = [...document.querySelectorAll("button,a[href],summary,select,input,textarea,[role=button],[role=switch],[data-spot],label.upfile")].filter(e => !e.disabled && (e.type === "file" || seen(e))), n = {}, out = [];
    for (const e of all) { const s = e.tagName.toLowerCase() + attr(e) + " " + words(e); n[s] = (n[s] || 0) + 1; out.push([n[s] > 1 ? s + " #" + n[s] : s, e]); }
    return out;
  };
  // Free to press: nothing else lies over its middle.
  const free = e => { if (e.type === "file") return true; e.scrollIntoView({block: "center", inline: "center"}); const r = e.getBoundingClientRect(), at = document.elementFromPoint(r.left + r.width / 2, r.top + r.height / 2); return !at || e.contains(at) || at.contains(e); };
  // Of twelve that x points out, the free one that has been pressed least: else the same few that are always there would have nearly all presses.
  window.leastPressed = (x, only, often) => {
    const list = presses().filter(p => !only || only.test(p[0])), some = Array.from({length: Math.min(12, list.length)}, () => { x = x * 9301.7 % 1; return list[Math.floor(x * list.length)]; });
    return some.sort((a, b) => (often[a[0].replace(/\d+/g, "#")] || 0) - (often[b[0].replace(/\d+/g, "#")] || 0)).find(p => free(p[1]))?.[0] || "";
  };
  const point = (e, type) => e.dispatchEvent(new PointerEvent(type, {bubbles: true, cancelable: true, composed: true, pointerId: 1, pointerType: "touch", isPrimary: true}));
  window.press = (name, value) => {
    const hit = presses().find(p => p[0] === name); if (!hit) return null;
    const [as, e] = hit, opts = {bubbles: true};
    if (!free(e)) return as + " (covered)";
    if (e.type === "file") { const t = new DataTransfer(); t.items.add(new File([new Uint8Array(value.bytes).fill(7)], value.name, {type: value.kind})); e.files = t.files; e.dispatchEvent(new Event("change", opts)); return as; }
    point(e, "pointerdown"); point(e, "pointerup");
    if (e.tagName === "SELECT") { e.focus(); e.selectedIndex = Math.floor(value.x * e.options.length); e.dispatchEvent(new Event("input", opts)); e.dispatchEvent(new Event("change", opts)); }
    else if (e.tagName === "TEXTAREA" || e.tagName === "INPUT" && !/^(checkbox|radio|button|submit|range|color)$/.test(e.type)) {
      e.focus(); e.value = e.maxLength > 0 ? value.text.slice(0, e.maxLength) : value.text; e.dispatchEvent(new Event("input", opts));
      if (value.end === "enter") { if (e.dispatchEvent(new KeyboardEvent("keydown", {key: "Enter", ...opts, cancelable: true}))) e.form?.requestSubmit(); } else if (value.end === "escape") e.dispatchEvent(new KeyboardEvent("keydown", {key: "Escape", ...opts, cancelable: true}));
      if (value.end !== "stay") { e.dispatchEvent(new Event("change", opts)); e.blur(); }
    } else if (e.type === "range") { e.value = +e.min + value.x * (e.max - e.min); e.dispatchEvent(new Event("input", opts)); e.dispatchEvent(new Event("change", opts)); }
    else { e.focus({preventScroll: true}); e.click(); }
    return as;
  };
  // What must never be seen, whatever has been done.
  window.look = () => {
    const bad = [], add = (what, x) => bad.push(what + ": " + String(x).replace(/\\s+/g, " ").slice(0, 300)), text = document.body.innerText;
    for (const f of FAULTS.splice(0)) add("fault", f);
    if (PWNED) add("a name was run as code", PWNED);
    const odd = text.match(/.{0,40}(\\bundefined\\b|\\bNaN\\b|\\[object|\\bInfinity\\b|\\bnull\\b|-\\d+:\\d\\d\\b).{0,40}/); if (odd) add("odd words", location.hash + " " + mode + " " + odd[0] + " in " + [...document.querySelectorAll("body *")].filter(e => e.innerText?.includes(odd[1])).slice(-3).map(e => e.outerHTML.slice(0, 160)).join(" < "));
    for (const e of document.querySelectorAll("[title],[aria-label]")) for (const k of ["title", "aria-label"]) if (/\\bundefined\\b|\\bNaN\\b|\\[object|\\bInfinity\\b/.test(e.getAttribute(k))) add("odd words in " + k, e.getAttribute(k));
    if (tv === null && ($("main").innerText.trim().length < 4 || !$("main").checkVisibility())) add("empty view", location.hash + " " + view + " " + mode);
    const ids = {}; for (const e of document.querySelectorAll("[id]")) ids[e.id] = (ids[e.id] || 0) + 1; for (const k in ids) if (ids[k] > 1) add("the same id twice", k);
    const wide = document.documentElement.scrollWidth - innerWidth; if (wide > 1) { const e = [...document.querySelectorAll("main *")].filter(e => e.getBoundingClientRect().right > innerWidth + 1 && e.checkVisibility()).at(-1); add("wider than the screen", innerWidth + " px, " + view + " " + (view === "settings" ? setPage : mode) + ", " + (e ? [e, e.parentElement, e.parentElement.parentElement].map(x => x.tagName + "#" + x.id + "." + x.className).join(" in ") + " " + e.innerText?.slice(0, 40) : "")); }
    const at = new Set(); for (const p of passes) { const k = p.boot + ":" + p.seat + ":" + p.ms; if (at.has(k)) { add("a pass twice", k); break; } at.add(k); }
    return bad;
  };
  // What still waits, once everything answers again.
  window.waits = () => {
    const w = {offline: !online() && !flying(), reading, late: performance.now() - gotAt > 3000, onWay: onWay.length > 0, start: !!startWait, race: !!raceSent, seats: !!seatWay, kept: keptBusy || keptLate || !!kept && keptTag != null && keptAgain, list: kept !== null && !listRead(), goggles: gogBusy, past: pastBusy, calling: calling && !queue.length ? false : queue.length > 0, hunt: false, clock: clockBusy};
    return Object.keys(w).filter(k => w[k]);
  };
  // Whose each pass is that lies ten seconds back, by name and by who that is; and what a user can have changed about it.
  const seat = sit; window.SAT = []; sit = (id, to, back) => { SAT.push([boot(), prefs.seated.indexOf(id)], [boot(), to]); return seat(id, to, back); };
  window.owners = () => {
    const by = flown(), own = {}; for (const [key, list] of by) for (const x of list) own[x.seat + ":" + x.ms] = [key, nameOf(key).toLowerCase(), x.ms < timerNow() - 10000];
    return {boot: boot(), log: JSON.stringify(prefs.flew[boot()] ?? null), store: kept?.store, set: JSON.stringify([sessionFrom(), stops(), takenOut(), prefs.minLap, prefs.maxLap]), own, stray: [...flownOf.stray], close: passes.filter(p => p.boot === boot() && passes.some(q => q.boot === p.boot && q.seat === p.seat && q.ms < p.ms && p.ms - q.ms < prefs.minLap)).map(p => p.seat + ":" + p.ms), sat: SAT.splice(0).filter(([, i]) => i >= 0).map(x => x.join(":")), n: passes.length};
  };
  window.lapsNow = () => {   // each pass of this session, and under whom it is counted
    const by = flown(), all = [...by.values()].flat(), n = new Map(); for (const x of all) { const k = x.seat + ":" + x.ms; n.set(k, (n.get(k) || 0) + 1); }
    return {boot: boot(), from: sessionFrom(), now: timerNow(), has: passes.filter(p => p.boot === boot()).map(p => p.seat + ":" + p.ms), twice: [...n].filter(x => x[1] > 1).map(x => x[0])};
  };
}`;

const NAMES = ["Anna", "Bo", "Zoë", "  spaces  ", "", "a".repeat(200), "<img src=x onerror=PWNED++>", "\"><script>PWNED++</script>", "O'Neil & \"Co\"", "🚁🏁👩‍🚀", "عربي", "%41&name=x", "p/abc", "tab\there", "{\"a\":1}", "Anna"];
const NUMBERS = ["0", "-1", "1", "3", "12", "99999999", "1e3", "0.5", "abc", "", " 7 ", "5800", "5658"];
const FILES = [{name: "a.mp3", kind: "audio/mpeg", bytes: 900}, {name: "big.mp3", kind: "audio/mpeg", bytes: 40000}, {name: "none.bin", kind: "application/octet-stream", bytes: 0}, {name: "station.c5u", kind: "application/octet-stream", bytes: 5000}];
const HASHES = ["", "#settings", "#signal", "#update", "#none", "#main"];
const SIZES = [[320, 568], [360, 740], [390, 844], [720, 900], [844, 390], [1024, 768], [1300, 900], [1920, 1080]];

// What a browser can have stored: cut off, of another kind than expected, and as older pages left it.
const P = (id, more) => ({id, name: id.toUpperCase(), ...more});
const STORED = {
  c5gate: ["{", "null", "[]", "7", '"text"', "{}", JSON.stringify({profiles: null, seated: null, heats: null, race: null, session: null, callouts: null}), JSON.stringify({profiles: {}, seated: {}, clipAt: 3, heats: "x", benched: null, race: [], session: 5, callouts: "on"}),
    JSON.stringify({profiles: [null, {}, P("a"), P("a")], seated: ["a", "a", "gone", null], heats: [null, {0: "a"}, {9: "zz"}], heatNext: 7, benched: ["a", "nobody"], raceUse: [99, -1], flew: {boot: 1}}),
    JSON.stringify({pilots: ["Anna", "", "Bo"], minLap: "4000", maxLap: null, race: {format: "best", laps: "three"}, session: {boot: "x", from: -5, stops: [1, 2, 3]}}),
    JSON.stringify({profiles: Array.from({length: 60}, (_, i) => P(`p${i}`)), seated: ["p1", "p2", "p3", "p4", "p5", "p6", "p7", "p8", "p9", "p10"], heats: Array.from({length: 9}, (_, h) => ({0: `p${h}`, 1: `p${h + 10}`})), heatNext: 0, heatsSet: "hand"})],
  c5kept: ["{", "[]", "null", "5", ...[null, {at: "x"}, {at: 1, items: null, as: null, mine: null}, {at: 1, tag: "x", rev: 1, items: {}, as: {}, mine: {"p/a": "x", "heats": "["}}].map(x => JSON.stringify({STORE: x}))],
  c5races: ["{", "null", "{}", "3", "[null]", "[{}]", JSON.stringify([{key: "1:1", boot: 1, rounds: [], pilots: [], passes: []}]), JSON.stringify([{key: "1:1", rounds: [{n: 1, start: 1000, end_ms: null, end_by: "laps", laps: 3}], pilots: [{seat: 0, name: "Old", mhz: 5658}], passes: [[0, 1000], [0, 9000]]}]),
    ...[{rounds: [null]}, {pilots: [null, 3]}, {passes: [null, [0], [0, 1000], [0, 9000]]}].map(x => JSON.stringify([{key: "1:1", rounds: [], pilots: [], passes: [], ...x}]))],
  c5passes: ["{", "null", "{}", "[]", '{"boot": BOOT, "list": null}', '{"boot": BOOT, "list": [[0, 1], null, "x", [9, 5], [0, "a"]]}'],
  c5lineups: ["{", "null", "[]", "4", ...[null, {at: 1}, {at: Date.now(), r: null, plan: null}, {at: 1, r: {1: null}}, "x"].map(x => JSON.stringify({KEY: x}))],
};

// What pages before this one have left: pilots with a seat of their own, and settings that did not exist yet.
const OLDER = [{}, {profiles: [P("a", {seat: 0}), P("b", {seat: 1})], minLap: 5000, maxLap: 3000, race: {format: "time", mins: 3}, callouts: {on: true, time: false}}, {profiles: [P("a", {mhz: 5658}), P("b", {mhz: 5695}), P("c", {gone: 1})], seated: ["a", "b", "", "", "", "", "", ""], heats: [{0: "a"}, {1: "b"}], heatNext: 1, heatsSet: "hand"}].map(x => JSON.stringify(x));

// What the mock is told, and how it is as usual again. gate: a dongle; else the timer's own page.
const GATE = ["station?restart=1&reading=2000", "station?restart=1&reading=1500&null=1", "station?restart=1&older_s=3", "station?held=0", "station?held=4", "link?up=0", "link?up=0&modem=0", "link?up=1", "drop?n=3", "rest?on=1", "rest?on=0", "rest?on=old", "idle?on=1", "idle?on=0", "kept?wipe=1", "kept?save=1", "kept?restart=1", "kept?old=1", "kept?old=0", "kept?fail=1", "kept?fail=damaged", "kept?fail=0", "kept?max=500", "kept?max=12000",
  "course?scene=two", "course?scene=three&case=waiting", "course?scene=none", "course?follow=none", "course?follow=down", "course?follow=up", "course?room=0", "course?room=1", "course?old=1", "course?old=0", "course?case=correct", "course?case=several", "goggles?error=the+radio+did+not+start", "goggles?old=1", "goggles?old=0", "pair?restart=1", "sim?on=1", "sim?on=0",
  "lost?cmd=start&next=1", "lost?cmd=slot&next=1", "lost?cmd=format&next=1", "lost?cmd=stop&next=1", "lost?cmd=", "waiting?what=the%20change%20of%20seat%203", "waiting?late=1", "waiting", "late?ms=1500", "late?ms=0"];
const BOTH = ["race?old=1", "race?old=0", "detect?old=1", "detect?old=0", "detect?unsure=0,3&weak=1", "power?source=battery&mv=3450", "power?source=poe", "power?battery=0", "power?battery=1", "power?mv=4208&seen=0", "gps?state=fix", "gps?state=silent", "gps?state=search", "signal?seat=0&s=1", "signal?seat=1&s=0.5", "signal?seat=3&s=2", "laprf?client=1&race=2", "laprf?client=1&race=0", "laprf?client=0", "clock?gps=0", "clock?off=86400", "clock?gps=1", "find?mhz=5732", "scan?state=RADIO%20FAULT", "scan?state=scanning", "modes?kind=days", "modes?kind=gap", "modes?kind=old", "laps?kind=days", "laps?kind=old", "laps?kind=empty", "air?fly=5695&guest=5806", "offline?s=5"];
const USUAL = {gate: ["station?held=4", "link?up=1", "rest?on=0", "idle?on=0", "kept?old=0&fail=0&max=12000", "course?old=0&room=1", "goggles?old=0", "sim?on=0", "lost?cmd=", "waiting", "late?ms=0"], both: ["race?old=0", "detect?old=0", "laprf?client=0", "scan?state=scanning", "offline?s=0", "power?source=poe&battery=1&mv=3860"]};

// The steps of a seed: [what, tab, a number from 0 to 1, value]. The mix is the seed's own.
export function draw(seed, steps) {
  const r = mulberry(seed * 7919 + 1), one = list => list[Math.floor(r() * list.length)], rough = seed % 3, out = [];   // rough 0: hardly any trouble from outside
  const mix = [["press", 40], ["aim", 30], ["text", 14], ["hash", 5], ["back", 4], ["reload", 2], ["size", 3], ["tab", 2], ["shut", 1], ["hide", 2], ["key", 2], ...rough ? [["net", 6], ["mock", 9], ["clock", 2], ["store", 1], ["disk", 1], ["voices", 1], ["dark", .4], ["switch", seed % 2 ? 4 : 0]] : [["mock", 1], ["switch", seed % 2 ? 4 : 0]]], sum = mix.reduce((s, x) => s + x[1], 0);
  for (let i = 0; i < steps; i++) {
    let x = r() * sum; const [what] = mix.find(m => (x -= m[1]) < 0) || mix[0], tab = Math.floor(r() * 5), at = r();
    const value = what === "press" || what === "text" || what === "aim" ? {x: r(), text: r() < .5 ? one(NAMES) : one(NUMBERS), end: one(["enter", "enter", "blur", "escape", "stay"]), ...one(FILES)} : what === "hash" ? one(HASHES) : what === "back" ? one([-1, -1, 1, -2]) : what === "size" ? one(SIZES)
      : what === "net" ? one([0, 0, 0, "refused", "silent", "deaf", "late", "late", "jumble", "jumble", "cut", "page", "error", "empty"]) : what === "mock" ? [r(), r()] : what === "clock" ? one([3600e3, -3600e3, 864e5, -864e5, 20000, -20000, 0]) : what === "store" ? ["c5gate", one(OLDER)] : what === "disk" ? one(["", "", "full", "blocked"]) : what === "key" ? one(["Escape", "Enter", " ", "Tab", "ArrowDown"]) : null;
    out.push([what, tab, at, value, i % 4 ? 40 : 40 + Math.floor(r() * 700)]);
  }
  return out;
}

// Where the page has been weakest: who sits where, whose laps they are, the timer in use, a race under way.
const AIM = /data-(who|pick|spot|spotadd|pseat|pmore|pact|lap|join|heatgo|nheat|round|hold|tie|use)=|data-act="?(start|stop|abort|clear|pstop|undo)|Undo|New name|New pilot|Laps too|^input/;
const AWAY = /navigat|context|X is not a function|press is not defined|look is not defined|destroyed|no such frame/i;
export function randomPresses({open, serve, until, sleep, lost, MOCK, PUB, chrome}) {
  const {SEEDS = "1-3", STEPS = 60, TRACE, REPLAY, SHRINK} = process.env; if (TRACE) mkdirSync(TRACE, {recursive: true});
  async function run(seed, steps, {quiet = false, host = `random-${seed}`} = {}) {
    const gate = seed % 5 !== 0, i = serve(...gate ? ["--gate"] : [], "--published", PUB, "--seed", String(seed), ...seed % 7 === 3 ? ["--air"] : []), at = `http://127.0.0.1:${MOCK + i}`, tell = q => fetch(`${at}/mock/${q}`, {method: "POST"}).then(r => r.text()).catch(() => ""), found = [], trace = [], often = {}, was = {}, touched = {}, net = {}, rnd = mulberry(seed + 5);
    await until("the mock", () => fetch(at + "/").then(r => r.ok));
    // An answer on its way to a tab, as the step "net" has set it for that tab.
    lost[i] = (req, res, ask) => {
      const how = net[req.headers["x-tab"]] || 0, wait = how === "late" ? 1500 + rnd() * 3500 : how === "jumble" ? rnd() * 900 : 0;
      if (how === "refused") return req.socket.destroy(); if (how === "silent") return;
      if (how === "error") { req.resume(); return void res.writeHead(503, {"Content-Type": "application/json"}).end('{"ok":false,"error":"no memory"}'); } if (how === "page") { req.resume(); return void res.writeHead(200, {"Content-Type": "text/html"}).end("<html><body>Sign in to this network</body></html>"); }
      ask(r => {
        if (how === "deaf") return r.resume(); if (how === "empty") { r.resume(); return res.writeHead(r.statusCode, {"Content-Type": "application/json"}).end(); }
        if (how === "cut") { const all = []; return r.on("data", d => all.push(d)).on("end", () => { const b = Buffer.concat(all); res.writeHead(r.statusCode, {"Content-Type": "application/json"}); res.end(b.subarray(0, b.length >> 1)); }); }
        setTimeout(() => { res.writeHead(r.statusCode, r.headers); r.pipe(res); }, how === "late" ? 0 : rnd() * wait);
      }, how === "late" ? wait : rnd() * wait);
    };
    const tabs = []; let no = 0;
    const tab = async () => { const n = no++, t = await open(host, {mock: i, first: FIRST(n), ready: false, path: `?published${rnd() < .5 ? "&mode=race" : "&mode=practice"}`}); t.no = n; tabs.push(t); await ready(t); return t; };
    const up = (t, ms) => until("the page's script", () => t.js("typeof loop === 'function' && loopT !== undefined && document.readyState !== 'loading'"), ms);
    // One that went back to before the page is brought home.
    const ready = async t => { await up(t, 4000).catch(async () => { await t.go(t.url); await up(t, 20000); }); await t.js(`window.press || (() => { ${TOOLS} })(); 0`); };
    // What is found is told once, by its words without numbers.
    const kinds = new Set(), tellOf = (list, t, step) => { for (const what of list) { const kind = what.replace(/\d+/g, "#").slice(0, 160); if (kinds.has(kind)) continue; kinds.add(kind); found.push({kind, what, tab: t?.no, step}); if (!quiet) console.log(`      seed ${seed}, step ${step}, tab ${t?.no}: ${what}`); } };
    const errorsOf = t => t.errors.splice(0).map(x => `thrown: ${x}`);
    // A pass that has been somebody's for ten seconds stays theirs, in every tab, over a reload and when its timer is in use again,
    // unless somebody was seated on its channel or moved from there while that timer was in use, or the dongle has another list; and it does not vanish while the session is the same, unless a pass that came late lies
    // closer before it than the shortest lap. One that was nobody's before this page had read the dongle's list may get a name from it.
    const owned = async (t, step) => {
      const now = await t.js("owners()"), key = `${t.no}:${now.boot}`, old = was[key]; now.sat.forEach(x => { touched[x] = step; }); if (old && old.store !== now.store) touched.all = step; was[key] = now; if (!old) return [];
      const bad = []; for (const p in old.own) { if (step - Math.max(touched.all ?? -99, touched[`${now.boot}:${p[0]}`] ?? -99) < 30) continue; const a = old.own[p], b = now.own[p]; if (!a[2] || old.log === "null" && a[0] === "s" + p[0]) continue; if (b ? a[0] !== b[0] && a[1] !== b[1] : old.set === now.set && !now.stray.includes(p) && !now.close.includes(p)) bad.push([p, a, b || "gone"]); }
      return bad.length ? [`whose laps they are has changed: ${bad.length} of ${Object.keys(old.own).length}, the first ${JSON.stringify(bad[0])}, ${now.n} passes in the page, before ${old.n}; seated ${now.log.slice(0, 300)}, before ${old.log.slice(0, 300)}`] : [];
    };
    const calm = async step => {
      for (const k in net) net[k] = 0; for (const q of [...gate ? USUAL.gate : [], ...USUAL.both]) await tell(q);
      for (const t of tabs) await t.js(`DISK = ""; if (HIDE) { HIDE = false; document.dispatchEvent(new Event("visibilitychange")); } 0`).catch(() => ready(t));
      if (gate && seed % 2) await switchTo(0);   // the first of its timers is heard; one that a press has forgotten, or another, need not be
      const from = Date.now(), here = !gate || !!(await fetch(`${at}/api/pair`).then(r => r.json()).catch(() => null))?.timers?.length; let left = [];
      for (const t of tabs) { for (;;) { left = await t.js(`waits()${here ? "" : ".filter(w => !/offline|reading|late/.test(w))"}`).catch(async e => { await ready(t); return [String(e.message)]; }); if (!left.length || Date.now() - from > 32000) break; await sleep(250); } if (left.length) tellOf([`still waits 32 s after all is well: ${left} (${await t.js(`JSON.stringify([st?.cmd, location.hash, mode, ties && ties.step, sim && sim.state, session().state, {busy: keptBusy, again: keptAgain, late: keptLate, tag: keptTag, has: kept?.tag, rest: keptRest - performance.now(), refused: keptNo, unsent: kept && Object.keys({...itemsNow(), ...kept.as}).filter(k => itemsNow()[k] !== kept.as[k])}])`).catch(e => e.message)})`], t, step); }
      // The passes of this start of the timer: the mock's, each once. Those of the last second may still be on their way.
      if (left.length) return;
      for (const t of tabs) {
        let mine = await t.js("lapsNow()"), S, theirs = [];
        for (let since = 0; ;) { S = await fetch(`${at}/api/state?since=${since}`).then(r => r.json()).catch(() => null); if (!S?.passes?.length) break; theirs.push(...S.passes); since = S.next; }
        if (S?.timer?.boot !== mine.boot) continue;
        const has = new Set(mine.has), gone = theirs.filter(p => p.boot === mine.boot && p.ms < mine.now - 1500 && !has.has(`${p.seat}:${p.ms}`));
        if (gone.length) tellOf([`${gone.length} passes gone, the first ${JSON.stringify(gone[0])}`], t, step);
        if (mine.twice.length) tellOf([`a lap counted twice: ${mine.twice[0]}`], t, step);
      }
      if (gate && tabs.length > 1) {
        const lists = await Promise.all(tabs.map(t => t.js(`JSON.stringify(Object.entries(itemsNow()).filter(([k]) => !/^(round|clip)/.test(k)).sort())`)));
        if (new Set(lists).size > 1) { await sleep(4000); const again = await Promise.all(tabs.map(t => t.js(`JSON.stringify(Object.entries(itemsNow()).filter(([k]) => !/^(round|clip)/.test(k)).sort())`))); const a = JSON.parse(again[0]), b = again.map(x => JSON.parse(x)).find(x => JSON.stringify(x) !== again[0]); if (b) tellOf([`tabs do not agree: ${JSON.stringify(a.filter(x => !b.some(y => y[0] === x[0] && y[1] === x[1]))).slice(0, 200)} against ${JSON.stringify(b.filter(x => !a.some(y => y[0] === x[0] && y[1] === x[1]))).slice(0, 200)}`], null, step); }
      }
    };
    // Another of the dongle's timers is taken in use, as from another phone.
    const switchTo = async x => { const p = await fetch(`${at}/api/pair`).then(r => r.json()).catch(() => null), all = p?.timers || []; if (all.length > 1) await fetch(`${at}/api/pair`, {method: "POST", body: `do=use&id=${all[Math.floor(x * all.length)].id}`}).catch(() => 0); };
    const memory = [];
    const weigh = async step => { const t = tabs[0]; if (!chrome || !t.weigh) return; const w = await t.weigh(); memory.push({step, tab: t.no, page: await t.js("performance.timeOrigin"), ...w}); };
    async function act([what, n, x, value, rest], step) {
      const t = tabs[n % tabs.length]; let did = null;
      if (what === "press" || what === "text" || what === "aim") {
        const name = typeof x === "string" ? x : await t.js(`leastPressed(${x}, ${what === "aim" ? AIM : what === "text" ? "/^(input|textarea|select)/" : "null"}, ${JSON.stringify(often)}) || leastPressed(${x}, null, {})`), kind = name.replace(/\d+/g, "#"), said = name && await t.js(`press(${JSON.stringify(name)}, ${JSON.stringify(value)})`); often[kind] = (often[kind] || 0) + 1;
        if (/"putback/.test(name)) touched.all = step;   // the list from before comes back, with its seats
        did = [what, n, said || x, value, rest];
      }
      else if (what === "hash") await t.js(`location.hash = ${JSON.stringify(value)}; 0`);
      else if (what === "back") await t.js(`history.length > 1 && history.go(${value}); 0`);
      else if (what === "reload") { await t.js("setTimeout(() => location.reload()); 0"); await sleep(400); await ready(t); }
      else if (what === "size") await t.size(...value);
      else if (what === "tab") { if (tabs.length < 5) await tab(); }
      else if (what === "shut") { if (tabs.length > 1) { tabs.splice(tabs.indexOf(t), 1); await t.close(); } }
      else if (what === "hide") await t.js(`HIDE = !HIDE; document.dispatchEvent(new Event("visibilitychange")); 0`);
      else if (what === "key") await t.js(`(document.activeElement || document.body).dispatchEvent(new KeyboardEvent("keydown", {key: ${JSON.stringify(value)}, bubbles: true, cancelable: true})); 0`);
      else if (what === "net") net[t.no] = value;
      else if (what === "mock") { const q = typeof value === "string" ? value : gate && value[0] < .65 ? GATE[Math.floor(value[1] * GATE.length)] : BOTH[Math.floor(value[1] * BOTH.length)]; if (q !== "modes?kind=x") await tell(q); did = [what, n, x, q, rest]; }
      else if (what === "switch") await switchTo(x);
      else if (what === "dark") {   // the dongle is gone for longer than any command is waited for: nothing may still be on its way, or look live
        const how = x < .5 ? "refused" : "silent"; for (const t of tabs) net[t.no] = how; await sleep(16000);
        // While an update runs the page holds on to the link for 20 s, and for 90 s when the dongle is about to start its own new firmware. Then it is said to be gone.
        const live = t => t.js("online() ? [performance.now() - gotAt, !updating() ? 0 : stBusy || fwChain?.beside || stn?.firmware?.waits ? 90000 : 20000, JSON.stringify([ota?.step, ota?.active, ota?.resumable, upBusy?.what, stBusy, fwChain?.step])] : null");
        for (const t of tabs) {
          let on; for (; (on = await live(t)) && on[0] < on[1] + 4000 && on[1]; ) await sleep(500);
          tellOf([...await t.js("waits().filter(w => /onWay|start|race|seats|goggles|past|clock/.test(w))"), ...on ? [`still online, ${Math.round(on[0] / 1000)} s after the last answer${on[1] ? `, an update runs: ${on[2]}` : ""}`] : []].map(w => `16 s without the dongle: ${w}`), t, step);
        }
        for (const t of tabs) net[t.no] = 0;
      }
      else if (what === "clock") await t.js(`OFF = ${value}; 0`);
      else if (what === "store") { touched.all = step; await t.js(`DISK = ""; localStorage.setItem(${JSON.stringify(value[0])}, ${JSON.stringify(value[1])}); setTimeout(() => location.reload()); 0`); await sleep(400); await ready(t); }
      else if (what === "disk") await t.js(`DISK = ${JSON.stringify(value)}; 0`);
      else if (what === "voices") await t.js(`{ const s = speechSynthesis, all = s.getVoices(); s.getVoices = () => ${x < .5} ? [] : all.slice(0, 1); s.dispatchEvent(new Event("voiceschanged")); } 0`);
      trace.push(did || [what, n, x, value, rest]); await sleep(rest);
      // A press can load the page again (an update, an answer from another build).
      // Something wide can still be on its way to its new place.
      const see = async () => { const saw = await t.js("look()"); if (saw.some(x => /^wider/.test(x))) { await sleep(700); const again = await t.js("look()"); saw.splice(0, saw.length, ...saw.filter(x => !/^wider/.test(x)), ...again); } tellOf([...errorsOf(t), ...saw, ...await owned(t, step)], t, step); };
      if (tabs.includes(t)) await see().catch(async () => { await ready(t); await see(); });
    }
    let step = 0; const began = Date.now();
    try {
      if (gate && seed % 2) await tell("pair?scene=many");
      await tab(); await until("its first answer", () => tabs[0].js("!!st")); await tabs[0].tap(); if (seed % 2) await tab();   // where timers are switched, two pages from the start: they write the same list
      for (const s of steps) {   // a step can take the page away under the question: it is then waited for
        await act(s, step).catch(async e => { if (!AWAY.test(e.message)) throw e; trace.push(s); for (const t of tabs) await ready(t); }); step++; if (step % 50 === 0) { await calm(step); await weigh(step); } }
      if (step % 50) { await calm(step); await weigh(step); }
    } catch (e) { tellOf([`the run ended: ${e.message}`], null, step); }
    // Of the same page and past its first look around: what is left after each round of cleaning must not only grow.
    const same = memory.filter(m => m.page === memory.at(-1)?.page).slice(1); if (same.length >= 4) { const a = same[0], b = same.at(-1), up = same.slice(1).every((m, k) => m.nodes >= same[k].nodes); if (b.heap > a.heap * 2 && b.heap - a.heap > 8e6 || up && b.nodes > a.nodes * 3) tellOf([`memory grows: ${same.map(m => `${(m.heap / 1e6).toFixed(1)} MB ${m.nodes} nodes`).join(", ")}`], null, step); }
    lost[i] = 0; for (const t of tabs) await t.close();
    if (!quiet && TRACE) writeFileSync(join(TRACE, `often-${seed}.json`), JSON.stringify(often));
    if (!quiet) console.log(`      seed ${seed}: ${step} steps, ${Object.keys(often).length} kinds of buttons in ${Math.round((Date.now() - began) / 1000)} s, ${tabs.length} tabs`);
    return {found, trace, memory};
  }

  // The fewest steps that still find the same: halves, then quarters and so on are left out.
  async function shrink(seed, steps, kind) {
    const finds = async s => { for (let k = 0; k < 2; k++) if ((await run(seed, s, {quiet: true, host: `shrink-${Math.random().toString(36).slice(2, 8)}`})).found.some(f => f.kind === kind)) return true; return false; };
    let n = 2; if (!await finds(steps)) return null;
    while (steps.length > 1) { const size = Math.ceil(steps.length / n); let less = false; for (let i = 0; i < steps.length; i += size) { const rest = [...steps.slice(0, i), ...steps.slice(i + size)]; if (rest.length && await finds(rest)) { steps = rest; n = Math.max(n - 1, 2); less = true; break; } } if (!less) { if (size === 1) break; n = Math.min(n * 2, steps.length); } }
    return steps;
  }

  // The callouts under attack: many passes at the same moment, in one to three tabs that are hidden, tapped, closed, opened and loaded
  // again, with voices that go, come back and fail, answers that are late, a clock that jumps and a dongle that starts again.
  // Of all tabs together each pass is said at most once, and none long after it was flown.
  async function called(seed) {
    const r = mulberry(seed * 31 + 7), one = list => list[Math.floor(r() * list.length)], i = serve("--gate", "--published", PUB, "--seed", String(seed)), at = `http://127.0.0.1:${MOCK + i}`, tell = q => fetch(`${at}/mock/${q}`, {method: "POST"}), net = {}, heard = [], did = [], tabs = []; let no = 0, sent = 0;
    await until("the mock", () => tell("flood?seat=0"));
    lost[i] = (req, res, ask) => { const how = net[req.headers["x-tab"]] || 0; if (how === "refused") return req.socket.destroy(); ask(a => setTimeout(() => { res.writeHead(a.statusCode, a.headers); a.pipe(res); }, how && r() * how), how && r() * how); };
    const mode = seed % 3 === 2 ? "race" : "practice", kind = one(["ok", "ok", "ok", "silent", "fails", "cut", "noend", "twice"]), local = r() < .7;
    // What is said, and about which pass, with how long ago that was flown.
    const EAR = `if (!window.EAR) { window.EAR = []; let now = null; const say = browserCallout, play = playPack, run = playAudio, tell = what => { if (now?.key && !now.test && !now.text) EAR.push([now.key, what, Math.round(timerNow() - now.key.split(":")[2]), Math.round(Date.now() - OFF)]); };
      browserCallout = async (j, v) => { now = j; try { return await say(j, v); } finally { now = null; } }; playPack = async (j, p) => { now = j; try { return await play(j, p); } finally { now = null; } };
      playAudio = (l, ...a) => { if (l.length) tell("pack"); return run(l, ...a); }; const push = HEARD.push; HEARD.push = function(t) { tell(t); return push.call(this, t); }; } 0`;
    const ready = async t => { for (let k = 0; ; k++) try { await until("the page", () => t.js("loopT !== undefined"), 15000); return await t.js(EAR); } catch (e) { if (k === 3) throw e; } };
    const tab = async () => { const t = await open(`called-${seed}`, {mock: i, kind, local, first: FIRST(no), ready: false, path: `?published&mode=${mode}`}); t.no = no++; tabs.push(t); await ready(t); await t.tap(); };
    const ears = async t => heard.push(...(await t.js("EAR.splice(0)").catch(() => [])).map(x => [...x, t.no]));
    await tab(); await tabs[0].js(`Object.assign(prefs.callouts, {diff: true}); savePrefs(); 0`); if (mode === "race") await tabs[0].js(`startRace(); 0`); await sleep(1500);
    for (const end = Date.now() + (+process.env.CALLS_S || 40) * 1000; Date.now() < end;) {
      const t = one(tabs), what = one(["pass", "pass", "pass", "pass", "flood", "flood", "hide", "tap", "tap", "tab", "shut", "load", "net", "clock", "voices", "station", "race", "hush"]); did.push(`${what} ${t.no}`);
      if (what === "pass") { sent++; await tell(`flood?seat=${one([0, 1, 3, 6])}`); } else if (what === "flood") { sent += 4; await tell(`flood?seat=0,1,3,6&ago=${Math.floor(r() * 300)}`); }
      else if (what === "hide") await t.js(`HIDE = !HIDE; document.dispatchEvent(new Event("visibilitychange")); 0`); else if (what === "tap") await t.tap();
      else if (what === "tab") { if (tabs.length < 3) await tab(); } else if (what === "shut") { if (tabs.length > 1) { await ears(t); tabs.splice(tabs.indexOf(t), 1); await t.close(); } }
      else if (what === "load") { await ears(t); await t.js("window.old = 1; setTimeout(() => location.reload()); 0"); await until("the page again", () => t.js("!window.old").catch(() => false)); await ready(t); }
      else if (what === "net") net[t.no] = one([0, 0, 300, 1200, "refused"]); else if (what === "clock") await t.js(`OFF = ${one([0, 3600e3, -3600e3, 20000])}; 0`);
      else if (what === "voices") await t.js(`{ const s = speechSynthesis, all = s.ALL ??= s.getVoices(); s.getVoices = () => ${one(["all", "all", "[]", "all.slice(0, 1)"])}; s.dispatchEvent(new Event("voiceschanged")); } 0`);
      else if (what === "station" && r() < .4) await tell("station?restart=1&reading=600"); else if (what === "race" && mode === "race") await t.js("startRace(); 0"); else if (what === "hush") await t.js(`{ const on = prefs.callouts.on; prefs.callouts.on = !on; savePrefs(); if (on) hush(); setTimeout(() => { prefs.callouts.on = true; savePrefs(); }, 400); } 0`);
      await sleep(60 + r() * 700);
    }
    for (const k in net) net[k] = 0; await sleep(6000); for (const t of tabs) { await ears(t); did.push(...t.errors.map(x => `thrown: ${x}`)); }
    const by = Map.groupBy(heard, x => x[0]), bad = [...did.filter(x => /^thrown/.test(x))];
    for (const [key, all] of by) { if (new Set(all.map(x => x[4])).size > 1 || all.filter(x => x[1] !== "pack").length > 1) bad.push(`said twice: ${JSON.stringify(all)}`); for (const x of all) if (x[2] > 9000) bad.push(`said ${x[2]} ms after it was flown: ${JSON.stringify(x)}`); }
    console.log(`      calls, seed ${seed}: ${mode}, voice ${kind}${local ? " and a local one" : ""}, ${did.length} steps, ${sent} passes sent, ${by.size} said, the latest ${Math.max(0, ...heard.map(x => x[2]))} ms after`);
    lost[i] = 0; if (bad.length) throw Error(bad.slice(0, 8).join("\n      ").slice(0, 3000)); if (!by.size && kind === "ok") throw Error("nothing said");
  }

  // Each damaged thing on its own, over a page that worked: it must come up, say no fault and draw all its views.
  async function damaged(key) {
    const i = serve("--gate", "--published", PUB), t = await open(`stored-${key}`, {mock: i, first: FIRST(0), ready: false, path: "?published"}), bad = [];
    await until("its first answer", () => t.js("!!st.race && !!kept")); const now = await t.js("({KEY: sessKey(), STORE: kept.store, BOOT: boot()})");
    for (const text of [...STORED[key], ...key === "c5gate" ? OLDER : []]) {
      const say = what => bad.push(`${key} = ${text.slice(0, 90)}: ${what.split("\n").slice(0, 2).join(" ").slice(0, 260)}`);
      await t.go("about:blank").catch(() => 0); await sleep(100); t.errors.length = 0;
      await t.go(`http://stored-${key}.test:${t.port}/timer/none`); await sleep(150); await t.put(key, text.replace(/KEY|STORE|BOOT/, x => now[x])); await t.go(`http://stored-${key}.test:${t.port}/?published`);
      const up = await until("up", () => t.js("!!st"), 4000).catch(e => say(`the page does not start (${e.message})`));
      if (up) try { await t.js(`(() => { ${TOOLS} })(); 0`); for (const [m, h] of [["practice", ""], ["race", ""], ["race", "signal"], ["race", "settings"]]) { await t.js(`mode = "${m}"; location.hash = "${h}"; 0`); await sleep(350); } await t.js("putBack; loopSaid && FAULTS.push(loopSaid); fault && FAULTS.push(fault); 0"); (await t.js("look()")).forEach(say); } catch (e) { say(e.message); }
      t.errors.splice(0).forEach(x => say(`thrown: ${x}`));
    }
    if (bad.length) throw Error(bad.join("\n      "));
  }

  const [from, to = from] = SEEDS.split("-").map(Number), tests = {};
  const judge = (seed, {found, trace, memory}) => {
    if (TRACE) { writeFileSync(join(TRACE, `random-${seed}.json`), JSON.stringify({seed, found, steps: trace}, null, 1)); }
    if (memory.length) console.log(`      seed ${seed}: ${memory.map(m => `${(m.heap / 1e6).toFixed(1)} MB ${m.nodes}`).join(", ")}`);
    if (found.length) for (const s of trace.slice(Math.max(0, found[0].step - 25), found[0].step + 1)) console.log(`      ${JSON.stringify(s).slice(0, 220)}`);   // what was done before the first
    if (found.length) throw Error(found.map(f => `step ${f.step}, tab ${f.tab}: ${f.what}`).join("\n      "));
  };
  if (REPLAY) tests["random presses again"] = async () => {
    const {seed, steps, found} = JSON.parse(readFileSync(REPLAY, "utf8"));
    if (!SHRINK) return judge(`${seed}-again`, await run(seed, steps));
    const f = found[+SHRINK - 1], short = await shrink(seed, steps.slice(0, f.step + 1), f.kind); console.log(short ? `      ${f.what}\n${short.map(s => `      ${JSON.stringify(s)}`).join("\n")}` : `      not found again: ${f.what}`);
  };
  else for (let seed = from; seed <= to; seed++) tests[`random presses, seed ${seed}`] = async () => judge(seed, await run(seed, draw(seed, +STEPS)));
  for (let seed = from; seed <= to; seed++) tests[`random calls, seed ${seed}`] = () => called(seed);
  for (const key in STORED) tests[`random: ${key} is damaged`] = () => damaged(key);
  return tests;
}
