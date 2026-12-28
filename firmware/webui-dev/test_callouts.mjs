// Browser test of the spoken callouts, each heard once, of when the page sends channels, a stopped practice, the status panel, the warnings and the sound button. It runs web/index.html, as the devices serve it, in headless Chrome, WebKit (the engine of Safari and of every browser on an iPhone) or Firefox against
// mock_server.py, with a stand-in for the browser's speech that behaves as Chrome's was measured to: tabs are
// played one after the other, and a voice that needs the internet gives no event at all without it.
//
//     node firmware/webui-dev/test_callouts.mjs [another index.html [part of a name]]     (Node 22 or later, Google Chrome)
//     BROWSER=webkit node …                                                                (playwright 1.66 and its WebKit)
//     BROWSER=firefox node …                                                               (FIREFOX= for another with its engine, and PulseAudio, or it leaves out what listens)
//     PART=2/3 node …                                                                      (the second third of them, beside the others)
//
// LANES=4 before it runs at most four tests at a time.
// The page is served as http://<name>.test, not localhost: like on the timer, without what browsers keep for https.
import {AsyncLocalStorage} from "node:async_hooks";
import {execFileSync, spawn, spawnSync} from "node:child_process";
import {existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync} from "node:fs";
import {createHash} from "node:crypto";
import {createRequire} from "node:module";
import {deflateSync} from "node:zlib";
import http from "node:http";
import net from "node:net";
import {tmpdir} from "node:os";
import {join, resolve} from "node:path";
import {randomPresses} from "./random_presses.mjs";

// Its ports are its own for as long as it runs, also beside other runs: whoever listens on 32000 + n has the 500 from 20000 + n * 500, and a run takes two such.
const OWN = await (async () => {
  const take = n => new Promise(r => { const s = net.createServer().once("error", () => r(null)).listen(32000 + n, "127.0.0.1", () => { s.unref(); r(s); }); });
  for (let i = 0; i < 12; i++) { const n = (process.pid + i) % 12 * 2, a = await take(n), b = a && await take(n + 1); if (b) return n; a?.close(); } throw Error("12 runs at once");
})();
const DIR = import.meta.dirname, ROOM = 499, PORT = 20000 + OWN * 500, MOCK = PORT + ROOM, DEBUG = MOCK + ROOM;   // room for so many mocks, all below the ports the system hands out
const SAFARI = process.env.BROWSER === "webkit", FIREFOX = process.env.BROWSER === "firefox";
// The page as it is written, its parts put together (tools/page_join.py), with a made-up app at Spotify whatever stands there.
// SPOTIFY=none: with none, as the page is until it has one. The tests of Spotify itself have it all the same (tunes()).
const OUR_APP = "fedcba9876543210fedcba9876543210", SPOTIFY = process.env.SPOTIFY !== "none", IN_PAGE = `SPOT_APP = "${SPOTIFY ? OUR_APP : ""}"`, WRITTEN = (() => {
  const dir = mkdtempSync(join(tmpdir(), "page-")), to = join(dir, "page.html"); execFileSync("python3", [join(DIR, "../tools/page_join.py"), resolve(process.argv[2] || join(DIR, "../../web/index.html")), to]);
  const page = readFileSync(to, "utf8"); rmSync(dir, {recursive: true}); return page.replace(/SPOT_APP = "[0-9a-f]*"/, IN_PAGE);
})();
// What makes a pilot's name is small files from here in every test page, so that no test fetches the real ones, and the runtime a stand-in that says every name as a tone.
// nameFiles.how: how each is sent to which page. ?named: a page that offers it at once.
const nameFiles = {asked: [], how: {}, bytes: {
  run: Buffer.from(`export const env = {wasm: {}}; export class Tensor { constructor(type, data, dims) { Object.assign(this, {type, data, dims}); } }
    export const InferenceSession = {create: async model => { if (new TextDecoder().decode(model) !== "the model" || new TextDecoder().decode(env.wasm.wasmBinary) !== "the runtime") throw Error("other files");
      return {run: async ({input_ids: {data}}) => ({waveform: {data: Float32Array.from({length: 2400 * data.length}, (_, i) => Math.sin(i * 2 * Math.PI / 110) * .3)}})}; }};`),
  style: Buffer.alloc(256 * 4 * 60), read: Buffer.concat([Buffer.from([2, 0, 0, 0, 0, 0, 0, 0]), Buffer.from("{}")]), words: Buffer.from(JSON.stringify({ana: "ˈænə", bo: "bˈO", kim: "kˈɪm", lars: "lˈɑɹz"})), wasm: Buffer.from("the runtime"), model: Buffer.from("the model")}};
const smallFiles = p => {
  const table = JSON.stringify(Object.entries(nameFiles.bytes).map(([k, b]) => [k, `/names/${k}`, b.length, createHash("sha256").update(b).digest("hex")])).replaceAll('"/names/', 'location.origin + "/names/');
  const own = p.replace(/return \[\["run"[^]*?\]\];/, () => `return ${table};`); if (p.includes("NAME_FILES") && !own.includes("/names/model")) throw Error("The table of files is not where it was"); return own;
};
// As the devices serve it (tools/page_short.py), with a way in for the test. That shortens the names in the page's script,
// so the test reaches them through an object that has each under its own: X("st.slots") is with that object around it.
const shortPage = change => {
  const dir = mkdtempSync(join(tmpdir(), "page-")), from = join(dir, "in.html"), to = join(dir, "out.html"), page = smallFiles(change(WRITTEN)), end = page.lastIndexOf("}\n</script>");   // the page's script is one block
  const names = JSON.parse(execFileSync(process.execPath, ["--expose-internals", "-e", `
    const {parse} = require("internal/deps/acorn/acorn/dist/acorn"), {body} = parse(require("fs").readFileSync(0, "utf8"), {ecmaVersion: "latest"}).body[0], out = [];
    const add = (p, set) => p && (p.type === "Identifier" ? out.push([p.name, set]) : p.type === "ObjectPattern" ? p.properties.forEach(x => add(x.value || x.argument, set)) : p.type === "ArrayPattern" ? p.elements.forEach(x => add(x, set)) : add(p.left || p.argument, set));
    for (const s of body) if (s.type === "VariableDeclaration") s.declarations.forEach(d => add(d.id, s.kind !== "const")); else if (s.id) add(s.id, true);
    console.log(JSON.stringify(out));`], {input: page.slice(page.lastIndexOf("<script>") + 8, end + 2), encoding: "utf8"}));
  const all = names.map(([n, set]) => `get ${n}() { return ${n}; }${set ? `, set ${n}(v) { ${n} = v; }` : ""}`).join(", ");
  writeFileSync(from, `${page.slice(0, end)}window.X = Function("PAGE_NAMES", "PAGE_CODE", "with (PAGE_NAMES) return eval(PAGE_CODE)").bind(null, {${all}});
    if (/quiet/.test(location.search)) { window.realAnnounce = announce; announce = () => {}; }\n${page.slice(end)}`);
  try { execFileSync("python3", [join(DIR, "../tools/page_short.py"), from, to], {stdio: ["ignore", "ignore", "inherit"]}); return readFileSync(to, "utf8"); }
  finally { rmSync(dir, {recursive: true}); }
};
const PAGE = shortPage(p => p);
const UPDATES = PAGE.replace("https://raw.githubusercontent.com/liltaket/c5-laptimer/firmware-updates/", "/mock/published/");   // ?published: from the mock, not GitHub
const refused = Object.fromEntries(Object.keys(nameFiles.bytes).map(k => [k, "refused"]));
const NAMED_LATER = p => { const own = p.replace("NAMES_LATER_MS = 10000", "NAMES_LATER_MS = 0"); if (own === p) throw Error("NAMES_LATER_MS is not where it was"); return own; };
let namedPage; const NAMED = () => namedPage ??= shortPage(NAMED_LATER);
const sleep = ms => new Promise(r => setTimeout(r, ms));
const profile = mkdtempSync(join(tmpdir(), "callouts-")), end = (sig, p = browser) => { try { return process.kill(-p.pid, sig); } catch { return false; } };   // end: a browser with the processes it started; 0: is any left
mkdirSync(process.env.TMPDIR = join(profile, "tmp"));   // what the browsers put beside their profile goes with it
// A mock of its own for each test that races, with the page under test before it. Its ETag changes with the firmware, as on the real servers.
// lost: what becomes of a device's answers: "refused" (nobody there), "silent" (no word), "deaf" (done, but no word of it) or a number: so many ms there and as many back, or a function (request, answer, ask) that sees to it all.
// holds: a function that is told of a question for the page itself, which then waits for its promise.
const mocks = [], servers = [], tags = [], lost = [], holds = [];
const opened = new AsyncLocalStorage();   // the pages of the test that runs, and its mocks
let mostMocks = 0; const mocksUp = () => mocks.filter(m => end(0, m));   // with the programs that they started
function serve(...args) {
  const i = mocks.length; if (i === ROOM) throw Error("No ports left: raise ROOM"); tags.push("one");
  mocks.push(spawn("python3", ["-I", join(DIR, "mock_server.py"), "--port", String(MOCK + i), ...args], {stdio: "ignore", detached: true})); opened.getStore()?.mocks.push(i); mostMocks = Math.max(mostMocks, mocksUp().length);
  servers.push(http.createServer((req, res) => {
    if (clouds.has(i) && req.url.startsWith("/api/links")) return clouds.get(i).answer(req, res);
    if (clouds.has(i) && /^\/($|\?)/.test(req.url)) return res.writeHead(200, {"Content-Type": "text/html; charset=utf-8", "Cache-Control": "no-cache"}).end(clouds.page ??= shortPage(p => p.replace(`const LINK_BY = "https:"`, `const LINK_BY = "http:"`)));
    if (spotifies.has(i) && (/^\/($|\?)/.test(req.url) || req.url.startsWith("/spotify/"))) return spotifies.get(i).answer(req, res);
    if (req.url === "/" || req.url.startsWith("/?")) return void (holds[i]?.(req) ?? Promise.resolve()).then(() => res.writeHead(200, {"Content-Type": "text/html; charset=utf-8", ETag: `"${tags[i]}"`, "Cache-Control": "no-cache"}).end(/[?&]published/.test(req.url) ? UPDATES : /[?&]named/.test(req.url) ? NAMED() : PAGE));
    if (req.url.startsWith("/names/")) {
      const what = req.url.slice(7), who = req.headers.host.split(".")[0], all = nameFiles.bytes[what], how = nameFiles.how[who]?.[what]; nameFiles.asked.push([who, what, `${req.url} ${JSON.stringify(req.headers)}`]);
      if (how === 404) return res.writeHead(404).end(); if (how === "refused") return res.destroy();
      res.writeHead(200, {"Content-Type": "application/octet-stream", "Content-Length": all.length}); if (!how) return res.end(all);
      if (how === "changed") return res.end(Buffer.from(all).fill(32, 0, 1)); res.write(all.subarray(0, 4)); return void (how === "cut" && setTimeout(() => res.destroy(), 300));   // or no more of it: "stuck"
    }
    const how = lost[i], ask = (then, ms = 0) => setTimeout(() => req.pipe(http.request({port: MOCK + i, host: "127.0.0.1", path: req.url, method: req.method, headers: req.headers}, then).on("error", () => res.destroy())), ms); if (typeof how === "function") return how(req, res, ask); if (how === "refused") return req.socket.destroy(); if (how === "silent") return;
    ask(r => { if (how === "deaf") return r.resume(); setTimeout(() => { res.writeHead(r.statusCode, r.headers); r.pipe(res); }, +how || 0); }, +how || 0);
  }).listen(PORT + i, "127.0.0.1"));
  return i;
}
async function stopMocks(which) {
  for (const i of which) { servers[i].close(); servers[i].closeAllConnections(); end("SIGTERM", mocks[i]); }
  for (let k = 0; which.some(i => end(0, mocks[i])); k++) { if (k === 50) which.forEach(i => end("SIGKILL", mocks[i])); if (k === 70) return; await sleep(100); }
}
execFileSync("python3", ["-I", join(DIR, "mock_host.py")], {stdio: "inherit"});   // once, before several mock servers want it
serve();   // 0: for the tests that do not race
// The browsers find no sound server, sound card or system voice, so no test is heard: --mute-audio does not cover Chrome's speech, and WebKit has no such switch.
// Firefox plays nothing at all without a sound server. It gets one of its own, whose only output goes nowhere; without PulseAudio on the computer the tests that listen are left out there.
const NOWHERE = join(profile, "none"), PULSE = process.env.PULSEAUDIO || "pulseaudio", SOUND = FIREFOX && !spawnSync(PULSE, ["--version"]).error && join(profile, "sound");
const sound = SOUND && spawn(PULSE, ["-n", "--daemonize=no", "--use-pid-file=no", "--exit-idle-time=-1", "-L", "module-null-sink", "-L", `module-native-protocol-unix socket=${SOUND} auth-anonymous=1`], {stdio: "ignore", detached: true, env: {...process.env, HOME: profile, XDG_RUNTIME_DIR: profile, DBUS_SESSION_BUS_ADDRESS: `unix:path=${NOWHERE}`}});
const SILENT = {...process.env, PULSE_SERVER: `unix:${SOUND || NOWHERE}`, PIPEWIRE_REMOTE: NOWHERE, SPEECHD_ADDRESS: `unix_socket:${NOWHERE}`, ALSA_CONFIG_PATH: NOWHERE};
// Without a graphics card Chrome gives WebGL only when it is asked to draw it itself: --enable-unsafe-swiftshader (Chromium's docs/gpu/swiftshader.md).
const browser = SAFARI ? null : FIREFOX ? firefox() : spawn(process.env.CHROME || "google-chrome", ["--headless=new", "--no-sandbox", "--mute-audio", "--no-first-run", "--enable-unsafe-swiftshader", `--remote-debugging-port=${DEBUG}`,
  `--user-data-dir=${profile}`, "--host-resolver-rules=MAP *.test 127.0.0.1", "--disable-background-timer-throttling", "--disable-renderer-backgrounding",
  "--disable-backgrounding-occluded-windows", "--window-size=1300,900", "about:blank"], {stdio: "ignore", env: SILENT, detached: true});
// With a profile of its own, where a tab behind the others is not slowed down.
function firefox() {
  const prefs = {"network.proxy.type": 1, "network.proxy.http": "127.0.0.1", "network.proxy.http_port": DEBUG, "media.volume_scale": "0.0", "media.autoplay.default": 0, "dom.min_background_timeout_value": 4, "dom.min_background_timeout_value_without_budget_throttling": 4, "dom.timeout.enable_budget_timer_throttling": false, "layout.throttled_frame_rate": 60,
    "datareporting.policy.dataSubmissionEnabled": false, "browser.shell.checkDefaultBrowser": false, "app.update.enabled": false, "app.normandy.enabled": false};
  writeFileSync(join(profile, "user.js"), Object.entries(prefs).map(x => `user_pref(${x.map(v => JSON.stringify(v)).join()});`).join("\n"));
  return spawn(process.env.FIREFOX || "firefox", ["--headless", "--no-remote", "--profile", profile, `--remote-debugging-port=${DEBUG + 1}`, "about:blank"], {stdio: "ignore", env: SILENT, detached: true});
}
process.on("exit", () => { if (browser) end("SIGKILL"); if (sound) end("SIGKILL", sound); mocks.forEach(m => end("SIGKILL", m)); });   // also after a crash, and when a browser cannot be started
// WebKit and Firefox have no names of their own for this computer: they go through a proxy, which knows them.
const proxy = (SAFARI || FIREFOX) && http.createServer((req, res) => { const {port, pathname, search} = new URL(req.url); req.pipe(http.request({port, host: "127.0.0.1", path: pathname + search, method: req.method, headers: req.headers}, r => { res.writeHead(r.statusCode, r.headers); r.pipe(res); r.on("close", () => r.complete || res.destroy()); }).on("error", () => res.destroy())); }).listen(DEBUG, "127.0.0.1");
const webkit = SAFARI && await createRequire(import.meta.url)("playwright").webkit.launch({env: SILENT, proxy: {server: `http://127.0.0.1:${DEBUG}`}});
async function tidy() {   // every process of a browser writes to its profile, Chrome up to 170 MB, until it has ended
  mocks.forEach(m => end("SIGTERM", m)); if (sound) end("SIGTERM", sound); if (proxy) { proxy.close(); proxy.closeAllConnections(); } if (SAFARI) await webkit.close(); else { end("SIGTERM"); for (let i = 0; end(0); i++) { if (i === 50) end("SIGKILL"); await sleep(100); } }
  rmSync(profile, {recursive: true, force: true}); if (existsSync(profile)) throw new Error(`Left behind: ${profile}`);
}
for (const [sig, n] of [["SIGINT", 2], ["SIGTERM", 15]]) process.on(sig, () => tidy().finally(() => process.exit(128 + n)));   // stopped halfway, as by timeout
process.on("uncaughtException", e => { console.error(e); tidy().finally(() => process.exit(1)); });
// Update packages as firmware/tools/ota_package.py makes them, but not signed: the mock does not look.
const OLD = "a31ed396d1626379", OLDER = "0b0b0b0b0b0b0b0b", NEW = "1111111111111111", GATE = "2222222222222222";   // the timer's build in the mock, one before it, and the new ones
const PUB = join(profile, "published");
function published() {
  const image = Buffer.alloc(3000, 7); image.writeUInt16LE(9, 12);   // an ESP32-S3's
  const part = (id, from, payload) => { const m = Buffer.alloc(196); m.write("C5U1"); m[4] = from ? 2 : 1; m.writeUInt32LE(image.length, 8); m.writeUInt32LE(payload.length, 12); createHash("sha512").update(image).digest().copy(m, 16, 0, 32); m.write(from || "", 84, "hex"); m.write(id, 92, "hex"); m.write("9.0.0", 100); return Buffer.concat([m, payload]); };
  const pack = (...parts) => Buffer.concat([Buffer.from("C5UP"), Buffer.from([1, parts.length, 0, 0]), ...parts]), whole = deflateSync(image);
  const timer = pack(part(NEW, "", Buffer.alloc(300000)), part(NEW, OLD, Buffer.alloc(40000)), part(NEW, OLDER, Buffer.alloc(30000))), gate = pack(part(GATE, "", whole));
  mkdirSync(join(PUB, "packages"), {recursive: true}); writeFileSync(join(PUB, "packages", "timer.c5u"), timer); writeFileSync(join(PUB, "packages", "gate.c5u"), gate);
  const v = {version: "9.0.0", date: "2026-12-22T00:00:00Z", notes: "One thing", protocol: 1};
  writeFileSync(join(PUB, "latest.json"), JSON.stringify({...v, id: NEW, package: "packages/timer.c5u", bytes: timer.length, min_station_protocol: 1, history: [{...v, id: NEW}, {...v, version: "1.2.3", id: OLD}, {...v, version: "1.2.2", id: OLDER}],
    parts: [{kind: "full", bytes: 300000}, {kind: "delta", from: OLD, bytes: 40000}, {kind: "delta", from: OLDER, bytes: 30000}], station: {...v, id: GATE, package: "packages/gate.c5u", bytes: gate.length, min_timer_protocol: 1, history: [{...v, id: GATE}]}}));
}
published();
async function until(what, f, ms = 15000) {
  let why = "", asked = 0, longest = 0;
  for (const t = Date.now(); Date.now() - t < ms; await sleep(100)) { const from = Date.now(), v = await Promise.resolve().then(f).catch(e => { why = e.message; }); asked++; longest = Math.max(longest, Date.now() - from); if (v) return v; }
  throw Error(`Timed out: ${what} ${why}`.trim() + (longest > 1000 ? ` (asked ${asked} times, one answer took ${(longest / 1000).toFixed(1)} s)` : ""));
}

// kind: ok, silent (no event at all), noend (starts, never ends), cut (fails after its start), fails (at once),
// novoices (a list of voices only in a frame), twice (tells of its start twice), robot (only eSpeak, as Firefox tells of it on Linux).
const ROBOTS = [["America, New York City", "en-US-NYC"], ["America", "en-US"], ["Great Britain", "en-GB"], ["Received Pronunciation", "en-GB-X-RP"], ["Caribbean", "en-029"]].flatMap(([where, lang]) => ["", "+Adam", "+male8", "+Mr_Serious"].map(as => [`English (${where})${as}`, lang]))
  .concat([["Swedish", "sv"], ["Swedish+anika", "sv"], ["German", "de"]]).map(([name, lang]) => ({name, lang, voiceURI: `urn:moz-tts:speechd:${encodeURI(name)}?${lang}`, localService: false, default: false}));
const SPEECH = (kind, local) => `{
  const heard = window.HEARD = []; window.CANCELS = 0; window.TIMES = []; window.PACE = 1;
  class Speech extends EventTarget {
    speaking = false; pending = false; paused = false; q = [];
    getVoices() { return ${kind === "novoices"} && window === top ? [] : [${kind === "robot" ? JSON.stringify(ROBOTS).slice(1, -1) : `{name: "Google US English", voiceURI: "Google US English", lang: "en-US", localService: false}`}, ${local ? `{name: "Basic", voiceURI: "basic", lang: "en-US", localService: true}` : ""}]; }
    speak(u) { this.q.push(u); if (!this.speaking) this.run(); }
    run() {
      const u = this.q[0]; this.speaking = !!u; if (!u) return;
      const kind = u.voice?.localService || ${kind === "novoices" || kind === "robot"} ? "ok" : ${JSON.stringify(kind)}, next = f => { if (this.q[0] !== u) return; this.q.shift(); f(); this.run(); };
      if (kind === "silent") return;
      if (kind === "fails") return setTimeout(next, 50, () => u.onerror?.({error: "network"}));
      setTimeout(() => {
        if (this.q[0] !== u) return;
        if (u.volume) { heard.push(u.text); TIMES.push([u.text, performance.now()]); } u.onstart?.({});
        if (kind === "twice") setTimeout(() => u.onstart?.({}), 400);
        if (kind === "cut") setTimeout(next, 200, () => u.onerror?.({error: "network"}));
        else if (kind === "ok" || kind === "twice" || !u.volume) setTimeout(next, /In less/.test(u.text) ? PACE * (450 + 55 * u.text.length) : 40 * u.text.length, () => { if (u.volume) TIMES.push(["end", performance.now()]); u.onend?.({}); });
      }, 100);
    }
    cancel() { CANCELS++; const u = this.q[0]; this.q = []; this.speaking = false; if (u && ${JSON.stringify(kind)} !== "silent") setTimeout(() => u.onerror?.({error: "interrupted"})); }
    resume() {}
  }
  Object.defineProperty(window, "speechSynthesis", {value: new Speech()});
  window.SpeechSynthesisUtterance = class { volume = 1; constructor(text) { this.text = text; } };
}`;
// What the page plays itself: the backup voice's clips, a pilot's recording and the chime.
const LISTEN = `{
  const items = audioItems, play = playAudio, ring = chime, call = callout, sound = tone; window.CALLED = [];
  audioItems = (list, pack) => { const keys = list.map(x => x[0]).filter(k => typeof k === "string"); if (keys.length) HEARD.push("backup " + keys.join(" ")); return items(list, pack); };
  playAudio = (list, ...rest) => { for (const x of list) if (x[0] !== pack?.buffer) HEARD.push("recording"); return play(list, ...rest); };
  chime = t => { HEARD.push("chime"); return ring(t); };
  tone = (hz, ms, ...rest) => { if (hz === 880 && ms === 650) TIMES.push(["tone", performance.now()]); return sound(hz, ms, ...rest); };   // the start tone
  callout = (job, age) => { if (!job.text) CALLED.push(job.name + " " + job.ms); return call(job, age); };
}`;
// Which callouts a tab takes, by key.
const KEEP = "{ window.TOOK = []; const turn = myTurn; myTurn = async key => { const mine = await turn(key); if (mine) TOOK.push(key); return mine; }; } 0";
const TEST_MS = (+process.env.MINUTES || 5) * 60000;   // a test that has not ended by then has lost an answer: it is named, and the others go on
// Chrome keeps a finger's events from a tab behind others, for over a minute if need be. A test with a finger has a window for each page.
async function ownWindow() {
  const {webSocketDebuggerUrl: url} = await fetch(`http://127.0.0.1:${DEBUG}/json/version`).then(r => r.json()), ws = new WebSocket(url); await new Promise(r => ws.onopen = r);
  const id = await new Promise(r => { ws.onmessage = ({data}) => { const m = JSON.parse(data); if (m.id) r(m.result.targetId); }; ws.send(JSON.stringify({id: 1, method: "Target.createTarget", params: {url: "about:blank", newWindow: true}})); }); ws.close();
  return until("its window", () => fetch(`http://127.0.0.1:${DEBUG}/json`).then(r => r.json()).then(all => all.find(x => x.id === id)));
}
const GONE = "the line to the browser is closed";   // what is sent on it then is dropped without a word: Node 22.24 closes one after 4096 messages
// A tab in either browser: js, go, tap, size, insets, finger, close, and the errors of its page. first: a script before the page's own.
async function chromeTab(first, finger) {
  const target = await (finger ? ownWindow() : until("Chrome", () => fetch(`http://127.0.0.1:${DEBUG}/json/new?about:blank`, {method: "PUT"}).then(r => r.json())));
  const ws = new WebSocket(target.webSocketDebuggerUrl); await new Promise(r => ws.onopen = r);
  let id = 0; const waiting = new Map(), errors = [];
  const cdp = (method, params = {}) => new Promise((r, no) => { if (ws.readyState > 1) return no(Error(GONE)); waiting.set(++id, m => m ? r(m) : no(Error(GONE))); ws.send(JSON.stringify({id, method, params})); });
  ws.onclose = () => waiting.forEach(r => r());
  ws.onmessage = ({data}) => {
    const m = JSON.parse(data);
    if (m.id) waiting.get(m.id)(m);
    else if (m.method === "Runtime.exceptionThrown") errors.push(m.params.exceptionDetails.exception?.description);
  };
  await cdp("Runtime.enable"); await cdp("Page.enable"); await cdp("Page.addScriptToEvaluateOnNewDocument", {source: first});
  return {errors, go: url => cdp("Page.navigate", {url}),
    js: async code => {
      const m = await cdp("Runtime.evaluate", {expression: `window.X(${JSON.stringify(code)})`, awaitPromise: true, returnByValue: true});
      if (m.error) throw Error(m.error.message);   // the page was left meanwhile
      if (m.result.exceptionDetails) throw Error(m.result.exceptionDetails.exception?.description);
      return m.result.result.value;
    },
    raw: expression => cdp("Runtime.evaluate", {expression}),   // also where there is no page of ours
    tap: async () => { for (const type of ["mousePressed", "mouseReleased"]) await cdp("Input.dispatchMouseEvent", {type, x: 700, y: 2, button: "left", clickCount: 1}); }, mouse: (x, y) => cdp("Input.dispatchMouseEvent", {type: "mouseMoved", x, y}),
    size: async (width, height, finger = true) => { await cdp("Emulation.setDeviceMetricsOverride", {width, height, deviceScaleFactor: 1, mobile: finger}); await cdp("Emulation.setTouchEmulationEnabled", {enabled: finger}); },   // finger: a phone's, where the page's margins are others too
    weigh: async () => { await cdp("HeapProfiler.collectGarbage"); const {nodes, jsEventListeners} = (await cdp("Memory.getDOMCounters")).result; return {heap: (await cdp("Runtime.getHeapUsage")).result.usedSize, nodes, listeners: jsEventListeners}; },   // after a round of cleaning
    insets: insets => cdp("Emulation.setSafeAreaInsetsOverride", {insets}),
    finger: async (at, ms) => { await cdp("Input.dispatchTouchEvent", {type: "touchStart", touchPoints: [at]}); await sleep(ms); await cdp("Input.dispatchTouchEvent", {type: "touchEnd", touchPoints: []}); },
    close: () => { waiting.clear(); ws.close(); return fetch(`http://127.0.0.1:${DEBUG}/json/close/${target.id}`); }};
}
// Firefox, through WebDriver BiDi: one connection for all windows.
const fox = {id: 0, waiting: new Map(), errors: new Map(), send: (method, params = {}) => new Promise((r, no) => { if (fox.ws.readyState > 1) return no(Error(GONE)); fox.waiting.set(++fox.id, [r, no, params.context || params.target?.context, opened.getStore(), method]); fox.ws.send(JSON.stringify({id: fox.id, method, params})); })};
async function foxStart() {
  fox.ws = await until("Firefox", () => new Promise((r, no) => { const ws = new WebSocket(`ws://127.0.0.1:${DEBUG + 1}/session`); ws.onopen = () => r(ws); ws.onerror = () => no(Error("does not listen")); }), 40000);
  fox.ws.onclose = () => { for (const [, no] of fox.waiting.values()) no(Error(GONE)); fox.waiting.clear(); };
  fox.ws.onmessage = ({data}) => {
    const m = JSON.parse(data), [r, no, context] = fox.waiting.get(m.id) || [];
    if (m.error === "no such frame" && !fox.errors.has(context)) return;   // asked of a page that its test has closed: Chrome says nothing then. Of an open one it is a fault.
    // A server elsewhere that is closed is a line in Firefox's console, as in the others', and no fault of the page.
    if (r) { fox.waiting.delete(m.id); m.type === "error" ? no(Error(m.message)) : r(m.result); } else if (m.method === "log.entryAdded" && m.params.type === "javascript" && m.params.level === "error" && !/\(Reason: CORS request did not succeed\)/.test(m.params.text)) fox.errors.get(m.params.source.context)?.push(m.params.text);
  };
  await fox.send("session.new", {capabilities: {}}); await fox.send("session.subscribe", {events: ["log.entryAdded"]});
}
// What this test's questions wait for, and what still answers: Firefox itself, or the same page when it is asked again.
async function foxStill() {
  const mine = [...fox.waiting.values()].filter(x => x[3] === opened.getStore()), said = p => Promise.race([p.then(() => "answers", e => `says ${e.message}`), sleep(5000).then(() => "is silent")]), page = mine.find(x => x[2])?.[2];
  return `Not answered by Firefox: ${mine.map(x => x[4]).join() || "nothing"}. Now Firefox ${await said(fox.send("session.status"))}${page ? `, its page ${await said(fox.send("script.evaluate", {expression: "1", target: {context: page}, awaitPromise: false}))}` : ""}`;
}
// In a tab behind the others Firefox's innerText can go on giving the text from before a change until something is measured, so a measure comes
// first. The page itself never reads innerText.
const FRESH = `{ const {get, ...rest} = Object.getOwnPropertyDescriptor(HTMLElement.prototype, "innerText"); Object.defineProperty(HTMLElement.prototype, "innerText", {...rest, get() { void this.ownerDocument.body?.offsetHeight; return get.call(this); }}); }`;
// Beside other tests a tab opens behind the others: Firefox may never answer for one in front when another takes its place meanwhile.
// A test that runs alone has its tab in front, as Firefox hardly draws one behind.
async function firefoxTab(first) {
  const {userContext} = await (opened.getStore().user ??= fox.send("browser.createUserContext")), {context} = await fox.send("browsingContext.create", {type: "tab", background: !opened.getStore().alone, userContext}), errors = []; fox.errors.set(context, errors);
  const size = (width, height) => fox.send("browsingContext.setViewport", {context, viewport: {width, height}}), at = (x, y) => ({type: "pointerMove", x: Math.round(x), y: Math.round(y)}), act = (pointerType, ...actions) => fox.send("input.performActions", {context, actions: [{type: "pointer", id: pointerType, parameters: {pointerType}, actions}]});
  await size(1300, 900); await fox.send("script.addPreloadScript", {functionDeclaration: `() => {${FRESH}${first}}`, contexts: [context]});
  return {errors, go: url => fox.send("browsingContext.navigate", {context, url, wait: "none"}), size,
    js: async code => {
      const m = await fox.send("script.evaluate", {expression: `(async () => JSON.stringify(await window.X(${JSON.stringify(code)})))()`, target: {context}, awaitPromise: true});
      if (m.type === "exception") throw Error(m.exceptionDetails.text); return m.result.value === undefined ? undefined : JSON.parse(m.result.value);
    },
    raw: expression => fox.send("script.evaluate", {expression, target: {context}, awaitPromise: false}),
    mouse: (x, y) => act("mouse", at(x, y)), tap: () => act("mouse", at(700, 2), {type: "pointerDown", button: 0}, {type: "pointerUp", button: 0}), finger: ({x, y}, ms) => act("touch", at(x, y), {type: "pointerDown", button: 0}, {type: "pause", duration: ms}, {type: "pointerUp", button: 0}),
    type: text => fox.send("input.performActions", {context, actions: [{type: "key", id: "keys", actions: [...text].flatMap(value => [{type: "keyDown", value}, {type: "keyUp", value}])}]}),
    close: () => { fox.errors.delete(context); return fox.send("browsingContext.close", {context}); }};
}
// Linux's WebKit plays with GStreamer, which can take the page down with it. Whether it has a decoder for the film differs from computer to
// computer: here it is given none to play, and says so as one without does. No test in WebKit is about the film.
const NO_FILM = process.platform === "linux" ? `Object.defineProperty(HTMLMediaElement.prototype, "src", {set() {}}); Object.assign(HTMLMediaElement.prototype, {load() {}, play: () => Promise.reject(new DOMException("No film here", "NotSupportedError"))});` : "";
// The pages of one test share what the browser keeps, as tabs do.
async function webkitTab(first, finger) {
  const context = await (opened.getStore().context ??= webkit.newContext({viewport: {width: 1300, height: 900}, hasTouch: finger})), tab = await context.newPage(), errors = []; tab.on("pageerror", e => errors.push(e.stack || e.message)); await tab.addInitScript(NO_FILM + first);
  return {errors, go: url => tab.goto(url, {waitUntil: "commit"}), js: code => tab.evaluate(c => window.X(c), code), raw: code => tab.evaluate(code), tap: () => tab.mouse.click(700, 2), mouse: (x, y) => tab.mouse.move(x, y),
    size: (width, height) => tab.setViewportSize({width, height}), finger: at => tab.touchscreen.tap(at.x, at.y), close: () => tab.close()};
}
async function open(host, {kind = "ok", local = false, mock = 0, voice = true, path = "?mode=practice&quiet", first = "", ready = true} = {}) {
  const store = opened.getStore(), url = `http://${host}.test:${PORT + mock}/${path}`, tab = await (SAFARI ? webkitTab : FIREFOX ? firefoxTab : chromeTab)(first + SPEECH(kind, local) + (voice ? "" : `Object.defineProperty(window, "SpeechSynthesisUtterance", {value: undefined});`), /\.phone\(/.test(opened.getStore().test)), {errors} = tab, js = code => { store.asked = code; return tab.js(code); };
  await until("the mock", () => fetch(`http://127.0.0.1:${MOCK + mock}/`).then(r => r.ok));
  await tab.go(url);
  if (!ready) { opened.getStore().push(tab); return {...tab, js, url, port: PORT + mock, put: (k, v) => tab.raw(`localStorage.setItem(${JSON.stringify(k)}, ${JSON.stringify(v)})`)}; }
  await until("the page", () => js("!!st?.slots")).catch(async e => { throw Error(`${e.message} ${errors} ${await Promise.race([js("JSON.stringify([document.readyState, Math.round(performance.now()), reachable, stale, refreshing, uploading, fault, loopSaid, !!st])").catch(e => e.message), sleep(5000).then(() => "the page is silent")])}`); });
  await js(LISTEN); await js("initialAudio.then(() => 1)");
  const page = {js, errors, stop: async () => { await js("window.loopWas ??= loop; loop = () => {}; 0"); await until("no question on its way", () => js("!refreshing")); await js("clearTimeout(loopT); 0"); }, go: () => js("loop = loopWas; loop(); 0"),   // it asks the timer nothing meanwhile
    heard: () => js("HEARD"), clear: () => js("HEARD.length = 0"),
    tap: tab.tap, mouse: tab.mouse, size: tab.size,
    // A phone, and a finger on it: on the middle of what the selector finds, or again on a place it returned.
    // The page was loaded wide, where the view slides in; a tab behind others would never finish that.
    phone: async (width = 390, height = 844) => { await tab.size(width, height); await until("the phone's layout", () => js(`innerWidth === ${width} && narrow.matches === ${width <= 720}`)); await js(`$("main").getAnimations().forEach(a => a.finish())`); await sleep(300); },
    insets: async insets => { await tab.insets(insets); await sleep(200); },
    touch: async (at, ms = 40) => {
      if (typeof at === "string") {   // where it stays for two frames
        let saw; at = await until(at, async () => { saw = await js(`(async () => {
          const e = document.querySelector(${JSON.stringify(at)}), frame = () => new Promise(requestAnimationFrame), mid = () => { const r = e.getBoundingClientRect(); return {x: Math.round(r.left + r.width / 2), y: Math.round(r.top + r.height / 2)}; };
          e.scrollIntoView({block: "center"}); const from = mid(), t0 = performance.now(); await frame(); await frame(); const to = mid(), hit = document.elementFromPoint(to.x, to.y);
          return {from, to, frames_ms: Math.round(performance.now() - t0), hit: e.contains(hit) || String(hit?.outerHTML).slice(0, 90)}; })()`);
          return saw.hit === true && saw.from.x === saw.to.x && saw.from.y === saw.to.y && saw.to; }).catch(e => { throw Error(`${e.message} ${JSON.stringify(saw)}`); });
      }
      await tab.finger(at, ms); return at;
    },
    close: tab.close};
  opened.getStore().push(page); return page;
}
// The start call: over before the tone, which comes within what it said. Tells the time between them.
function inTime(times, less) {
  const [[text, from], [end, over], [tone, at]] = times, gap = at - over;
  if (end !== "end" || tone !== "tone") throw Error(`Not a whole call and then the tone: ${JSON.stringify(times)}`);
  if (gap < 200 || gap > less * 1000) throw Error(`The tone came ${Math.round(gap)} ms after "${text}"`);
  console.log(`      ${text} (${((over - from) / 1000).toFixed(1)} s) Tone ${(gap / 1000).toFixed(1)} s later`);
}
async function racer(host, {min = 2, max = 5, args = [], random, pace = 1, ...rest} = {}) {
  const t = await open(host, {mock: serve(...args), path: "?mode=race&quiet", ...rest}); await t.tap();
  await until("the race", () => t.js("!!st.race"));
  await t.js(`PACE = ${pace}; { const send = command; window.SENT = []; command = (body, ...more) => { SENT.push(body); return send(body, ...more); }; }`);
  if (random != null) await t.js(`Math.random = () => ${random}`);
  await t.js(`command("cmd=format&end_by=laps&laps=3&holeshot=0&min_lap_ms=3000&delay_min=${min}&delay_max=${max}&auto=0")`);
  await until("the format", () => t.js(`st.race.format.delay_max === ${max} && st.race.format.delay_min === ${min}`));
  await until("silence", () => t.js("!trying")).catch(() => {}); await t.js("HEARD.length = TIMES.length = SENT.length = 0");
  return t;
}
// A dongle's page in Practice with nobody on the air and two timers, whose starts have the same number. laps(): of each who has flown any, the name and each lap's ms.
const lapsOf = t => t.js(`practiceView().rows.filter(r => r.n).map(r => [r.p.name, ...r.laps].join(" "))`);
// Loaded again, and the old page gone: WebKit ends what it is asked meanwhile.
async function reloaded(t) { await t.js("window.old = 1; setTimeout(() => location.reload()); 0"); await until("the page again", () => t.js("!window.old").catch(() => false)); }
// now: not before whoever sat down last did, for an answer that comes late sets the page's clock back.
async function twoTimers(name, scene = "pair?scene=two&hear_s=0&same_boot=1") {
  const i = serve("--gate"), at = `http://127.0.0.1:${MOCK + i}`, set = q => fetch(`${at}/mock/${q}`, {method: "POST"}); await until("the mock", () => set("air?empty=1").catch(() => null)); await set(`${scene}&empty=1`); await set("pass?forget=1");
  const t = await open(name, {mock: i}); await until("read", () => t.js("!!ties?.id && !!kept")); await t.js("prefs.minLap = 3000; savePrefs(); 0");
  return {i, at, t, set, ids: ["1A2B3C4D", "5D5D5D5D"], laps: () => lapsOf(t), now: () => t.js("Math.max(Math.round(timerNow()), ...flewLog().map(x => x[0]))"), fly: (seat, ...ms) => set(`pass?seat=${seat}&ms=${ms.join()}`), sit: (who, seat) => t.js(`sit((pilotNamed("${who}") || addPerson("${who}")).id, ${seat}); 0`),
    use: async id => { await t.js(`tieDo("do=use&id=${id}")`); await until("heard", () => t.js(`inUse()?.id === "${id}" && online() && !!st.slots`)); await sleep(700); }};
}
// Signal with several timers: Start gate counts, and Back field has other channels and another detection.
async function signals(name, scene = "two") {
  const mock = serve("--gate"), at = `http://127.0.0.1:${MOCK + mock}`, post = (path, body) => fetch(at + path, {method: "POST", body}), A = "1A2B3C4D", B = "5D5D5D5D", cmd = (id, q) => post("/api/cmd", `${q}&timer=${id}`), read = id => fetch(`${at}/api/state?timer=${id}`).then(r => r.json());
  await until("the mock", () => post(`/mock/pair?scene=${scene}&hear_s=0`).catch(() => null)); const set = async (id, list) => { for (let i = 0; i < 8; i++) await cmd(id, `cmd=slot&seat=${i}&on=${+!!list[i]}&mhz=${list[i] || 5865}&t=${id === A ? 2500 : 2150}`); };
  await set(A, {0: 5658, 1: 5695, 3: 5769}); await set(B, {0: 5740, 1: 5695, 2: 5732}); await cmd(B, "cmd=detect&mode=auto"); if (scene === "four") for (const id of ["77E0A102", "0C0C0C0C"]) await set(id, {0: 5658, 1: 5695, 3: 5769});
  const t = await open(name, {mock, path: "?mode=practice&quiet#signal"}), front = () => t.js(`Object.defineProperty(document, "hidden", {value: false, configurable: true}); 0`);   // a tab behind the others asks nothing of the timers beside
  await front(); await until("both are read", () => t.js(`!!kept && crew()?.every(x => stateOf(x.id)?.slots) && !!$("sync")?.querySelector(".btn")`)); await t.js(`sit((pilotNamed("Anna") || addPerson("Anna")).id, 0); 0`);
  return {t, A, B, front, post, cmd, slot: async (id, i) => (await read(id)).slots[i], all: async id => { const s = await read(id); return {slots: s.slots, mode: s.detect.mode, drop: s.detect.drop}; }, bar: () => t.js(`[...document.querySelectorAll("#tsw button")].map(b => b.querySelector("b").textContent + (b.getAttribute("aria-pressed") === "true" ? "*" : ""))`),
    show: async id => { await t.js(`document.querySelector('[data-sigof="${id}"]').click()`); await until("its cards", () => t.js("!!document.querySelector('[data-sc]')")); },
    press: async (act, id) => { const q = `[data-sync=${act}]${id ? `[data-id="${id}"]` : ""}`; await until(`the button ${act}`, () => t.js(`!!document.querySelector('${q}:not(:disabled)')`)); await t.js(`document.querySelector('${q}').click()`); },
    rows: ticks => t.js(`[...document.querySelectorAll(".syto li")].map(l => { const chip = l.querySelector(".chip")?.textContent, w = [...l.querySelectorAll("span:has(> .oldnew)")].map(s => (s.querySelector("small") ? s.querySelector("small").textContent + " " : "") + s.querySelector("s").textContent + " > " + s.querySelector(".oldnew b").textContent + (${!!ticks} ? s.querySelector(":scope > i")?.textContent || "" : "")); return (chip ? chip + " " : "") + l.querySelector("b").textContent + ": " + w.join(", "); })`)};
}
// The dongle's page in Settings at its timers, in a scene of mock_pair.py.
async function tied(name, scene = "new", more = "", published = false, how = {}) {
  const i = serve("--gate", ...published ? ["--published", PUB] : []), at = `http://127.0.0.1:${MOCK + i}`, set = q => fetch(`${at}/mock/pair?${q}`, {method: "POST"}); await until("the mock", () => set(`scene=${scene}&find_s=3&${more}`));
  const t = await open(name, {mock: i, path: published ? "?published&quiet" : "?mode=practice&quiet", ...how}); await until("asked", () => t.js("ties !== null && online()")); await t.js(`location.hash = "settings"`); await until("Settings", () => t.js(`!!document.querySelector("[data-goto=link]")`)); await t.js(`document.querySelector("[data-goto=link]").click()`); await sleep(300);
  // The owner's name typed, or a pilot's button; then the timer's name as it stands, or another.
  const type = (form, v) => t.js(`{ const i = $("${form}").querySelector("input"); i.value = ${JSON.stringify(v)}; i.dispatchEvent(new Event("input", {bubbles: true})); $("${form}").requestSubmit(); }`);
  const owner = async (v, club) => { await until("asked for the owner", () => t.js(`!!$("pairown")`)); if (await t.js(`!$("pairown").querySelector("input")`)) await t.js(`document.querySelector("[data-tie=ownnew]").click()`); if (club) await t.js(`document.querySelector("[data-tie=kind][data-id=club]").click()`); await type("pairown", v); };
  // left: what the setup still asks for after it, all of it when it is null.
  const named = async (v, left = "goggles") => { await until("asked for the timer's name", () => t.js(`!!$("pairname")`)); if (left != null) await t.js(`keepWrite("c5setup", "${left}"); 0`); const as = await t.js(`$("pairname").querySelector("input").value`); await (v ? type("pairname", v) : t.js(`$("pairname").requestSubmit()`)); return as; };
  const added = async () => { for (const [x, act] of [["Is this your timer?", "blink"], ["Same on the timer?", "add"]]) { await until(x, () => t.js(`document.querySelector("#pair .say h1")?.textContent === ${JSON.stringify(x)} && !document.querySelector("#pair .go").disabled`)); await t.js(`document.querySelector('#pair .go').click()`); } await until("added", () => t.js(`!!document.querySelector("#pair .plate")`)); };
  // Out of the setup, which ends in Practice, and back to the timers in Settings.
  const skip = async () => { await t.js(`document.querySelector('#pair [data-su="skip"]').click(); 0`); await until("Practice", () => t.js(`!$("pair") && view === "timing" && mode === "practice"`), 6000); await t.js(`location.hash = "settings"; 0`); await until("Settings", () => t.js(`!!document.querySelector("[data-goto=link]")`)); await t.js(`document.querySelector("[data-goto=link]").click()`); };
  return {t, i, skip, set, air: q => fetch(`${at}/mock/air?${q}`, {method: "POST"}), api: path => fetch(at + path).then(r => r.json()).catch(() => null), station: q => fetch(`${at}/mock/station?${q}`, {method: "POST"}), owner, named, added, lose: how => { lost[i] = how; }, goggles: () => fetch(`${at}/api/goggles`).then(r => r.json()), pair: () => fetch(`${at}/api/pair`).then(r => r.json()), said: x => until(x, () => t.js(`[...document.querySelectorAll("#pair h1")].some(e => e.textContent === ${JSON.stringify(x)})`)),
    press: async (act, id) => { const s = `[data-tie="${act}"]${id ? `[data-id="${id}"]` : ""}:not(:disabled)`; await until(`the button ${act}`, () => t.js(`(e => !!e && (e.click(), true))(document.querySelector('${s}'))`)); }};
}
// Why the browser gives no WebGL, in its own words; "" when it does. It has five seconds, as one that has just started can need some.
const noWebgl = t => t.js(`(async () => { for (let k = 0, why = "no reason given"; ; k++) { const c = document.createElement("canvas"); c.addEventListener("webglcontextcreationerror", e => { why = e.statusMessage || why; });
  if (c.getContext("webgl")) return ""; if (k === 20) return why; await new Promise(r => setTimeout(r, 250)); } })()`);
// Several timers without a course, the second on another channel than the rest. Before that the dongle is one that follows a single timer.
async function apart(scene) {
  const all = await tied("apart", scene, "find_s=1"), {t} = all, at = MOCK - PORT + +await t.js("location.port");
  const rows = () => t.js(`[...document.querySelectorAll("#mytimers .mt")].map(x => [x.querySelector("small"), x.querySelector(".lk")].map(e => e?.textContent || "").join(", "))`), help = () => t.js(`[...document.querySelectorAll("#mytimers .keeper p")].map(x => x.textContent).filter(x => /^Not heard/.test(x))`), again = () => t.js("followedAt = -Infinity; 0"), follow = q => fetch(`http://127.0.0.1:${at}/mock/course?${q}`, {method: "POST"});
  await until("its timers", () => t.js("ties.timers.length > 1")); await follow("follow=none"); await t.js("followed = null; 0"); await again(); await until("asked", () => t.js("followed === false")); same("nothing said", [(await rows()).filter(x => /channel/.test(x)), await help()], [[], []]);
  await follow("follow=channel"); await t.js("followed = null; 0"); await again(); return {...all, follow, again, rows, help};
}
// A dongle that follows several timers. lines(): each timer as it stands in Settings; corner(): its links, the words, and what a mouse is told.
async function several(name, scene) {
  const i = serve("--gate"), at = `http://127.0.0.1:${MOCK + i}`, set = q => fetch(`${at}/mock/${q}`, {method: "POST"}); await until("the mock", () => set(`pair?scene=${scene}`).catch(() => null));
  const t = await open(name, {mock: i, path: "?mode=practice&quiet"}); await until("the timers, and what the dongle says of them", () => t.js("online() && !!st.slots && !!ties && (ties.timers.length < 2 || !!followed)"));
  const settings = async () => { await t.js(`location.hash = "settings"; 0`); await until("Settings", () => t.js(`!!document.querySelector("[data-goto=link]")`)); await t.js(`document.querySelector("[data-goto=link]").click()`); await until("the timers", () => t.js(`!!course && !!document.querySelector("#mytimers .card")`)); };
  return {t, i, set, settings, course: () => fetch(`${at}/api/course`).then(r => r.json()), again: async q => { await set(q); await t.js("followedAt = -Infinity; askFollowed()"); },
    corner: () => t.js(`(() => { const e = document.querySelector("[data-si=link]"); return [[...e.querySelectorAll(".marks > *")].map(x => x.querySelector(".bars")?.className.slice(-1) ?? "?").join(""), e.querySelector("small").textContent, e.title]; })()`),
    lines: () => t.js(`[...document.querySelectorAll("#mytimers .mtw")].map(e => [...["b", "small", ".lk", ".gg text"].map(s => e.querySelector(".mt").querySelector(s)?.textContent ?? ""), [...e.querySelectorAll(".mtd .btn")].map(x => x.textContent + (x.disabled ? " off" : "")).join(" + ")].join(", "))`),
    press: async (act, id) => { const s = `#mytimers [data-${act}]${id ? `:is([data-id="${id}"], .mtw:has([data-id="${id}"]) *)` : ""}:enabled`; await until(`the button ${act}`, () => t.js(`(e => !!e && (e.click(), true))(document.querySelector('${s}'))`)); }};
}
// The page with an address for live links, and a server for them that does what cloud/worker answers, as far as the page can tell.
// how: "up", "off" (no coverage), "busy" (503) or "slow" (no answer at all). code: what opens a link there. line: what is pasted in Settings, the whole of it when nothing else is said.
const clouds = new Map();
// What Spotify's terms want beside every Connect: the words, and where the two links lead.
const AGREED = ["By connecting you agree to the terms. Your data is handled as the privacy policy says.", true, "terms #terms, privacy policy #privacy"], agreed = (t, at) => t.js(`(e => [e.textContent, e.checkVisibility() && getComputedStyle(e).display === "block", [...e.querySelectorAll("a")].map(a => a.textContent + " " + a.href.replace(SPOT_RETURN, "")).join(", ")])(document.querySelector("${at}"))`);
// A made-up Spotify for one person beside mock i, and the page that brings people back from it. Its state follows a command after 100 ms. no: the answer at the sign-in is no; barred: signed in, but the player answers 403 with this. hold: somebody is still at its sign-in. app: the Client ID in the page. here: false for the page's own list of addresses, which has none of the tests'.
const spotifies = new Map(), NOT_ADDED = "Check settings on https://developer.spotify.com/dashboard, the user may not be registered.", IN_FRONT = `Object.defineProperty(document, "hidden", {value: false, configurable: true});`;   // a hidden tab asks Spotify nothing, and Firefox has the tests' tabs behind each other
function tunes(i, app = OUR_APP, here = true) {
  const s = {playing: true, vol: 60, at: 0, commands: [], signin: null, signedIn: 0, no: false, barred: "", renewed: [], asked: 0, hold: false, slow: 0}, later = f => setTimeout(f, 100); spotifies.set(i, s);
  s.answer = async (req, res) => {
    const url = new URL(req.url, "http://x"), say = (code, body, kind = "application/json") => res.writeHead(code, {"Content-Type": kind, "Cache-Control": "no-cache"}).end(typeof body === "string" ? body : JSON.stringify(body)), what = url.pathname.slice(9), go = to => res.writeHead(302, {Location: to}).end();
    if (url.pathname === "/") return say(200, spotifies[`page${app}${here}`] ??= shortPage(p => [[IN_PAGE, `SPOT_APP = "${app}"`], [`SPOT_RETURN = "https://liltaket.github.io/c5-laptimer/return/"`, `SPOT_RETURN = location.origin + "/spotify/back"`], [`"https://accounts.spotify.com"`, `location.origin + "/spotify"`], [`"https://api.spotify.com/v1/me/player"`, `location.origin + "/spotify/player"`], ...(here ? [[`!location.port && SPOT_HOST.test(`, `/\\.test$/.test(`]] : [])].reduce((p, [a, b]) => { if (p.split(a).length !== 2) throw Error(`${a} is not where it was`); return p.replace(a, () => b); }, p)), "text/html; charset=utf-8");
    if (what === "authorize") { s.signin = Object.fromEntries(url.searchParams); if (s.hold) return say(200, "Sign in", "text/plain"); return go(`${s.signin.redirect_uri}?${new URLSearchParams({...(s.no ? {error: "access_denied"} : {code: "the-code"}), state: s.signin.state})}`); }
    if (what === "back") return go(`/#spotify${url.search}`);
    let body = ""; for await (const x of req) body += x; await sleep(s.slow); const q = new URLSearchParams(body);
    if (what === "api/token" && q.get("grant_type") === "refresh_token") { s.renewed.push(q.get("client_id")); return say(200, {access_token: `access-${++s.signedIn}`, expires_in: 3600}); }
    if (what === "api/token") {
      const right = q.get("client_id") === app && s.signin?.client_id === app && q.get("code") === "the-code" && createHash("sha256").update(q.get("code_verifier") ?? "").digest("base64url") === s.signin?.code_challenge && q.get("redirect_uri") === s.signin.redirect_uri;
      return right ? say(200, {access_token: `access-${++s.signedIn}`, refresh_token: "refresh", expires_in: 3600}) : say(400, {error: "invalid_grant"});
    }
    if (req.headers.authorization !== `Bearer access-${s.signedIn}`) return say(401, {error: {status: 401}}); s.asked++; if (s.barred) return say(403, s.barred);
    if (req.method === "GET") return say(200, {is_playing: s.playing, progress_ms: 5000, item: {name: ["One <b>bold</b>", "Two"][s.at], uri: `t:${s.at}`, duration_ms: 200000, artists: [{name: "Somebody"}], album: {images: []}}, actions: {disallows: {}}, device: {id: "d", volume_percent: s.vol, supports_volume: true}});
    const v = url.searchParams.get("volume_percent"); s.commands.push(what.slice(7) + (v ?? "")); later(() => v ? s.vol = +v : what.endsWith("next") ? s.at = 1 : s.playing = what.endsWith("play")); res.writeHead(204).end();
  };
  return s;
}
async function sharing(name, {path = "?mode=practice&quiet", line, args = []} = {}) {
  const i = serve(...args), links = new Map(), c = {how: "up", mock: `http://127.0.0.1:${MOCK + i}`, asked: 0, watching: 0, links, held: [], code: "K7QM-2XWD", refuse: "", base: `http://127.0.0.1:${PORT + i}`, last: () => [...links.values()].at(-1)}; clouds.set(i, c);
  c.answer = async (req, res) => {
    let text = ""; for await (const d of req) text += d;
    const say = (code, body) => res.writeHead(code, {"Content-Type": "application/json", "Access-Control-Allow-Origin": "*"}).end(JSON.stringify(body)), [, id, what] = req.url.match(/^\/api\/links\/?([^/]*)\/?(.*)$/), b = JSON.parse(text), l = links.get(id); c.asked++;
    if (c.how === "off") return req.socket.destroy(); if (c.how === "slow") return c.held.push(res); if (c.how === "busy") return say(503, {error: "closed"});
    if (!id && b.code !== c.code) return say(403, {error: "code"}); if (!id && c.refuse) return say(429, {error: c.refuse});
    if (!id) { const n = {id: `link${links.size}`, key: `secret${links.size}`, n: 0, laps: new Map(), twice: 0, sets: 0, ended: false}; links.set(n.id, n); return say(201, {id: n.id, key: n.key, url: `https://laps.test/l#${n.id}`, qr: {n: 21, rows: Array(21).fill("155555")}, ends: Date.now() + 432e5, gone: Date.now() + 648e6}); }
    if (!l) return say(404, {error: "gone"}); if (b.key !== l.key) return say(403, {error: "key"}); if (what === "erase") { links.delete(id); return say(200, {}); }
    if (l.ended) return say(410, {error: "ended"}); if (b.n !== l.n + 1) return say(409, {n: l.n});
    l.n = b.n; if (b.set) l.sets++; for (const d of b.del) l.laps.delete(d.id); for (const x of b.put) { if (l.laps.has(x.id)) l.twice++; l.laps.set(x.id, x); } l.ended = !!b.end; say(200, {n: l.n, ends: Date.now() + 432e5, watching: c.watching});
  };
  const tab = async (host = name) => { const t = await open(host, {mock: i, path}); await until("laps", () => t.js("!!shareView()")); return t; }, t = await tab(); if (line !== null) await t.js(`linkGiven(${JSON.stringify(line ?? `${c.base}/#${c.code}`)})`);
  // The card fades in, which a tab behind others would never finish.
  const press = async (x, on = t) => { const b = `document.querySelector('[data-share="${x}"]')`; await on.js(`openShare(true), $("shcard").getAnimations().forEach(a => a.finish())`); await until(`the button ${x}, to be seen`, () => on.js(`${b}?.checkVisibility({visibilityProperty: true, opacityProperty: true})`)); await on.js(`${b}.click()`); };
  return {t, c, tab, press, laps: (on = t) => on.js("shareView().laps.length"), says: (x, on = t) => until(x, () => on.js(`$("shcard").innerText.includes(${JSON.stringify(x)}) || shareSays().join(" ").includes(${JSON.stringify(x)})`))};
}
// The dongle's page and the simulator (mock_sim.py): state(what) waits for what is said, sim() is the mock's /api/sim.
async function simmed(name, more = "", path) {
  const i = serve("--gate"), at = `http://127.0.0.1:${MOCK + i}`, mock = x => fetch(`${at}/mock/${x}`, {method: "POST"}), post = (x, body) => fetch(`${at}/api/${x}`, {method: "POST", body: Object.entries(body).map(x => x.join("=")).join("&")}).then(r => r.json());
  await until("the mock", () => mock(`sim?${more}`)); const t = await open(name, {mock: i, path}); await t.tap(); await until("asked", () => t.js("sim !== null && !!ties && online()"));
  return {t, at, mock, post, sim: () => fetch(`${at}/api/sim`).then(r => r.json()), press: async (x, first = "") => { const b = `document.querySelector('[data-sim="${x}"]')`; if (!["controller", "key"].includes(x)) await t.js("openPop(true)"); await until(`the button ${x}`, () => t.js(`!!${b}`)); await t.js(`${first}; ${b}.click()`); },   // first: done at the same moment, so that no lap comes in between
    state: (x, ms) => until(x, () => t.js(`simSays().join(" ").includes(${JSON.stringify(x)})`), ms).catch(async e => { throw Error(`${e.message}: ${await t.js(`simSays().join(" ")`)}`); }),
    uid: () => post("goggles", {pilot: "sim", uid: "1,2,3,4,5,6"}).then(() => t.js("askGog()"))};
}
// The dongle's page with an update for both devices.
async function updater(host) {
  const mock = serve("--gate", "--published", PUB), at = `http://127.0.0.1:${MOCK + mock}`, get = path => fetch(at + path).then(r => r.json()).catch(() => null);
  await until("the mock", () => get("/api/ota")); for (const k of ["modem", "heard", "race", "github"]) await fetch(`${at}/mock/station?${k}_s=0.5`, {method: "POST"});
  const t = await open(`update-${host}`, {mock, path: "?published#update"}), hero = () => t.js("$('uphero')?.innerText || ''"), station = async () => (await get("/api/station"))?.firmware ?? {}, ota = async () => await get("/api/ota") ?? {};
  return {t, i: mock, hero, station, ota, mock: what => fetch(`${at}/mock/${what}`, {method: "POST"}),
    press: async () => { await until("Update both", () => t.js("!!$('upbtns')?.querySelector('[data-act=fwboth]:enabled')")); await t.js("document.querySelector('[data-act=fwboth]').click()"); },
    both: async () => {
      await until("both said to be new", async () => /Both the dongle and the timer now run 9.0.0/.test(await hero()), 60000); await until("both new", async () => (await station()).id === GATE && (await ota()).timer?.id === NEW);
    }};
}
// Anna on R1 and Erik on R2, the other channels off; SENT has the commands from then on.
async function twoPilots(host, path) {
  const t = await open(host, {mock: serve(), path}); await t.tap();
  for (let i = 0; i < 8; i++) await t.js(`command("cmd=slot&seat=${i}&on=${+(i < 2)}&mhz=" + st.slots[${i}].mhz + "&t=" + st.slots[${i}].t)`);
  await until("two channels", () => t.js("seatsOn().join() === '0,1'"));
  await t.js(`{ prefs.profiles = []; prefs.heats = [{}]; prefs.raceUse = null; }`); for (const n of ["Anna", "Erik"]) await t.js(SEAT(n));
  await t.js(`{ const send = command; window.SENT = []; command = (body, ...more) => { SENT.push(body); return send(body, ...more); }; }`);
  return t;
}
// Chrome hides a tab behind the others, and a hidden page lets the screen go: as if this one were in front.
const inFront = t => t.js(`Object.defineProperty(document, "hidden", {get: () => !!window.BEHIND})`);
// What is said of the last of these laps of the first pilot, flown just now, with these switches on ("name time"). dropped: laps the session leaves out. rival: a lap the second pilot flew before.
const switched = on => `Object.assign(prefs.callouts, ${JSON.stringify(Object.fromEntries(["name", "time", "diff", "best"].map(k => [k, on.split(" ").includes(k)])))})`;
async function lapSaid(t, on, laps, {dropped = [], rival = 0, who = {name: "Bruno"}} = {}) {
  await until("silence", () => t.js("!queue.length && !calling && !trying")); await t.clear();
  await t.js(`{ refreshing = true; clearTimeout(loopT); prefs.profiles = ${JSON.stringify(who ? [{id: "one", ...who}] : [])}; prefs.seated[0] = ${JSON.stringify(who ? "one" : "")}; prefs.flew = {}; ${switched(on)}; const laps = ${JSON.stringify(laps)}, all = flown;
    let ms = Math.round(timerNow()) - 100; const list = [{boot: boot(), seat: 0, ms, n: 0, peak: 0}]; for (const l of [...laps].reverse()) list.unshift({...list[0], ms: ms -= l});
    if (${rival}) list.unshift({...list[0], seat: 1, ms: ms - ${rival} - 50}, {...list[0], seat: 1, ms: ms - 50});
    passes.splice(0, passes.length, ...list); flownOf = null;
    flown = () => new Map([...all()].map(([who, l]) => [who, l.map((x, i) => ${JSON.stringify(dropped)}.includes(i - 1) ? {...x, lap: 0} : x)]));
    realAnnounce([list.at(-1)]); flown = all; }`);
  await until("silence", () => t.js("!queue.length && !calling")); return (await t.heard()).join(" + ");
}
const slotsSent = t => t.js("SENT.filter(x => /cmd=slot/.test(x)).length");
const tone = (t, ms = 16000) => until("the tone", () => t.js(`TIMES.some(x => x[0] === "tone") && TIMES`), ms);
const lap = `{seat: 0, id: "", name: "Bruno", ms: 12400, key: "lap"}`;
const said = list => list.filter(x => x !== "chime");

// A browser with only a robot's voices, on the page that makes names from small files (nameFiles), with Ana on the first channel and Bo on the second.
async function named(host, {people = true} = {}) {
  const t = await open(host, {kind: "robot", path: "?quiet&named"}); await t.tap(); await until("the backup voice", () => t.js(`!!pack${MUTE ? "" : " && ac?.state === 'running'"}`));
  if (people) await t.js("{ for (const [i, n] of ['Ana', 'Bo'].entries()) sit(addPerson(n).id, i); savePrefs(); } 0"); return t;
}
const MUTE = FIREFOX && !SOUND;   // what would be said is then only looked up
const nameSaid = async t => { if (MUTE) return await t.js(`pilotClip({id: prefs.seated[0], seat: 0, name: "Ana"}, pack).then(x => typeof x === "string" ? ["backup " + x + " n_12 t_4"] : ["backup n_12 t_4", "recording"])`); await t.clear(); await t.js(`callout({key: "n" + Math.random(), id: prefs.seated[0], seat: 0, name: "Ana", ms: 12400, test: true})`); return said(await t.heard()); };
// The page with nobody on its list and R1 to R4 on. In Practice it hears only what fly() gives it: passes on a channel, so many ms ago.
async function people(host, path) {
  const mock = serve(), air = q => fetch(`http://127.0.0.1:${MOCK + mock}/mock/air?${q}`, {method: "POST"}); await until("the mock", () => air("gone=90"));   // a timer that listens, and nobody in the air
  const t = await open(host, {mock, path}); await t.tap(); await until("it listens", () => t.js("listens()"));
  for (let i = 0; i < 8; i++) await t.js(`command("cmd=slot&seat=${i}&on=${+(i < 4)}&mhz=" + st.slots[${i}].mhz + "&t=" + st.slots[${i}].t)`);
  await until("four channels", () => t.js("seatsOn().join() === '0,1,2,3'"));
  await t.js(`{ prefs.profiles = []; prefs.seated = Array(8).fill(""); prefs.heats = [{}]; prefs.raceUse = null; prefs.flew = {}; savePrefs(); arrange(); }`);
  // No reading from here on: one under way ends first, or it would put back what the timer hears.
  if (/practice/.test(path)) await until("no reading", () => t.js(`!refreshing && (refreshing = true)`)), await t.js(`{ clearTimeout(loopT); passes.length = 0; flownOf = null; setPractice({from: 0, stops: []}); }`);
  const fly = (seat, ago, now = "timerNow()") => t.js(`{ const now = Math.round(${now}); addPasses(${JSON.stringify(ago)}.map(d => ({boot: boot(), seat: ${seat}, ms: now - d, n: 0, peak: 0}))); flownOf = null; }`);
  return {...t, fly, air, seated: () => t.js("prefs.seated.map(id => id && nameOf(id)).join()")};
}
// In the page: a pilot on the list, and on the next channel that is on in Practice; and names into heats on these channels, as pressed on the Race page.
const SEAT = name => `{ const p = addPerson(${JSON.stringify(name)}), i = slotsNow().findIndex((s, i) => s.on && !prefs.seated[i]), j = i >= 0 ? i : prefs.seated.findIndex(x => !x); if (j >= 0) sit(p.id, j); }`;
const HEATS = (names, use) => `{ prefs.profiles = []; prefs.seated = Array(8).fill(""); prefs.flew = {}; prefs.raceUse = ${JSON.stringify(use)}; prefs.heatsSet = "hand"; prefs.heatNext = 0; const ids = ${JSON.stringify(names)}.map(n => addPerson(n).id), n = Math.ceil(ids.length / raceSeats().length); prefs.heats = Array.from({length: n}, (_, h) => seatHeat(ids.filter((_, i) => i % n === h), raceSeats())); savePrefs(); arrange(); }`;
const TESTS = {
  async "a timer without a battery shows what it runs on, and nothing of a battery"() {
    for (const [name, args] of [["bare", ["--gate"]], ["bareown", []]]) {
      const i = serve(...args), set = q => fetch(`http://127.0.0.1:${MOCK + i}/mock/power?${q}`, {method: "POST"}); await until("the mock", () => set("board=test").catch(() => null)); const t = await open(name, {mock: i, path: "?quiet#settings"});
      await until("Settings", () => t.js("!!$('setwrap') && online() && noBatt(power())")); await t.js("if (!expert()) flipExpert(); openPage(pageOf('battery'))"); await until("what it runs on", () => t.js(`/USB-C/.test($("bstat").textContent)`)); await sleep(300);
      const seen = () => t.js(`(() => { openPop(true); return [$("bstat").querySelectorAll(".gg").length, document.querySelectorAll("[data-si=batt]:not([hidden]) .gg").length, $("pop").querySelectorAll(".gg").length, ["s-off", "s-power", "s-saving", "day"].filter(id => $(id) && !$(id).hidden).join(), document.querySelectorAll(".snav .gg").length, /%|No battery|Charg/.test($("bstat").textContent + $("pop").textContent)]; })()`);
      same(`${name}: no ring, no level, no charging`, await seen(), [0, 0, 0, "", 0, false]); same("the source and the temperature", await t.js(`[...$("bstat").querySelectorAll("small")].map(e => e.textContent).join()`), "Runs on,Inside the timer");
      same("restart stays", await t.js(`!!$("s-restart") || direct()`), true); same("its page of settings", await t.js(`!!document.querySelector(".snav [data-goto=power]")`), name === "bare");
      // Not known is not the same as none. And one with a battery has it all.
      same("not known", await t.js(`st.timer.power.battery = null; renderBattery(); [/Without|No battery/.test($("bstat").textContent), $("s-off").hidden, $("bstat").querySelector("text").textContent]`), [false, false, "–"]);
      same("with a battery", await t.js(`Object.assign(st.timer.power, {battery: true, bat_mv: 3900, bat_pct: 60}); renderBattery(); [$("bstat").querySelectorAll(".gg").length, $("s-off").hidden, !!document.querySelector(".snav [data-goto=power]")]`), [1, false, true]); same("no fault", t.errors, []);
    }
  },
  async "Settings: what the page does not know yet looks so, and cannot be pressed"() {
    const i = serve("--gate"), t = await open("unknown", {mock: i, path: "?quiet#settings"}); await until("Settings", () => t.js("!!$('setwrap') && online() && ties !== null && sim !== null && !!stn")); await t.stop(); await t.js("if (!expert()) flipExpert()");
    const open_ = sel => t.js(`[...document.querySelectorAll("${sel}")].filter(e => !e.hidden && !e.disabled).length`), known = [await open_("[data-ma],[data-full]"), await open_("[data-pwr=charge]")]; same("known", known, [await t.js("CURRENTS.length + FULLS.length"), 1]);
    await t.js("{ delete st.timer.power.settings; renderBattery(); }"); same("not known", [await open_("[data-ma],[data-full]"), await open_("[data-pwr=charge]")], [0, 0]);
    await t.js("{ sim = null; drawSimSet(); }"); same("the simulator", await t.js(`[$("s-sim").querySelectorAll("button").length, /Asking the dongle/.test($("s-sim").textContent)]`), [0, true]); same("no fault", t.errors, []);
  },
  async "few settings to see, all of them with Expert"() {
    const i = serve("--gate"), t = await open("expert", {mock: i, path: "?quiet#settings"}), mock = x => fetch(`http://127.0.0.1:${MOCK + i}/mock/${x}`, {method: "POST"}); await until("Settings", () => t.js("!!$('setwrap') && online() && ties !== null && simPage()"));
    const seen = () => t.js(`[...document.querySelectorAll(".snavl [data-goto]")].filter(b => b.offsetParent).map(b => b.dataset.goto).join()`), says = () => t.js(`$("xsay").textContent`), shown = id => t.js(`!!$("${id}")?.offsetParent`), flip = () => t.js(`document.querySelector("[data-act=expert]").click()`);
    same("an ordinary day", [await seen(), await says()], [`pilots,callouts${SPOTIFY ? ",music" : ""},link,sim,update`, ""]);
    await t.js(`openPage("link")`); same("the timer: its battery, no figures", [await shown("bstat"), await shown("s-link")], [true, false]);
    await flip(); same("all", [await seen(), await shown("s-link")], [`pilots,callouts${SPOTIFY ? ",music" : ""},link,sim,update,channels,detect,race,power`, true]);
    await t.js(`openPage("power")`); await until("the mark is on its choice", () => t.js(`$("maseg").querySelector("i").offsetWidth > 20`));
    await t.js(`openPage("detect")`); await flip(); same("back from a page that goes", [await t.js("setPage"), await t.js("prefs.expert")], ["pilots", false]);
    await t.js(`command("cmd=detect&mode=auto")`); await until("hidden, and said", async () => /Detection: Auto/.test(await says()) && await t.js(`[...document.querySelectorAll(".spage")].filter(p => p.offsetParent).length`) === 1); same("nothing was changed", await t.js("st.detect.mode"), "auto");
    await t.js(`$("xsay").querySelector("a").click()`); await until("it leads there", () => t.js(`setPage === "detect" && !!$("detbox").offsetParent`)); same("lent, not chosen", await t.js("[expert(), prefs.expert]"), [true, false]);
    await t.js(`document.querySelector("[data-nav=practice]").click()`); await t.js(`location.hash = "settings"`); await until("few again", async () => (await seen()).split(",").length === (SPOTIFY ? 6 : 5));
    await flip(); await reloaded(t); await until("kept", () => t.js(`!!$("setwrap")?.classList.contains("expert") && online() && ties !== null && simPage()`).catch(() => false)); await t.phone(); await t.js("closePage()"); same("on a phone", (await seen()).split(",").length, SPOTIFY ? 10 : 9); same("no error", t.errors, []);
  },
  async "two tabs: every pass once"() {   // by either: on a busy computer the silent tab may take over; who speaks is the next test's
    const path = "?mode=practice", a = await open("tabs", {path}), b = await open("tabs", {path}), tabs = [a, b];
    for (const t of tabs) await t.tap();
    for (const t of tabs) await until("silence", () => t.js("!queue.length && !calling && !(HEARD.length = CALLED.length = 0)"));
    await sleep(16000);
    for (const t of tabs) await t.js("announce = () => {}");
    await until("silence", () => b.js("!queue.length && !calling"));
    const heard = (await Promise.all(tabs.map(t => t.heard()))).map(said), called = await b.js("CALLED");
    if (called.length < 3) throw Error(`Only ${called.length} passes: too few to tell`);
    if (heard.flat().length !== called.length) throw Error(`${called.length} passes, heard ${JSON.stringify(heard)}`);
  },
  async "two tabs that take over at the same moment say it once, also when they hear each other late"() {
    for (const late of [120, 500]) {
      const [a, b, c] = await Promise.all([0, 1, 2].map(() => open(`both${late}`))), n = async t => said(await t.heard()).length;
      for (const t of [a, b, c]) { await t.tap(); await t.clear(); }
      for (const t of [a, b]) await t.js(`{ const post = chan.postMessage.bind(chan); chan.postMessage = m => { if (m.claim || m.said) setTimeout(post, ${late}, m); else post(m); }; }`);
      await c.js("chan.onmessage = null; 0"); await Promise.all([a, b].map(t => t.js(`callout({...${lap}, key: "both"})`))); await sleep(400); same(`${late} ms late: once`, await n(a) + await n(b), 1);
    }
  },
  async "another tab takes over when the one that speaks is closed, or stops answering"() {
    const [a, b, c] = [await open("close"), await open("close"), await open("close")], n = async t => said(await t.heard()).length;
    for (const t of [a, b, c]) { await t.tap(); await t.clear(); }
    const all = async (key, tabs) => { const at = await Promise.all(tabs.map(t => t.js(`(async () => { const at = Date.now(); await callout({...${lap}, key: "${key}"}); return at; })()`))); return at; };
    const at = await all("one", [a, b, c]), apart = Math.max(...at) - Math.min(...at); same("all open: said once", await n(a) + await n(b) + await n(c), 1); if (apart < 200) same("by the one tapped last", await n(c), 1);   // on a busy computer it can stand still, and another takes over
    // On a busy computer the others may ask only when it is awake again, and then it says the callout as it should: that try does not count.
    for (const ms of [400, 2000]) for (let k = 1, counts; !counts; k++) {
      if (k > 8) throw Error(`The others never asked while it stood still for ${ms} ms`);
      await c.tap(); for (const t of [a, b, c]) await t.clear(); await c.js(`{ window.beeps = 0; audio().createOscillator = () => { beeps++; return AudioContext.prototype.createOscillator.call(ac); }; tone(880, 20); }`); await sleep(50); same("a tone in its turn", await c.js("beeps"), 1);
      const still = c.js(`{ const t = Date.now(); while (Date.now() - t < ${ms}); Date.now(); }`); c.js("tone(880, 20)"); const at = await all(`still${ms}-${k}`, [a, b, c]), left = await still - Math.min(at[0], at[1]);
      if (counts = left > 320) same(`it stood still for ${ms} ms, ${left} of them after the others asked: once, by another`, [await n(a) + await n(b), await n(c), await c.js("beeps")], [1, 0, 1]);
    }
    await c.tap(); for (const t of [a, b, c]) await t.clear();
    await c.close(); await sleep(600);
    await all("two", [a, b]); same("one closed", await n(a) + await n(b), 1);
    const [dead, left] = await n(a) ? [a, b] : [b, a];
    await dead.js("chan.onmessage = null"); await left.js(`callout({...${lap}, key: "three"})`);
    same("no answer", await n(left), 1);
  },
  async "one tab has the word, also when the one that had it stood still"() {
    const tabs = [await open("word"), await open("word"), await open("word")], c = tabs[2];
    for (const [k, ms] of [0, 260, 400, 400, 400, 2000].entries()) {
      await c.js("claimSpeech()"); await until("known to all", async () => (await Promise.all(tabs.map(t => t.js("speaker?.id")))).every((x, _, all) => x && x === all[2]));
      if (ms) c.js(`{ const t = Date.now(); while (Date.now() - t < ${ms}); }`); same(`${ms} ms`, (await Promise.all(tabs.map(t => t.js(`myTurn("k${k}")`)))).filter(Boolean).length, 1);
    }
  },
  async "a pass said just before another tab was tapped is not said there"() {
    const a = await open("moved"), b = await open("moved");
    for (const t of [a, b]) { await t.tap(); await t.clear(); }
    await b.js(`callout(${lap})`); await a.tap(); await a.js(`callout(${lap})`);
    same("heard", said([...await a.heard(), ...await b.heard()]).length, 1);
  },
  async "settings stored by a tab that has just been opened, before it has heats: the race view draws them"() {
    const t = await open("older", {path: "?mode=race"}); await until("the race", () => t.js(`!!document.querySelector("[data-spot], [data-spotadd]")`)); await t.stop();
    await t.js(`{ const now = JSON.parse(localStorage.getItem("c5gate")); now.heats = null; now.heatsSet = false; const text = JSON.stringify(now); localStorage.setItem("c5gate", text); dispatchEvent(new StorageEvent("storage", {key: "c5gate", newValue: text})); }`);
    same("faults", t.errors, []); same("heats", await t.js("Array.isArray(prefs.heats)"), true);
  },
  async "a pass said while another tab was loading is not said there, also when the first one does not answer"() {
    let asked = false, give; const path = "?mode=practice", i = serve("--gate"), a = await open("loading", {mock: i, path}), fly = () => fetch(`http://127.0.0.1:${MOCK + i}/mock/flood?seat=0,1,3`, {method: "POST"});
    const given = new Promise(resolve => { give = resolve; }); holds[i] = () => { asked = true; return given; };
    await a.tap(); await a.js(KEEP); const opening = open("loading", {mock: i, path, ready: false, first: `addEventListener("DOMContentLoaded", () => window.X(${JSON.stringify(KEEP)}));`});
    await until("the second asks for the page", () => asked); await sleep(300); const was = await a.js("TOOK.length"); await fly(); const early = await until("said by the first", async () => { const took = (await a.js("TOOK")).slice(was); return took.length && took; }); await a.js("chan.onmessage = null"); give();
    const b = await opening; await until("the page", () => b.js("!!st?.slots")); await b.tap(); await until("the same passes there", () => b.js(`${JSON.stringify(early)}.every(k => passes.some(p => k === p.boot + ":" + p.seat + ":" + p.ms))`)); await sleep(600);
    await fly(); await until("said by the second", async () => (await b.js("TOOK")).some(k => !early.includes(k))); same("said again", (await b.js("TOOK")).filter(k => early.includes(k)), []);
  },
  async "a pass said just before another tab was opened is not said there, however late its first answers are read"() {
    const path = "?mode=practice", i = serve("--gate"), a = await open("late", {mock: i, path}), fly = () => fetch(`http://127.0.0.1:${MOCK + i}/mock/flood?seat=0,1,3`, {method: "POST"});
    await a.tap(); await a.js(KEEP); await fly(); const early = await until("said by the first", async () => { const took = await a.js("TOOK"); return took.length && took; });
    // The dongle answers at once, and the answers to the new tab's questions for all there is arrive a good while later.
    lost[i] = (req, res, ask) => ask(r => setTimeout(() => { res.writeHead(r.statusCode, r.headers); r.pipe(res); }, /^\/api\/state\?since=0\b/.test(req.url) ? 1500 : 0));
    await a.js("chan.onmessage = null"); const b = await open("late", {mock: i, path, first: `addEventListener("DOMContentLoaded", () => window.X(${JSON.stringify(KEEP)}));`}); lost[i] = 0;
    await b.tap(); await until("the same passes there", () => b.js(`${JSON.stringify(early)}.every(k => passes.some(p => k === p.boot + ":" + p.seat + ":" + p.ms))`)); await sleep(600);
    await fly(); await until("said by the second", async () => (await b.js("TOOK")).some(k => !early.includes(k))); same("said again", (await b.js("TOOK")).filter(k => early.includes(k)), []);
  },
  async "one tab alone says every pass from when it has loaded, also one that was hidden, stood still or was loaded again"() {
    const i = serve("--gate"), t = await open("alone", {mock: i, path: "?mode=practice"}), fly = () => fetch(`http://127.0.0.1:${MOCK + i}/mock/flood?seat=0,1,3`, {method: "POST"});
    const missed = () => t.js(`passes.filter(p => p.boot === boot() && p.ms > FROM && timerNow() - p.ms > 5000 && passAt(p)[1]).map(p => p.boot + ":" + p.seat + ":" + p.ms).filter(k => !TOOK.includes(k))`);
    const hide = on => t.js(`Object.defineProperty(document, "hidden", {value: ${on}, configurable: true}); document.dispatchEvent(new Event("visibilitychange")); 0`);
    const all = async what => { await sleep(5600); same(what, await missed(), []); };
    await t.tap(); await t.js(KEEP); await t.js("window.FROM = timerNow(); 0"); await fly(); await all("in view");
    await hide(true); await sleep(300); await fly(); await sleep(1500); await hide(false); await all("flown while it was hidden");
    const still = t.js("{ const at = Date.now(); while (Date.now() - at < 1500); 0 }"); await sleep(400); await fly(); await still; await all("flown while it stood still");
    if ((await t.js("TOOK.length")) < 5) throw Error("Too few passes to tell");
    await t.js("setTimeout(() => location.reload()); 0"); await sleep(400); await until("loaded again", () => t.js("!!st?.slots && !window.TOOK")); await t.js(KEEP); await t.js("window.FROM = timerNow(); 0"); await fly(); await all("loaded again"); if (!await t.js("TOOK.length")) throw Error("Nothing said after it was loaded again");
  },
  async "a pass said just as another tab is tapped is said once"() {   // between two tabs of a busy computer a message takes a while
    const [a, b] = [await open("both"), await open("both")]; for (const t of [a, b]) await t.js("{ const post = chan.postMessage; chan.postMessage = m => setTimeout(() => post.call(chan, m), 40); }");
    const took = []; for (let k = 0; k < 6; k++) { const [x, y] = k % 2 ? [a, b] : [b, a]; await sleep(300); took.push((await Promise.all([y.js(`myTurn("t${k}")`), x.js(`dispatchEvent(new PointerEvent("pointerdown")); myTurn("t${k}")`)])).filter(Boolean).length); }
    same("tabs that said it", took, [1, 1, 1, 1, 1, 1]);
  },
  async "a voice that needs the internet, without it: the backup says each callout once, in time"() {
    const t = await open("offline", {kind: "silent"}); await t.tap(); await t.clear();
    await t.js(`callout(${lap})`); await t.js(`callout({text: "Race stopped", parts: ["race_stopped"], key: "stop"})`);
    same("heard", said(await t.heard()), ["backup n_12 t_4", "backup race_stopped"]);
  },
  async "a voice that needs the internet, which goes away between two laps: another says the lap at once"() {
    const t = await open("gone", {local: true}); await t.tap(); await until("tried", () => t.js("!trying && speechUnlocked")); await t.clear();
    await t.js(`{ const speak = speechSynthesis.speak; speechSynthesis.speak = function(u) { if (u.voice?.localService) speak.call(this, u); else this.q.push(u); }; }`);
    await t.js(`{ window.FROM = performance.now(); callout({...${lap}, key: "one"}, 200); }`); await until("said", async () => said(await t.heard()).length);
    const late = await t.js("TIMES.find(x => /12 4/.test(x[0]))[1] - FROM"); if (late > 2500) throw Error(`Said after ${Math.round(late)} ms`);
    same("once, by the other", [said(await t.heard()), await t.js("voice().name")], [["Bruno, 12 4"], "Basic"]);
  },
  async "a browser with only a robot's voices: the backup voice speaks, and the robot what that cannot say"() {
    const t = await open("robot", {kind: "robot", path: "?quiet#settings"}), says = async job => { await t.clear(); await t.js(`callout(${job})`); return said(await t.heard()); };
    await t.tap(); await until("the backup voice", () => t.js("!!pack && ac?.state === 'running'")); same("no word of it before", said(await t.heard()), []);
    same("a lap", await says(lap), ["backup n_12 t_4"]); same("the start call", await says(`{text: "In less than 5.", parts: [["in_less", 5]], key: "s"}`), ["backup in_less_5"]);
    same("a speed", await says(`{key: "v", speed: 90, rung: true}`), ["speed 90"]);
    const shown = () => t.js(`(renderPack(), [$("voice").options.length, $("voice").value || $("voice").textContent, /robotic voice, so the backup voice speaks/.test($("voicenote").textContent), /until the backup voice/.test($("voicenote").textContent)])`);
    same("Settings", await shown(), [1, "Backup voice", true, false]);
    await t.js("window.PACK = pack; pack = null; noPack = true; 0"); same("no backup voice", [await says(`{...${lap}, key: "none"}`), await shown()], [["Bruno, 12 4"], [1, "English (America, New York City)", false, true]]);
    await t.js("pack = PACK; noPack = false; 0"); same("it is there again", await says(`{...${lap}, key: "again"}`), ["backup n_12 t_4"]); same("no fault", t.errors, []);
  },
  async "a robot's voices beside another: the other speaks, and a robot chosen before does not"() {
    const t = await open("beside", {kind: "robot", local: true}); await t.js(`prefs.callouts.voice = ${JSON.stringify(ROBOTS[1].voiceURI)}; 0`); await t.tap(); await t.clear();
    await t.js(`callout(${lap})`); same("heard", [said(await t.heard()), await t.js("voice().name"), await t.js("voices.length")], [["Bruno, 12 4"], "Basic", 1]);
    same("languages", await t.js(`["en_US", "en-US-NYC"].map(langName)`), ["American English", "en-US-NYC"]); same("another synthesiser of the same system is no robot", await t.js(`isRobot({name: "Alan", voiceURI: "urn:moz-tts:speechd:Alan?en"})`), false);
  },
  async "a voice that starts and never tells of its end is not repeated"() {
    const t = await open("noend", {kind: "noend"}); await t.tap(); await sleep(400);
    await t.js(`callout({text: "Race stopped", parts: ["race_stopped"], key: "stop"})`); same("heard", said(await t.heard()), ["Race stopped"]);
  },
  async "a voice cut off half way is not repeated, and the next callout takes another"() {
    const t = await open("cut", {kind: "cut", local: true});
    await t.js(`callout(${lap})`); same("heard", said(await t.heard()), ["Bruno, 12 4"]);
    await t.js(`callout({...${lap}, key: "next"})`); same("then", said(await t.heard()), ["Bruno, 12 4", "Bruno, 12 4"]);
    same("the voice in use", await t.js("voice().name"), "Basic");
  },
  async "after a recorded name, the backup voice says only the rest"() {
    const t = await open("recorded", {kind: "fails"}); await t.tap(); await until("the backup voice", () => t.js("ac.state === 'running' && !!pack")); await t.clear();
    await t.js(`if (typeof brokenVoices !== "undefined") brokenVoices.clear(); clips.set("rec", {buffer: audio().createBuffer(1, 2400, 24000)})`);
    await t.js(`callout({...${lap}, id: "rec"})`); same("heard", (await t.heard()).sort(), ["backup n_12 t_4", "chime", "recording"]);
  },
  async "names in the backup voice: fetched when it is asked for and not before, then said, also without the internet"() {
    const t = await named("names"), asked = () => nameFiles.asked.filter(x => x[0] === "names");
    await until("the question", () => t.js("askNameVoice()")); same("what it says", await t.js("nameVoice()"), {state: "none", got: 0, size: Object.values(nameFiles.bytes).reduce((n, b) => n + b.length, 0), why: "", again: true});
    same("until then", await nameSaid(t), ["backup pilot_1 n_12 t_4"]); await sleep(1500); same("nothing was fetched", asked().length, 0);
    await t.js("fetchNameVoice(); 0"); await until("made", () => t.js(`!!madeNames.get("Ana") && !!madeNames.get("Bo") && !maker.worker`)); same("fetched once each", asked().map(x => x[1]).sort(), Object.keys(nameFiles.bytes).sort());
    same("no name in what was asked", asked().some(x => /ana|bo\b/i.test(x[2])), false); same("no question any more", await t.js("[askNameVoice(), nameVoice().state]"), [false, "here"]);
    same("said", await nameSaid(t), ["backup n_12 t_4", "recording"]); same("as long and as loud as it should", await t.js(`{ const x = madeNames.get("Ana").getChannelData(0), top = Math.max(...x); [x.length > 6000, x.length < 24000, top > .2, top < .85] }`), [true, true, true, true]);
    // Another tab of this browser learns of it, and one that is opened when nothing can be fetched.
    nameFiles.how.names = refused;
    try {
      const b = await named("names", {people: false}); await until("kept", () => b.js(`nameVoice()?.state === "here" && !!madeNames.get("Ana")`)); same("said after a reload", await nameSaid(b), ["backup n_12 t_4", "recording"]);
      await b.js(`{ const p = addPerson("Ana Bo"); clips.clear(); 0 }`); await until("a new name", () => b.js(`!!madeNames.get("Ana Bo")`)); same("fetched no more", asked().length, 6);
      same("no question as it is removed", await b.js("(dropNameVoice(), askNameVoice())"), false); await until("told in the other tab", () => t.js(`maker.state === "none" && !madeNames.size`)); same("as before it", await nameSaid(b), ["backup pilot_1 n_12 t_4"]);
      await until("nothing kept", () => b.js(`nameStore("readonly", s => s.count()).then(n => n === 0)`)); same("not asked again", await b.js("askNameVoice()"), false);
    } finally { delete nameFiles.how.names; }
    same("no fault", t.errors, []);
  },
  async "names in the backup voice: asked in Practice and offered on Callouts, and each says how the fetching goes"() {
    const t = await named("nameq"), ask = () => t.js(`$("p-names")?.textContent`), card = () => t.js(`$("namecard")?.textContent`), row = () => t.js(`$("namerow")?.textContent`), H = "Hear your pilots' names", press = (at, act) => t.js(`{ namesAt = -Infinity; document.querySelector('#${at} [data-names="${act}"]').click(); 0 }`), size = "0 MB";
    const callouts = () => t.js(`location.hash = "#settings"; openPage("callouts"); 0`), practice = () => t.js(`document.querySelector("[data-nav=practice]").click(); 0`);
    try {
      await practice(); const kept = await t.js("JSON.stringify([prefs.profiles, prefs.seated])"); await t.js(`prefs.seated = Array(8).fill(""); prefs.heats = [{}]; 0`); await sleep(600); same("nobody with a name in Practice or a heat: not asked", await ask(), "");
      await t.js(`[prefs.profiles, prefs.seated] = ${kept}; 0`); await until("the question", async () => (await ask()) === `${H}A natural voice. ${size}, once.Not nowDownload`);
      nameFiles.how.nameq = {model: "stuck"}; await press("p-names", "fetch"); await until("under way", async () => (await ask()) === `${H}0 of 0 MB. Keep this page open.Cancel`);
      await t.js(`namesAt = -Infinity; namesPress("cancel"); namesPress("fetch"); 0`); same("cancelled, and the second press of a double one did not fetch again", await t.js("maker.state"), "none"); same("not asked again", await ask(), "");
      await until("the answer is written again once all is gone", () => t.js(`/^no \\d/.test(keepRead("c5names"))`)); await t.js(`localStorage.removeItem("c5names"); 0`); nameFiles.how.nameq = refused; await until("asked anew", async () => /Download$/.test(await ask())); await press("p-names", "fetch"); await until("why", async () => (await ask()) === `${H}There is no internet.Not nowTry again`);
      await callouts(); await until("on Callouts too", async () => (await card()) === `${H}There is no internet. Nothing was kept.Try again`); same("nothing to take away", await row(), "");
      await practice(); await press("p-names", "no"); same("answered", await ask(), "");
      nameFiles.how.nameq = {}; await callouts(); await press("namecard", "fetch"); await until("said that it is there, once a name can be heard", async () => (await card()) === "Ready\u201cAna, 24.3\u201dListen"); same("there", [await t.js(`!!madeNames.get("Ana")`), await row()], [true, `Voice for names: ${size}, kept in this browser. Remove`]);
      if (!MUTE) { await t.clear(); await press("namecard", "listen"); await until("heard as it is written", async () => { const x = said(await t.heard()); return x.includes("recording") && x.includes("backup n_20 n_4 t_3"); }).catch(async e => { throw Error(`${e.message}: ${JSON.stringify(await t.heard())}`); }); }
      await practice(); await until("nothing to ask", async () => (await ask()) === ""); await callouts(); await until("said once", async () => (await card()) === ""); await press("namerow", "drop"); same("removed, and offered there again", [await row(), await card()], ["", `${H}A natural voice says who it was.Download${size}, once. Needs internet.`]);
      await t.js(`namesNow("failed", "The dongle needs a newer version for it"); maker.again = false; drawNameVoice(); 0`); same("where no new try helps there is none", await card(), `${H}The dongle needs a newer version for it. Nothing was kept.`); await t.js(`maker.again = true; namesNow("none"); 0`);
    } finally { delete nameFiles.how.nameq; }
    const own = await open("nameown"); await own.tap(); await own.js(`location.hash = "#settings"; openPage("callouts"); 0`); await until("drawn", () => own.js(`!!$("namecard")`)); await sleep(600); same("a browser with a good voice is offered nothing", await own.js(`[$("namerow").textContent, $("namecard").textContent, $("browserVoice").hidden]`), ["", "", false]);
    same("no fault", [...t.errors, ...own.errors], []);
  },
  async "names in the backup voice: what goes wrong leaves nothing behind, and the names are said as before"() {
    const t = await named("namefail"), why = () => t.js("[maker.state, maker.why, !!maker.worker]"), none = () => t.js(`nameStore("readonly", s => s.count())`);
    const tried = async (what, word) => { await t.js("fetchNameVoice(); 0"); await until(what, async () => (await why())[0] === "failed"); same(what, await why(), ["failed", word, false]); same(`${what}: nothing kept`, await none(), 0); same(`${what}: said`, await nameSaid(t), ["backup pilot_1 n_12 t_4"]); };
    try {
      nameFiles.how.namefail = refused; await tried("no internet", "There is no internet"); nameFiles.how.namefail = {};
      nameFiles.how.namefail = {run: "changed"}; await tried("another program", "The dongle needs a newer version for it"); nameFiles.how.namefail = {model: "changed"}; await tried("another model", "The dongle needs a newer version for it");
      nameFiles.how.namefail = {model: "cut"}; await tried("cut", "The download was cut off"); nameFiles.how.namefail = {wasm: 404}; await tried("gone", "The download was cut off"); nameFiles.how.namefail = {};
      await t.js(`window.STORE = nameStore; nameStore = function nameStore(mode, work) { return mode === "readonly" ? Promise.resolve() : Promise.reject(new DOMException("full", "QuotaExceededError")); }; 0`); await t.js("fetchNameVoice(); 0"); await until("full", async () => (await why())[0] === "failed"); same("full", await why(), ["failed", "There is no room for it in this browser", false]);
      await t.js("nameStore = STORE; 0"); same("full: nothing kept", await none(), 0);
      nameFiles.how.namefail = {model: "stuck"}; await t.js("fetchNameVoice(); 0"); await until("under way", () => t.js("nameVoice().got > 0")); same("no question as it is cancelled", await t.js("(cancelNameVoice(), askNameVoice())"), false); same("cancelled", await why(), ["none", "", false]); await sleep(300); same("cancelled: nothing kept, not asked again", [await none(), await t.js("askNameVoice()")], [0, false]);
      nameFiles.how.namefail = {}; await t.js("fetchNameVoice(); 0"); await until("at last", () => t.js(`!!madeNames.get("Ana")`)); same("said", await nameSaid(t), ["backup n_12 t_4", "recording"]);
    } finally { nameFiles.how.namefail = {}; }
    same("no fault", t.errors, []);
  },
  async "names in the backup voice: who is asked, and when the names are made"() {
    const t = await named("nameask"), ask = () => t.js("[askNameVoice(), !!nameVoice()]"); await until("asked", () => t.js("askNameVoice()"));
    for (const [what, set, back, want] of [["callouts off", "prefs.callouts.on = false", "prefs.callouts.on = true", [false, true]], ["no names wanted", "prefs.callouts.name = false", "prefs.callouts.name = true", [false, true]],
      ["a good voice", `voices = [{name: "Google US English", voiceURI: "g", lang: "en-US"}]`, "voices = []", [false, false]], ["all have recordings", "for (const p of people()) clips.set(p.id, {})", "clips.clear()", [false, true]],
      ["a race", "window.SESSION = session; session = () => ({...SESSION(), state: 'running'})", "session = SESSION", [false, true]]]) { await t.js(`${set}; 0`); same(what, await ask(), want); await t.js(`${back}; 0`); same(`${what}, over`, await ask(), [true, true]); }
    await t.js("session = () => ({...SESSION(), state: 'running'}); fetchNameVoice(); 0"); await until("fetched", () => t.js(`maker.state === "here"`)); await sleep(1500); same("not in a race", await t.js("[madeNames.size, !!maker.worker]"), [0, false]);
    await t.js("session = SESSION; 0"); await until("after it", () => t.js("madeNames.size === 2"));
    const no = await named("nameno"); await until("asked", () => no.js("askNameVoice()")); await no.js("noNameVoice(); 0"); same("No", await no.js("[askNameVoice(), nameVoice().state]"), [false, "none"]);
    await reloaded(no); await until("No, remembered", () => no.js("!!pack && !!st?.slots && sitting().length === 2 && namesToMake().length === 2 && !askNameVoice()")); same("nothing was fetched", nameFiles.asked.filter(x => x[0] === "nameno"), []);
  },
  async "a tab with nothing to say does not cut off another page's speech"() {
    const t = await open("hush"); await t.js("queue.length = 0; speaking.clear(); CANCELS = 0; hush()"); same("cancelled", await t.js("CANCELS"), 0);
  },
  async "a pass flown before the page was opened is not said"() {
    const t = await open("reload");
    // The clock stands still one second after the page began to hear the other tabs: how long it took to load does not matter.
    const said = await t.js(`{ const tick = performance.now, say = age => { const p = {boot: boot(), seat: 0, ms: Math.round(timerNow() - age), n: 0, peak: 0}; passes.splice(0, passes.length, p); CALLED.length = 0; realAnnounce([p]); return CALLED.length > 0; };
      performance.now = () => hears + 1000; try { [say(1200), say(800)] } finally { performance.now = tick; } }`);
    same("before it was opened, and after", said, [false, true]);
  },
  async "several timers: one without a name of its own is called the same in every view"() {
    const {t, settings} = await several("onename", "three"), id = "77E0A102", name = sel => t.js(`document.querySelector(${JSON.stringify(sel)})?.textContent`), go = v => t.js(`location.hash = "${v}"; 0`), says = {};
    await settings(); says.settings = await name(`#mytimers .mt:has([data-id="${id}"]) span > b`);
    await go("signal"); await until("its button", () => name(`[data-sigof="${id}"] .cut`)); says.signal = await name(`[data-sigof="${id}"] .cut`); await t.js(`document.querySelector('[data-sigof="${id}"]').click()`); await until("shown", () => name(".whose")); says.trigger = (await name(".whose")).replace("Trigger at ", "");
    Object.assign(says, await t.js(`({sync: syncName("${id}"), place: placeName({id: "${id}", name: ""}, 1), panel: [...(openPop(true), document.querySelectorAll("#pop .cut"))].map(x => x.textContent).find(x => /timer/i.test(x))})`));
    same("one name", says, Object.fromEntries(Object.keys(says).map(k => [k, "Bruno's timer"]))); same("all looked at", Object.keys(says).length, 6); same("no fault", t.errors, []);
  },
  async "signal: of several timers one is shown, its trigger goes to that one, and the laps stay where they were"() {
    const s = await signals("sigs-1"), {t, A, B} = s; same("both, the one that counts first", await s.bar(), ["Start gate*", "Back field"]);
    const scope = () => t.js(`(e => [e.classList.contains("edit"), ...[e.offsetWidth, e.offsetHeight]])(document.querySelector('[data-scope="0"]'))`), [, ...size] = await scope(); await t.js("setTrigger(0, slotsNow()[0].t + 64); 0"); same("its picture is as large while the trigger is moved", await scope(), [true, ...size]); await t.js("sigEdit = {}; tickSignal(); 0");
    await s.show(B); same("the other", [await s.bar(), await t.js(`document.querySelector(".whose").textContent`), await t.js("inUse().id")], [["Start gate", "Back field*"], "Trigger at Back field", A]);
    const was = [await s.slot(A, 0), await s.slot(B, 0)]; await t.js(`document.querySelector('[data-tstep="0"][data-d="1"]').click()`); await until("written there", async () => (await s.slot(B, 0)).t === was[1].t + 64); await until("and shown", () => t.js(`document.querySelector("[data-k=pill]").textContent !== "Sending…"`));
    same("the one that counts has its own still", [await s.slot(A, 0), await t.js("inUse().id")], [was[0], A]);
    await s.post(`/mock/lost?cmd=slot&next=1&timer=${B}`); await t.js(`document.querySelector('[data-tstep="0"][data-d="1"]').click()`); await until("not saved", () => t.js(`document.querySelector("[data-k=pill]").textContent === "Not saved"`), 9000); same("as it was", (await s.slot(B, 0)).t, was[1].t + 64);
    await t.js(`tieDo("do=use&id=${B}")`); await until("in use", () => t.js(`timerId() === "${B}" && online() && !!st.slots`)); await until("still shown", async () => JSON.stringify(await s.bar()) === '["Start gate","Back field*"]'); same("no fault", t.errors, []);
  },
  async "signal: sync says from which to which and what changes, writes that, and takes it back"() {
    const s = await signals("sigs-2"), {t, A, B} = s, before = await s.all(B), source = await s.all(A);
    await until("the difference", () => t.js(`$("sync").textContent === "Back field has other channels and detection.Sync to Back field"`)); await s.press("open");
    same("from, and to", await t.js(`[document.querySelector(".syfrom").textContent, ...[...document.querySelectorAll(".syto > .hd b")].map(e => e.textContent)]`), ["FromStart gate", "Back field"]);
    same("old and new", await s.rows(), ["R1 Anna: F1 > R1", "R3 5732 MHz: R3 > Off", "R4 5769 MHz: Off > R4", "Detection: Auto (beta) > Manual"]); same("nothing is written before", await s.all(B), before);
    await s.press("trig"); same("the triggers too", (await s.rows()).filter(x => /Trigger/.test(x)).length, 3); await s.press("trig"); same("and not", (await s.rows()).filter(x => /Trigger/.test(x)).length, 0); await s.press("trig");
    await s.press("go"); await until("written", () => t.js(`document.querySelector(".syto em").textContent === "Same as Start gate"`), 40000); const now = await s.all(B), on = x => x.slots.map(y => y.on && y.mhz);
    same("the same channels and detection", [on(now), now.mode], [on(source), "manual"]); same("over the quiet level as there", await t.js(`[0, 1, 3].map(i => Math.abs(overQuiet("${A}", i) - overQuiet("${B}", i)) < TRIG_ALIKE)`), [true, true, true]); same("the source has all that it had", await s.all(A), source);
    await s.press("undo"); await until("undone", () => t.js(`document.querySelector(".syto em").textContent === "As it was before"`), 40000); same("as before", await s.all(B), before); await s.press("close"); same("the way to it again", await t.js(`!!document.querySelector("[data-sync=open]")`), true); same("no fault", t.errors, []);
  },
  async "signal: sync tells what a timer did not get, tries again, and stays away from a round"() {
    const s = await signals("sigs-3"), {t, A, B} = s; await s.press("open"); await s.post(`/mock/lost?cmd=slot&next=1&timer=${B}`); await s.press("go");
    await until("told", () => t.js(`document.querySelector(".syto em").textContent === "Not all of it"`), 20000); same("what it got and why", [(await s.rows(true)).map(x => x.at(-1)).join(""), await t.js(`document.querySelector(".syno p").textContent`)], ["✕✕✕✓", "Back field did not answer. Only what is ticked was written."]);
    await s.press("again"); await until("the rest", () => t.js(`document.querySelector(".syto em").textContent === "Same as Start gate"`), 20000); await s.press("close"); await until("quiet when they are the same", () => t.js(`!!$("sync").querySelector(".same") && !$("sync").querySelector(".btn")`));
    await s.cmd(B, "cmd=slot&seat=1&on=1&mhz=5740&t=2150"); await s.press("open"); await s.cmd(A, "cmd=start"); await until("not during a round", () => t.js(`document.querySelector(".syend p").textContent === "Not during a round." && document.querySelector("[data-sync=go]").disabled`)); same("no fault", t.errors, []);
  },
  async "signal: sync takes the triggers along between two of a kind, and keeps what was chosen for the two"() {
    const s = await signals("sigs-4"), {t, A, B} = s, on = () => t.js(`document.querySelector(".sytr .sw").getAttribute("aria-checked")`), why = () => t.js(`document.querySelector(".sytr small")?.textContent || ""`), kind = async (id, b) => { await s.post(`/mock/timers?id=${id}&board=${b}`); await t.js("followedAt = -Infinity; 0"); await until("told", () => t.js(`nowOf("${id}").board === "${b}"`)); };
    await s.press("open"); same("not known", [await on(), await why()], ["false", "Two kinds of timer hear differently."]); await kind(A, "c5"); await kind(B, "zero"); await until("two kinds", async () => (await why()) === "They are two kinds of timer, and hear differently."); same("out", await on(), "false");
    await kind(B, "c5"); await until("of a kind: in", async () => (await on()) === "true"); same("nothing to explain", await why(), ""); await s.press("trig"); same("left out", await on(), "false"); await reloaded(t); await s.front(); await until("read", () => t.js("!!$('sync')?.querySelector('.btn') && !!nowOf(timerId())?.board")); await s.press("open"); same("kept", await on(), "false"); same("no fault", t.errors, []);
  },
  async "signal: sync to several: all of them, or those chosen"() {
    const s = await signals("sigs-5", "four"), {t, B} = s, C = "77E0A102", go = () => t.js(`document.querySelector("[data-sync=go]").textContent`); await s.cmd(C, "cmd=slot&seat=0&on=1&mhz=5740&t=2150"); await until("two differ", () => t.js(`document.querySelector("[data-sync=open]")?.textContent === "Sync to 2 timers"`)); await s.press("open"); same("both", await go(), "Write to 2 timers");
    const was = await s.all(B); await s.press("who", B); same("one", await go(), "Write to Long straight"); await s.press("go"); await until("written", () => t.js("!syncBusy() && !!sync.to")); same("only that one", [(await s.slot(C, 0)).mhz, await s.all(B)], [5658, was]); same("no fault", t.errors, []);
  },
  async "a page opened or loaded again in Signal starts"() {
    const t = await open("signalfirst", {mock: serve(), path: "?mode=practice&quiet#signal"}), starts = async () => { await until("an answer", () => t.js("!window.old && !!st?.slots").catch(() => false)); same("a card for each channel", await t.js("document.querySelectorAll('[data-sc]').length > 0"), true); };
    await starts(); await t.js("window.old = 1; setTimeout(() => location.reload(), 0)"); await starts(); same("no fault in the page", t.errors, []);
  },
  async "firmware: How it works is a list, and a dongle that does not answer is said to"() {
    const t = await open("fwhow", {mock: serve("--gate"), path: "?quiet#update"}); await until("the page", () => t.js(`!!document.querySelector("#s-update ol.steps")`)); same("a line under the other", await t.js(`(() => { const o = document.querySelector("#s-update ol.steps"); for (let e = o; e; e = e.parentElement) if (e.localName === "details") e.open = true; return [...o.children].every((e, i, a) => e.checkVisibility() && (!i || e.getBoundingClientRect().top >= a[i - 1].getBoundingClientRect().bottom)); })()`), true);
    same("no answer", /The dongle does not answer\./.test(await t.js(`(() => { const was = [ota, otaFailed]; ota = null; otaFailed = true; const h = JSON.stringify(upHero()); [ota, otaFailed] = was; return h; })()`)), true); same("no fault", t.errors, []);
  },
  async "Update both: only the timer's part goes up, and the dongle takes its own image meanwhile"() {
    const u = await updater("both"); await u.mock("station?upload_s=5"); await u.press();
    const at = await until("the dongle's image", () => u.t.js("besidePct != null && ota.step"), 30000); same("while the timer checks and tries its own", ["verify", "reboot", "confirm"].includes(at), true);
    same("no Cancel meanwhile", await u.t.js("document.querySelector('[data-act=upcancel]').disabled"), true); same("said", /The dongle updates meanwhile/.test(await u.hero()), true);
    await until("it is there", async () => (await u.station()).waits); same("one part went up", (({bytes, parts}) => ({bytes, parts}))((await u.ota()).package), {bytes: 8 + 196 + 40000, parts: [{kind: "delta", from: OLD, bytes: 40000}]});
    same("still answered for", await u.t.js("reachable"), true); await u.both();
  },
  async "Update both: the timer goes back to its firmware, and the dongle keeps its own too"() {
    const u = await updater("back"), was = await u.station(); await u.press(); await until("the dongle's image", async () => (await u.station()).waits, 30000);
    await u.mock("ota?fail=confirm"); await until("the timer's end", async () => (await u.ota()).step === "failed"); await until("said", async () => /Not updated/.test(await u.hero())); await sleep(1500);
    same("the dongle", await u.station(), {...was, refused: "the timer did not keep its new firmware"}); same("the note", /The dongle is left as it is/.test(await u.t.js("$('upnote').textContent")), true);
    // Another build on the timer now: the package there has nothing for it, and is fetched again.
    await u.mock(`ota?timer=${OLDER}`); await until("the timer's other build", () => u.t.js(`ota?.timer?.id === "${OLDER}" && !ota.timer.update_mode`)); await u.press(); await u.both(); same("its own part", (await u.ota()).package.parts, [{kind: "delta", from: OLDER, bytes: 30000}]);
  },
  async "Update both: a page loaded again while the dongle's image waits goes on"() {
    const u = await updater("again"); await u.press(); await until("the dongle's image", async () => (await u.station()).waits, 30000); await u.t.js("location.reload()"); await sleep(500);
    await until("the update again", async () => /of 2/.test(await u.hero())); await u.both();
  },
  async "Update both: gone on with after the link failed, the dongle's own button is there and nothing says it still updates"() {
    const u = await updater("goon"), {t} = u; await u.press(); await until("sending", async () => (await u.ota()).step === "send", 30000); await u.mock("ota?fail=send"); await until("Continue", () => t.js(`!!$("upbtns").querySelector("[data-act=upstart]:enabled")`), 30000);
    await t.js(`window.SEEN = []; setInterval(() => { const x = [document.querySelector("#uphero b")?.textContent, $("upbtns").textContent, pageSum("update"), ota?.step].join("|"); if (SEEN.at(-1) !== x) SEEN.push(x); }, 20); $("upbtns").querySelector("[data-act=upstart]").click()`);
    await until("the dongle's button", () => t.js(`!!$("upbtns").querySelector("[data-act=stget]:enabled")`), 40000); await sleep(1500);
    const seen = await t.js("SEEN"), done = seen.filter(x => x.startsWith("Updated|")); if (!done.length) throw Error(`Never said Updated: ${seen.join(" / ")}`);
    same("Updated, and what is left", done.filter(x => !/^Updated\|Update dongle to 9.0.0/.test(x)), []); same("not still updating", seen.filter(x => /\|Updating…\|(done|idle)/.test(x)), []);
  },
  async "Update both: a race that has begun when the timer is done keeps the dongle's firmware, and it says so"() {
    const u = await updater("race"), was = await u.station(); await u.press(); await until("the dongle's image", async () => (await u.station()).waits, 30000); await u.mock("laprf?client=1&race=2");
    await until("why not", () => u.t.js("/The timer now runs 9.0.0. The dongle was not updated: LiveTime runs a race/i.test($('upnote').textContent)"), 30000); same("the dongle", (await u.station()).id, was.id);
    await u.mock("laprf?client=0&race=0"); await until("its own button", () => u.t.js("/^Update dongle to 9.0.0/.test($('upbtns').textContent) && !$('upbtns').querySelector('.btn').disabled"));
  },
  async "Update both: an older dongle gets its image after the timer"() {
    const u = await updater("older"); await u.mock("station?beside=0"); await until("an older one", () => u.t.js("stn?.firmware && (!stn.firmware.beside || (stn = null, false))")); await u.press();
    await until("the timer is on trial", async () => (await u.ota()).step === "confirm", 30000); await sleep(1000); same("nothing sent meanwhile", await u.t.js("[ahead, besidePct, fwChain.beside ?? null]"), [null, null, null]); await u.both();
  },
  async "a device newer than GitHub's list: the list is called old and read again soon, and the way back is no main button"() {
    const u = await updater("newer"), {t} = u, NEXT = "3333333333333333", NEXT_GATE = "4444444444444444";
    const runs = async (station, timer) => { await u.mock(`station?version=${station[0]}&id=${station[1]}`); await u.mock(`ota?version=${timer[0]}&timer=${timer[1]}`);
      await t.js("stn = null"); await until("both read", () => t.js(`stn?.firmware?.id === "${station[1]}" && stn.firmware.version === "${station[0]}" && ota?.timer?.id === "${timer[1]}" && ota.timer.version === "${timer[0]}" && !!pub`)); await t.js("renderUpdate()");
      return t.js(`[$("uphero").querySelector("b").textContent, [...$("upbtns").children].map(e => e.textContent).join(), [...$("fwmanualbtns").children].map(e => e.textContent).join(), /unpublished/.test($("upcard").textContent), pageSum("update")]`); };
    // The word, the main buttons, those among the individual updates, whether it says unpublished, and the list's line.
    const old = more => ["Newer than listed", "Check", more, false, "Newer than listed"], test = (main, more) => ["Test build", `${main},Check`, more, true, "Test build"];
    same("both newer", await runs(["9.1.0", NEXT_GATE], ["9.1.0", NEXT]), old("Return both to 9.0.0,Dongle only,Timer only"));
    same("the timer newer", await runs(["9.0.0", GATE], ["9.1.0", NEXT]), old("Return timer to 9.0.0"));
    same("the base station newer", await runs(["9.1.0", NEXT_GATE], ["9.0.0", NEW]), old("Return dongle to 9.0.0"));
    same("the timer newer, the base station older", await runs(["8.0.0", "5555555555555555"], ["9.1.0", NEXT]), ["Update available", "Update dongle to 9.0.0,Check", "Dongle only,Timer only", false, "Update available"]);
    same("builds of the listed version", await runs(["9.0.0", NEXT_GATE], ["9.0.0", NEXT]), test("Return both to 9.0.0", "Dongle only,Timer only"));
    same("an older build of the timer", await runs(["9.0.0", GATE], ["8.0.0", NEXT]), test("Return timer to 9.0.0", ""));
    // GitHub is asked again within two minutes on any page, not only in Settings, until its list has the release.
    await t.js(`{ const real = fetch; window.ASKED = 0; window.fetch = async (url, o) => { if (!/latest\.json/.test(url)) return real(url, o); ASKED++; const p = await (await real(url, o)).json(); return new Response(JSON.stringify(window.LISTED ? {...p, version: "9.1.0", id: "${NEXT}", station: {...p.station, version: "9.1.0", id: "${NEXT_GATE}"}} : p)); }; document.querySelector("[data-nav=practice]").click(); }`);
    await until("Practice", () => t.js("view === 'timing'")); const asked = ago => t.js(`(async () => { while (otaIn || pubIn) await new Promise(r => setTimeout(r, 20)); const n = ASKED; pubAt = Date.now() - ${ago}; await otaPoll(); while (pubIn) await new Promise(r => setTimeout(r, 20)); return ASKED - n; })()`);
    same("a build of its own: not yet", await asked(125000), 0);
    await u.mock(`station?version=9.1.0&id=${NEXT_GATE}`); await u.mock(`ota?version=9.1.0&timer=${NEXT}`); await t.js("stn = null"); await until("both newer again", () => t.js("(otaPoll(), listOld() && stAhead() && tmAhead())"));
    same("sooner than two minutes", await asked(60000), 0); same("after two minutes", await asked(125000), 1); await t.js("LISTED = true"); same("again", await asked(125000), 1); same("the new list", await t.js(`[listOld(), pageSum("update")]`), [false, "Up to date"]);
  },
  async "Update both: a timer too old to have a race"() {
    const u = await updater("norace"); await u.mock("race?old=1"); await until("no race", () => u.t.js("st.race === null && st.race_mode === false"));
    same("nothing waits for it", await u.t.js("(() => { const was = fwChain; fwChain = {timerId: pub?.id}; const lack = chainLack(); fwChain = was; return [reading, updateBlock(), /race/.test(lack?.[0])]; })()"), [false, null, false]);
    const old = await open("norace-2", {mock: u.i, path: "?mode=race&quiet"}); await until("said, and not read for ever", () => old.js(`/Update the timer to race/.test($("panel").textContent)`)); await u.press(); await u.both();
  },
  async "Updated: said once the timer has answered with its new firmware for three seconds, and taken back if it does not hold"() {
    const u = await updater("early"), only = async () => { await until("the timer's own button", () => u.t.js("!!$('fwmanualbtns').querySelector('[data-act=upget]:enabled,[data-act=upstart]:enabled')")); await u.t.js("$('fwmanualbtns').querySelector('[data-act=upget],[data-act=upstart]').click()"); };
    const at = () => u.t.js("[ota.step, ota.timer?.on_trial]"), card = async () => (await u.hero()).replace(/\s+/g, " ").trim(); await u.mock("ota?confirm_s=9"); await only();
    await until("the trial", async () => (await at())[0] === "confirm", 30000); same("not yet", /Finishing|Step 5/.test(await card()), true); const from = Date.now();
    await until("said", async () => /^Firmware Updated The timer now runs 9.0.0/.test(await card())); const took = Date.now() - from; same("after three seconds", took > 2500 && took < 5500 || took, true); same("while it is on trial", await at(), ["confirm", true]);
    same("no Cancel, and the next update waits", await u.t.js("[...$('upbtns').querySelectorAll('.btn')].map(b => [b.textContent, b.disabled])"), [["Update dongle to 9.0.0", true]]); same("nothing on trial in the table", /trial/.test(await u.t.js("$('upfacts').innerText")), false); same("still held", await u.t.js("updating()"), true);
    await u.mock("ota?fail=confirm"); await until("it went back", async () => (await at())[0] === "failed"); await until("said so", async () => /Not updated The update did not hold. The timer runs (?!9.0.0)\S+\.$/.test(await card()));
    await u.t.js("{ const o = {...ota, timer: null}; ota = o; renderUpdate(); }"); same("not known which", /The update did not hold\.$/.test(await card()), true);
    await u.t.js("{ const o = {...ota, timer: {...ota.timer, id: ota.package.id, on_trial: true, version: '9.0.0'}}; ota = o; renderUpdate(); }"); same("the new one still on trial", /The timer tries 9.0.0/.test(await card()), true);
    await u.mock("ota?confirm_s=5"); await until("the button again", () => u.t.js("!!document.querySelector('#upbtns [data-act=upstart]:enabled,#fwmanualbtns [data-act=upstart]:enabled')")); await u.t.js("document.querySelector('#upbtns [data-act=upstart],#fwmanualbtns [data-act=upstart]').click()");
    await until("said again", async () => /^Firmware Updated/.test(await card()), 30000); same("before it is kept", (await at())[0], "confirm"); await until("kept", async () => (await at())[0] === "done"); await sleep(300); same("still said", /^Firmware Updated The timer now runs 9.0.0/.test(await card()), true); same("no fault in the page", u.t.errors, []);
  },
  async "Updated: each thing it waits for"() {
    const u = await updater("sure"); await until("the first answers", () => u.t.js("!!ota && !!st?.link?.up && !!stn"));
    // The page's clock and answers are given here: each step is half a second and one answer from the timer.
    const run = (what, steps = 7) => u.t.js(`{ refreshing = otaIn = true; clearTimeout(loopT); clearTimeout(otaT); const real = performance.now; let now = real.call(performance) + 1e6; performance.now = () => now; const was = {st, ota, stn, fwChain}; sure = upSaid = null;
      st = {...st, slots: st.slots.map(s => ({...s, on: true})), link: {...st.link, up: true, replies: 100}, timer: {...st.timer, boot: 7, receiver_stopped: false}}; ota = {...ota, active: true, step: "confirm", link: true, package: {...ota.package, id: "${NEW}", version: "9.0.0"}, timer: {id: "${NEW}", version: "9.0.0", update_mode: false, on_trial: true}};
      const out = []; for (let k = 0; k <= ${steps}; k++) { now += 500; st.link.replies++; { ${what} } noteSure(); out.push(upEarly()); } performance.now = real; ({st, ota, stn, fwChain} = was); sure = upSaid = null; out.indexOf(true) }`);
    const never = -1; same("all well: after 3 s", await run(""), 6);
    for (const [k, what] of Object.entries({"another step": `ota.step = "reboot"`, "no link to the timer": "ota.link = false", "another build": `ota.timer.id = "${OLD}"`, "in update mode": "ota.timer.update_mode = true", "not told yet what it runs": "ota.timer = null", "its receiver stopped": "st.timer.receiver_stopped = true", "it does not answer": "st.link.up = false", "too few answers": "st.link.replies = 101 + (k > 3)", "it starts over and over": "st.timer.boot = k",
      "the dongle's turn is next": "fwChain = {tmFirst: true}", "the dongle's image waits": "stn = {...stn, firmware: {...stn.firmware, waits: true}}"})) same(k, await run(what), never);
    same("a break: the three seconds start again", await run("ota.link = k !== 4", 14), 11); same("it started again: from there", await run("st.timer.boot = k < 4 ? 7 : 8", 14), 10); same("the dongle first, then the timer", await run("fwChain = {tmFirst: false}"), 6);
  },
  async "a command that takes long: which one, no word of loss while the dongle tries it, and one done after all"() {
    const i = serve("--gate"), t = await open("waiting", {mock: i, path: "?mode=race&quiet"}), mock = what => fetch(`http://127.0.0.1:${MOCK + i}/mock/${what}`, {method: "POST"}), wait = (what, more = "") => mock(`waiting?what=${encodeURIComponent(what)}${more}`);
    await until("the race", () => t.js("online() && !!st.slots && !!st.race && !!$('panel')?.firstElementChild")); const line = () => t.js("[...$('panel').querySelectorAll('.lost')].map(e => [e.textContent, e.classList.contains('bad')])"); same("nothing waits", await line(), []);
    await wait("the change of seat 3"); const [ms, say] = JSON.parse(await until("heard of", () => t.js(`st.cmd.waiting && JSON.stringify([st.cmd.waiting.ms, waitSay("seat")])`))); if (ms < 1000) same("not in the first second", say, ""); await until("said", async () => (await line()).length); same("which one", await line(), [["Sending the change of channel 3…", false]]);
    await wait("the race start", "&sending=0"); await until("the other", async () => /hear/.test((await line())[0]?.[0])); same("no longer sent", await line(), [["Waiting to hear whether the timer got it.", false]]);
    // Watched here for longer than the page waits by itself: not lost while the dongle tries it.
    await t.js(`window.ENDED = null; watch("race", () => false, good => { ENDED = good; }); onWay.at(-1).at -= 2 * LOST_MS; raceSent = {at: performance.now() - 2 * RACE_SENT_MS, failed: 0, end: new AbortController(), act: "start"}; 0`); await sleep(1200); same("still on its way", await t.js("[ENDED, !!raceSent]"), [null, true]);
    await mock("waiting"); await until("nothing waits any more", () => t.js("!st.cmd.waiting")); same("nothing said of it", await line(), []); await t.js("onWay.at(-1).at -= LOST_MS; raceSent.at -= RACE_SENT_MS; 0"); await until("then it is lost", () => t.js("ENDED === false && !raceSent"));
    await mock("lost?cmd=slot"); await until("told", () => t.js("!!st.cmd.error")); same("said", (await line()).some(x => x[1] && /change of channel 1/.test(x[0])), true); await mock("waiting?late=1"); await until("taken back", () => t.js("/^Done after all: the change of channel 1\\.$/.test($('toast').textContent) && !$('toast').hidden")); await until("nothing left of it, the other still said", async () => (await line()).map(x => x[0]).join() === "The timer did not confirm the change. Check the link and try again.");
    await t.js(`location.hash = "settings"`); await until("Settings", () => t.js("!!document.querySelector('[data-goto=power]')")); await t.js("showSec('power')"); await until("the power page", () => t.js("!!$('pwsending')")); await t.js(`watch("power", () => false, () => {}); 0`); await wait("the power settings");
    await until("said there too", () => t.js("renderBattery(), $('pwsending').textContent === 'Sending the power settings…'")); same("no fault in the page", t.errors, []);
  },
  // Another page chooses another timer while the package is on its way: from GitHub, or while the dongle's image goes first.
  async "firmware: a dongle that goes away is gone after 20 s while the timer alone is updated, and after 90 s when it starts its own"() {
    const i = serve("--gate", "--published", PUB), t = await open("awayup", {mock: i}); await until("the dongle read", () => t.js("online() && !!ota && !!stn?.firmware?.beside"));
    lost[i] = req => req.socket.destroy(); await until("a question asked before that is answered", () => t.js("!reachable"));   // its answer would count as one from the dongle
    const after = (s, waits) => t.js(`{ reachable = true; ota = {...ota, active: true, step: "confirm"}; upSeen = performance.now(); stn = {...stn, firmware: {...stn.firmware, waits: ${waits}}}; gotAt = performance.now() - ${s * 1000}; } refresh().then(() => online())`);
    same("one slow answer is no loss", await after(10, false), true); same("gone", await after(21, false), false); same("it starts its new firmware", await after(21, true), true); same("that took too long", await after(91, true), false);
  },
  async "firmware: an update is only for the timer it was pressed for"() {
    const [A, B] = ["1A2B3C4D", "5D5D5D5D"], use = u => u.t.js(`fetch("/api/pair", {method: "POST", body: "do=use&id=${B}"}).then(r => r.status)`), none = async u => { same("no update has begun", [(await u.ota()).active, await u.t.js("window.BEGUN")], [false, []]); same("no fault", u.t.errors, []); };
    const two = async name => { const u = await updater(name); await u.mock("pair?scene=two&hear_s=0"); await until("the first timer", () => u.t.js(`ota?.timer_id === "${A}" && !!ota.timer`)); await u.t.js(`{ const get = getPackage, post = api; window.HOLD = new Promise(go => window.GIVE = go); getPackage = async x => { window.ASKED = 1; await HOLD; return get(x); };
      window.BEGUN = []; api = (p, body, ...a) => { if (/action=start/.test(body)) window.BEGUN.push(body); return post(p, body, ...a); }; 0; }`); return u; };
    await Promise.all([
      (async () => { const u = await two("other-1"); await until("the button", () => u.t.js(`!!document.querySelector("[data-act=upget]:enabled")`)); await u.t.js(`document.querySelector("[data-act=upget]").click()`); await until("on its way", () => u.t.js("window.ASKED === 1"));
        await use(u); await until("the other one", () => u.t.js(`ota?.timer_id === "${B}"`)); await u.t.js("GIVE(); 0"); await until("it says why", async () => /Another timer is in use now/.test(await u.t.js(`upMsg?.text || ""`)), 15000); await none(u); })(),
      (async () => { const u = await two("other-2"); await u.press(); await until("on its way", () => u.t.js("window.ASKED === 1"), 30000); await use(u); await until("the other one", () => u.t.js(`ota?.timer_id === "${B}"`)); await u.t.js("GIVE(); 0");
        await until("it says why", async () => /Another timer is in use now/.test(await u.t.js(`upMsg?.text || ""`)), 15000); await sleep(1500); await none(u); same("the chain has ended", await u.t.js("fwChain"), null); })(),
    ]);
  },
  // Pressed with none in use yet, and one is by the time the package is there. And one that stopped for another timer goes on with the one in use when its button is pressed.
  async "firmware: an update pressed before a timer is in use goes on with the first one that is, and a new press with the one in use then"() {
    const A = "1A2B3C4D", listen = u => u.t.js(`{ const get = getPackage, post = api; window.HOLD = new Promise(go => window.GIVE = go); getPackage = async x => { window.ASKED = 1; await HOLD; return get(x); };
      window.BEGUN = []; api = (p, body, ...a) => { if (/action=start/.test(body)) window.BEGUN.push(body); return post(p, body, ...a); }; 0; }`), begun = async u => { await until("it begins, for that timer", () => u.t.js("window.BEGUN.length > 0"), 20000); same("named", await u.t.js("window.BEGUN"), [`action=start&timer=${A}`]); same("no fault", u.t.errors, []); };
    const none = async (name, act) => { const u = await updater(name); await u.mock("pair?scene=new"); await until("none in use", () => u.t.js("ota?.timer_id === null && !!ota.timer")); await listen(u); await until("the button", () => u.t.js(`!!document.querySelector("[data-act=${act}]:enabled")`)); await u.t.js(`document.querySelector("[data-act=${act}]").click()`);
      await until("on its way", () => u.t.js("window.ASKED === 1"), 30000); await u.mock("pair?scene=two&hear_s=0"); await until("one in use", () => u.t.js(`ota?.timer_id === "${A}" && !!ota.timer`)); await u.t.js("GIVE(); 0"); await begun(u); };
    await Promise.all([none("none-1", "upget"), none("none-2", "fwboth"),
      (async () => { const u = await updater("again"); await u.mock("pair?scene=two&hear_s=0"); await until("the first timer", () => u.t.js(`ota?.timer_id === "${A}" && !!ota.timer && !!pub`)); await listen(u); await u.t.js("GIVE(); fwChain = {...newChain('wait', false), of: '5D5D5D5D'}; tickChain(); 0");
        await until("the button", () => u.t.js(`/Another timer is in use now/.test(upMsg?.text) && !!document.querySelector("[data-act=fwgo]:enabled")`)); same("not by itself", await u.t.js("window.BEGUN"), []); await u.t.js(`document.querySelector("[data-act=fwgo]").click()`); await begun(u); })()]);
  },
  async "a tab left open over a firmware update takes the new page"() {
    const mock = serve(), t = await open("update", {mock}); await t.js("window.before = 1; typeof openedTag === 'undefined' || openedTag"); await sleep(600);
    tags[mock] = "two"; await t.js("run = -1"); await until("the new page", async () => !await t.js("window.before").catch(() => 1), 5000);
  },
  async "start call: the shortest wait"() {
    const t = await racer("shortest", {random: 0}); await t.js("startRace(false)");
    const times = await tone(t); same("said", times[0][0], "In less than 5."); inTime(times, 5);
  },
  async "start call: Start is the first tap, and the voice is slow to answer its first try"() {
    const t = await racer("first", {random: 0}); await t.js(`trying = new Promise(r => setTimeout(r, 1300)).then(() => { trying = null; }); startRace(false)`);
    const times = await tone(t); same("said", times[0][0], "In less than 5."); inTime(times, 5);
  },
  async "start call: the longest wait"() {
    const t = await racer("longest", {random: 0.9999}); await t.js("startRace(false)"); inTime(await tone(t), 5);
  },
  async "start call: a slow voice, first and second time"() {
    const t = await racer("slow", {random: 0, pace: 1.3}); await t.js("startRace(false)"); inTime(await tone(t), 5);
    await t.js("stopRace()"); await until("the stop", () => t.js("!raceState() && !queue.length && !calling")); await t.js("TIMES.length = 0; startRace(false)"); inTime(await tone(t), 5);
  },
  async "start call: over the gate link, and in the backup voice"() {
    const t = await racer("gate", {random: 0, args: ["--gate"]}); await t.js("startRace(false)"); inTime(await tone(t), 5);
    const p = await racer("pack", {random: 0, voice: false}); await until("the pack", () => p.js("!!pack")); await p.js("startRace(false)"); await tone(p);
    same("said", said(await p.heard()), ["backup in_less_5"]);
    const o = await racer("oldpack", {random: 0, voice: false}); await until("the pack", () => o.js("!!pack"));
    await o.js(`delete pack.meta.clips.in_less; delete pack.meta.clips.in_less_5; pack.meta.clips.pilots_ready = [0.1, 0.8]; startRace(false)`); await tone(o);
    same("an older pack", said(await o.heard()), ["backup pilots_ready"]);
  },
  async "start call: true words for every delay"() {
    const t = await open("words"), words = (max, final = false, heat = null) => t.js(`startCalls(${final}, ${JSON.stringify(heat)}, {delay_max: ${max}})[0]?.text ?? "nothing"`);
    same("words", await Promise.all([words(0), words(1), words(30), words(5, true), words(5, false, "B")]), ["nothing", "In less than 1.", "In less than 30.", "Final. In less than 5.", "Heat B. In less than 5."]);
    same("the pack's clips", await t.js(`[5, 12, 21].map(n => partClips(["in_less", n], {in_less_5: 1, n_12: 1}).map(x => x[0]).join(" "))`), ["in_less_5", "in_less n_12", "in_less n_20 n_1"]);
  },
  async "start call: it does not wait for what is being said"() {
    const t = await racer("busy", {random: 0}); await t.js("startRace(false)"); await t.js(`say("Race stopped, and a good deal more to say about it, for several seconds", ["race_stopped"])`);
    const times = await tone(t), i = times.findIndex(x => x[0] === "In less than 5."); if (i < 0) throw Error(`No call: ${JSON.stringify(times)}`); inTime(times.slice(i), 5);
  },
  async "start call: a voice that tells of its start twice is timed from the first"() {
    const t = await racer("twice", {random: 0, kind: "twice"}); await t.js("startRace(false)"); inTime(await tone(t), 5);
    const ms = await t.js("speechMs('In less than 5.', voice())"); if (ms < 1400) throw Error(`Taken to last ${ms} ms`);
  },
  async "start call: a latest delay of 1 is true, and of 0 there is only the tone"() {
    const t = await racer("one", {min: 0, max: 1}); await t.js("startRace(false)"); const times = await tone(t); same("said", times[0][0], "In less than 1."); inTime(times, 1);
    const o = await racer("nodelay", {min: 0, max: 0}); await o.js("startRace(false)"); same("heard and tone", (await tone(o)).map(x => x[0]), ["tone"]); same("sent", await o.js("SENT.map(x => x.replace(/&by=\\d+$/, ' in time'))"), ["cmd=start in time"]);
  },
  async "start call: earliest delay 0, the longest wait is still less than the number"() {
    // The call has 0.3 s to spare: a page that stood still for longer just then leaves it out, as it should, and that try does not count.
    for (let k = 1; ; k++) {
      const t = await racer(`zero${k}`, {min: 0, max: 5, random: 0.9999}); await t.js("{ const call = callStart; callStart = (calls, end, key) => { window.LEFT = end - timerNow() - bestCallMs(calls); call(calls, end, key); }; } startRace(false)");
      const times = await tone(t); if (k < 5 && times[0][0] === "tone" && await t.js("LEFT < 0")) { await t.close(); continue; }
      same("said", times[0][0], "In less than 5."); return inTime(times, 5);
    }
  },
  async "a browser that tells this page of no voices: a frame is told of them"() {
    const t = await open("novoices", {kind: "novoices"}); await t.tap(); await until("the voices", () => t.js("voices.length > 0"));
    await until("the try", () => t.js("!trying")); await t.js(`callout(${lap})`); await until("silence", () => t.js("!queue.length && !calling"));
    same("heard", said(await t.heard()), ["Bruno, 12 4"]);
  },
  async "start call: a page that only watches says the same for a short and a long wait"() {
    const t = await racer("watch", {min: 3, max: 6}), got = [];
    for (const delay of [3000, 6000]) {
      await t.js(`TIMES.length = 0; fetch("/api/cmd", {method: "POST", body: "cmd=start&delay=${delay}"}).then(() => 1)`); const times = await tone(t);
      got.push(times[0][0]); inTime(times, 6);
      await t.js("stopRace()"); await until("the stop", () => t.js("!raceState() && !queue.length && !calling"));
    }
    same("said", got, ["In less than 6.", "In less than 6."]);
  },
  async "start call: callouts off, only the tone after the timer's own delay"() {
    const t = await racer("off"); await t.js("prefs.callouts.on = false; startRace(false)");
    same("heard and tone", (await tone(t)).map(x => x[0]), ["tone"]); same("sent", await t.js("SENT.map(x => x.replace(/&by=\\d+$/, ' in time'))"), ["cmd=start in time"]);
  },
  async "a round stopped just as it starts: the next, with the same number, is called and has its tone"() {
    const t = await racer("again", {random: 0}); await t.js("startRace(false)"); await until("staged", () => t.js("session().state === 'staged'"));
    // Between two answers the page starts the round by its own clock, while the timer has just taken it back.
    await t.js(`refreshing = true; new Promise(r => setTimeout(r, goAt - timerNow() - 60)).then(() => fetch("/api/cmd", {method: "POST", body: "cmd=stop"})).then(() => 1)`);
    await tone(t); await t.js("refreshing = false; loop()"); await until("the stop", () => t.js("!raceState() && !queue.length && !calling"));
    await t.js("TIMES.length = 0; startRace(false)"); inTime(await tone(t), 5);
    same("round", await t.js("session().rounds.at(-1).n"), 1);
  },
  async "start call: a cancelled start is not called, nor its tone played"() {
    const t = await racer("cancel", {random: 0}); await t.js("startRace(false)"); await until("staged", () => t.js("session().state === 'staged'"));
    await sleep(700); await t.js(`stopRace("abort")`); await sleep(5000);
    const last = (await t.js("TIMES")).filter(x => x[0] !== "end").map(x => x[0]); same("last", last.at(-1), "Start cancelled"); same("tone", last.includes("tone"), false);
  },
  async "start call: auto-start with an earliest delay of 0 has only the tone"() {
    const t = await open("autozero", {mock: serve(), path: "?mode=race"}); await t.tap();
    await t.js(`command("cmd=format&end_by=laps&laps=1&holeshot=0&min_lap_ms=3000&delay_min=0&delay_max=3&auto=10")`);
    await until("the format", () => t.js("st.race.format.delay_max === 3")); await t.js("startRace(false)"); await tone(t); await t.js("TIMES.length = 0"); await tone(t, 50000);
    same("start calls", (await t.js("TIMES")).filter(x => /In less/.test(x[0])).length, 0);
  },
  async "start call: auto-start turned off during its call says so, and no tone comes"() {
    const t = await open("autooff", {mock: serve(), path: "?mode=race"}); await t.tap();
    await t.js(`command("cmd=format&end_by=laps&laps=1&holeshot=0&min_lap_ms=3000&delay_min=2&delay_max=2&auto=10")`);
    await sleep(800); await t.js("startRace(false)"); await tone(t); await t.js("TIMES.length = 0");
    await until("the call", () => t.js("TIMES.some(x => /In less/.test(x[0]))"), 45000); await t.js(`command("cmd=format&auto=0")`); await sleep(5000);
    const last = (await t.js("TIMES")).map(x => x[0]); same("last", last.at(-2), "Start cancelled"); same("tone", last.includes("tone"), false);
  },
  async "channels: none go out during LiveTime's race"() {
    const t = await twoPilots("livetime", "?mode=practice&quiet"), race = on => t.js(`fetch("/mock/laprf?client=1&race=${on}", {method: "POST"}).then(() => 1)`);
    await race(2); await until("LiveTime's race", () => t.js("st.timer.laprf.race === 2"));
    await t.js(`{ sit("", 0); sit(addPerson("Tim").id, 2); }`);
    await t.js("toPractice()"); await t.js(`mode = "race"; startRace(false).then(() => { mode = "practice"; })`); await sleep(1500);
    same("sent during the race", await t.js("SENT"), []); same("on", await t.js("seatsOn()"), [0, 1]);
    await race(0); await until("over", () => t.js("st.timer.laprf.race === 0")); await t.js("toPractice()"); await until("the change", () => t.js("seatsOn().join() === '0,1,2'"));
  },
  async "channels: a pilot who comes during auto-start is in the race from the next Start"() {
    const t = await twoPilots("autoadd", "?mode=race&quiet"), flew = n => t.js(`Object.values(lineupOf(session().rounds.find(r => r.n === ${n})).s).map(p => p.name)`);
    const waiting = n => until(`the wait after round ${n}`, () => t.js(`session().state === "waiting" && session().rounds.at(-1).n === ${n}`), 40000);
    await t.js(`command("cmd=format&end_by=laps&laps=1&holeshot=0&min_lap_ms=3000&delay_min=1&delay_max=1&auto=11")`); await until("the format", () => t.js("st.race.format.auto === 11"));
    await t.js("startRace(false)"); await until("round 1", () => t.js(`session().state === "running"`));
    await t.js(`sit(addPerson("Tim").id, 2); renderTiming()`); const says = () => t.js(`$("heats").textContent`);
    same("said", await says(), "Tim is not in the race until you press Start: R3 is off on the timer.");
    await waiting(1); await waiting(2); same("round 2", await flew(2), ["Anna", "Erik"]); same("channels sent", await slotsSent(t), 0);
    await t.js("startRace(false)"); await until("round 3", () => t.js(`session().rounds.at(-1).n === 3 && session().state === "running"`));
    same("round 3", await flew(3), ["Anna", "Erik", "Tim"]); same("said then", await says(), ""); same("channels sent then", await slotsSent(t), 1);
  },
  async "practice: stopped, nothing counts, in every tab and after a reload; resumed, no lap spans the stop"() {
    const mock = serve(), path = "?mode=practice", a = await open("stop", {mock, path}), b = await open("stop", {mock, path}); await a.tap();
    const now = t => t.js(`({time: Math.floor(practiceView().time / 1000), total: practiceView().total, stopped: stoppedAt() != null, says: $("p-say").textContent, button: $("p-stop").textContent, cur: practiceStats().rows.map(r => r.cur)})`);
    const passed = (since, n) => a.js(`{ const k = {}; for (const p of passes) if (p.boot === boot() && p.ms > ${since}) k[p.seat] = (k[p.seat] || 0) + 1; Object.values(k).filter(x => x >= ${n}).length > 1; }`);
    await until("laps", () => a.js("practiceView().total > 1"), 40000); await a.js(`$("p-stop").click()`);
    const stop = await a.js("stoppedAt()"); await sleep(1500); const was = await now(a);   // a pass from just before the stop may still have been on its way
    same("stopped", [was.stopped, was.says, was.button], [true, "Practice stopped", "Resume"]); await a.js("CALLED.length = 0");
    await until("passes during the stop", () => passed(stop, 1), 40000); await sleep(500);
    same("after passes", await now(a), was); same("callouts", (await a.js("CALLED")).concat(await b.js(`CALLED.filter(() => stoppedAt() == null)`)), []);
    same("the other tab", await now(b), was); await reloaded(b); await sleep(1500);
    await until("the reload", () => b.js("!!st?.slots && practiceView().total > 0")); same("after a reload", await now(b), was);
    await b.js(`$("p-stop").click()`); await until("resumed in both", async () => !(await now(a)).stopped); const go = await b.js("stops().at(-1)");
    same("no lap runs yet", (await now(a)).cur.filter(x => x != null), []);
    await until("laps after it", () => passed(go, 2), 60000); await sleep(300);
    const [got, want, time] = await a.js(`{ const by = i => passes.filter(p => p.boot === boot() && p.seat === i).map(p => p.ms), laps = l => l.slice(1).map((x, i) => x - l[i]).filter(x => x >= prefs.minLap && x <= prefs.maxLap);
      const rows = practiceView().rows; [rows.map(r => r.laps), rows.map(r => [...laps(by(r.p.seat).filter(x => x < ${stop})), ...laps(by(r.p.seat).filter(x => x > ${go}))]), practiceView().time - (timerNow() - Math.min(...passes.filter(p => p.boot === boot()).map(p => p.ms)))]; }`);
    same("laps", got, want); if (Math.abs(time + go - stop) > 50) throw Error(`The time is ${time} ms off the clock, stopped for ${go - stop}`);
    await a.js(`$("p-stop").click()`); same("stopped again", (await now(a)).stopped, true);
    const at = await a.js("boot()"); await a.js(`command("cmd=restart")`); await until("the timer's restart", () => a.js(`boot() !== ${at} && !!st?.slots`), 30000); await sleep(500);
    same("after a restart", (await now(a)).says, "Practice session");
    await until("its laps", () => a.js("practiceView().total > 0"), 50000); same("the button", (await now(a)).button, "Stop");
  },
  async "status panel: a value a row, in words the battery's mode and what is not as it should be"() {
    const t = await open("panel", {mock: serve("--gate"), path: "?mode=practice&quiet"}); await until("the timer", () => t.js("online() && !!st.detect && !!st.link.from_timer"));
    // What the panel shows for a changed state, and the tips, which screen readers get.
    const rows = patch => t.js(`(() => { const was = st; st = copy(st); const tm = st.timer, p = tm.power, l = st.link; l.loss = 0; l.rtt_ms = 36; for (const d of [l.to_timer, l.from_timer]) Object.assign(d, {loss: 0, snr: l.snr_floor + 20});
      Object.assign(p, {source: "poe", charge: "fast", charge_ma: 1024, bat_mv: 3860, bat_pct: 89, low: false, cold: false, hot: false, temp_c: 50}); tm.gps = {receiver: "ok", fix: true, sats: 9}; tm.laprf = {client: false, race: 0}; ${patch}; renderLink();
      const seen = e => [...e.children].map(x => x.textContent).filter(Boolean).join(" ") + ((e.querySelector(".v.warn,.v.bad") || e.matches(".low")) ? " !" : "");
      const out = {rows: [...document.querySelectorAll("#pop .tip,#pop .pmrow,#pop .pr:not([data-sys=fw])")].map(e => e.matches(".tip") ? e.textContent : seen(e)), bolt: document.querySelector("#pop .gg")?.dataset.mark === "cable", tips: [...document.querySelectorAll("#pop [title]")].map(e => e.getAttribute("aria-label") || e.title).join(" | ")};
      const rx = document.querySelector("#pop [data-sys=rx]"); out.rx = rx && (rx.querySelector(".ic.ok") && rx.querySelector(".v .ok svg") ? "green" : rx.querySelector(".ic.bad") && rx.querySelector(".v.bad") ? "red" : rx.querySelector(".ok, .bad, .warn") ? "?" : "grey");
      st = was; renderLink(); return out; })()`);
    const normal = ["89 Charging 1.0 A", "Timer 36 ms", "5.8 GHz"], but = o => normal.map((x, i) => o[i] ?? x);
    let v = await rows(""); same("normal", [v.rows, v.bolt, v.rx], [normal, true, "green"]);
    v = await rows(`p.source = "battery"; p.charge = "none"; p.bat_pct = 12; p.low = true; tm.gps = {receiver: "silent"}; l.loss = 22; l.from_timer.loss = 22; ltGoneAt = performance.now(); tm.laprf = {client: false, race: 2}`);
    same("trouble", [v.rows, v.bolt], [["12 Low 3.86 V !", "Timer 22 % lost !", "5.8 GHz"], false]); await t.js("ltGoneAt = 0");
    same("weak", (await rows("l.to_timer.snr = l.snr_floor + 1")).rows, but({1: "Timer Weak !"}));
    same("LiveTime, while it is connected", (await rows("tm.laprf = {client: true, race: 0}")).rows, [...normal, "LiveTime"]);
    same("too hot", (await rows(`p.hot = true; p.charge = "none"; p.temp_c = 75`)).rows, but({0: "89 Hot 3.86 V"}));
    same("too cold", (await rows(`p.cold = true; p.charge = "none"; p.temp_c = 20`)).rows, but({0: "89 Cold 3.86 V"}));
    // The receiver: what the timer says of it, never how much there is to hear.
    for (const [what, patch, colour, says] of [["stopped", "tm.receiver_stopped = true", "red", "5.8 GHz Stopped !"], ["nothing on the air", "tm.levels = tm.levels.map(() => 0); tm.passes = 0", "green"], ["resting", "tm.resting = true", "green"],
      ["no channel", "for (const s of st.slots) s.on = false", "grey", "5.8 GHz No channel"], ["a timer that does not say", "tm.receiver_stopped = null", "grey", "5.8 GHz –"], ["stopped, and then no link", "tm.receiver_stopped = true; l.up = false", "grey", "5.8 GHz –"]]) {
      v = await rows(patch); same(what, [v.rx, v.rows.find(x => x.startsWith("5.8"))], [colour, says || "5.8 GHz"]); }
    same("no battery", (await rows("p.battery = false; p.bat_pct = null; p.charge = 'none'")).rows, but({0: "Power PoE"}));
    v = await rows("l.up = false; l.age = 200000"); same("not heard", v.rows, ["89 Last known 3.86 V", "Timer No link !", "5.8 GHz –"]);
    if (!/last heard 3 min ago/.test(v.tips) || !/Charging from PoE/.test(v.tips)) throw Error(`The tips lack it: ${v.tips}`);
    same("not heard since the start", (await rows("l.up = false; l.age = null; st.timer = st.slots = st.detect = st.race = null")).rows, ["Timer No link !"]);
  },
  async "warnings: what is wrong, and at most two lines on what to do"() {
    // Every warning there is, drawn above the status button: its title, its advice, and the lines the advice takes.
    const cards = (t, patch) => t.js(`(() => { const was = [st, reachable, keepBad, ltGoneAt, dropped, sentWas, sentAt, fwMismatch]; st = copy(st); const tm = st.timer, p = tm.power, l = st.link;
      Object.assign(p, {source: "poe", charge: "fast", bat_pct: 89, low: false, cold: false, hot: false, faults: 0}); tm.gps = {receiver: "ok", fix: true, sats: 9}; if (l) for (const d of [l.to_timer, l.from_timer]) Object.assign(d, {loss: 0, snr: l.snr_floor + 20});
      ${patch}; const b = $("banner"), html = b.innerHTML, hidden = b.hidden; b.hidden = false; b.innerHTML = alerts().filter(x => x.lvl !== "info").map(x => alertCard(x)).join("");
      const out = [...b.querySelectorAll(".wc")].map(e => { const p = e.querySelector("p"); return {title: e.querySelector("b").textContent, text: p?.textContent || "", lines: p ? Math.round(p.getBoundingClientRect().height / parseFloat(getComputedStyle(p).lineHeight)) : 0, wide: Math.round(b.getBoundingClientRect().width)}; });
      b.innerHTML = html; b.hidden = hidden; [st, reachable, keepBad, ltGoneAt, dropped, sentWas, sentAt, fwMismatch] = was; alertSeen.clear(); return out; })()`);
    const all = {
      "This browser's storage is full": [`keepBad = "full"`, "Free some space, or new results are lost."],
      "This browser saves nothing": [`keepBad = "blocked"`, "Allow site data, or new results are lost."],
      "Timer turning off": [`p.turning_off = true`, "Plug in power to turn it on again."],
      "LiveTime is gone": [`ltGoneAt = performance.now()`, {gate: "Reconnect it within 1 min.", timer: "Reconnect it within 30 s."}],
      "3 passes were lost": [`dropped = {n: 3, at: performance.now()}`, ""],
      "Timer battery low": [`p.source = "battery"; p.low = true`, "Plug in power, or timing stops."],
      "Too cold to charge": [`p.cold = true; p.charge = "none"`, ""],
      "Too hot to charge": [`p.hot = true; p.charge = "none"`, "Move the timer out of the sun."],
      "The GPS is silent": [`tm.gps = {receiver: "silent"}`, "Restart the timer after the session."],
      "Laps may be wrong for R1": [`st.detect.seats[0].state = "unsure"`, "See Detection."],
      "No laps for R1": [`Object.assign(st.detect.seats[0], {floor: 592, enter: 556, exit: 396, state: "unsure"}); st.slots[0].t = 556`, "The trigger is below the noise. Set level"],
    }, gate = {
      "The dongle does not answer": [`reachable = false`, "Check its cable."],
      "Receiver stopped": [`tm.receiver_stopped = true`, "Nothing is timed. Restart the timer."],
      "The dongle's radio has stopped": [`l.up = false; l.polls = 9; sentWas = l.sent; sentAt = -1e6`, "Unplug it and plug it in again."],
      "No timer connected": [`l.up = false; l.polls = 9; sentAt = performance.now()`, "Check that it is on, or move closer."],
      "The link is weak": [`l.to_timer.snr = l.snr_floor + 1`, "Raise the antennas."],
      "Firmware mismatch": [`fwMismatch = () => ({who: "station"})`, "Update the dongle."],
    }, timer = {
      "The timer does not answer": [`reachable = false`, "Check its cable and power."],
      "The timer is in safe mode": [`st.safe_mode = true`, "Nothing is timed. Restart it."],
      "Receiver stopped": [`st.scanning = false`, "Nothing is timed. Restart the timer."],
    };
    for (const [name, own, args] of [["gate", gate, ["--gate"]], ["timer", timer, []]]) {
      const t = await open(`cards-${name}`, {mock: serve(...args)}); await until("the timer", () => t.js("online() && !!st.detect && !!power()"));
      for (const [title, [patch, text]] of Object.entries({...all, ...own})) {
        const got = await cards(t, patch); same(`${name}, ${title}`, got.map(c => [c.title, c.text]), [[title, text[name] ?? text]]);
        if (got[0].lines > 2 || got[0].wide > 220) throw Error(`${name}, ${title}: ${got[0].lines} lines at ${got[0].wide} px`);
      }
      // The charger's faults: the worst by name, the others under Settings.
      for (const [f, text] of [[8, "Battery voltage too high."], [0x10, "Input voltage out of range."], [0x20, "Too hot, charging stopped."], [0x30, "Charging took too long."], [0x40, "5 V boost for the LEDs overloaded."], [6, "Thermistor reads hot."], [0x80, "Watchdog ran out."], [0x48, "Battery voltage too high, and 1 more."], [1, "Code 0x01."]]) {
        const got = await cards(t, `p.faults = ${f}`); same(`${name}, charger ${f}`, got.map(c => [c.title, c.text]), [["Charger fault", text]]);
        if (got[0].lines > 2) throw Error(`${name}, charger ${f}: ${got[0].lines} lines`);
      }
    }
  },
  async "sound button: by the name, says what a press did, and asks when the browser wants a tap"() {
    const t = await open("sound"), now = () => t.js(`({cls: $("snd").className.trim(), says: $("snd").getAttribute("aria-label").split(".")[0], toast: $("toast").hidden ? "" : $("toast").textContent})`), press = () => t.js(`$("snd").click()`);
    await t.tap(); await until("the sound here", async () => (await now()).cls === "snd");
    await press(); same("muted", await now(), {cls: "snd off", says: "Callouts off", toast: "Callouts off"}); same("the muted icon is not faint", await t.js(`getComputedStyle($("snd").firstElementChild).opacity`), "1");
    await press(); same("on", await now(), {cls: "snd", says: "Callouts on", toast: "Callouts on"});
    await t.js("soundBlocked = true; drawSound()"); same("asks", (await now()).says, "Tap for sound"); same("seen", (await now()).cls, "snd ask");
    await press(); same("after the tap", await now(), {cls: "snd", says: "Callouts on", toast: "Callouts on"});
    const at = await t.js(`(() => { document.querySelector(".wm b").textContent = "A very long name for a lap timer"; const a = $("snd").getBoundingClientRect(), b = document.querySelector(".wm").getBoundingClientRect(), h = document.querySelector("header").getBoundingClientRect(); return [a.left >= b.right, a.right < h.right, a.width >= 40, a.height >= 40]; })()`);
    same("beside a long name, large enough", at, [true, true, true, true]);
  },
  async "a finger: the button that takes over from the one pressed is not pressed too"() {
    const t = await open("finger", {mock: serve(), path: "?mode=race&quiet"}); await t.phone(); const race = () => t.js("({state: session().state, rounds: session().rounds.length})");
    const delay = async s => { await t.js(`command("cmd=format&end_by=laps&laps=9&holeshot=0&min_lap_ms=3000&delay_min=${s}&delay_max=${s}&auto=0")`); await until("the format", () => t.js(`fmtNow().laps === 9 && fmtNow().delay_max === ${s}`)); };
    const seen = () => until("the button on screen a while", () => t.js("performance.now() - mainAt > 800")); await delay(8);   // long enough for a slow computer
    // Start turns into Cancel start under a double tap, however slow; a tap that means it still cancels.
    for (const gap of [120, 300]) {
      await seen(); const at = await t.touch("[data-act=start]"); await sleep(gap); await t.touch(at);
      await until("the start", async () => (await race()).state === "staged"); await sleep(1200); same(`a double tap, ${gap} ms`, (await race()).state, "staged"); await seen();
      await t.touch("[data-act=abort]"); await until("the start cancelled", async () => (await race()).state === "idle"); await until("Start again", () => t.js("!!$('panel').querySelector('[data-act=start]:enabled')"));
    }
    // A start that waited for its channels: the button said Cancel start all along, so it counts as soon as the round is staged.
    await t.js(`{ const real = fetch; window.fetch = async (u, o) => { if (/cmd=slot/.test(o?.body || "")) await new Promise(r => setTimeout(r, 2000)); return real(u, o); }; } flipUse(raceSeats()[0]);
      window.SAID = []; new MutationObserver(() => { const b = $("panel").querySelector(".main")?.textContent; if (b !== SAID.at(-1)) SAID.push(b); }).observe($("panel"), {childList: true, subtree: true, characterData: true, attributes: true}); 0`);
    await seen(); await t.touch("[data-act=start]"); await until("the start after its channels", async () => (await race()).state === "staged" && await t.js("!!$('panel').querySelector('[data-act=abort]')")); await t.touch("[data-act=abort]");
    await until("it cancelled", async () => (await race()).state === "idle", 2500); same("what the button said", await t.js("SAID.slice(SAID.indexOf('Cancel start')).slice(0, 3)"), ["Cancel start", "Starting…", "Cancel start"]);
    await until("Start once more", () => t.js("!!$('panel').querySelector('[data-act=start]:enabled')")); await seen(); await delay(3);
    // Hold to stop turns into Start under the finger that holds it.
    const n = (await race()).rounds; await t.touch("[data-act=start]"); await until("the round", async () => (await race()).state === "running"); await sleep(900);
    await t.touch("[data-hold=stop]", 300); await sleep(600); same("let go too early", (await race()).state, "running");
    await t.touch("[data-hold=stop]", 1500); await sleep(1500); same("held, then let go", await race(), {state: "idle", rounds: n + 1});
  },
  async "a finger on a page that is busy: a tap counts from when the finger came down"() {
    const i = serve(), t = await open("busy", {mock: i, path: "?mode=race&quiet"}); await t.phone(); const state = async () => (await (await fetch(`http://127.0.0.1:${MOCK + i}/api/state`)).json()).race.state;
    await t.js(`window.busy = ms => { const t = performance.now(); while (performance.now() - t < ms); }; command("cmd=format&end_by=laps&laps=9&holeshot=0&min_lap_ms=3000&delay_min=9&delay_max=9&auto=0")`); await until("the format", () => t.js("fmtNow().delay_max === 9"));
    const again = async () => { await until("the button on screen a while", () => t.js("performance.now() - mainAt > 800")); await t.touch("[data-act=abort]"); await until("the start cancelled", () => t.js("session().state === 'idle' && !!$('panel').querySelector('[data-act=start]:enabled') && performance.now() - mainAt > 800")); };
    // Busy once Cancel start is on screen, and the second tap within that.
    let at, quick = false;
    for (let i = 0; i < 6 && !quick; i++) {   // on a slow computer the second tap can come too late to be one of a double tap
      at = await t.touch("[data-act=start]"); const shown = await until("Cancel start", () => t.js("$('panel').querySelector('[data-act=abort]') && Number.isFinite(mainAt) && mainAt")), long = t.js("busy(1200)"); await sleep(100); await t.touch(at); await long; await sleep(600);
      quick = await t.js(`pressAt - ${shown} < TURN_MS`);   // the start itself may still be on its way
      const on = await until("staged, or called off", async () => await state() === "staged" ? "staged" : await t.js("!startWait && !raceSent && session().state === 'idle' && performance.now() - mainAt > 800") && "called off");
      if (quick) same("busy after it is drawn", on, "staged"); if (on === "staged") await again();
    }
    same("a second tap within that", quick, true);
    // Busy before it is: the finger still taps Start, however late.
    await t.js(`{ const o = new MutationObserver(() => { if ($("panel").querySelector("[data-act=abort]")) { o.disconnect(); busy(2000); } }); o.observe($("panel"), {childList: true, subtree: true, attributes: true}); }`);
    at = await t.touch("[data-act=start]"); await until("staged", async () => await state() === "staged"); await sleep(1200); await t.touch(at); await sleep(600);
    same("busy before it is drawn", await state(), "staged"); await again();
    // Hold to stop, let go early: the page hears of it late.
    await t.js(`command("cmd=start&delay=0")`); await until("the round", () => t.js("!!$('panel').querySelector('[data-hold=stop]')")); at = await t.touch("[data-hold=stop]", 100); await sleep(600);
    await Promise.all([t.touch(at, 300), sleep(100).then(() => t.js("busy(1500)"))]); await sleep(800); same("a short hold", await state(), "running");
    await Promise.all([t.touch(at, 900), sleep(100).then(() => t.js("busy(1500)"))]); await until("a whole hold stops it", async () => await state() === "idle", 3000);
    // Practice's Stop, twice.
    const p = await open("busy-practice", {mock: serve()}); await p.phone(); await until("laps", () => p.js("practiceView().active")); await p.js("window.busy = ms => { const t = performance.now(); while (performance.now() - t < ms); }");
    quick = false;
    for (let i = 0; i < 6 && !quick; i++) {
      await sleep(800); at = await p.touch("#p-stop"); await until("stopped", () => p.js("stoppedAt() != null")); const first = await p.js("lastPress.pstop"), long = p.js("busy(1200)"); await sleep(100); await p.touch(at); await long; await sleep(300);
      quick = await p.js(`pressAt - ${first} < TURN_MS`); if (quick) same("stays stopped", await p.js("stoppedAt() != null"), true);
    }
    same("a second Stop within that", quick, true);
  },
  async "a finger on Starting…: Cancel start, back under it on a busy page, is not pressed"() {
    const i = serve(), t = await open("starting", {mock: i, path: "?mode=race&quiet"}); await t.phone(); const main = act => t.js(`!!$("panel").querySelector(".main[data-act=${act}]:enabled") && performance.now() - mainAt > 800`);
    await t.js(`command("cmd=format&end_by=laps&laps=9&holeshot=0&min_lap_ms=3000&delay_min=9&delay_max=9&auto=0")`); await until("the format", () => t.js("fmtNow().delay_max === 9"));
    // Channels take 150 ms; the start is answered once the finger is down on Starting…, and the page is busy from when Cancel start is back.
    await t.js(`{ const real = fetch, wait = ms => new Promise(r => setTimeout(r, ms)); let said = "";
      window.fetch = async (u, o) => { const b = o?.body || ""; if (/cmd=slot/.test(b)) await wait(150); if (/cmd=start/.test(b)) { while (!window.down) await wait(5); await wait(50); } return real(u, o); };
      document.addEventListener("pointerdown", e => { if (e.target.closest(".main")?.textContent === "Starting…") window.down = performance.now(); }, true);
      document.addEventListener("click", e => { if (window.down) window.landed = e.target.closest(".main")?.dataset.act; }, true);
      new MutationObserver(() => { const b = $("panel").querySelector(".main")?.textContent; if (b === said) return; if (b === "Cancel start" && said === "Starting…") { const t = performance.now(); while (performance.now() - t < 1300); } if (b === "Cancel start" && !window.shown) window.shown = performance.now(); said = b; }).observe($("panel"), {childList: true, subtree: true, characterData: true, attributes: true}); 0; }`);
    let tried = false;
    for (let n = 0; n < 8 && !tried; n++) {   // on a slow computer the second tap can come too late, or be over too soon
      await until("Start", () => main("start")); await t.js("window.down = window.shown = window.landed = 0; flipUse(raceSeats()[0])"); const at = await t.touch("[data-act=start]");
      await until("Starting…", () => t.js(`$("panel").querySelector(".main")?.textContent === "Starting…"`)); await t.touch(at, 250); await sleep(1700);
      tried = await t.js(`landed === "abort" && down - shown < TURN_MS`); const on = await t.js("session().state");
      if (tried) same("the start", on, "staged");
      if (on === "staged") { await until("Cancel start", () => main("abort")); await t.touch("[data-act=abort]"); await until("idle", () => t.js("session().state === 'idle'")); }
    }
    same("a second tap that landed late", tried, true);
    // A browser whose events have another clock: Start and Hold to stop work all the same.
    for (const clock of ["Date.now()", "0"]) {
      await t.js(`Object.defineProperty(Event.prototype, "timeStamp", {configurable: true, get: () => ${clock}}); command("cmd=start&delay=0")`); await until("the round", () => t.js("session().state === 'running'")); await sleep(800);
      await t.touch("[data-hold=stop]", 1000); await until("held to stop", () => t.js("session().state === 'idle'"), 3000);
      await until("Start", () => main("start")); await t.touch("[data-act=start]"); await until("the start", () => t.js("session().state === 'staged'"), 3000); await until("Cancel start", () => main("abort")); await t.touch("[data-act=abort]"); await until("idle", () => t.js("session().state === 'idle'"), 3000);
    }
  },
  async "a phone: laps on screen in a race with heats, whole lap lists, solid buttons, room for the notch, and Back in Settings"() {
    const t = await open("phone", {mock: serve(), path: "?mode=race&quiet"}); await t.phone(); const top = s => t.js(`document.querySelector("${s}").getBoundingClientRect().top + scrollY`);
    await t.js(`${HEATS("Anna,Erik,Maximilian Andersson,Jo,Christoffer Lind,Sara,Wolfgang-Amadeus Mzt,Bo,Gustav,Ali".split(","), null)} renderTiming()`);
    same("before the first round: the heats, no empty board", await t.js(`[document.querySelectorAll(".heat").length, document.querySelector(".lb").hidden]`), [2, true]);
    await t.js(`command("cmd=format&end_by=laps&laps=3&holeshot=0&min_lap_ms=3000&delay_min=1&delay_max=1&auto=0")`); await until("the format", () => t.js("fmtNow().laps === 3")); await t.js("startRace(false)");
    await until("a lap", () => t.js("raceView().rows.some(r => r.n)"), 30000); await until("the rows in place", () => t.js("![...document.querySelectorAll('.row')].some(e => e.getAnimations().length)")); const at = await top(".row"); if (at >= 600) throw Error(`The first row starts at ${at}`); same("the heats come after it", await top("#heats") > at, true);
    await t.js("sheetSeat = document.querySelector('.row').dataset.pseat; renderSheet()"); same("a lap is one line", await t.js(`[...document.querySelectorAll(".lapl li:not(.brk)")].every(li => new Set([...li.children].map(e => Math.round(e.getBoundingClientRect().top + e.offsetHeight / 2))).size === 1)`), true); await t.js("sheetSeat = null; renderSheet()");
    await t.js("stopRace()"); await until("the end", () => t.js("session().state === 'idle' && !!document.querySelector('[data-act=start]')")); await sleep(500); same("the board stays where it was, below the result", await top("#heats") > await top(".row"), true);
    same("what is off covers what is under it", await t.js(`(() => { const e = document.querySelector(".main"); e.disabled = true; const c = getComputedStyle(e); return [c.opacity, /rgba|\\/ 0?\\.\\d/.test(c.backgroundColor)]; })()`), ["1", false]);
    const page = () => t.js(`$("setwrap").classList.contains("list") ? "list" : [...document.querySelectorAll(".spage")].find(e => !e.hidden).dataset.page`), go = async (what, code, want) => { await t.js(code); await until(what, async () => await page() === want); };
    await t.js(`location.hash = "#settings"`); await until("Settings", () => t.js("!!$('setwrap')")); await go("a page", `document.querySelector("[data-goto=timer]").click()`, "timer"); await go("Back", "history.back()", "list");
    await go("another page", `document.querySelector("[data-goto=callouts]").click()`, "callouts"); await go("the Settings tab", `$("setlink").click()`, "list"); await t.js("history.back()"); await until("Back to the race", () => t.js("view === 'timing'"));
    await t.insets({top: 47, bottom: 34}); same("the bar clears the clock", await t.js(`document.querySelector(".gig").getBoundingClientRect().top >= 47`), true);
    await t.phone(844, 390); await t.insets({left: 47, right: 47, bottom: 21}); same("on its side: the menu clears the notch, the status button is whole", await t.js(`(() => { const r = s => document.querySelector(s).getBoundingClientRect(); return [r(".tabs").left >= 47, r("#live").left >= 47, r("#live").bottom <= innerHeight - 21, r("#live").top >= r("#setlink").bottom]; })()`), [true, true, true, true]);
  },
  async "practice: the latest pass has its pilot's name as soon as it is given, without a new pass"() {
    const t = await people("spot", "?mode=practice&quiet"); await t.phone(); for (const [seat, ago] of [[0, 1000], [1, 2000], [2, 3000]]) await t.fly(seat, [ago + 9000, ago]); await t.js("tickPractice(true); 0"); const says = () => t.js(`$("spot").querySelector("[data-f=nm]").textContent`); same("nobody yet", await says(), "Unknown pilot");
    same("named, renamed and taken back, all on one pass", await t.js(`(() => { const s = practiceView().rows.flatMap(r => r.at).sort((a, b) => b.ms - a.ms)[0].seat, p = addPerson("Anna"), at = $("spot"), nm = () => at.querySelector("[data-f=nm]").textContent, out = [], back = undoable(() => sit(p.id, s, true)); at.classList.remove("hit");
      tickPractice(true); out.push(nm()); renamePerson(p.id, "Annika"); tickPractice(true); out.push(nm()); back(); tickPractice(true); out.push(nm()); return [out, at.classList.contains("hit")]; })()`), [["Anna", "Annika", "Unknown pilot"], false]); same("no fault", t.errors, []);
  },
  async "practice: the laps so far are given to whoever flew them, and back"() {
    const t = await people("whose", "?mode=practice&quiet"); await until("two minutes on the timer's clock", () => t.js("timerNow() > 5000"), 20000); await t.js(`{ st.timer.now = Math.max(timerNow(), 300000); gotAt = performance.now(); st.air.heard = []; window.T = Math.round(timerNow()); for (const n of ["Bo", "Cy", "Di"]) addPerson(n); sit(pilotNamed("Bo").id, 0); 0 }`);
    const rows = () => t.js("practiceView().rows.filter(r => r.n || r.p.id).map(r => `${r.p.name}${r.p.left ? ' left' : ''} ${r.laps.map(x => x / 1000).join('+')}`).sort().join(', ')");
    const sheet = () => t.js(`[...document.querySelectorAll("#psheet .whow button, #psheet .whow + p, #psheet .sh-head + p")].map(e => e.textContent + (e.getAttribute("aria-pressed") === "true" ? "*" : "")).join(" / ")`), names = () => t.js(`[...document.querySelectorAll("#psheet [data-pick]")].map(e => e.textContent + (e.disabled ? " off" : "")).join()`);
    const card = (seat, of = "") => t.js(`document.querySelector('.tile .t-ch[data-who="${seat}"]${of && `[data-of="${of}"]`}, .prow .t-ch[data-who="${seat}"]${of && `[data-of="${of}"]`}, .mini .t-ch[data-who="${seat}"]${of && `[data-of="${of}"]`}').click()`), how = v => t.js(`document.querySelector('[data-pickhow="${v}"]').click()`), pick = name => t.js(`[...document.querySelectorAll("#psheet [data-pick]")].find(e => e.firstElementChild?.textContent === "${name}").click()`);
    const toast = () => t.js(`$("toast").hidden ? "" : $("toast").firstChild.textContent`), undo = () => t.js(`$("toast").querySelector("button").click()`), from = v => t.js(`window.${v} = Math.round(timerNow()); 0`), took = x => t.js(`(${x}) / 1000`), later = s => t.js(`{ st.timer.now = timerNow() + ${s} * 1000; gotAt = performance.now(); 0 }`), shown = () => t.js("tickPractice(true); 0");
    await shown(); await card(0); same("no laps, no choice of which", [await sheet(), await names()], ["Who flies here now?", "Cy,Di,Not flying"]); await t.js("closeSheet()");
    await t.fly(0, [50000, 40000], "T"); await shown(); await card(0); same("one lap", await sheet(), "From now on* / The lap / Both / Bo keeps the lap. Who flies here now?"); await how("laps"); same("one lap's own words", await sheet(), "From now on / The lap* / Both / Bo stays on R1 and starts over. Whose is it?"); await t.js("closeSheet()");
    await t.fly(0, [29000, 17000, 4000], "T"); await shown(); const flown = "Bo 10+11+12+13"; same("four laps", await rows(), flown);
    // Only the laps: Bo flies on, from nothing.
    await card(0); same("more of them", await sheet(), "From now on* / The 4 laps / Both / Bo keeps the 4 laps. Who flies here now?"); await how("laps"); same("nobody who does not fly has flown them", await names(), "Cy,Di"); await pick("Cy"); same("said", await toast(), "The 4 laps are Cy's"); same("they are Cy's, and Bo flies on", [await rows(), await t.seated()], ["Bo , Cy left 10+11+12+13", "Bo,,,,,,,"]);
    // By when they were given, not by how fast the test comes here.
    await from("G"); await later(40); await t.fly(0, [-1000, -15000], "G"); const next = await took("G + 1000 - T + 4000"); same("what comes then is Bo's, and begins a run", await rows(), "Bo 14, Cy left 10+11+12+13"); await undo(); same("taken back, with what came since", [await rows(), await t.seated()], [`Bo 10+11+12+13+${next}+14`, "Bo,,,,,,,"]);
    // Both: the laps and the channel.
    await shown(); await card(0); await how("all"); same("asked", await sheet(), "From now on / The 6 laps / Both* / Who was it?"); await pick("Cy"); same("both said", await toast(), "Cy has R1 and the 6 laps"); same("both are Cy's", [await rows(), await t.seated()], [`Cy 10+11+12+13+${next}+14`, "Cy,,,,,,,"]); await undo(); same("and back", [await rows(), await t.seated()], [`Bo 10+11+12+13+${next}+14`, "Bo,,,,,,,"]);
    // From now on: the laps stay, on a card of somebody who has left. Whose they are can be told there too.
    await shown(); await card(0); await pick("Di"); same("from now on", [await rows(), await t.seated()], [`Bo left 10+11+12+13+${next}+14, Di `, "Di,,,,,,,"]); await from("D"); await later(20); await t.fly(0, [-1000, -8000], "D"); const sat = await took("D - G - 14000"); await shown(); const bo = await t.js(`pilotNamed("Bo").id`); await card(0, bo); same("the card of one who left", [await sheet(), await names()], ["Whose are the 6 laps?", "DiR1,Cy"]);
    await pick("Cy"); same("given from there", [await rows(), await t.seated()], [`Cy left 10+11+12+13+${next}+14, Di 7`, "Di,,,,,,,"]); await undo(); same("back there", await rows(), `Bo left 10+11+12+13+${next}+14, Di 7`);
    // Nobody known is on the channel, and no row says so: what comes after is not whoever got the laps before it.
    const had = await t.js("JSON.stringify([prefs.flew, prefs.seated])"); await t.js(`{ prefs.flew[boot()] = prefs.flew[boot()].filter(x => x[2] !== pilotNamed("Di").id); prefs.seated[0] = ""; keepList("c5gate", JSON.stringify(prefs)); flownOf = null; giveLaps(pilotNamed("Bo").id, pilotNamed("Cy").id); 0 }`); same("the channel is nobody's", await t.js("[flewLog().findLast(x => x[1] === 0)[2], prefs.seated[0]]"), ["", ""]);
    await t.js(`{ [prefs.flew, prefs.seated] = ${had}; keepList("c5gate", JSON.stringify(prefs)); flownOf = null; 0 }`); same("as before that", await rows(), `Bo left 10+11+12+13+${next}+14, Di 7`);
    // Whoever flew on another channel meanwhile cannot have flown these.
    await t.js(`{ sit(pilotNamed("Cy").id, 1); prefs.flew[boot()].forEach(x => { if (x[1] === 1) x[0] = 0; }); flownOf = null; 0 }`); await t.fly(1, [30000, 10000], "T"); await shown(); await card(0, bo); same("one was in the air then", await names(), "DiR1,Cyflew then off");
    await t.js(`choose(pilotNamed("Cy").id)`); same("nor typed", [await toast(), await t.js("!!pick")], ["Cy flew at the same time", true]); await t.js("closeSheet()");
    // Changed since on another page: it is not taken back over that.
    await card(0, bo); await pick("Di"); const given = await rows(); await t.js(`giveLaps(pilotNamed("Di").id, pilotNamed("Bo").id)`); await undo(); same("changed since", await toast(), "Changed since, so it stays"); same("all laps have somebody", [given, await t.js("practiceView().rows.reduce((n, r) => n + r.n, 0)")], [`Cy 20, Di 10+11+12+13+${next}+14+${sat}+7`, 9]); same("no fault", t.errors, []);
  },
  async "practice: laps given to somebody else are so in every tab and after a reload, and are not taken back over another's change"() {
    const i = serve(); await until("the mock", () => fetch(`http://127.0.0.1:${MOCK + i}/mock/air?empty=1`, {method: "POST"}).catch(() => null)); const a = await open("whose2", {mock: i}), b = await open("whose2", {mock: i}), S = 5;   // a channel with only the passes given here
    for (let i = 0; i < 8; i++) await a.js(`command("cmd=slot&seat=${i}&on=${+(i === S)}&mhz=" + st.slots[${i}].mhz + "&t=4000")`); for (const t of [a, b]) await until("one channel", () => t.js(`seatsOn().join() === "${S}" && !document.querySelector(".prow,.mini")`));
    await a.js(`{ for (const n of ["Bo", "Cy", "Di"]) if (!pilotNamed(n)) addPerson(n); sit(pilotNamed("Bo").id, ${S}); 0 }`); const from = await a.js("Math.round(timerNow()) - 70000"); same("a time the timer has had", from > 0, true);
    const fly = async (...at) => { for (const t of [a, b]) await t.js(`addPasses(${JSON.stringify(at)}.map(s => ({boot: boot(), seat: ${S}, ms: ${from} + s * 1000, id: 60000 + s, peak: 3000}))); tickPractice(true)`); };
    const rows = t => t.js("practiceView().rows.filter(r => r.n || r.p.id).map(r => `${r.p.name} ${r.laps.map(x => x / 1000).join('+')}`).sort().join(', ')"), both = async (what, want) => { for (const t of [a, b]) await until(what, async () => await rows(t) === want).catch(async e => { throw Error(`${e.message}: ${await rows(t)}, expected ${want}`); }); };
    const give = async (t, how, name) => t.js(`{ openPick({seat: ${S}}); pick.how = "${how}"; choose(pilotNamed("${name}").id); 0 }`), undo = t => t.js(`$("toast").querySelector("button").click()`);
    await fly(0, 20, 41, 63); await both("as flown", "Bo 20+21+22"); await give(a, "laps", "Cy"); await both("given", "Bo , Cy 20+21+22"); await a.js("window.old = 1; setTimeout(() => location.reload()); 0"); await until("the page again", () => a.js("!window.old && !!st?.slots && prefs.seated.some(x => x)")); await fly(0, 20, 41, 63); await both("after a reload", "Bo , Cy 20+21+22");
    // The other tab gives them on, and takes that back after another pass; then the first changes them before it does.
    await b.js(`{ openPick({seat: ${S}, key: pilotNamed("Cy").id}); choose(pilotNamed("Di").id); 0 }`); await both("given on", "Bo , Di 20+21+22"); await fly(66); await undo(b); await both("taken back after a pass", "Bo , Cy 20+21+22");
    await b.js(`{ openPick({seat: ${S}, key: pilotNamed("Cy").id}); choose(pilotNamed("Di").id); 0 }`); await both("given on again", "Bo , Di 20+21+22"); await a.js(`{ openPick({seat: ${S}, key: pilotNamed("Di").id}); choose(pilotNamed("Bo").id); 0 }`); await both("the first gives them to Bo", "Bo 20+21+22"); await undo(b);
    same("not over that", await b.js(`$("toast").firstChild.textContent`), "Changed since, so it stays"); await both("as the last one said", "Bo 20+21+22"); same("no fault", [...a.errors, ...b.errors], []);
  },
  async "Practice: a pass too many is taken out, in every tab and after a reload, and can be put back"() {
    const i = serve(); await until("the mock", () => fetch(`http://127.0.0.1:${MOCK + i}/mock/air?empty=1`, {method: "POST"}).catch(() => null));   // no passes but the ones given here
    const a = await open("joins", {mock: i}), b = await open("joins", {mock: i}), S = 5;   // a channel with only the passes given here: its trigger is above every pass of the mock's
    for (let i = 0; i < 8; i++) await a.js(`command("cmd=slot&seat=${i}&on=${+(i === S)}&mhz=" + st.slots[${i}].mhz + "&t=4000")`);
    for (const t of [a, b]) await until("one channel", () => t.js(`seatsOn().join() === "${S}" && !document.querySelector(".prow,.mini")`));
    // 26 is one too many; 63 is too soon after 61 to count. The last was 5 s ago.
    const from = await a.js("Math.round(timerNow()) - 85000"), fly = `addPasses([0, 20, 26, 40, 61, 63, 80].map((s, i) => ({boot: boot(), seat: ${S}, ms: ${from} + s * 1000, id: 60000 + i, peak: 3000}))); tickPractice(true)`; same("a time the timer has had", from > 0, true);
    for (const t of [a, b]) await t.js(fly);
    const laps = t => t.js("practiceView().rows[0]?.laps.map(x => x / 1000) ?? []"), list = t => t.js(`[...document.querySelectorAll(".t-laps [data-lap] b")].map(e => +e.textContent).reverse()`);
    const lap = async n => { await a.js(`[...document.querySelectorAll(".t-laps [data-lap]")].at(-${n}).click()`); return a.js(`[...document.querySelectorAll(".joins button")].map(e => [...e.children].map(x => x.textContent).join(": "))`); };
    const press = n => a.js(`document.querySelectorAll(".joins button")[${n}].click()`), toast = () => a.js(`$("toast").hidden ? "" : $("toast").textContent`), undo = () => a.js(`$("toast").querySelector("button").click()`);
    const both = async (what, want) => { for (const t of [a, b]) { await until(what, async () => JSON.stringify(await laps(t)) === JSON.stringify(want)).catch(async e => { throw Error(`${e.message} ${JSON.stringify(await laps(t))}`); }); same(`${what}: the list`, await list(t), want); } };
    const all = [20, 6, 14, 21, 19]; await both("as flown", all);
    // The first session of this timer start, undone: what was taken out meanwhile stays out.
    await a.js(`document.querySelector("[data-act=clear]").click(); takeOut(["${S}:${from + 26000}"], true)`); await undo(); await both("the first session undone", [20, 20, 21, 19]); await a.js(`takeOut(["${S}:${from + 26000}"], false)`); await both("as flown again", all);
    same("lap 2", await lap(2), ["With lap 1: 26.00", "With lap 3: 20.00"]); await press(1); same("said", await toast(), "Lap 2 joined with lap 3Undo"); same("the choice is gone", await a.js(`[!!document.querySelector(".joins"), document.querySelector("header").inert]`), [false, false]);
    await both("joined", [20, 20, 21, 19]); same("best, average and best 3", await b.js("(r => [r.best, r.avg, r.best3, practiceView().fastest, practiceView().total])(practiceView().rows[0])"), [19000, 20000, 60000, 19000, 4]);
    same("the CSV", await a.js(`sessionCsv(sessionData()).trim().split("\\n").slice(1).map(l => +l.split(",")[5])`), [20, 20, 21, 19]); same("the timer's passes stay", await a.js(`passes.filter(p => p.seat === ${S}).length`), 7);
    await undo(); await both("Undo", all); await lap(2); await press(0); await both("with the one before", [26, 14, 21, 19]); await undo(); await both("Undo again", all);
    // The first and the last of a run, and a pass that was too soon after the one taken out.
    same("lap 1", await lap(1), ["Take it out: The run starts after it", "With lap 2: 26.00"]); await press(0); same("lap 1 said", await toast(), "Lap 1 taken outUndo"); await both("without the first", [6, 14, 21, 19]); await undo();
    same("the last", await lap(5), ["Start at the next pass: 17.00", "With the lap flown now: It ends at the next pass"]); await press(1); await both("without the last", [20, 6, 14, 21]); await undo();
    same("a real one after it", await lap(4), ["With lap 3: 35.00", "End at the next pass: 23.00"]); await press(1); await both("the real one counts", [20, 6, 14, 23, 17]); await undo(); await both("all again", all);
    await a.js("prefs.maxLap = 30000; savePrefs(); tickPractice(true)"); same("longer than a lap may be", (await lap(4))[0], "With lap 3: 35.00 is over the longest lap: neither counts"); await a.js("closeSheets(); prefs.maxLap = 60000; savePrefs(); tickPractice(true)");
    await lap(5); await a.js("stopSession()"); same("stopped: the lap goes", await a.js(`document.querySelectorAll(".joins button")[1].textContent`), "Take it outThe last lap of the run"); await a.js("closeSheets(); stopSession()");
    await lap(2); await a.js(`location.hash = "#signal"`); await until("another view", () => a.js("view === 'signal'")); same("the menu works there", await a.js(`document.querySelector("header").inert`), false); await a.js("history.back()"); await until("back in Practice", () => a.js("view === 'timing' && !!$('pbody')")); same("without the choice", await a.js(`!!document.querySelector(".joins")`), false);
    // Kept through a stop, a new session that is undone, and a reload.
    await lap(2); await press(1); await a.js("stopSession()"); await a.js("stopSession()"); await a.js(`document.querySelector("[data-act=clear]").click()`); await until("a new session", async () => (await laps(b)).length === 0); await undo(); await both("after a new session undone", [20, 20, 21, 19]);
    await a.js("window.old = 1; setTimeout(() => location.reload()); 0"); await until("the page again", () => a.js("!window.old && !!st?.slots && practiceView().rows[0]?.n > 0")); await both("after a reload", [20, 20, 21, 19]);
    await lap(1); await press(0); await both("one more", [20, 21, 19]); same("told in the list", await b.js(`[...document.querySelectorAll(".t-laps .struck")].map(e => e.textContent)`), ["Removed6.00", "Removedstart"]);
    for (const s of [26, 0]) await b.js(`document.querySelector("[data-putback='${S}:${from + s * 1000}']").click()`); await both("put back", all);
    // The practice as it is kept when the timer restarts.
    await lap(2); await press(1); await both("joined again", [20, 20, 21, 19]); await a.js(`window.first = boot(); fetch("/mock/safe?on=0", {method: "POST"}).then(() => 1)`); await until("the timer again", () => a.js("boot() !== first && online()"));
    same("Earlier sessions", await a.js(`sessionCsv(earlier()[0]).trim().split("\\n").slice(1).map(l => +l.split(",")[5])`), [20, 20, 21, 19]);
  },
  async "a false lap goes with one press and comes back with one: Practice, in every tab, after a reload and in what is kept"() {
    const i = serve(), S = 5; await until("the mock", () => fetch(`http://127.0.0.1:${MOCK + i}/mock/air?empty=1`, {method: "POST"}).catch(() => null));
    const a = await open("cut", {mock: i}), b = await open("cut", {mock: i}); for (let i = 0; i < 8; i++) await a.js(`command("cmd=slot&seat=${i}&on=${+(i === S)}&mhz=" + st.slots[${i}].mhz + "&t=4000")`);
    for (const t of [a, b]) await until("one channel", () => t.js(`seatsOn().join() === "${S}" && !document.querySelector(".prow,.mini")`));
    const from = await a.js("Math.round(timerNow()) - 85000"), at = s => `${S}:${from + s * 1000}`, fly = `addPasses([0, 20, 26, 40, 61, 80].map((s, i) => ({boot: boot(), seat: ${S}, ms: ${from} + s * 1000, id: 60000 + i, peak: 3000}))); tickPractice(true)`; same("a time the timer has had", from > 0, true); for (const t of [a, b]) await t.js(fly);
    const row = t => t.js("(r => [r.laps.map(x => x / 1000), r.best / 1000])(practiceView().rows[0])"), both = async (what, want) => { for (const t of [a, b]) await until(what, async () => JSON.stringify(await row(t)) === JSON.stringify(want)).catch(async e => { throw Error(`${e.message} ${JSON.stringify(await row(t))}`); }); };
    const press = (t, what, s) => t.js(`document.querySelector("[data-${what}='${at(s)}']").click()`), had = [[20, 6, 14, 21, 19], 6]; await both("as flown", had);
    same("each lap has its cross", await a.js(`document.querySelectorAll(".t-laps [data-cut]").length`), 5); await press(a, "cut", 26); await both("its time joins the next lap's", [[20, 20, 21, 19], 19]);
    same("struck out where it was", await b.js(`[...document.querySelectorAll(".t-laps li")].map(e => e.classList.contains("struck"))`), [false, false, false, true, false]); same("nothing floats", await a.js(`$("toast").hidden`), true);
    same("the CSV", await a.js(`sessionCsv(sessionData()).trim().split("\\n").slice(1).map(l => +l.split(",")[5])`), [20, 20, 21, 19]);
    await sleep(700); await press(b, "putback", 26); await both("put back", had); await sleep(700);
    // Two laps in a row, one straight after the other; and the second press of a double one is not for the button that came there.
    await press(a, "cut", 26); await press(a, "putback", 26); await press(a, "cut", 80); await both("both gone, neither back", [[20, 20, 21], 20]);
    await a.js("window.old = 1; setTimeout(() => location.reload()); 0"); await until("the page again", () => a.js("!window.old && !!st?.slots && practiceView().rows[0]?.n > 0")); await both("after a reload", [[20, 20, 21], 20]);
    // By key: the focus is on what undoes it.
    await a.js(`document.querySelector("[data-putback='${at(80)}']").focus()`); await press(a, "putback", 80); same("the keyboard stays there", await a.js("document.activeElement.dataset.cut"), at(80)); await both("one back", [[20, 20, 21, 19], 19]);
    await a.js(`window.first = boot(); fetch("/mock/safe?on=0", {method: "POST"}).then(() => 1)`); await until("the timer again", () => a.js("boot() !== first && online()"));
    same("Earlier sessions", await a.js(`sessionCsv(earlier()[0]).trim().split("\\n").slice(1).map(l => +l.split(",")[5])`), [20, 20, 21, 19]);
  },
  async "a false lap in a race: its time joins the next, places and the session follow, also for the holeshot and in what is kept"() {
    const i = serve(), post = q => fetch(`http://127.0.0.1:${MOCK + i}/mock/${q}`, {method: "POST"}); await until("the mock", () => post("air?empty=1").catch(() => null));
    const t = await open("racecut", {mock: i, path: "?mode=race&quiet"}); await until("the race", () => t.js("!!st?.race")); await until("a while on the timer's clock", () => t.js("timerNow() > 60000"), 70000); for (let i = 0; i < 8; i++) await t.js(`command("cmd=slot&seat=${i}&on=${+(i < 2)}&mhz=" + st.slots[${i}].mhz + "&t=4000")`); await t.js(`{ sit(addPerson("Ana").id, 0); sit(addPerson("Bo").id, 1); }`); await until("two pilots", () => t.js("racePilots().filter(p => p.name === 'Ana' || p.name === 'Bo').length === 2"));
    await until("no answer on its way", () => t.js("!refreshing && (refreshing = true, clearTimeout(loopT), true)"));
    const start = await t.js(`(() => { const start = Math.round(timerNow()) - 50000; window.PASS = (seat, l) => l.map((s, i) => ({boot: boot(), seat, ms: start + s * 1000, id: 61000 + seat * 100 + i, peak: 0})); passes.length = 0; flownOf = null; addPasses([...PASS(0, [2, 12, 16, 24, 34]), ...PASS(1, [3, 14, 25, 33.5])]);
      st.race = {...st.race, state: "idle", format: {...st.race.format, rank: "best"}, rounds: [{n: 1, final: false, end_by: "mins", laps: 5, mins: 10, holeshot: true, min_lap_ms: 3000, start, end_ms: start + 40000}]}; roundSel = null; renderTiming(); return start; })()`);
    const id = s => `0:${start + s * 1000}`, view = () => t.js(`(v => ["laps", "best", "total"].map(k => { const x = v.rows.find(r => r.p.seat === 0)[k]; return x.map ? x.map(y => y / 1000) : x / 1000; }).concat(v.rows.findIndex(r => r.p.seat === 0) + 1))(roundView(session().rounds[0]))`), press = (what, s) => t.js(`document.querySelector(".lapl [data-${what}='${id(s)}']").click()`);
    same("as flown", await view(), [[10, 4, 8, 10], 4, 32, 1]); await t.js(`document.querySelector("#rows .row").click()`); same("each has its cross, the holeshot too", await t.js(`document.querySelectorAll(".lapl [data-cut]").length`), 5);
    await press("cut", 16); same("one press", await view(), [[10, 12, 10], 10, 32, 2]); same("in the session", await t.js("sessionView().rows.find(r => r.p.seat === 0).best"), 10000); same("said there", await t.js(`document.querySelector(".lapl .struck").textContent`), "Removed4.00");
    same("the CSV", await t.js(`sessionCsv(sessionData()).trim().split("\\n").slice(1).map(l => +l.split(",")[5]).sort((a, b) => a - b)`), [8.5, 10, 10, 11, 11, 12]);
    same("what is kept", await t.js("keepSession(); Object.keys(archived().find(d => d.rounds.length).out)"), [id(16)]); await sleep(700); await press("putback", 16); same("and back", await view(), [[10, 4, 8, 10], 4, 32, 1]); await sleep(700);
    await press("cut", 2); same("the holeshot: the next pass is it", await view(), [[4, 8, 10], 4, 22, 2]); await sleep(700); await press("putback", 2); await press("cut", 34); same("the last", await view(), [[10, 4, 8], 4, 22, 1]);
  },
  async "a lap the timer doubts: quietly marked, no best and none for the next, until it is kept or removed"() {
    const i = serve("--gate"), S = 5, post = q => fetch(`http://127.0.0.1:${MOCK + i}/mock/${q}`, {method: "POST"}); await until("the mock", () => post("air?empty=1").catch(() => null));
    const a = await open("doubt", {mock: i}), b = await open("doubt2", {mock: i}); for (let i = 0; i < 8; i++) await a.js(`command("cmd=slot&seat=${i}&on=${+(i === S)}&mhz=" + st.slots[${i}].mhz + "&t=4000")`);
    for (const t of [a, b]) await until("one channel", () => t.js(`seatsOn().join() === "${S}" && !!kept`)); await until("a while on the timer's clock", () => a.js("timerNow() > 75000"), 90000);
    const from = await a.js("Math.round(timerNow()) - 72000"), at = s => `${S}:${from + s * 1000}`; for (const s of [0, 20, 26, 40, 61]) await post(`pass?seat=${S}&ms=${from + s * 1000}${s === 26 ? "&doubt=1" : ""}`);
    const row = t => t.js("(r => [r.laps.map(x => x / 1000), r.best / 1000])(practiceView().rows[0] || {laps: [], best: 0})"), both = async (what, want) => { for (const t of [a, b]) await until(what, async () => JSON.stringify(await row(t)) === JSON.stringify(want)).catch(async e => { throw Error(`${e.message} ${JSON.stringify(await row(t))}`); }); };
    await both("counted, and no best", [[20, 6, 14, 21], 20]); const marks = t => t.js(`[...document.querySelectorAll(".t-laps li")].reverse().map(e => (e.classList.contains("unsure") ? "?" : "") + (e.querySelector("[data-keep]") ? "keep" : ""))`); same("its mark, and one on the lap that begins with it", await marks(a), ["", "?keep", "?", ""]);
    same("the CSV says it", await a.js(`sessionCsv(sessionData()).trim().split("\\n").slice(1).map(l => l.split(",").at(-1))`), ["0", "1", "1", "0"]);
    await a.js("window.old = 1; setTimeout(() => location.reload()); 0"); await until("the page again", () => a.js("!window.old && !!st?.slots && practiceView().rows[0]?.n > 0")); await both("after a reload", [[20, 6, 14, 21], 20]);
    await a.js(`document.querySelector("[data-keep='${at(26)}']").click()`); await both("kept, on both", [[20, 6, 14, 21], 6]); same("no mark left", await marks(b), ["", "", "", ""]); await sleep(700);
    await a.js(`document.querySelector("[data-cut='${at(26)}']").click()`); await both("or removed", [[20, 20, 21], 20]); same("no fault", [...a.errors, ...b.errors], []);
  },
  async "a lap the timer doubts gets its time in the call, no best and no difference, nor does the next"() {
    const t = await open("doubtsaid"); await t.tap(); await until("a second", () => t.js("performance.now() > 1500 && !trying"));
    const go = async (gone, sure) => { await t.clear(); await t.js(`{ refreshing = true; clearTimeout(loopT); prefs.profiles = [{id: "one", name: "Bruno"}]; prefs.seated[0] = "one"; prefs.flew = {}; ${switched("name time diff best")}; const now = Math.round(timerNow()) - 100;
      passes.splice(0, passes.length, ...${JSON.stringify(gone)}.map((d, i) => ({boot: boot(), seat: 0, ms: now - d, n: 0, peak: 0, ...i === ${sure} ? {doubt: 1} : {}}))); flownOf = null; setPractice({from: 0, stops: [], ok: {}}); realAnnounce([passes.at(-1)]); }`); await until("silence", () => t.js("!queue.length && !calling")); return (await t.heard()).join(" + "); };
    same("sure", await go([32700, 20000, 0], -1), "chime + Bruno, 20 0, plus 7 3"); same("a fastest lap", await go([27400, 12400, 0], -1), "chime + Bruno, 12 4, minus 2 6, fastest lap");
    same("a doubted one", await go([45000, 12400, 0], 2), "chime + Bruno, 12 4"); same("the lap after it", await go([45000, 12400, 0], 1), "chime + Bruno, 12 4");
  },
  async "the shortest lap stands beside the race and beside Practice, worded alike, and reaches the timer"() {
    const t = await open("shortest", {mock: serve(), path: "?mode=race&quiet"}); await until("the race", () => t.js("!!st?.race")); await t.js(`document.querySelector("[data-racepop=format]").click()`);
    const f = `document.querySelector("[data-rshort][data-d='1']").closest(".field")`, race = await t.js(`${f}.querySelector("span").textContent`), was = await t.js("st.race.format.min_lap_ms"); await t.js(`document.querySelector("[data-rshort][data-d='1']").click()`); await t.js(`document.querySelector("[data-rshort][data-d='1']").click()`);
    await until("on the timer", () => t.js(`st.race.format.min_lap_ms === ${was + 1000}`)); same("shown", await t.js(`${f}.querySelector(".t").textContent`), `${((was + 1000) / 1000).toFixed(1)} s`);
    await t.js("setMode('practice')"); await until("Practice", () => t.js("!!document.querySelector('[data-pact=rules]')")); same("alike", await t.js(`document.querySelector("[data-cstep=minLap]").closest(".field").querySelector("span").textContent`), race); same("each has its own", await t.js("prefs.minLap"), 4000);
  },
  async "a finger: the crosses of a pilot's laps are as large as a fingertip, and the list fits a narrow phone"() {
    const i = serve(), t = await open("cutfinger", {mock: i}); for (const w of [360, 390]) { await t.phone(w); await until("laps", () => t.js("practiceView().rows.some(r => r.n > 2)"), 60000);
      await t.js("addPasses = () => []; zoomed || zoomPilot(practiceView().rows.find(r => r.n > 2).p.key)"); await until("the crosses", () => t.js(`!!document.querySelector(".t-laps [data-cut]")`));
      same(`nothing sticks out at ${w}`, await t.js("document.documentElement.scrollWidth <= innerWidth"), true); same("high enough", await t.js(`Math.min(...[...document.querySelectorAll(".t-laps [data-cut]")].map(e => Math.min(e.offsetWidth, e.offsetHeight))) >= 36`), true); }
    const n = () => t.js("Object.keys(takenOut()).length"), at = await t.touch(".t-laps li:nth-child(2) [data-cut]"); await sleep(150); await t.touch(at); await sleep(300); same("a double tap removes it once, and leaves it so", await n(), 1); await sleep(700); await t.touch(".t-laps .struck [data-putback]"); await until("put back", async () => await n() === 0);
  },
  async "a finger: a double tap on a lap changes nothing, nor does one on a choice take away its Undo"() {
    const t = await open("joins-finger", {mock: serve()}); await t.phone(); await until("laps", () => t.js("practiceView().rows.some(r => r.n > 2)"), 60000);
    await t.js("zoomPilot(practiceView().rows.find(r => r.n > 2).p.key)"); await t.js("addPasses = () => []; 0");   // no lap moves under the finger
    await t.js("document.getAnimations().forEach(a => a.effect.getTiming().iterations === Infinity || a.finish())"); await sleep(400); const n = () => t.js("Object.keys(takenOut()).length"), at = await t.touch(".t-laps li:nth-child(2) [data-lap]"); await sleep(150); await t.touch(at); await sleep(300);
    same("open, and nothing chosen", [await t.js(`!!document.querySelector(".joins")`), await n()], [true, 0]); await sleep(700);
    const on = await t.touch(".joins button:last-child"); await sleep(150); await t.touch(on); await sleep(300); same("chosen once", [await n(), await t.js(`!!document.querySelector(".joins")`), await t.js("!!zoomed"), await t.js(`/Undo/.test($("toast").textContent) && !$("toast").hidden`)], [1, false, true, true]);
    await sleep(700); await t.touch("#toast button"); await until("Undo", async () => await n() === 0);
  },
  async "a finger: a session goes only when asked for once and for real"() {
    const r = await open("session", {mock: serve(), path: "?mode=race&quiet"}); await r.phone(); const rounds = () => r.js("session().rounds.length");
    await r.js(`command("cmd=start&delay=300")`); await until("a round", () => r.js("session().state === 'running'")); await sleep(500); await r.js("stopRace()"); await until("its end", () => r.js("session().state === 'idle' && session().rounds.length === 1"));
    await r.touch("[data-round=session]"); await sleep(300); const at = await r.touch("#sessfoot .btn:last-of-type"); await sleep(1200); same("a tap clears nothing", await rounds(), 1);
    await r.touch(at, 1000); await until("a new session", async () => await rounds() === 0);
    // Practice: the second tap of a double tap neither resumes what the first stopped, nor takes away its Undo.
    const t = await open("practice-taps", {mock: serve()}); await t.phone(); await until("laps", () => t.js("practiceView().active"));
    let b = await t.touch("#p-stop"); await sleep(200); await t.touch(b); await sleep(300); same("stopped", await t.js("stoppedAt() != null"), true);
    await sleep(800); await t.touch("#p-stop"); await sleep(300); same("resumed", await t.js("stoppedAt() == null"), true); await sleep(800);
    b = await t.touch("#p-sessbtn"); await sleep(200); await t.touch(b); await sleep(300); same("Undo", await t.js(`/Undo/.test($("toast").textContent)`), true);
  },
  async "Settings: the LEDs and the beep are on the timer as soon as they are changed"() {
    const t = await open("leds", {mock: serve(), path: "#settings"}); await until("the timer's settings", () => t.js("!!$('lbr')")); await t.js("openPage('timer')");
    const leds = () => t.js(`api("/api/timer").then(x => { const {brightness, idle, flashMs, beep} = x.leds; return {brightness, idle, flashMs, beep}; })`), was = await leds(), set = (id, v) => t.js(`{ const e = $("${id}"); e.value = "${v}"; for (const n of ["input", "change"]) e.dispatchEvent(new Event(n, {bubbles: true})); }`);
    const pilot = await t.js(`api("/api/timer").then(x => x.leds.pilot.join())`), arrives = async (what, want) => { await sleep(600); same(what, await leds(), want); };
    await t.js(`document.querySelector("[data-act=beep]").click()`); await arrives("the beep", {...was, beep: !was.beep});
    await set("lbr", 35); await set("lidle", "#112233"); await arrives("three at once", {brightness: 35, idle: "#112233", flashMs: was.flashMs, beep: !was.beep});
    same("the pilots' colours are left alone", await t.js(`api("/api/timer").then(x => x.leds.pilot.join())`), pilot);
    await t.js(`$("tname").value = "typing"; document.querySelector("[data-act=lamps]").click()`); await sleep(600);
    same("this page's colours", await t.js(`api("/api/timer").then(x => x.leds.pilot.join().toUpperCase() === LAMPS.join())`), true); same("nothing more to offer, and the name being typed stays", await t.js(`[document.querySelector("[data-act=lamps]").hidden, $("tname").value]`), [true, "typing"]);
    await t.js(`window.realFetch = fetch; window.fetch = (u, o) => /leds/.test(u) ? Promise.reject(Error("no network")) : realFetch(u, o); 0`); await set("lbr", 80); await sleep(900);
    same("one that failed goes back", await t.js(`$("lbr").value`), "35"); same("and is said", await t.js(`!$("toast").hidden`), true);
  },
  async "a round by laps: its time limit is shown, and apart from a timed round's minutes"() {
    const t = await racer("limit", {min: 0, max: 0}), press = sel => t.js(`document.querySelector(${JSON.stringify(sel)}).click()`), button = () => t.js(`document.querySelector("[data-racepop=format]").textContent`);
    const has = (what, v) => until(what, () => t.js(`Object.entries(${JSON.stringify(v)}).every(([k, x]) => st.race.format[k] === x) && !fmtSent`));
    same("the timer's own, short", await button(), "First to 3 laps, max 2 min"); same("nothing sent by looking", await t.js("SENT"), []);
    await press("[data-racepop=format]"); await press("[data-fmt=mins]"); await has("a timed round", {end_by: "mins", mins: 2});
    for (let i = 0; i < 2; i++) await press("[data-rstep][data-d='1']"); await has("four minutes", {mins: 4});
    await press("[data-fmt=laps]"); await has("the limit nobody chose", {end_by: "laps", mins: 10}); same("not short", await button(), "First to 3 laps");
    for (let i = 0; i < 3; i++) await press("[data-lstep][data-d='-1']"); await has("a limit of seven", {mins: 7}); same("short", await button(), "First to 3 laps, max 7 min");
    await press("[data-fmt=mins]"); await has("the four minutes again", {end_by: "mins", mins: 4});
    // Ended by the limit, nobody through. In one go, before the next answer.
    same("why it ended", await t.js(`(() => { const was = st.race, flown = passes.splice(0), now = Math.round(timerNow()), r = {n: 1, final: false, end_by: "laps", laps: 3, mins: 2, holeshot: false, min_lap_ms: 3000, start: now - 130000};
      const say = end_ms => { st.race = {...was, state: "idle", rounds: [{...r, end_ms}]}; renderPanel(); return $("p-state").textContent; }, out = [say(now - 10000), say(now - 50000)]; st.race = was; passes.push(...flown); renderPanel(); return out; })()`), ["Round 1 ended at the 2 min limit", "Round 1 stopped at 1:20.0"]);
    // The final has the limit, and the timed round its minutes back after it.
    const round = (n, running) => until(`round ${n}`, () => t.js(`session().state === "${running ? "running" : "idle"}" && !raceSent && st.race.rounds.length === ${n}`));
    await t.js("startRace(false)"); await round(1, true); await t.js("stopRace()"); await round(1);
    await press("[data-racepop=final]"); same("in the final", await t.js(`document.querySelector("[data-lstep]").parentElement.querySelector(".t").textContent`), "7 min");
    await press("[data-act=final]"); await round(2, true); same("the final", await t.js("(({final, laps, mins}) => [final, laps, mins])(st.race.rounds[1])"), [true, 3, 7]); same("the button keeps the timed round's", await t.js("fmtNow().mins"), 4);
    await t.js("stopRace()"); await round(2); await has("the timed round's minutes", {end_by: "mins", mins: 4});
    // Closed during its final, and opened again: right after it the minutes go back, once others have flown on nothing is sent.
    const left = async n => { await t.js(`command("cmd=format&mins=7")`); await has("the final's minutes", {mins: 7}); await t.js(`prefs.lentMins = {key: sessKey(), n: ${n}, at: Date.now() - 300000, mins: 4, limit: 7}; savePrefs()`); };
    await left(2); await has("given back", {mins: 4}); await t.js("startRace(false)"); await round(3, true); await t.js("stopRace()"); await round(3);
    await left(2); await until("forgotten", () => t.js("!prefs.lentMins && st.race.format.mins === 7")); await sleep(900); same("left as it is", await t.js("st.race.format.mins"), 7);
  },
  async "a format changed just before Start is the one that is flown"() {
    const t = await racer("quick", {min: 0, max: 0}); await t.js("setFormat({laps: 5}); startRace(false)");
    await until("the round", () => t.js("st.race.state === 'running'")); same("laps", await t.js("st.race.rounds[0].laps"), 5);
  },
  async "two tabs, heats: the final has its own pilots, and a late tab does not take the heats back"() {
    const mock = serve(), path = "?mode=race&quiet", a = await open("late", {mock, path});
    await a.js(`${HEATS(["Ann", "Bo", "Cy", "Di"], [0, 1])} renderTiming()`);
    await a.js(`command("cmd=format&end_by=laps&laps=1&holeshot=0&min_lap_ms=3000&delay_min=0&delay_max=0&auto=0")`); await until("the format", () => a.js("st.race.format.laps === 1"));
    const b = await open("late", {mock, path}), fly = async n => { await a.js("startRace(false)"); await until(`round ${n}`, () => a.js(`session().state === "running" && st.race.rounds.length === ${n}`)); await a.js("stopRace()"); await until("its end", () => a.js("session().state === 'idle' && !raceSent")); };
    const stop = t => until("no answer on its way", () => t.js("!refreshing && (refreshing = true, clearTimeout(loopT), true)")), go = t => t.js("refreshing = false; loop()");
    await fly(1); await until("heat B", () => b.js("prefs.heatNext === 1 && st.race.rounds.at(-1)?.end_ms != null"));
    // The timer's quick answer: a round is on its way. That it is the final comes with the next. Here someone else asked for it.
    await stop(b);
    const who = await b.js(`(() => { const was = st, key = sessKey(), at = Math.round(timerNow()) + 3000, all = {...st.timer, race: 1, start: at}, r = {...st.race.rounds[0], n: 2, final: true, laps: 1, start: at, end_ms: null};
      const n = () => Object.values(lineups[key].r[2]?.s || {}).map(p => p.name), out = [];
      st = {...was, timer: all}; noteStart(); noteRounds(); out.push(n()); st = {...was, timer: all, race: {...was.race, state: "staged", rounds: [...was.race.rounds, r]}}; noteRounds(); out.push(n(), lineups[key].r[2].h, prefs.heatNext);
      const best = Object.values(finalWho()).map(p => p.name); st = was; noteStart(); noteRounds(); return [out, best]; })()`);
    same("nobody yet, then the final's; heat B is still next", who[0], [[], who[1], null, 1]);
    // A tab that slept through New session, and heat A after it.
    await a.js("newSession()"); await until("a new session", () => a.js("!session().rounds.length")); await fly(1); same("heat B is up", await a.js("prefs.heatNext"), 1);
    await go(b); await until("the late tab's answer", () => b.js("st.race.session === " + "session().session && st.race.rounds.length === 1 && !refreshing")); await sleep(500);
    same("and stays", [await a.js("prefs.heatNext"), await b.js("prefs.heatNext")], [1, 1]);
  },
  async "Practice: three in a row are from one run, and a heat's laps after its round are nobody's"() {
    const t = await twoPilots("runs", "?mode=practice&quiet"), fly = (seat, gaps) => t.js(`{ let ms = Math.max(Math.round(timerNow()), passes.at(-1)?.ms || 0) + 1; addPasses(${JSON.stringify(gaps)}.map(g => ({boot: boot(), seat: ${seat}, ms: ms += g, peak: 0}))); }`);
    const stop = () => until("no answer on its way", () => t.js("!refreshing && (refreshing = true, clearTimeout(loopT), true)")), anna = k => t.js(`practiceView().rows.find(r => r.p.name === "Anna").${k}`);
    await stop(); await t.js("setPractice({from: Math.round(timerNow()), stops: []})");
    await fly(0, [1000, 10000, 10000, 90000, 10000, 20000, 20000, 20000]); same("best 3", await anna("best3"), 50000);
    same("two and one: none", await t.js("[best3Of([1000, 1000, 0, 1000]), best3Of([3, 2, 1])]"), [0, 6]);
    // Four in two heats on the two channels; then a pass on Anna's after the round.
    await t.js("refreshing = false; setPractice({from: Math.round(timerNow()) + 200000, stops: []}); for (const [i, n] of ['Cy', 'Di'].entries()) sit(addPerson(n).id, i + 2); prefs.raceUse = [0, 1]; prefs.heatsSet = 'hand'; prefs.heats = [{}]; setHeats(2); toPractice(); loop()");
    await until("the four channels", () => t.js("!seatWay && seatsOn().length === 4")); await t.js("setMode('race')"); same("heats", await t.js("prefs.heats.length"), 2);
    await t.js("startRace(false)"); await until("the round", () => t.js("session().state === 'running'")); await t.js("stopRace()"); await until("its end", () => t.js("session().state === 'idle' && !raceSent"));
    await stop(); await t.js("setPractice({from: Math.round(timerNow()), stops: []}); passes.length = 0; flownOf = null"); await fly(0, [100, 10000, 10000]);
    same("laps after the round", await anna("n"), 0);
    await t.js("refreshing = false; loop(); setMode('practice'); toPractice()"); await until("Practice's channels", () => t.js("!prefs.raced && seatsOn().length === 4"));
    await stop(); await t.js("passes.length = 0; flownOf = null"); await fly(0, [0, 5000, 5000]); same("laps in Practice", await anna("n"), 2);
  },
  async "a pilot's laps in the race: the best three are what the session is ranked by, or in a row"() {
    const t = await open("sheet", {mock: serve(), path: "?mode=race&quiet"}); await until("the race", () => t.js("!!st.race")); await until("no answer on its way", () => t.js("!refreshing && (refreshing = true, clearTimeout(loopT), true)"));
    const sheet = rank => t.js(`(() => { const start = Math.round(timerNow()) - 90000; passes.length = 0; flownOf = null; let ms = start; addPasses([5000, 9000, 5000, 9000, 5000].map(g => ({boot: boot(), seat: 0, ms: ms += g, peak: 0})));
      st.race = {...st.race, state: "idle", format: {...st.race.format, rank: "${rank}"}, rounds: [{n: 1, final: false, end_by: "laps", laps: 5, mins: 10, holeshot: false, min_lap_ms: 0, start, end_ms: ms}]}; roundSel = null; renderTiming();
      document.querySelector("#rows .row").click(); return document.querySelector(".sh-stats span:last-child").textContent; })()`);
    same("ranked by the best three", await sheet("best3"), "Best 315.00"); same("else", await sheet("best"), "3 in a row19.00");
  },
  async "a start that gets no answer: given up when the page says so, called off while channels are set, and shown if it came through"() {
    const t = await racer("stalled", {min: 0, max: 0}), main = () => t.js(`document.querySelector("#panel .main").textContent`), press = sel => t.js(`document.querySelector(${JSON.stringify(sel)}).click()`);
    // What it is told to hold gets no answer: the connection stays open. GIVEN: those the page gave up.
    await t.js(`{ const real = fetch; window.HOLD = /cmd=start/; window.HELD = 0; window.GIVEN = 0; window.fetch = (u, o) => !HOLD?.test(o?.body || "") ? real(u, o) : (HELD++, new Promise((_, no) => o.signal?.addEventListener("abort", () => { GIVEN++; no(o.signal.reason); }))); }`);
    await press("[data-act=start]"); await until("the request", () => t.js("HELD === 1")); await until("the page to say so", () => t.js("!raceSent"), 12000);
    same("given up", [await t.js("GIVEN"), await t.js("!$('toast').hidden"), await main()], [1, true, "Start round 1"]);
    await t.js("HOLD = null; window.LATE = null; api('/api/cmd', SENT.at(-1)).catch(e => { LATE = e.message; }); 0"); await until("its answer, had it come through now", () => t.js("LATE")); same("too late for the timer", [await t.js("LATE"), await t.js("SENT.at(-1).replace(/\\d+/, 'T')")], ["the start came too late", "cmd=start&by=T"]);
    await t.js(`HOLD = null; command("cmd=start&delay=4000")`); await until("the round that came through all the same", async () => await main() === "Cancel start");
    await press("[data-act=abort]"); await until("idle", () => t.js("session().state === 'idle' && !raceSent && st.race.rounds.length === 0"));
    // The race's channels hang: Start can be called off, and does not go out later.
    await t.js(`HOLD = /cmd=slot/; HELD = GIVEN = 0; SENT.length = 0; flipUse(raceSeats()[0])`); await press("[data-act=start]"); await until("the channels on their way", () => t.js("HELD === 1"));
    same("while it waits", [await main(), await t.js("$('p-state').textContent")], ["Cancel start", "Setting channels"]);
    await press("[data-act=abort]"); same("called off", await main(), "Start round 1"); same("and nothing stopped", await t.js("SENT.some(x => /stop/.test(x))"), false);
    // Someone else's round starts while this page's own start waits: Stop stops it.
    await press("[data-act=start]"); await t.js(`command("cmd=start&delay=0")`); await until("their round", async () => await main() === "Hold to stop"); same("still waiting", await t.js("!!startWait"), true);
    await t.js("HOLDS.stop()"); await until("their round stopped", () => t.js("st.race.state === 'idle' && st.race.rounds.length === 1 && !startWait")); await t.js("SENT.length = 0");
    await until("the channels given up", () => t.js("GIVEN > 0 && !seatWay"), 25000); await sleep(500); same("no start", await t.js("SENT.some(x => /start|stop/.test(x))"), false);
    // The answers stop while the format is on its way: the start is dropped, and does not go out when they are back.
    await t.js(`HOLD = null; prefs.raceUse = null; prefs.heatsSet = false; savePrefs(); arrange(); SENT.length = 0; { const real = fetch; window.DEAF = true; window.fetch = (u, o) => DEAF && /state/.test(u) ? Promise.reject(Error("no network")) : real(u, o); } setFormat({laps: 4}); startRace(false); 0`);
    await until("the start dropped", () => t.js("!startWait"), 25000); await t.js("DEAF = false"); await until("the answers again", () => t.js("online() && !fmtSent")); await sleep(500); same("no late start", await t.js("SENT.filter(x => /start/.test(x))"), []);
    // A fault among the channels blocks nothing after it.
    await t.js(`sendSeats(() => { throw Error("a fault") }).catch(() => {}); 0`); await sleep(100);
    await press("[data-act=start]"); await until("the round", () => t.js("st.race.state === 'running'"));
  },
  async "a stop names its round: held up on its way it spares the next, on the timer's page and the dongle's"() {
    await Promise.all([[], ["--gate"]].map(async args => {
      const t = await racer(args.length ? "latestopgate" : "latestop", {args, min: 0, max: 0}), at = args.length ? "dongle" : "timer", runs = n => until(`round ${n}`, () => t.js(`st.race.state === "running" && st.race.rounds.length === ${n}`));
      await t.js("startRace(false)"); await runs(1); const first = await t.js("st.race.rounds[0].start");
      await t.js("HOLDS.stop()"); await until("its end", () => t.js("st.race.state === 'idle' && !raceSent")); same(`${at}: names it`, await t.js("SENT.at(-1)"), `cmd=stop&start=${first}`);
      await t.js("startRace(false)"); await runs(2); await t.js(`LATE = ""; FAILED = st.cmd?.failed || 0; raceCommand("cmd=stop&start=${first}", {act: "stop"})`);
      await until(`${at}: why not`, () => t.js(args.length ? "st.cmd.failed > FAILED && /another round has started since/.test($('panel').textContent)" : "!$('toast').hidden && /Another round has started since/.test($('toast').textContent)"));
      await until("Hold to stop again", () => t.js("!!$('panel').querySelector('[data-hold=stop]:enabled')")); same(`${at}: it runs on`, await t.js("st.race.state"), "running");
      await t.js("HOLDS.stop()"); await until("the second's end", () => t.js("st.race.state === 'idle' && !raceSent"));
      // A countdown is not a round: its stop names none, and stops also the round it turns into.
      await t.js(`command("cmd=format&end_by=laps&laps=1&holeshot=0&min_lap_ms=3000&delay_min=0&delay_max=0&auto=30")`); await until("auto-start", () => t.js("fmtNow().auto === 30")); await t.js("startRace(false)");
      await until("the countdown", () => t.js("session().state === 'waiting'"), 40000); await t.js("document.querySelector('#panel [data-act=abort]').click()"); await until("it stopped", () => t.js("st.race.state === 'idle'")); same(`${at}: the countdown's stop`, await t.js("SENT.at(-1)"), "cmd=stop");
      // A round the timer has not told of yet has no start to name.
      await t.js("st.timer.race = 1; st.race.state = 'idle'; SENT.length = 0; stopRace('abort')"); same(`${at}: a round not told of yet`, await t.js("SENT"), ["cmd=stop"]);
    }));
  },
  async "a timer that restarts over the gate: its new laps are shown, though it numbers them from 1 again"() {
    const i = serve("--gate"), post = q => fetch(`http://127.0.0.1:${MOCK + i}/mock/${q}`, {method: "POST"}); await until("the mock", () => post("air?empty=1").catch(() => null));
    const t = await open("gaterestart", {mock: i}); await until("read", () => t.js("online() && !!st?.slots && !!kept")); const now = await t.js("Math.round(timerNow())"); await post(`pass?seat=0&ms=${[9, 8, 7, 6, 5].map(s => now - s * 1000)}`); await until("five passes", () => t.js("next >= 5"));
    await t.js(`window.first = boot(); command("cmd=restart")`); await until("the timer again", () => t.js("boot() !== first && online() && timerNow() > 0"), 30000); await sleep(500);
    const at = await t.js("Math.round(timerNow())"); await post(`pass?seat=0&ms=${at - 300}`); await until("its first pass", () => t.js(`passes.some(p => p.boot === boot() && p.ms === ${at - 300})`));
  },
  async "a timer that restarts by itself: said, a clean board, and the laps under Earlier sessions"() {
    const t = await racer("restart", {min: 0, max: 0}), cut = () => t.js(`fetch("/mock/safe?on=0", {method: "POST"}).then(() => 1)`), card = () => t.js("alerts().find(x => x.id === 'restarted')?.text ?? null");
    await t.js("window.first = boot(); startRace(false)"); await until("laps", () => t.js("session().state === 'running' && raceView().rows.some(r => r.n > 0)"), 30000);
    await cut(); await until("the timer again", () => t.js("boot() !== first && online()"));
    same("said", /Earlier sessions/.test(await card()), true); same("no lap on the board", await t.js(`[!/\\d\\.\\d/.test($("rows").textContent), document.querySelectorAll("#rtabs .live").length, document.querySelector("#panel .main").textContent]`), [true, 0, "Start round 1"]);
    await t.js(`renderLink(); 0`); await until("the card", () => t.js(`!!document.querySelector("[data-act=earlier]")`)); await t.js(`document.querySelector("[data-act=earlier]").click()`);
    same("the round that was cut", await t.js(`[...document.querySelectorAll(".arch li span:nth-child(2)")].map(e => e.textContent)`), ["1 round"]); same("its laps", await t.js("sessionCsv(earlier()[0]).trim().split('\\n').length > 1"), true); same("read", await card(), null);
    // Practice, and one that was asked for.
    await t.js("setMode('practice'); window.first = boot()"); await until("laps in Practice", () => t.js("practiceView().total > 1"), 30000); await cut(); await until("the timer again", () => t.js("boot() !== first && online()"));
    same("said in Practice", /Earlier sessions/.test(await card()), true); same("kept", await t.js("earlier().map(d => d.rounds.length)"), [0, 1]); same("its CSV", await t.js("/^practice,/m.test(sessionCsv(earlier()[0]))"), true);
    await t.js("restartAt = -Infinity; window.first = boot(); restartTimer()"); await until("the timer again", () => t.js("boot() !== first && online()")); same("asked for: not said", await card(), null);
    // Practices leave the races their places.
    same("places", await t.js(`(() => { for (let i = 0; i < 6; i++) archiveSession({key: "p" + i, saved: i, rank: "laps", rounds: [], pilots: [], passes: [[0, 1, 1]]}); return [archived().filter(d => !d.rounds.length).length, archived().filter(d => d.rounds.length).length]; })()`), [3, 1]);
  },
  async "earlier sessions: what the timer has saved, with the names this browser kept, and nothing of it on the board"() {
    const i = serve("--gate"), kind = k => fetch(`http://127.0.0.1:${MOCK + i}/mock/laps?kind=${k}`, {method: "POST"}); await until("the mock", () => kind("days").catch(() => null)); await fetch(`http://127.0.0.1:${MOCK + i}/mock/pair?scene=two`, {method: "POST"});
    const t = await open("saved", {mock: i, path: "?mode=practice&quiet"}), rows = () => t.js(`[...document.querySelectorAll(".pt-open > span:nth-child(2)")].map(e => e.textContent)`), note = () => t.js(`[...document.querySelectorAll(".pt-note")].map(e => e.textContent)`);
    const list = async n => { await until(`${n} sessions`, async () => (await rows()).length === n && !await t.js("pastBusy")); return rows(); }, fold = () => t.js(`document.querySelector("#archbox summary").click()`), anew = async k => { await kind(k); await t.js("pastFor = null"); };
    await until("folded", () => t.js(`!!$("archbox") && !$("archbox").open`)); same("not read before", await t.js("past.recs.length"), 0); await fold();
    same("by its starts, its rounds, a loan and a long silence", await list(6), ["1 round, R1 first", "2 rounds, R1 first", "A friend, 10 laps", "Practice, 28 laps", "Practice, 11 laps", "4 rounds, 39 other laps, R1 first"]);
    same("a day nobody knows", await t.js(`[...document.querySelectorAll(".pt-open > :first-child")].map(e => e.textContent === "Date unknown")`), [false, false, false, false, true, false]);
    same("history only", await t.js("[passes.some(p => p.boot !== boot()), new Set(savedSessions(past.recs, false).map(d => d.boot)).has(boot())]"), [false, false]);
    // One of them was flown before this page, so it has the names, a round that does not count and a lap the timer has not.
    await t.js(`{ const d = pastSessions()[1], P = ["Ann", "Bo", "Cid", "Di"]; window.HAD = d.key; archiveSession({key: d.boot + ":7", saved: Date.now(), utcOff: null, rank: "best", rounds: [{...d.rounds[0], off: true}, d.rounds[1]], pilots: d.pilots.map((p, i) => ({...p, name: P[i], id: "p" + i, key: "p" + i})), passes: d.passes.slice(0, 5)}); drawPast(); }`);
    same("one, not two", await list(6), ["1 round, R1 first", "1 round, Ann first", "A friend, 10 laps", "Practice, 28 laps", "Practice, 11 laps", "4 rounds, 39 other laps, R1 first"]);
    await t.js(`document.querySelector('[data-past="' + HAD + '"]').click()`); same("who flew it", await t.js(`[...document.querySelectorAll(".arch ol b")].map(e => e.textContent)`), ["Ann", "Bo", "Cid", "Di"]);
    same("its CSV", await t.js(`sessionCsv(pastSessions()[1]).split("\\n").filter(l => /,Ann,/.test(l) && /T.*Z/.test(l)).length`), 3); same("laps beside the rounds too", await t.js(`sessionCsv(pastSessions()[5]).split("\\n").filter(l => /^practice/.test(l)).length`), 39);
    // Cleared after a question. It is not shown as done before it is, and what this browser kept stays.
    await t.js(`document.querySelector("[data-act=pastask]").click()`); same("asked", await t.js(`!!document.querySelector(".pt-ask")`), true); await t.js(`document.querySelector("[data-act=pastkeep]").click()`); same("kept", (await rows()).length, 6);
    const OLD = await fetch(`http://127.0.0.1:${MOCK + i}/api/laps?before=0`).then(r => r.json()); OLD.saved.clearing = true; await t.js(`window.OLD = ${JSON.stringify(JSON.stringify(OLD))}`);
    // An answer from before the press says nothing of it, however late it comes, and none is asked for until the dongle has the word.
    await until("no reading", () => t.js("!pastBusy")); await t.js(`window.OLDER = ${JSON.stringify(JSON.stringify({...OLD, saved: {...OLD.saved, clearing: false}}))}; window.FETCH = fetch; window.LAPASKS = []; window.fetch = (u, o) => /api.laps/.test(u) ? new Promise(go => LAPASKS.push([o?.method || "GET", () => go(o?.method ? FETCH(u, o) : new Response(OLDER))])) : FETCH(u, o); pastAt = -Infinity; tendPast()`); same("a reading under way", await t.js("LAPASKS.map(x => x[0])"), ["GET"]);
    await t.js(`document.querySelector("[data-act=pastask]").click(); document.querySelector("[data-act=pastclear]").click()`); await t.js("LAPASKS[0][1]()"); await until("it is thrown away", () => t.js("!pastBusy")); await t.js("pastAt = -Infinity; tendPast()"); same("nothing is asked meanwhile, and nothing is said", await t.js(`[LAPASKS.map(x => x[0]), $("toast").textContent.includes("cleared")]`), [["GET", "POST"], false]); await t.js("window.fetch = FETCH; LAPASKS[1][1]()"); same("under way", await t.js(`/Clearing/.test($("past").textContent)`), true); same("this browser's own, which has no lap of the round that counts", await list(1), ["1 round"]); const read = async what => { await until("no reading", () => t.js("!pastBusy")); await t.js("pastAt = -Infinity; window.READ = past"); await until(what, () => t.js("past !== READ && !pastBusy")); };
    // Until the timer has heard it the dongle still gives them. They do not come back on the page.
    await t.js(`window.FETCH = fetch; window.fetch = async (u, o) => u === "/api/laps?before=0" ? new Response(OLD) : FETCH(u, o)`); await read("an answer from before the timer heard it"); same("still gone", await t.js(`[past.saved.laps, past.saved.clearing, past.recs.length, /Reading/.test($("past").textContent), /Clearing/.test($("past").textContent)]`), [OLD.saved.laps, true, 0, false, true]); same("still this browser's own", await rows(), ["1 round"]); await t.js("window.fetch = FETCH");
    await until("the dongle's own word", async () => { await read("an answer"); return t.js("past.saved.laps === 0"); }); same("not done yet", await t.js(`[past.saved.clearing, past.saved.laps, /Clearing/.test($("past").textContent), $("toast").textContent.includes("cleared")]`), [true, 0, true, false]);
    // Not all of it, and passes that are missing.
    await anew("part"); await until("said", async () => (await note()).includes("Not all of the timer's laps are here.")); await until("marked", async () => (await rows()).some(x => /some missing/.test(x)));
    // So many that they come in parts, and the dongle has room for the newest only.
    await anew("many"); await list(6); same("older ones", await t.js("past.more"), true); await t.js(`document.querySelector("[data-act=pastmore]").click()`); await list(8); same("no older ones", await t.js(`[past.more, !!document.querySelector("[data-act=pastmore]")]`), [false, false]); same("each once", await t.js("new Set(past.recs.map(x => x.at)).size === past.recs.length"), true);
    // None to be had: this browser's own are still there, and nothing is offered.
    for (const [k, say] of [["old", 0], ["lent", 0], ["broken", 1]]) { await anew(k); await until(k, () => t.js(`past.state === "${k === "broken" ? k : "none"}"`)); same(k, [await list(1), (await note()).length, await t.js(`!!document.querySelector("[data-act=pastask]")`)], [["1 round"], say, false]); }
    same("no fault on the way", t.errors, []);
  },
  async "earlier sessions: on the timer's own page, and cleared there"() {
    const i = serve(); await until("the mock", () => fetch(`http://127.0.0.1:${MOCK + i}/mock/laps?kind=days`, {method: "POST"}).catch(() => null)); const t = await open("savedown", {mock: i, path: "?mode=practice&quiet"});
    await until("folded", () => t.js(`!!$("archbox") && ties !== null && pastFor === "true:" + (ties.id ?? "")`)); await t.js(`document.querySelector("#archbox summary").click()`); await until("read", () => t.js(`document.querySelectorAll(".pt-open").length === 6 && !pastBusy`));
    await t.js(`document.querySelector("[data-act=pastask]").click()`); same("nothing kept here", await t.js(`document.querySelector(".pt-ask p").textContent`), "Clear the laps saved on the timer?They cannot be brought back."); await t.js(`document.querySelector("[data-act=pastclear]").click()`);
    await until("done", () => t.js(`!past.saved?.clearing && /are cleared/.test($("toast").textContent) && !$("archbox")`)); same("no fault on the way", t.errors, []);
  },
  async "earlier sessions: a clear that gets no answer ends, and the timer is asked again"() {
    const i = serve(); await until("the mock", () => fetch(`http://127.0.0.1:${MOCK + i}/mock/laps?kind=days`, {method: "POST"}).catch(() => null)); const t = await open("savedstall", {mock: i, path: "?mode=practice&quiet"});
    await until("folded", () => t.js(`!!$("archbox") && ties !== null && pastFor === "true:" + (ties.id ?? "")`)); await t.js(`document.querySelector("#archbox summary").click()`); await until("read", () => t.js(`document.querySelectorAll(".pt-open").length === 6 && !pastBusy`));
    await t.js(`{ const real = fetch, limit = AbortSignal.timeout.bind(AbortSignal); AbortSignal.timeout = ms => limit(Math.min(ms, 700)); window.GETS = 0; window.fetch = (u, o) => { if (!/^.api.laps/.test(u)) return real(u, o); if (o?.method !== "POST") { GETS++; return real(u, o); } return new Promise((_, no) => o.signal?.addEventListener("abort", () => no(o.signal.reason))); }; }`);
    await t.js(`document.querySelector("[data-act=pastask]").click(); document.querySelector("[data-act=pastclear]").click()`); same("under way", await t.js("past.saved.clearing"), true);
    await until("said", () => t.js(`/may still be there/.test($("toast").textContent)`)); same("not clearing any more", await t.js("!!past.saved.clearing"), false); await t.js("pastAt = -Infinity; GETS = 0"); await until("asked again", () => t.js(`GETS > 0 && !pastBusy && document.querySelectorAll(".pt-open").length === 6`));
  },
  async "the timer's own settings: an older reading never replaces a newer one"() {
    const i = serve(), t = await open("hworder", {mock: i, path: "?mode=practice&quiet"}); await inFront(t);
    await t.js(`{ const real = fetch; window.HELD = []; window.fetch = (u, o) => /^.api.hw/.test(u) ? new Promise(go => HELD.push(n => go(new Response(JSON.stringify({...HW, uptime_s: n}))))) : real(u, o); }`);
    await t.js(`(async () => { const go = window.fetch; window.HW = await (await new Promise(r => { const x = new XMLHttpRequest(); x.open("GET", "/api/hw"); x.onload = () => r({json: () => JSON.parse(x.responseText)}); x.send(); })).json(); })()`);
    await t.js(`location.hash = "settings"`); await until("asked", () => t.js("(window.FIRST = HELD.length) > 0")); await t.js(`document.dispatchEvent(new Event("visibilitychange"))`); await until("asked again", () => t.js("HELD.length > FIRST"));
    await t.js("HELD.at(-1)(200)"); await until("the newer", () => t.js("hw?.uptime_s === 200")); await t.js("window.WAS = hwAt; HELD[0](100)"); await sleep(200); same("the older says nothing", await t.js("[hw.uptime_s, hwAt === WAS]"), [200, true]);
  },
  async "the timer's own settings: a pilot's name half written stays when the rest arrives"() {
    const i = serve(), t = await open("half", {mock: i, path: "?mode=practice&quiet"});
    await t.js(`{ const real = fetch; window.TIMER = []; window.fetch = (u, o) => /^.api.timer$/.test(u) && !o?.method ? new Promise(go => TIMER.push(() => go(real(u, o)))) : real(u, o); } location.hash = "settings"`); await until("asked", () => t.js("TIMER.length === 1"));
    await t.js(`{ const e = document.querySelector("#newPilot input"); e.focus(); e.value = "Kim"; } TIMER[0]()`); await until("the timer's settings", () => t.js("!!tmr")); await sleep(100);
    same("still there", await t.js(`[document.querySelector("#newPilot input").value, document.activeElement === document.querySelector("#newPilot input")]`), ["Kim", true]);
  },
  async "earlier sessions: not read during a round, and the one that goes on is not among them"() {
    const i = serve("--gate"); await until("the mock", () => fetch(`http://127.0.0.1:${MOCK + i}/mock/laps?kind=days`, {method: "POST"}).catch(() => null)); const t = await open("savedrace", {mock: i, path: "?mode=race&quiet"});
    await until("the race", () => t.js("!!st?.race && online()")); await t.js(`{ const real = fetch; window.ASKED = 0; window.fetch = (u, ...a) => { if (/api.laps/.test(u)) ASKED++; return real(u, ...a); }; command("cmd=start&delay=0"); }`); await until("a round", () => t.js("inRound()"));
    await until("no read under way", () => t.js("!pastBusy")); await t.js(`ASKED = 0; pastOpen = true; pastAt = -Infinity; roundSel = "session"; renderTiming()`); await sleep(1500); same("not now", await t.js("[inRound(), ASKED]"), [true, 0]);
    await t.js(`stopRace()`); await until("then", () => t.js("past.recs?.length > 0"), 20000); same("this one is not earlier", await t.js("pastSessions().some(d => d.boot === boot())"), false);
  },
  async "a reload in a long practice keeps the laps the server no longer has"() {
    const t = await open("long", {mock: serve()}); await until("the race", () => t.js("!!st.race")); const n = () => t.js("passes.filter(p => p.boot === boot() && p.seat === 0 && p.id == null).length");
    await t.js("addPasses(Array.from({length: 300}, (_, i) => ({boot: boot(), seat: 0, ms: 1 + i * 10, peak: 0}))); 0"); same("before", await n(), 300);
    await t.js("window.old = 1; setTimeout(() => location.reload(), 0)"); await until("the page again", async () => await t.js("!window.old && !!st?.slots").catch(() => false)); same("after", await n(), 300);
    same("no race session of it", await t.js("archived().length"), 0);
  },
  async "power: Power saving says why a timer on outside power stays awake, and nothing where it is not known"() {
    const i = serve("--gate"), t = await open("staysawake", {mock: i}), mock = x => fetch(`http://127.0.0.1:${MOCK + i}/mock/${x}`, {method: "POST"}); await until("the timer", () => t.js("online() && !!power() && !!setNow('saving')"));
    await t.js(`prefs.expert = true; location.hash = "settings"; 0`); await until("Settings", () => t.js(`!!$("restnote")`)); const says = want => until(want, () => t.js(`$("restnote").textContent === ${JSON.stringify(want)}`), 6000), QUIET = "Without a race, pass or command.";
    await mock("power?source=usb"); await says("On USB power: it stays awake."); await mock("power?source=poe"); await says("On PoE: it stays awake."); await mock("power?source=battery"); await says(QUIET);
    await mock("power?source=usb"); await says("On USB power: it stays awake."); const now = (js, what, want) => t.js(`(() => { ${js}; renderSaving(); return $("restnote").textContent; })()`).then(x => same(what, x, want));
    await now("st.timer.power.source = null", "not told", QUIET); await now("st.timer.power = null", "no power told of", QUIET); await now(`st.timer.power = {source: "usb"}; st.timer.saving.rest_min = 10`, "beside a time set elsewhere", "Now 10 min, set elsewhere. On USB power: it stays awake."); await now("st.timer.saving = {...st.timer.saving, rest_min: 5, rest: false}", "rest is off", QUIET); same("no fault", t.errors, []);
  },
  async "power: the battery tells which mode the timer is in, and never one it has not told"() {
    const i = serve("--gate"), t = await open("mode", {mock: i}), mock = x => fetch(`http://127.0.0.1:${MOCK + i}/mock/${x}`, {method: "POST"}); await until("the timer", () => t.js("online() && !!power() && st.timer.resting != null"));
    // [mode, its word in the corner, in the panel and on its page or "", the marks of all three rings, a warning about power]
    const read = t => t.js(`[powerMode(power()), document.querySelector("[data-si=batt] small").textContent, $("pop").querySelector(".pmrow b").textContent, $("bstat")?.querySelector(".pmbig b")?.textContent ?? "", [...new Set([...document.querySelectorAll("[data-si=batt] .gg,.pmrow .gg,#bstat .gg")].map(e => e.dataset.mark))].join(), alerts().some(x => x.id === "low")]`);
    const is = (what, want, tab = t) => until(what, async () => JSON.stringify(await read(tab)) === JSON.stringify(want)).catch(async e => { throw Error(`${e.message}: ${JSON.stringify(await read(tab))}`); }), hint = () => t.js(`document.querySelector("[data-si=batt]").title`), wakes = /A video transmitter, a command, a race or power wakes it/;
    await mock("power?source=battery&mv=3860"); await is("awake", ["awake", "Awake", "Awake", "", "awake", false]); await mock("rest?on=1"); await is("resting", ["rest", "Resting", "Resting", "", "rest", false]); same("what wakes it", wakes.test(await hint()), true);
    await t.js(`location.hash = "settings"`); await until("Settings", () => t.js(`!!document.querySelector("[data-goto=power]")`)); await t.js(`showSec("battery")`); await is("also on its page", ["rest", "Resting", "Resting", "Resting", "rest", false]); same("and in the menu", /data-mark="rest"/.test(await t.js(`pageIcon("link")`)), true);
    await mock("power?source=poe"); await is("a cable wins over rest", ["cable", "Charging", "Charging", "Charging", "cable", false]); await mock("power?mv=4200"); await is("full", ["cable", "Full", "Full", "Full", "full", false]); same("its ring is closed", await t.js(`(() => { const [a, b] = document.querySelectorAll("#bstat .gg circle"); return a.getAttribute("stroke-dasharray") === b.getAttribute("stroke-dasharray"); })()`), true);
    await mock("power?source=battery&mv=3860"); await mock("rest?on=old"); await is("an older timer does not say", ["", "On battery", "On battery", "On battery", "unk", false]);
    await mock("rest?on=0"); await mock("power?mv=3480"); await is("low", ["awake", "Low", "Low", "Low", "low", true]); await mock("power?mv=3860"); await is("awake again", ["awake", "Awake", "Awake", "Awake", "awake", false]);
    await mock("link?up=0"); await is("out of reach: not known", ["", "Last known", "Last known", "Last known", "unk", false]); await mock("link?up=1"); await is("heard again", ["awake", "Awake", "Awake", "Awake", "awake", false]); same("no fault", t.errors, []);
    // Its own page needs a network cable, and it does not rest with one in.
    const j = serve(), own = await open("ownmode", {mock: j}), at = x => fetch(`http://127.0.0.1:${MOCK + j}/mock/${x}`, {method: "POST"}); await at("power?source=battery&mv=3860"); await is("its own page, on battery", ["awake", "Awake", "Awake", "", "awake", false], own); await at("power?source=usb"); await is("its own page, on a cable", ["cable", "Charging", "Charging", "", "cable", false], own); same("no fault there", own.errors, []);
  },
  async "power: off is said only when the timer said that it turns off, and never of silence alone"() {
    const i = serve("--gate"), t = await open("off", {mock: i}), mock = x => fetch(`http://127.0.0.1:${MOCK + i}/mock/${x}`, {method: "POST"}); await until("the timer", () => t.js("online() && !!power()")); await mock("power?source=battery&mv=3860"); await until("on battery", () => t.js("power().source === 'battery'"));
    // Silence, seen in one go so that no answer comes in between: age in ms, what the last answer said, and how long before it the timer said that it turns off.
    const silent = (age, power, said = null) => t.js(`(() => { const was = st, at = offSaid; st = structuredClone(st); Object.assign(st.link, {up: false, age: ${age}}); Object.assign(st.timer.power, ${JSON.stringify(power)}); st.timer.resting = false; offSaid = ${said == null ? "-Infinity" : `performance.now() - ${age} - ${said}`}; renderLink();
      const out = [powerMode(st.timer.power), document.querySelector("[data-si=batt] small").textContent, document.querySelector("[data-si=batt] .gg").dataset.mark, alerts().filter(x => ["off", "isoff", "low", "link"].includes(x.id)).map(x => x.id).join()]; st = was; offSaid = at; renderLink(); return out; })()`);
    const unknown = ["", "Last known", "unk", "link"], off = ["off", "Off", "off", "isoff"];
    same("silent", await silent(65000, {}), unknown); same("silent after low", await silent(65000, {low: true}), unknown); same("on its way off", (await silent(8000, {turning_off: true})).slice(0, 3), unknown.slice(0, 3)); same("off", await silent(25000, {turning_off: true}), off);
    same("off, though the last answer did not say it", await silent(25000, {}, 4000), off); same("said long before", await silent(25000, {}, 60000), unknown); same("on a cable it does not turn off", (await silent(25000, {turning_off: true, source: "poe"}))[0], ""); same("no fault", t.errors, []);
  },
  async "power: the day stands still under a mouse that does, and follows one that moves"() {
    const i = serve("--gate"), t = await open("daymouse", {mock: i, path: "?quiet#settings"}); await until("the timer", () => t.js("online() && !!power()"));
    // A day of short stretches, and a reading of the battery every ten minutes.
    await t.js(`{ const day = midnight(Date.now(), -1), items = [], lens = [95, 6, 1.5, 22, .4, 3, 41, .7, 12, 2, 18, .3, 5, 33, 1, 9], kinds = [["cable", "usb"], ["awake", "unplugged"], ["rest", "idle"], ["awake", "signal"]]; let at = 1, m = 600.2, k = 0, pct = 97;
      const add = (from, mode, why, len) => items.unshift({at: at++, boot: 1, ms: Math.round(from * 6e4), utc: day + Math.round(from * 6e4), mode, why, pct: Math.round(pct -= mode === "cable" ? -.4 : .9), for_ms: Math.round(len * 6e4)});
      while (m < 1090) { const [mode, why] = kinds[k % 4]; let len = lens[k++ % 16]; while (len > 0) { const n = Math.min(10, len); add(m, mode, why, n); m += n; len -= n; } }
      window.FAKE = {items, more: false, state: "ok"}; readModes = async () => {}; modeLog = FAKE; modeLogAt = Infinity; dayStart = day; showSec("battery"); seeDay(); 0 }`);
    for (const w of [1300, 800]) {
      await t.size(w, 900, false); await until("that wide, for a mouse", () => t.js(`innerWidth === ${w} && !document.documentElement.classList.contains("touch")`)); await t.js(`$("dplot").scrollIntoView({block: "center"}); 0`); await sleep(200); const [left, top, width] = await t.js(`(({left, top, width}) => [left, top, width])($("dplot").getBoundingClientRect())`), wrong = [];
      for (let k = 0; k < 16; k++) {
        const x = Math.round(left + width * .42 + k * 4); await t.mouse(x, Math.round(top + 60)); await sleep(60); const [l, wide, line, idle] = await t.js(`(p => [p.left, p.width, $("dcur").hidden ? -1 : $("dcur").getBoundingClientRect().left, $("dsay").innerHTML === dayBox.idle])($("dplot").getBoundingClientRect())`);
        if (Math.abs(l - left) > 1 || Math.abs(wide - width) > 1 || Math.abs(line - x) > 1.5 || idle) wrong.push(`the mouse at ${x}: the day ${Math.round(wide)} wide of ${Math.round(width)}, the line at ${Math.round(line)}${idle ? ", nothing said" : ""}`);
      }
      same(`${w} wide: the line where the mouse is, and the day as wide as it was`, wrong, []);
      // Held still while it is drawn again and again: every frame looks the same.
      await until("the bars beside it have faded", () => t.js(`(all => { all.forEach(e => e.getAnimations().forEach(a => a.finish())); return all.length > 1 && all.every(e => getComputedStyle(e).opacity === (e.matches(".at") ? "1" : "0.3")); })([...document.querySelectorAll("#dplot.on .dband i")])`));   // a fade stands still in a hidden tab, as Firefox has the tests' tabs
      const {n, seen} = await t.js(`(async () => { const seen = new Set(), was = drawDay, end = performance.now() + 1500; let n = 0; drawDay = () => { n++; was(); }; while (performance.now() < end) { const r = $("dplot").getBoundingClientRect(), c = $("dcur"); seen.add([r.left, r.top, r.width, r.height, c.hidden, c.getBoundingClientRect().left, getComputedStyle(c).getPropertyValue("--y"), $("dsay").textContent, ...[...document.querySelectorAll(".dband i")].map(e => getComputedStyle(e).opacity)].join(" ")); if (seen.size < 9) drawDay(); await new Promise(r => setTimeout(r, 30)); } drawDay = was; return {n, seen: [...seen]}; })()`);
      same(`${w} wide: drawn again meanwhile`, n > 5, true); same(`${w} wide: nothing moves under a mouse that is held still`, seen.slice(1), []); await t.mouse(5, 5); await until("let go", () => t.js(`$("dcur").hidden`));
    }
    same("nothing went wrong", t.errors, []);
  },
  async "power: how the timer spent its day, and what is missing is left empty"() {
    const i = serve("--gate"), t = await open("day", {mock: i, path: "?quiet#settings"}), at = `http://127.0.0.1:${MOCK + i}`, mock = x => fetch(`${at}/mock/${x}`, {method: "POST"}); await until("the timer", () => t.js("online() && !!power()"));
    const look = `(() => ({name: $("day").querySelector(".dayh b")?.textContent, text: $("day").textContent, hidden: $("day").hidden, modes: dayBox?.of.map(s => s.m).join(), n: document.querySelectorAll("#dplot .dband i").length, tot: Object.fromEntries([...document.querySelectorAll(".dtots div")].map(e => [e.querySelector("small").textContent, e.querySelector("b").textContent])), left: !document.querySelector("[data-day]")?.disabled}))()`;
    const kind = async k => { await mock(`modes?kind=${k}`); await t.js(`modeLog = {items: [], more: false, state: ""}; modeLogAt = -Infinity; dayStart = null; dayBox = null; showSec("battery"); seeDay(); 0`); await until(`${k} read`, () => t.js("modeLog.state !== '' && !modeLogBusy")); return t.js(look); };
    // Against the log itself, not the page's own reading of it: how long each mode lasted, day by day, to its end. The dates are to a second.
    const log = async () => { const all = []; for (let b = 0, more = true; more;) { const j = await (await fetch(`${at}/api/modes?before=${b}`)).json(); all.push(...j.items); more = j.more; b = all.findLast(x => !x.gap).at; } return all; };
    const step = async d => { await t.js(`document.querySelectorAll("[data-day]")[${d < 0 ? 0 : 1}].click()`); await until("read", () => t.js("!modeLogBusy")); return t.js(look); };
    const agrees = async (k, v) => {
      const items = await log(), days = []; if (!await t.js("!!dayBox")) throw Error(`${k}: no day is drawn: ${JSON.stringify(v)} ${await t.js("JSON.stringify([modeLog.state, modeLog.items.length, modeLog.items.slice(0, 2)])")}`);
      for (;;) {
        const {day, end, ms, words} = await t.js(`(() => { const ms = {}; for (const s of dayBox.of) ms[s.m] = (ms[s.m] || 0) + s.b - s.a; return {day: dayBox.day, end: midnight(dayBox.day, 1), ms, words: Object.fromEntries(Object.entries(ms).map(([m, x]) => [DAY_MODES[m], dayLasts(x)]))}; })()`), want = {};
        for (const x of items) if (x.utc != null && x.mode !== "unknown") { const l = Math.min(x.utc + ((x.last ? x.seen_ms : x.for_ms) ?? 0), end) - Math.max(x.utc, day); if (l > 0) want[x.mode] = (want[x.mode] || 0) + l; }
        for (const m of new Set([...Object.keys(ms), ...Object.keys(want)])) if (Math.abs((ms[m] || 0) - (want[m] || 0)) > 3000) throw Error(`${k}, ${v.name}: ${m} is ${ms[m]} ms, in the log ${want[m]}`);
        for (const w in words) same(`${k}, ${v.name}: ${w}`, v.tot[w], words[w]);
        same(`${k}, ${v.name}: block for block`, v.n, v.modes.split(",").length); days.push(v); if (!v.left) break; v = await step(-1);
      }
      same(`${k}: to the end of the log`, await t.js("modeLog.more"), false); return days;
    };
    let v = await kind("days"), days = await agrees("days", v); same("the days", [days[0].name, days[1].name, !!days[1].tot.Off, days.length], ["Today", "Yesterday", true, 3 - (new Date().getHours() >= 20)]);
    for (const k of ["crash", "loose", "flat", "hidden", "late", "nobattery", "long"]) { days = await agrees(k, await kind(k)); if (k === "nobattery") same("no empty graph", await t.js(`!!document.querySelector("#dplot .dlvl")`), false); if (k === "long") same("the newest days alone", days.length > 2 && days.length < 6, true); }
    same("no stretch over what was not saved", (await kind("loose"), await t.js(`dayParts().spans.some(s => s.a < Date.now() - 828e4 && s.b > Date.now() - 828e4)`)), false);
    // Another timer's log is not joined to the one before it.
    await agrees("crash", await kind("crash")); await mock("modes?kind=flat"); await t.js("dayStart = null; modeLogAt = -Infinity; seeDay(); 0"); await until("read again", () => t.js("performance.now() - modeLogAt < 5000 && !modeLogBusy")); const starts = new Set((await log()).map(x => x.boot)); same("one timer's starts", (await t.js("modeLog.items.map(x => x.boot)")).filter(x => !starts.has(x)).length, 0);
    v = await kind("days"); while (v.left) v = await step(-1); while (v.name !== "Today") v = await step(1);
    // What woke it, for a mouse, a finger and the keys.
    same("a drone on any channel is as one on a seat's", await t.js("DAY_WHY.drone[0]"), "Video"); same("what caused it", await t.js(`(() => { const out = {}; for (const s of dayParts().spans) { dayStart = midnight(s.a); drawDay(); const k = dayBox.of.findIndex(x => x.from === s.a); pointDay((dayBox.of[k].a + dayBox.of[k].b) / 2); out[s.why ?? "none"] = $("dsay").firstChild.textContent; } dayStart = null; unpointDay(); drawDay(); return out; })()`), {poe: "PoE", idle: "Resting", signal: "Video", asked: "Turned off", usb: "USB", unplugged: "Unplugged", race: "Race", start: "Turned on", command: "Command", network: "Network"});
    await t.js(`$("dplot").focus(); $("dplot").dispatchEvent(new KeyboardEvent("keydown", {key: "ArrowRight", bubbles: true}))`); same("a key points", await t.js(`!$("dcur").hidden && document.querySelectorAll("#dplot .at").length`), 1); await t.js(`drawDay()`); same("and it stays when drawn again", await t.js(`!$("dcur").hidden`), true);
    await t.js(`$("dplot").dispatchEvent(new KeyboardEvent("keydown", {key: "Escape", bubbles: true}))`); same("and lets go", await t.js(`$("dcur").hidden`), true);
    // Never more than is known.
    await kind("gap"); const holes = () => t.js(`modeLog.items.filter(x => x.gap).length`), there = () => t.js(`dayParts().spans.some(s => s.a < Date.now() - 72e5 && s.b > Date.now() - 72e5)`); same("a hole", [await holes(), await there()], [1, false]); await fetch(`${at}/api/modes?before=0`); await fetch(`${at}/api/modes?before=0`); await t.js("modeLogAt = -Infinity; seeDay(); 0"); await until("filled in later", async () => await holes() === 0 && await there());
    await kind("unheard"); same("drawn no further than it was heard", await t.js("Math.abs(Date.now() - 72e5 - dayParts().spans.at(-1).b) < 6e4"), true);
    same("no dates", (await kind("undated")).text, "The timer's log has no dates yet."); same("borrowed, or an older timer: none of it", (await kind("empty")).hidden, true); same("broken is not empty", (await kind("broken")).text, "The timer's log cannot be read."); same("older firmware: none of it", (await kind("old")).hidden, true);
    // The timer's own page.
    const j = serve(), own = await open("ownday", {mock: j, path: "?quiet#settings"}); await until("its own", () => own.js("!!power()")); await own.js(`showSec("battery"); 0`); await until("its day", () => own.js(`!$("day").hidden && !!document.querySelector("#dplot .d-rest")`));
    await fetch(`http://127.0.0.1:${MOCK + j}/mock/modes?kind=lent`, {method: "POST"}); await own.js("modeLogAt = -Infinity; seeDay(); 0"); await until("lent: none of it", () => own.js(`$("day").hidden`)); same("no fault there", own.errors, []);
    same("no fault", t.errors, []);
  },
  async "a fault in drawing ends no polling"() {
    const t = await open("fault", {mock: serve()}); await t.js("console.error = () => {}; tickSignal = () => { throw Error('a fault') }; window.at = gotAt"); await sleep(1500);
    same("answers since", await t.js("gotAt - at > 500"), true);
  },
  async "every button has something to do, and nothing is kept for a button that is gone"() {
    // A word can be put together in the page ("${offer[0]}"): then it stands there on its own as a text.
    const t = await open("buttons", {mock: serve()}), text = WRITTEN, all = re => [...new Set([...text.matchAll(re)].map(m => m[1]))];
    const {act, press} = await t.js("({act: Object.keys(ACT), press: Object.keys(PRESS)})"), used = all(/data-act="(\w+)"/g), quoted = new Set(all(/"(\w+)"/g));
    same("a button without a deed", used.filter(a => !act.includes(a)), []); same("a deed without a button", act.filter(a => !used.includes(a) && !quoted.has(a)), []);
    same("an attribute that nothing has", press.filter(k => !new RegExp(`[ '\"\`]data-${k}[= "]|"${k}"`).test(text)), []);
  },
  async "live link: with no address there is none of it"() {
    const t = await open("nolink", {mock: serve()}); await sleep(1200); same("no server, and a button only for reports", await t.js(`[linkAt(prefs.link), share, $("shr").hidden || $("shr").title, $("shcard").hidden]`), [null, null, "Pack report", true]); same("no fault", t.errors, []);
  },
  async "live link: shared, looked at, ended, shared again and deleted, and the key is nowhere to be seen"() {
    const {t, c, press, laps, says} = await sharing("link1", {line: null}); await t.js(`linkGiven("${c.base}")`); same("nothing asked before it is shared", c.asked, 0); await t.js("openShare(true)"); await says("see everyone on the timer by name");
    await t.js(`$("shcode").querySelector("input").value = "K7"`); await t.js("addPasses([{boot: boot(), seat: 0, ms: timerNow(), peak: 0, id: passes.at(-1).id}])"); await t.js("drawShare()"); same("what is typed stays", await t.js(`$("shcode").querySelector("input").value`), "K7"); await t.js(`{ const f = $("shcode"); f.querySelector("input").value = "${c.code}"; f.requestSubmit(); }`); await says("0 watching"); same("nor the code", await t.js(`document.documentElement.outerHTML.includes("${c.code}")`), false);
    await until("every lap", async () => c.last().laps.size >= await laps() && c.last().laps.size > 5); same("once each", c.last().twice, 0); same("the code to scan", await t.js(`!!document.querySelector("#shcard .shqr path").getAttribute("d")`), true);
    same("the key", await t.js(`[document.documentElement.outerHTML, location.href, JSON.stringify(performance.getEntriesByType("resource").map(e => e.name))].some(x => x.includes("secret0"))`), false);
    c.watching = 3; await t.js("addPasses([{boot: boot(), seat: 0, ms: timerNow(), peak: 0, id: passes.at(-1).id}])"); await until("three friends on the icon", () => t.js(`$("shr").textContent === "3" && $("shr").title === "Live, 3 watching"`)); same("the number in the middle of its badge", await t.js(`(() => { const i = $("shr").querySelector("i"), r = document.createRange(); r.selectNodeContents(i); const n = r.getBoundingClientRect(), b = i.getBoundingClientRect(); return Math.abs(n.y + n.height / 2 - b.y - b.height / 2) <= 1 && n.width < b.width; })()`), true); await t.js(`document.dispatchEvent(new KeyboardEvent("keydown", {key: "Escape", bubbles: true}))`); same("closed", await t.js(`$("shcard").hidden`), true);
    await press("end"); await says("Friends can read it for 7 days"); same("ended there", c.last().ended, true); same("no sign on the icon", await t.js(`!!$("shr").querySelector("i")`), false); const n = c.last().laps.size;
    await press("start"); await until("another one", () => c.links.size === 2 && c.last().laps.size >= n); await press("end"); await says("Ended"); await says("1 earlier link");
    await press("old"); same("asked first", c.links.size, 2); await press("old"); await until("the earlier one is gone", () => c.links.size === 1); await press("erase"); same("asked first here too", c.links.size, 1); await press("erase"); await until("all gone", () => c.links.size === 0); await says("Share your laps"); same("nothing kept", await t.js(`keepRead("c5share")`), null); same("no fault", t.errors, []);
  },
  async "live link: without coverage, with a server that is closed or does not answer, laps wait and the page does not"() {
    const {t, c, press, laps, says} = await sharing("link2"); await press("start"); await until("up", () => c.links.size === 1 && c.last().laps.size > 5);
    for (const how of ["off", "busy", "slow"]) {
      c.how = how; const n = await laps(), at = await t.js("gotAt"); await until(`${how}: laps wait`, () => t.js(how === "slow" ? "shared.left > 0" : "shared.waiting && shared.left > 0"), 30000);
      if (how !== "slow") { await says(how === "busy" ? "The server is busy" : "Waiting for coverage"); await until("on the icon", () => t.js(`$("shr").querySelector("i.warn")?.textContent === String(shared.left)`)); }
      await until(`${how}: a new answer`, () => t.js(`gotAt > ${at}`)); same(`${how}: the page goes on`, await t.js(`[performance.now() - gotAt < 2000, reachable, alerts().some(x => /link|share/i.test(x.id))]`), [true, true, false]); await until(`${how}: and counts`, async () => await laps() > n, 40000);
      c.how = "up"; c.held.splice(0).forEach(r => r.destroy()); await t.js("dispatchEvent(new Event('online'))"); await until(`${how}: all there afterwards`, async () => c.last().laps.size >= await laps() && await t.js("!shared.waiting"), 30000);
    }
    same("one link, each lap once", [c.links.size, c.last().twice], [1, 0]); c.how = "off"; await press("end"); await says("Waiting for coverage"); c.how = "up"; await until("ended once there is coverage", () => c.last().ended, 30000);
    c.how = "off"; await press("start"); await says("Waiting for coverage"); await press("cancel"); await says("Share your laps"); same("no fault", t.errors, []);
  },
  async "live link: a reload in the middle and a second tab, still one link and each lap once"() {
    const {t, c, tab, press, laps, says} = await sharing("link3"); await press("start"); await until("up", () => c.links.size === 1 && c.last().laps.size > 5);
    await t.js("window.old = 1; setTimeout(() => location.reload(), 0)"); await until("the page again", () => t.js("!window.old && !!shareView()").catch(() => false)); await until("still live", () => t.js(`shared.step === "live" && !!$("shr").querySelector("i")`)); const n = await laps(); await until("and goes on", async () => c.last().laps.size > n, 40000);
    const b = await tab(); await until("the other tab shows it", () => b.js(`shared.step === "live"`)); await sleep(3000); same("one link, each lap once", [c.links.size, c.last().twice], [1, 0]);
    await press("end", b); await until("ended", () => c.last().ended); await until("the first tab shows it", () => t.js(`shared.step === "ended"`)); same("no fault", [...t.errors, ...b.errors], []);
  },
  async "live link: a fault in drawing it ends neither the sending nor the page, and Copy keeps the focus"() {
    const {t, c, press, laps} = await sharing("link5"); await press("start"); await until("up", () => c.links.size === 1 && c.last().laps.size > 5);
    await press("copy"); same("the focus", await t.js(`document.activeElement.dataset.share`), "copy"); await t.js("openShare(false)");
    await t.js(`window.threw = 0; window.said = []; console.error = x => said.push(String(x)); window.drawn = drawShare; drawShare = () => { if (!threw++) throw Error("drawn wrong"); drawn(); }`); await until("it threw while sending", () => t.js("threw"), 40000);
    const n = await laps(); await until("laps still go there", async () => c.last().laps.size > n, 40000); same("the page goes on", await t.js("performance.now() - gotAt < 2000"), true); same("told of once", await t.js("said.filter(x => /drawn wrong/.test(x)).length"), 1); same("no other fault", t.errors, []);
  },
  async "live link: a pack report is told all of it in its address"() {
    const {t, c} = await sharing("link4"), {readPack} = await import(join(DIR, "../../cloud/site/laps.js")); await until("a pack", () => t.js("lastPacks().length > 1"), 40000); await t.js("openShare(true)"); await until("shown", () => t.js(`document.querySelectorAll(".shpack a").length > 1`));
    const [href, want] = await t.js(`(() => { drawShare(); const x = lastPacks()[0]; return [document.querySelector(".shpack a").getAttribute("href"), [x.p.name, label(x.p.mhz), x.p.seat, x.laps]]; })()`), got = readPack(href.split("#")[1]);
    same("what the report reads", [got.name, got.ch, got.c, got.laps], want); same("flown just now", Math.abs(got.at - Date.now()) < 180000, true); same("the server is not asked", c.asked, 0); same("the address", href.startsWith("https://liltaket.github.io/c5-laptimer/pack/#"), true);
  },
  async "live link: a pack report needs no live link"() {
    const {t, c} = await sharing("link6", {line: null}); same("no address", await t.js("shareBase"), "");
    await until("the button comes with the first pack", () => t.js(`lastPacks().length > 0 && !$("shr").hidden`), 40000); same("what it is", await t.js(`$("shr").title`), "Pack report"); await t.js("openShare(true)");
    same("only reports", await t.js(`[$("shcard").textContent.trim().startsWith("Pack report"), !!$("shcard").querySelector("[role=status],form,button"), document.activeElement.closest(".shpack") !== null]`), [true, false, true]); same("whose, and how many laps", await t.js(`(drawShare(), [...document.querySelectorAll(".shpack a")].map(e => [...e.children].slice(0, 3).map(x => x.checkVisibility() && x.textContent).join(" ")).join() === lastPacks().map(x => [label(x.p.mhz), x.p.id ? x.p.name : UNKNOWN, lapsSay(x.laps.length)].join(" ")).join())`), true); same("the server is not asked", c.asked, 0);
    await t.js(`nav("race")`).catch(() => t.js(`document.querySelector('[data-nav="race"]').click()`)); await until("gone where there are no packs", () => t.js(`$("shr").hidden && $("shcard").hidden`)); same("no fault", t.errors, []);
  },
  async "live link: the address is pasted in Settings and every page on the dongle has it, the code stays in the browser"() {
    const {t, c, tab, press, says} = await sharing("linkset", {line: null, args: ["--gate"]}), kept = () => fetch(`${c.mock}/api/kept`).then(r => r.text());
    const type = (form, text, on = t) => on.js(`{ const f = $("${form}"), i = f.querySelector("input"); i.focus(); i.value = ${JSON.stringify(text)}; i.dispatchEvent(new Event("input", {bubbles: true})); f.requestSubmit(); }`);
    await until("the dongle's list", () => t.js("!!kept")); await t.js(`prefs.expert = true; savePrefs(); gotoSec = "share"; location.hash = "#settings"`); await until("the place for it", () => t.js(`!!$("linkform")?.checkVisibility()`)); same("typed hidden", await t.js(`getComputedStyle($("linkform").querySelector("input").parentElement).display !== "none" && $("linkform").querySelector(".secret").classList.contains("hid")`), true);
    for (const x of ["ftp://laps.test/#A", "laps.test", "javascript:alert(1)"]) { await type("linkform", x); same(`${x} is none`, await t.js(`[/begin with/.test($("linkform").textContent), prefs.link, $("shr").hidden || $("shr").title === "Pack report"]`), [true, "", true]); }
    await type("linkform", ` ${c.base}/#${c.code} `); await until("the button, and which server it is", () => t.js(`!$("shr").hidden && $("linkset").textContent.includes(new URL(prefs.link).host) && !$("linkform")`)); await until("on the dongle", async () => (await kept()).includes(`link\t`)); same("without the code", (await kept()).includes(c.code), false);
    same("the code is not on the page", await t.js(`document.documentElement.outerHTML.includes(${JSON.stringify(c.code)})`), false); await press("start"); await says("0 watching"); await press("end"); await says("Ended");
    const b = await tab("linkset-b"); await until("another browser has the button", () => b.js(`!!shareBase && !$("shr").hidden`)); await b.js("openShare(true)"); same("and is asked for the code", await b.js(`[!!$("shcode"), !!document.querySelector("[data-share=start]")]`), [true, false]); const n = c.asked;
    await type("shcode", "WRONG", b); await says("Wrong code", b); same("asked once, no sign on the icon", [c.asked - n, await b.js(`!!$("shr").querySelector("i")`)], [1, false]); await type("shcode", c.code, b); await says("0 watching", b); await press("end", b); await says("Ended", b);
    for (const [why, text] of [["full today", "No more links today"], ["too many links", "Too many links are live"], ["closed", "Closed for now"]]) { c.refuse = why; await press("start", b); await says(text, b); } c.refuse = "";
    await t.js("window.old = 1"); const unlink = () => t.js(`document.querySelector("[data-share=unlink]").click()`); await unlink(); same("asked first", await t.js("!!prefs.link"), true); await unlink(); await until("loaded again, without it", () => t.js(`!window.old && !!shareView() && !prefs.link && !keepRead("c5share-code")`).catch(() => false)); await until("gone from the dongle", async () => !(await kept()).includes("link\t"));
    same("no fault", [...t.errors, ...b.errors].filter(x => !/Live link stopped/.test(x)), []);
  },
  async "simulator: the first time, with a question, the phrase and one restart"() {
    const {t, at, press, state, sim} = await simmed("sim1", "", "?mode=practice"), asked = () => fetch(`${at}/api/goggles`).then(r => r.json()).then(g => g.mock.asked);
    await until("a lap just flown", () => t.js("flownJust()")); same("off", [await t.js("flying()"), await t.js(`$("simbar").textContent`)], [false, ""]);
    await t.js(`$("live").click()`); same("in the status panel, and nowhere else", await t.js(`[popOpen(), $("simsec").checkVisibility(), $("simgo").hidden]`), [true, true, true]);
    await press("turn"); await until("the question", () => t.js(`simAsk === "sure" && /Laps are being flown/.test($("simsec").textContent)`)); same("not on yet", (await sim()).on, false); await press("no"); same("called off", await t.js("simAsk"), "");
    await press("turn"); await until("again", () => t.js(`simAsk === "sure"`)); await press("sure"); await until("the phrase", () => t.js(`!!$("simform")`));
    await t.js(`{ const i = $("simform").querySelector("input"); i.value = "my own phrase"; $("simform").requestSubmit(); }`); await state("restarts once"); await t.js("HEARD.length = 0");
    same("no warning while it restarts", await t.js("alerts().filter(x => x.lvl !== 'info').map(x => x.id)"), []); await until("the dongle is away", () => t.js("!reachable")); same("nor while it is away", await t.js("alerts().map(x => x.id)"), []);
    await state("Ready to fly"); same("the page stayed where it was", await t.js(`view + " " + mode`), "timing practice"); same("its UID went there, not the phrase", (await asked()).filter(x => x.uid || x.phrase).map(x => Object.keys(x).sort().join() + " " + x.uid.split(",").length), ["pilot,uid 6"]);
    same("nor is it kept here", await t.js(`JSON.stringify({...localStorage, ...sessionStorage}).includes("my own phrase")`), false);
    const was = await t.js("[...stickAt]"); await until("the sticks move", async () => (await t.js("[...stickAt]")).some((v, i) => Math.abs(v - was[i]) > .05)); same("no fault", t.errors, []);
    await press("turn"); await until("off", async () => !(await sim()).on); await until("and out of sight", () => t.js(`$("simgo").hidden && !!$("simsec").querySelector("[aria-label='Start simulator']")`)); await until("the timer is back", () => t.js("online()")); await until("the sticks rest", () => t.js("stickAt.every((v, i) => Math.abs(v - [0, -1, 0, 0][i]) < .01)"));
    await until("not flying", () => t.js("!flying() && online()")); await press("turn", "passes.push({...passes.at(-1), ms: timerNow() - 700000})"); await state("Ready to fly"); same("no second restart, phrase or question", [(await sim()).controller, await t.js("simAsk")], [true, ""]);
  },
  async "simulator: every view is calm meanwhile, and the laps come afterwards"() {
    const {t, press, state, uid, mock, sim} = await simmed("sim2", "controller=1", "?mode=practice"); await uid();
    await until("laps", () => t.js("practiceView().total > 0")); await press("turn"); await until("the question", () => t.js(`simAsk === "sure"`)); await press("sure"); await state("Ready to fly"); const had = await t.js("passes.length"), heard = await t.js("HEARD.length");
    for (const v of ["practice", "race", "signal"]) {
      await t.js(`document.querySelector("[data-nav=${v}]").click()`); await sleep(500);
      same(`${v} says it`, await t.js(`$("simbar").textContent === SIM_WAITS[${JSON.stringify(v)}]`), true); same(`${v} has no warning`, await t.js(`[$("banner").textContent, alerts().length, /cannot be reached|not heard|does not answer|No link/.test(document.body.innerText)]`), ["", 0, false]);
    }
    await t.js(`location.hash = "settings"`); await until("Settings, too", () => t.js(`/settings wait for the simulator/.test($("simbar").textContent)`)); await t.js(`document.querySelector("[data-goto=link]").click()`); await until("the link's last values are grey", () => t.js(`getComputedStyle(document.querySelector("#mytimers .facts")).filter === "grayscale(1)"`)); await t.js(`document.querySelector("[data-nav=practice]").click()`);
    // What the dongle turns down gets the same answer, and the value goes back.
    await t.js(`location.hash = "settings"`); await sleep(300); await t.js(`showSec("race")`); const lap = `document.querySelector("[aria-label='Latest start, seconds']")`; await until("the field", () => t.js(`!!${lap}`)); const was = await t.js(`${lap}.value`);
    await t.js(`{ const e = ${lap}; $("toast").hidden = true; e.focus(); e.value = "9"; e.dispatchEvent(new Event("input", {bubbles: true})); e.dispatchEvent(new Event("change", {bubbles: true})); e.blur(); }`); await until("a setting says why", () => t.js(`!$("toast").hidden && $("toast").textContent === "The simulator is onStop simulator"`)); await until("the value is back", () => t.js(`${lap}.value === ${JSON.stringify(was)}`));
    same("its row in Settings", await t.js(`document.querySelector("[data-sum=sim]").textContent`), "Flying"); await t.js(`document.querySelector("[data-goto=update]").click()`); await until("the link is paused, no fault", () => t.js(`[...document.querySelectorAll("[data-page=update] b")].some(b => b.textContent === "Paused" && !b.closest(".bad") && !b.classList.contains("bad"))`)); await t.js(`document.querySelector("[data-nav=practice]").click()`);
    // A dead button says why, wherever it is; one that works does not.
    await t.js(`document.querySelector("[data-nav=race]").click()`); await until("Start is dead", () => t.js(`!!document.querySelector("#panel .main:disabled")`)); const press2 = sel => t.js(`{ const q = document.querySelector(${JSON.stringify(sel)}), b = q.getBoundingClientRect(); $("toast").hidden = true; (getComputedStyle(q).pointerEvents === "none" ? q.parentElement : q).dispatchEvent(new MouseEvent("click", {bubbles: true, clientX: b.x + b.width / 2, clientY: b.y + b.height / 2})); $("toast").hidden ? "" : $("toast").textContent; }`);
    same("Start says why", await press2("#panel .main"), "The simulator is onStop simulator"); same("the format still opens", await press2("[data-racepop=format]"), ""); await press2("[data-racepop=format]"); await t.js(`document.querySelector("[data-nav=practice]").click()`);
    await sleep(6000); same("no voice", await t.js("HEARD.length"), heard); same("no pass", await t.js("passes.length"), had); same("no lap clock runs", await t.js(`[...document.querySelectorAll("[data-f=cur]")].every(e => e.textContent === "–")`), true);
    await press("turn"); await until("the laps come", () => t.js(`passes.length > ${had}`)); same("not a warning after it either", await t.js("alerts().filter(x => x.lvl !== 'info').map(x => x.id)"), []); same("no fault", t.errors, []);
    // In a narrow window the corner is an icon that leads to its page in Settings, and the line over the page has the button.
    await t.phone(900, 800); await press("turn"); if (await until("on or asked", () => t.js("flying() || simAsk")) === "sure") await press("sure"); await t.js("openPop(false)"); await state("Ready to fly"); same("the panel stays closed", await t.js("popOpen()"), false);
    await t.js(`$("simgo").click()`); await until("its page", () => t.js(`view === "settings" && setPage === "sim" && $("simbar").textContent === ""`)); await t.js(`document.querySelector("[data-nav=practice]").click()`); same("still on", await t.js("flying()"), true);
    await t.phone(1300, 900); await t.js(`openPop(true)`); await t.phone(900, 800); await until("no empty panel in a window made narrow", () => t.js("!popOpen()")); await t.js(`$("simbar").querySelector("button").click()`); await until("off from the line", () => t.js("!flying() && online()")); await t.phone(1300, 900);
    // Another page turns it on: this one follows.
    await mock("sim?on=1"); await until("told", () => t.js("flying()")); await mock("sim?on=0"); await until("and back", () => t.js("!flying() && online()")); same("off", (await sim()).on, false);
  },
  async "simulator: a page opened meanwhile says only what it knows"() {
    const {t, uid, press, state} = await simmed("simlate", "controller=1"); await uid(); await press("turn"); if (await until("on or asked", () => t.js("flying() || simAsk")) === "sure") await press("sure"); await state("Ready to fly");
    await t.js(`location.hash = "signal"; window.old = 1; setTimeout(() => location.reload(), 0)`); await until("it flies in a new page", async () => await t.js("!window.old && flying() && !st").catch(() => false)); const none = "Shown when the simulator is off."; await until("Signal", () => t.js(`$("main").textContent.includes(${JSON.stringify(none)})`)); same("no fault", t.errors, []);
    await sleep(1500); same("nor that it waits for the dongle, which answers", await t.js(`/Connecting|first answer/.test(document.querySelector(".dock").textContent + document.querySelector(".dock").innerHTML)`), false); same("and whose page it is", await t.js(`$("devname").textContent`), "Dongle");
    await t.js(`location.hash = "settings"`); await until("Settings", () => t.js(`!!document.querySelector("[data-goto=race]")`)); await t.js(`showSec("race")`); await until("Race", () => t.js(`document.querySelector("[data-page=race]").textContent.includes(${JSON.stringify(none)})`));
    await t.js(`document.querySelector("[data-goto=link]").click()`); same("nothing is made up", await t.js(`/time of day|did not answer/.test(document.querySelector("[data-page=link]").innerText)`), false); same("no fault in Settings", t.errors, []);
  },
  async "simulator: what is wrong with the handset is said once it has lasted"() {
    const {t, press, state, uid, mock} = await simmed("sim3", "controller=1&scene=nothing"); await uid(); await t.js("passes.length = 0"); await press("turn"); if (await until("on or asked", () => t.js(`flying() || simAsk`)) === "sure") await press("sure");
    await state("Looking for your handset"); await state("No handset heard Set it to 500 Hz first, then check the binding phrase."); await mock("sim?scene=following"); await state("Ready to fly");
    await mock("sim?scene=lost"); await state("Handset lost"); same("no hint at once", await t.js("simSays()[1]"), ""); await state("It goes on by itself");
    await mock("sim?scene=other_rate"); await state("Set the handset to 500 Hz It sends at 250 Hz."); await mock("sim?scene=unmatched"); await state("Handset does not match"); await press("phrase"); same("another phrase", await t.js(`!!$("simform")`), true); await sleep(700); same("the form stays while it is filled in", await t.js(`simAsk + " " + !!$("simform")`), "phrase true");
    await mock("sim?scene=no_receiver"); await state("The dongle's radio does not answer"); await mock("sim?scene=following&usb=0"); await state("The computer does not see the controller"); same("no fault", t.errors, []);
  },
  async "simulator: an icon, the sticks or what is to be done, and one button"() {
    const {t, press, state, uid, mock} = await simmed("simicon", "controller=1&scene=nothing"); await uid(); await t.js("passes.length = 0");
    // The icon's colour, whether the sticks are there, the words, the button's ring and its name.
    const row = () => t.js(`(() => { const e = $("simsec"), b = e.querySelector(".simb"); return [e.querySelector(".simi").classList[1] || "", !!e.querySelector(".simlv"), e.innerText.replace(/\\s+/g, " ").trim(), b.classList[1] || "", b.getAttribute("aria-label"), e.checkVisibility({visibilityProperty: true, opacityProperty: true})]; })()`), is = (what, ...want) => until(what, async () => JSON.stringify(await row()) === JSON.stringify([...want, true])).catch(async e => { throw Error(`${e.message}: ${JSON.stringify(await row())}`); });
    await t.phone(1300, 900); await t.js("openPop(true)"); await is("off", "", false, "Simulator", "", "Start simulator"); await press("turn"); if (await until("on or asked", () => t.js(`flying() || simAsk`)) === "sure") await press("sure"); const stop = "Stop simulator";
    await is("looking, without a word", "look", true, "", "look", stop); const wrong = (what, words, st = "warn") => is(what, st, false, words, st, stop); await wrong("no handset: the likely reason first", "Handset to 500 Hz, or change phrase"); await mock("sim?scene=following"); await is("flying, without a word", "fly", true, "", "fly", stop); await t.js("openPop(false)"); await is("in a wide window's corner always", "fly", true, "", "fly", stop);
    const bars = () => t.js(`[...$("simsec").querySelectorAll(".simlv i")].map(e => getComputedStyle(e).backgroundSize).join()`), was = await bars(); same("four sticks", was.split(",").length, 4); await until("they move", async () => await bars() !== was);
    same("the rest in the icon's hint", await t.js(`[$("simsec").querySelector(".ic").title, $("simgo").getAttribute("aria-label")]`), Array(2).fill(await t.js(`"Simulator: Ready to fly. " + simFacts()`))); same("with the rate", /500 Hz$/.test(await t.js("simFacts()")), true);
    const seen = () => t.js(`$("simbar").innerText.trim()`), mark = () => t.js(`$("simsec").querySelector(".simi").innerHTML`), marks = []; await mock("sim?scene=lost"); await wrong("lost", "Check the handset"); marks.push(await mark()); await mock("sim?scene=nothing"); await wrong("not heard", "Handset to 500 Hz, or change phrase"); marks.push(await mark()); await mock("sim?scene=unmatched"); await wrong("another's", "Disarm, or change phrase"); marks.push(await mark()); await mock("sim?scene=other_rate"); await wrong("another rate", "Handset to 500 Hz"); marks.push(await mark()); await mock("sim?scene=no_radio"); await wrong("its radio", "Replug the dongle", "bad"); marks.push(await mark());
    same("an icon for each, and the rate's for both that can be it", [new Set(marks).size, marks[1] === marks[3]], [4, true]); same("not said twice", await seen(), "New laps wait for the simulator"); same("one button there", await t.js(`$("simbar").querySelector("button").checkVisibility()`), false);
    for (const [w, h] of [[900, 800], [390, 800]]) { await t.phone(w, h); same(`${w}: only the icon in the corner`, await t.js(`[$("simgo").checkVisibility(), $("simgo").innerText, $("simgo").querySelector(".simi").classList[1]]`), [true, "", "bad"]); same(`${w}: the line says what to do, and has the button`, [await seen(), await t.js(`$("simbar").querySelector("button").checkVisibility()`)], ["Replug the dongle", true]);
      const box = await t.js(`(() => { const b = $("simbar").querySelector("button").getBoundingClientRect(), hit = document.elementFromPoint(b.x + b.width / 2, b.y - 7); return [!!hit?.closest(".simb"), document.documentElement.scrollWidth <= innerWidth]; })()`); same(`${w}: 44 to press, and nothing outside`, box, [true, true]); }
    await mock("sim?scene=unmatched"); await until("the way to another phrase", () => t.js(`!!$("simbar").querySelector("[data-sim=phrase]")`)); await t.js(`$("simbar").querySelector("[data-sim=phrase]").click()`); await until("opens the question", () => t.js(`popOpen() && $("simform").checkVisibility()`)); await press("no");
    await t.js(`location.hash = "settings"`); await until("Settings", () => t.js(`!!document.querySelector("[data-goto=sim]")`)); await t.js(`document.querySelector("[data-goto=sim]").click()`); await mock("sim?scene=following"); await until("name and rate on its page", () => t.js(`$("s-sim").textContent.includes("Ready to fly" + simFacts()) && /500 Hz/.test(simFacts())`)); same("no fault", t.errors, []);
  },
  async "simulator: a dongle that restarts by itself goes on, and says why when it gives up"() {
    const {t, press, state, uid, mock, sim} = await simmed("sim7", "controller=1"); await uid(); await t.js("passes.length = 0"); await t.js(`location.hash = "settings"`); await until("Settings", () => t.js(`!!document.querySelector("[data-goto=link]")`)); await t.js(`document.querySelector("[data-goto=link]").click()`);
    await press("turn"); if (await until("on or asked", () => t.js("sim.on || simAsk")) === "sure") await press("sure"); await state("Ready to fly");
    await t.js("window.ask = askSim; askSim = async () => drawSim(); 0"); await until("its last answer", () => t.js("!simBusy"));   // from here the page knows only what it was told before the restart
    await mock("sim?crash=1"); await until("away", () => t.js("!reachable")); await state("The dongle does not answer"); await until("no sticks as if it flew", () => t.js(`!$("simgo").querySelector(".simi").classList.contains("fly") && simWord() === "Looking"`)); await until("they rest", () => t.js("stickAt.every((v, i) => Math.abs(v - [0, -1, 0, 0][i]) < .01)"));
    await until("it answers again", () => t.js("reachable")); same("not ready on what it said before the restart", await t.js("[simSays()[0], simWord()]"), ["Starting", "Looking"]); await t.js("askSim = ask; 0");
    await state("Ready to fly"); same("still on, and counted", [(await sim()).on, await t.js("simFacts().split(', ').at(-1)")], [true, "back after 1 restart"]);
    await mock("sim?crash=4"); await until("given up", async () => t.js("!flying() && reachable")); same("why, where it is started", await until("said", () => t.js(`popOpen() && $("simsec").querySelector("p").textContent`)), "The dongle restarted by itself again and again while it was on."); same("no fault", t.errors, []);
  },
  async "simulator: a phrase the dongle refuses stays in its field with the reason, in all three places"() {
    const {t, at, post, press, sim} = await simmed("sim8", "controller=1"), phrase = "my own phrase", has = () => fetch(`${at}/api/goggles`).then(r => r.json()).then(g => g.pilots);
    for (let i = 0; i < 16; i++) await post("goggles", {pilot: `p${i}`, uid: `2,0,0,0,0,${i}`}); await t.js("passes.length = 0; askGog()");
    const type = (id, x = phrase) => t.js(`{ const f = $("${id}"), i = f.querySelector("input"); i.value = ${JSON.stringify(x)}; i.dispatchEvent(new Event("input", {bubbles: true})); f.requestSubmit(); }`), why = id => t.js(`$("${id}")?.querySelector(".pwhy").textContent`);
    const refused = async (id, x, want) => { await t.js(`$("toast").textContent = ""; 0`); await type(id, x); await until(`${id}: why`, async () => want.test(await why(id)) && !await t.js(`$("${id}").querySelector("button:not([type])").disabled`)); same(`${id}: what was typed stays, and why is not a passing note`, await t.js(`[$("${id}").querySelector("input").value, $("toast").textContent]`), [x, ""]); };
    await press("turn", "passes.length = 0"); await until("the phrase is asked for", () => t.js(`!!$("simform")`)); same("with the rate it needs", /set to 500 Hz/.test(await t.js(`$("simform").textContent`)), true); await refused("simform", phrase, /no room for more pilots/); same("not on", (await sim()).on, false); await press("no");
    await t.js(`location.hash = "settings"`); await until("Settings", () => t.js(`!!document.querySelector("[data-goto=sim]")`)); await t.js(`document.querySelector("[data-goto=sim]").click()`); await press("key"); same("nothing said before", await why("simkey"), "");
    await refused("simkey", phrase, /no room for more pilots/); await refused("simkey", "1,2,3,4,5,600", /must be 0 to 255/); await t.js(`$("simkey").querySelector("input").dispatchEvent(new Event("input", {bubbles: true}))`); same("gone once it is changed", await why("simkey"), "");
    await t.js(`{ window.real = fetch; window.fetch = (u, o) => u === "/api/goggles" && o.method ? Promise.reject(new TypeError("Failed to fetch")) : real(u, o); }`); await refused("simkey", phrase, /did not answer/); await t.js("window.fetch = real; 0");
    await post("goggles", {pilot: "p0", forget: 1}); await type("simkey"); await until("taken now, and closed", () => t.js(`!$("simkey")`)); const one = (await has()).find(x => !/^p\d/.test(x)); same("the dongle has it", !!one, true);
    await t.js(`{ addPerson("Another"); document.querySelector("[data-goto=pilots]").click(); }`); const id = await t.js("prefs.profiles.at(-1).id"); await t.js("renderPilots()"); await until("the pilot's row", () => t.js(`!!document.querySelector('[data-pmore="${id}"]')`)); await t.js(`document.querySelector('[data-pmore="${id}"]').click()`); await until("the button for goggles", () => t.js(`!!document.querySelector("[data-gog=add]")`)); await t.js(`document.querySelector("[data-gog=add]").click()`);
    await refused("gogform", phrase, /no room for more pilots/); await t.js("renderPilots()"); same("also after it is drawn anew", [/no room/.test(await why("gogform")), await t.js(`$("gogform").querySelector("input").value`)], [true, phrase]);
    await post("goggles", {pilot: "p1", forget: 1}); await type("gogform"); await until("taken", async () => (await has()).includes(id)); same("no fault", t.errors, []);
  },
  async "simulator: a Mac that does not know the controller yet is spoken of before the restart, and only then"() {
    const {t, press, state, uid, sim} = await simmed("simmac", "controller=0"); await t.js("passes.length = 0"); const said = () => t.js(`$("simsec").textContent`), mac = await t.js("MAC"); same("Safari's is a Mac here", mac, SAFARI);
    await press("turn", "passes.length = 0"); await until("the phrase", () => t.js(`!!$("simform")`)); same("with the phrase", /Keep the Mac unlocked/.test(await said()), mac); await press("no"); await uid(); await press("turn", "passes.length = 0");
    if (mac) { await until("asked first", () => t.js(`simAsk === "mac"`)); same("what to do", /Keep the Mac unlocked, and press Allow if it asks/.test(await said()), true); same("nothing yet", (await sim()).restarting, false); await press("sure"); }
    await state("restarts once"); await state("Ready to fly"); await press("turn"); await until("off", async () => !(await sim()).on && await t.js("!flying() && online()")); await press("turn", "passes.length = 0"); await state("Ready to fly"); same("not again", [await t.js("simAsk"), await t.js("simNewToMac()")], ["", false]); same("no fault", t.errors, []);
  },
  async "a dongle that keeps the question until there is news: asked at once, but never in a rush, and as before where it does not"() {
    const i = serve("--gate"), at = `http://127.0.0.1:${MOCK + i}`, t = await open("held", {mock: i, path: "?mode=practice&quiet"}), mock = q => fetch(`${at}/mock/station?${q}`, {method: "POST"});
    // How often and how long it asked for the state, for two seconds.
    const asks = async () => { await t.js("performance.clearResourceTimings()"); await sleep(2000); const ms = await t.js(`performance.getEntriesByType("resource").filter(e => e.name.includes("/api/state")).map(e => e.duration)`); return {n: ms.length, long: ms.filter(x => x > 180).length, waits: await t.js("askNow")}; };
    const calm = (what, a, long) => { if (a.n < 3 || a.n > 24 || long != null && long !== a.long > 0) throw Error(`${what}: ${JSON.stringify(a)}`); };
    calm("kept", await asks(), true);
    // A pass is read when it comes, not when the page next asks.
    const late = await t.js(`new Promise(r => { const add = addPasses, out = []; addPasses = l => { const f = add(l); f.forEach(p => out.push(timerNow() - p.ms)); if (out.length >= 4) { addPasses = add; r(out); } return f; }; })`); console.log(`      read ${late.map(Math.round).join(", ")} ms after the pass`);
    const from = Date.now(); await t.js(`command("cmd=slot&seat=0&on=1&mhz=5732&t=90")`); if (Date.now() - from > 1500) throw Error(`A command waited ${Date.now() - from} ms`); await until("and the page has it", () => t.js("st.slots[0].mhz === 5732"));
    // All its places are taken: answered at once, and the page rests between.
    let on = true; const others = [0, 1, 2, 3].map(async () => { for (let news = ""; on;) news = (await fetch(`${at}/api/state?since=99999&wait=250&news=${news}`)).headers.get("X-News"); });
    calm("no place", await asks()); on = false; await Promise.all(others);
    await mock("held=0"); await sleep(400); const old = await asks(); calm("an older dongle", old, false); same("and it rests", old.waits, false);
    await mock("held=4"); await sleep(600); calm("kept again", await asks(), true); same("no fault", t.errors, []);
  },
  async "reading: what waits at the server is asked for at once, and only while it comes"() {
    const t = await open("behind"); await sleep(400);
    // READS: when each question was asked and when it was answered. Only the page's own rest between them counts, not how quick the mock is.
    // PLAN: what the next answers bring: 32 new passes of another start of the timer, the same ones again, or no answer at all; after that none.
    await t.js(`{ window.READS = []; window.PLAN = []; const real = fetch; window.fetch = async (u, o) => {
      if (!/api.state/.test(u)) return real(u, o); const what = PLAN.shift(), since = +/since=(\\d+)/.exec(u)[1]; one = [performance.now()]; READS.push(one); if (what === "gone") { one[1] = performance.now(); throw Error("gone"); }
      const r = await real(u, o), s = await r.json(), from = what === "same" ? since - 32 : since; s.passes = Array.from({length: what ? 32 : 0}, (_, i) => ({n: from + i + 1, boot: 1, id: from + i + 1, seat: 0, ms: 1000 * (from + i), peak: 1})); s.next = from + s.passes.length;
      one[1] = performance.now(); return new Response(JSON.stringify(s), {status: r.status, headers: r.headers}); }; }`);
    const rests = async plan => { await t.js(`READS.length = 0; PLAN = ${JSON.stringify(plan)}; 0`); await until("all of it asked", () => t.js(`READS.length > ${plan.length + 2}`)); return t.js("READS.slice(1).map((x, i) => x[0] - READS[i][1])"); };
    const all = await rests(Array(10).fill("new")), quick = all.slice(0, 10).sort((a, b) => a - b); if (quick[5] > 200 || Math.min(...all.slice(10)) < 240) throw Error(`ten answers, then the usual pace: ${all.map(Math.round)}`);
    for (const what of ["same", "gone"]) { const slow = (await rests(["new", what, what, what])).slice(1); if (Math.min(...slow) < 240) throw Error(`new ones, then ${what}: ${slow.map(Math.round)}`); }
    same("no fault in the page", t.errors, []);
  },
  async "the mock: half a request holds up nobody else"() {
    const port = MOCK + serve("--gate"), get = path => fetch(`http://127.0.0.1:${port}${path}`, {signal: AbortSignal.timeout(3000)}).then(r => r.status); await until("it answers", () => get("/api/state").catch(() => 0));
    const half = net.connect(port, "127.0.0.1"); half.write("POST /api/cmd HTTP/1.1\r\nHost: x\r\nContent-Length: 20\r\n\r\ncmd"); await sleep(300);
    try { same("the others", await Promise.all(["/", "/api/state", "/api/pair"].map(get)), [200, 200, 200]); } finally { half.destroy(); }
  },
  async "simulator: shown only where it can be used, and why it did not start"() {
    const {t, press, state, uid, mock, sim, at} = await simmed("sim4", "controller=1&board=0"), shown = () => t.js(`!$("simsec").hidden`); same("over USB, and only in the status panel", [await shown(), await t.js(`$("simgo").hidden`)], [true, true]); await uid(); await t.js("passes.length = 0");
    // For some seconds after a start the dongle does not know its radio board, which is not too old for that.
    await press("turn"); if (await until("answered", () => t.js("simSaid || simAsk")) === "sure") await press("sure"); await state("The receiver board has not said yet");
    await t.js(`location.hash = "settings"`); await until("Settings", () => t.js(`!!document.querySelector("[data-goto=sim]")`)); await t.js(`document.querySelector("[data-goto=sim]").click()`); const page = () => t.js(`[$("s-sim").textContent, $("s-sim").querySelectorAll("button").length]`);
    same("all of it there meanwhile", (await page())[1] > 2, true); await mock("sim?board=6"); await until("too old: no row by itself", async () => !await shown()); same("one line in Settings, and nothing to press", await page(), ["SimulatorThe dongle's radio needs newer firmware to fly a simulator. The update on this page does not include it yet.", 0]); await until("and in the menu", () => t.js(`/Needs newer firmware/.test(document.querySelector("[data-goto=sim]").textContent)`));
    await mock("sim?board=7&controller=0&trouble=a+race+is+running"); await t.js("askSim()"); same("a board that can: offered, and nothing old is said", [await shown(), await t.js("simSaid"), (await page())[1] > 2], [true, "", true]); await press("turn"); for (;;) { const asks = await until("on its way or asked", () => t.js("simWait ? 'no' : simAsk")); if (asks === "no") break; await press("sure"); await until("the next", () => t.js(`simAsk !== "${asks}"`)); } await state("A race is running."); same("off", (await sim()).on, false);
    const sw = () => t.js(`document.querySelector("#s-sim .sw").getAttribute("aria-checked")`);
    await mock("sim?controller=1"); await t.js("askSim()"); same("a controller", await sw(), "true"); await press("controller"); await until("none any more", async () => await sw() === "false" && !await t.js("simWait")); same("so the dongle says", (await sim()).controller, false);
    await press("key"); await t.js(`{ const f = $("simkey"); f.querySelector("input").value = "another phrase"; f.requestSubmit(); }`); await until("another phrase saved", () => t.js(`!$("simkey") && !simKey && /Saved/.test($("s-sim").textContent)`)); same("not kept here", await t.js(`JSON.stringify({...localStorage, ...sessionStorage}).includes("another phrase")`), false);
    same("no fault", t.errors, []);
    const old = serve("--gate"); await until("an older dongle", () => fetch(`http://127.0.0.1:${MOCK + old}/mock/sim?old=1`, {method: "POST"})); const o = await open("sim5", {mock: old}); await until("asked", () => o.js("sim !== null && online()")); same("an older dongle has none", [await o.js("sim"), await o.js(`$("simsec").hidden`)], [false, true]);
    const own = await open("sim6"); await sleep(800); same("nor the timer's own page", [await own.js("sim"), await own.js(`$("simsec").hidden`)], [null, true]);
  },
  async "TV view: fills the screen, fits, survives a reload, follows the race, and Esc goes back"() {
    const i = serve("--gate"), at = `http://127.0.0.1:${MOCK + i}`, t = await open("tv1", {mock: i, path: "?mode=practice&quiet"}); await until("laps", () => t.js("online() && practiceView().total > 6")); await t.phone(1920, 1080); const url = () => t.js("location.search");
    // What leaves the screen, is wider than its place, or runs into what stands before it in its row.
    const bad = () => t.js(`(() => { const tv = $("tv"), bad = []; for (const e of tv.querySelectorAll("*")) { if (e.closest("svg,.tvtools,.tvpace,ol")) continue; const r = e.getBoundingClientRect(); if (r.width && (r.right > innerWidth + 1 || r.bottom > innerHeight + 1)) bad.push("out: " + e.className); if (e.scrollWidth > e.clientWidth + 1 && getComputedStyle(e).display !== "inline" && !e.closest(".tvwho")) bad.push("wide: " + e.className + e.textContent.slice(0, 20)); }
      for (const row of tv.querySelectorAll(".tvrow,.tvcols")) { let x = -1; for (const e of row.children) { if (e.classList.contains("tvpace") || !e.textContent) continue; const q = document.createRange(); q.selectNodeContents(e); const r = (e.classList.contains("tvwho") ? e : q).getBoundingClientRect(); if (r.left < x) bad.push("over: " + e.textContent); x = r.right; } } return [...new Set(bad)]; })()`);
    await t.js(`document.querySelector(".tvgo").click()`); same("on, dark, and in the address", [await t.js(`[$("tv").hidden, getComputedStyle($("tv")).backgroundColor, $("main").inert]`), await url()], [[false, "rgb(0, 0, 0)", true], "?mode=practice&quiet=&tv=dark"]);
    await t.js(`window.was = tvView; window.made = (n, more) => { tvView = () => { const v = was(), k = v.rows; v.rows = Array.from({length: n}, (_, i) => ({...k[i % k.length], p: {...k[i % k.length].p, key: "k" + i, seat: i, name: i ? "Pilot " + i : "Fredrik Lindström-Karlsson"}, last: 98760 + more, best: 98760 + more, avg: 98760 + more, pos: i + 1})); return v; }; drawTv(); }`);
    const sizes = async what => { for (const [w, h] of [[1920, 1080], [1280, 720], [1280, 960], [2560, 1080]]) { await t.phone(w, h); for (const [n, more] of [[1, 0], [4, 0], [8, 0], [8, 30000]]) { await t.js(`made(${n}, ${more})`); same(`${what}, ${w}x${h}, ${n} pilots, ${98760 + more} ms`, await bad(), []); } } await t.phone(1920, 1080); await t.js("tvView = was; drawTv()"); };
    await sizes("practice"); await t.js(`document.querySelector("[data-tv=light]").click()`); same("light", [await t.js(`getComputedStyle($("tv")).backgroundColor`), await url()], ["rgb(255, 255, 255)", "?mode=practice&quiet=&tv=light"]);
    const key = await t.js("practiceView().rows[0].p.key"); await t.js(`document.querySelector(".tvrow").click()`); same("one pilot", [await t.js(`document.querySelectorAll(".tvone li").length > 2`), await bad()], [true, []]);
    await t.js("window.old = 1; setTimeout(() => location.reload(), 0)"); await until("the same after a reload", () => t.js(`!window.old && tv === "light" && tvOne === ${JSON.stringify(key)} && !!document.querySelector(".tvone li")`).catch(() => false)); await t.js(`document.querySelector(".tvone").click()`); same("everyone again", await url(), "?mode=practice&quiet=&tv=light");
    await t.js(`window.glowed = null; new MutationObserver(all => { for (const x of all) if (x.target.classList.contains("tvhit")) glowed = x.target; }).observe($("tv"), {subtree: true, attributeFilter: ["class"]})`); await until("a row lights up at a pass", () => t.js("!!glowed"), 40000);
    // The light is over: a row that then moves must not light up again.
    same("once", await t.js(`["hit", "tvhit"].map(k => { const e = document.createElement("i"); e.className = k; $("tv").append(e); e.dispatchEvent(new AnimationEvent("animationend", {animationName: k, bubbles: true})); const left = e.className; e.remove(); return left; })`), ["", ""]);
    await fetch(`${at}/mock/link?up=0`, {method: "POST"}); await until("a warning is seen", () => t.js(`/^No timer connected/.test(document.querySelector(".tvwarn").textContent)`), 40000); same("and fits", await bad(), []); await fetch(`${at}/mock/link?up=1`, {method: "POST"}); await until("the link again", () => t.js(`online() && !document.querySelector(".tvwarn").textContent`), 30000);
    await fetch(`${at}/api/cmd`, {method: "POST", body: "cmd=start&delay=0"}); await until("the race comes by itself", () => t.js(`mode === "practice" && !!document.querySelector("#tv.race") && /^Round 1/.test(document.querySelector(".tvtop h1").textContent)`), 20000);
    await t.js(`window.was = tvView; window.made = (n, more) => { tvView = () => { const v = was(), k = v.rows; v.rows = Array.from({length: n}, (_, i) => ({...k[i % k.length], p: {...k[i % k.length].p, key: "k" + i, seat: i, name: "Pilot " + i}, n: 10, last: 98760 + more, best: 98760 + more, avg: 98760 + more, gap: i ? "+123.45" : "Winner", pos: i + 1})); v.race = {...v.race, laps: 10}; return v; }; drawTv(); }`); await sizes("a race");
    await t.js(`dispatchEvent(new KeyboardEvent("keydown", {key: "Escape"}))`); same("back on the page", [await t.js(`[$("tv").hidden, $("main").inert, tv]`), await url()], [[true, false, null], "?mode=practice&quiet="]); same("no fault", t.errors, []);
  },
  async "a phone 360 px wide: what a lost command says over the list makes nothing wider than the window"() {
    const t = await open("narrow", {mock: serve("--gate")}); await until("the laps", () => t.js("practiceView().total > 0")); await t.phone(360, 800);
    await t.js(`notSaved.seat = {at: performance.now(), text: "The timer did not confirm channel 1."}; tickPractice()`); same("said", await t.js(`/did not confirm/.test($("p-off").textContent)`), true); same("as wide as the window", await t.js("[innerWidth, document.documentElement.scrollWidth]"), [360, 360]);
    same("the choice under it", await t.js(`(() => { const a = $("p-off").getBoundingClientRect(), b = $("rankseg").getBoundingClientRect(); return [b.top >= a.bottom, b.right <= 360, b.width > 300]; })()`), [true, true, true]);
    // Start stays over the tab bar, but not in a window so low that it would cover the pilots.
    const r = await open("low", {mock: serve(), path: "?mode=race&quiet"}); await until("Start", () => r.js(`!!document.querySelector(".race .main.go")`)); const at = () => r.js(`getComputedStyle(document.querySelector(".race .main.go")).position`); await r.phone(360, 800); same("over the bar", await at(), "fixed"); await r.phone(600, 450); same("in its place", await at(), "static");
  },
  async "nothing is ready, and nothing starts, while the receiver stands still or the timer has no link"() {
    const own = serve(), gate = serve("--gate"), post = (i, q) => fetch(`http://127.0.0.1:${MOCK + i}/mock/${q}`, {method: "POST"}), t = await open("stopped", {mock: own, path: "?mode=practice&quiet"}), g = await open("nolink", {mock: gate, path: "?mode=practice&quiet"});
    const signal = x => x.js(`[$("sigsum").textContent, [...document.querySelectorAll("[data-k=pill]")].filter(e => e.textContent).length]`), show = (x, v) => x.js(`document.querySelector("[data-nav=${v}]").click()`), start = () => t.js(`[$("p-sessbtn").disabled, $("p-dot").hidden || $("p-dot").classList.contains("still")]`);
    same("at work", await start(), [false, false]); await post(own, "scan?state=RADIO%20FAULT"); await until("it stopped", () => t.js("receiverDown()")); await until("no session", async () => (await start()).every(Boolean));
    await show(t, "signal"); await until("Stopped", async () => JSON.stringify(await signal(t)) === '["Stopped",0]'); await post(own, "scan?state="); await until("ready again", async () => /ready/i.test((await signal(t))[0])); await show(t, "practice");
    await post(own, "safe?on=1"); await until("safe mode", () => t.js("safeMode()")); await until("no session in safe mode", async () => (await start()).every(Boolean));
    await show(g, "signal"); await until("ready", async () => /ready/i.test((await signal(g))[0])); await post(gate, "link?up=0"); await until("No link", async () => JSON.stringify(await signal(g)) === '["No link",0]', 20000);
    await show(g, "practice"); await until("nor a search", () => g.js(`document.querySelector("[data-hunt=start]")?.disabled === true`)); await g.js(`location.hash = "#settings"; 0`); await until("Settings", () => g.js("view === 'settings'")); await g.js("prefs.expert = true; savePrefs(); renderSettings(); openPage('detect')"); await until("nor another detection", () => g.js(`[...document.querySelectorAll("[data-detmode]")].map(e => e.disabled).join() === "true,true,true"`));
    await post(gate, "link?up=1"); await until("again", () => g.js(`[...document.querySelectorAll("[data-detmode]")].map(e => e.disabled).join() === "false,false,false"`), 20000); same("no fault", [...t.errors, ...g.errors], []);
  },
  async "a pair that is damaged: every view says that the timer cannot be read, and none that it waits"() {
    const i = serve("--gate"), post = q => fetch(`http://127.0.0.1:${MOCK + i}/mock/${q}`, {method: "POST"}); const t = await open("damaged", {mock: i, path: "?mode=practice&quiet"}); await post("pair?scene=damaged"); await reloaded(t); await sleep(500);
    await until("read", () => t.js(`ties?.state === "damaged"`)); const text = () => t.js(`[$("main"), $("live")].map(e => e.innerText).join(" ")`), waits = /Reading|Waiting|Connecting/;
    for (const v of ["practice", "race", "signal"]) { await t.js(`document.querySelector("[data-nav=${v}]").click()`); await until(`${v} says so`, async () => /cannot be read/i.test(await text())); same(v, (await text()).match(waits)?.[0], undefined); }
    await t.js(`location.hash = "settings"`); await until("Settings", () => t.js(`!!$("mytimers")`)); await t.js(`openPage("link")`); await sleep(300); same("no battery to wait for", [await t.js(`$("s-battery").offsetParent === null`), (await text()).match(waits)?.[0]], [true, undefined]);
  },
  async "simulator: Start in Settings asks there, and Start in the panel asks in the panel"() {
    const {t} = await simmed("simask", "controller=1", "?mode=practice"), at = () => t.js(`[!!document.querySelector("#s-sim .simq"), !!document.querySelector("#simsec .simq")]`), press = q => t.js(`document.querySelector(${JSON.stringify(q)}).click()`);
    await t.js("flownJust = () => true; 0").catch(() => 0); await until("laps", () => t.js("practiceView().total > 0")); await t.js(`location.hash = "settings"`); await until("Settings", () => t.js(`!!$("s-sim")`)); await t.js(`openPage("sim")`); await until("its button", () => t.js(`!!document.querySelector("#s-sim [data-sim=turn]")`));
    await press("#s-sim [data-sim=turn]"); await until("the question where it was pressed", async () => JSON.stringify(await at()) === "[true,false]"); same("Start has the focus", await t.js(`document.activeElement.matches("#s-sim [data-sim=sure]")`), true); await press("#s-sim [data-sim=no]"); same("gone", await at(), [false, false]);
    await press("#s-sim [data-sim=turn]"); await until("again", async () => (await at())[0]); await t.js(`document.querySelector("[data-nav=practice]").click()`); await until("not asked any more", () => t.js("!simAsk"));
    await press("#live"); await press("#simsec [data-sim=turn]"); await until("in the panel", async () => JSON.stringify(await at()) === "[false,true]");
  },
  async "heats: a pilot who was picked up is put back with Cancel"() {
    const t = await open("putback", {mock: serve(), path: "?mode=race&quiet"}); await t.js(`${HEATS(["Ann", "Bo", "Cy", "Di"], [0, 1])} renderTiming()`); const was = await t.js("JSON.stringify(prefs.heats)");
    await t.js(`document.querySelector("[data-spot]:not(.free)").click()`); await until("picked up", () => t.js("!!moving")); await t.js(`document.querySelector("[data-act=stay]").click()`); same("as before", await t.js("[moving, JSON.stringify(prefs.heats), !!document.querySelector('[data-spot].free')]"), [null, was, false]);
  },
  async "pairing: Cancel stands beside Blink at every step until the colours, and calls it off"() {
    const {t, pair, set, said, press} = await tied("cancel"), no = () => t.js(`(() => { const g = document.querySelector("#pair .ghost"); g.getAnimations().forEach(a => a.finish()); return [g.textContent, g.dataset.tie, getComputedStyle(g).visibility, g.disabled]; })()`), CANCEL = ["Cancel", "shut", "visible", false];
    await set("find_s=2"); await press("first"); await until("while it looks", async () => JSON.stringify(await no()) === JSON.stringify(CANCEL)); await said("Is this your timer?"); same("before Blink", await no(), CANCEL); await set("fail=exchanging&why=the+timer+did+not+answer"); await press("blink"); same("while it asks", await no(), CANCEL);
    await until("why", () => t.js(`/did not answer/.test(document.querySelector("#pair .mid").textContent)`), 20000); same("after a fault", await no(), CANCEL); await press("blink"); await until("asked again", async () => (await pair()).step === "exchanging"); await press("shut"); same("closed", await t.js(`!!$("pair")`), false); await until("and called off", async () => (await pair()).step === "idle");
  },
  async "pairing: the first timer, from the search to its owner's name, and the way out"() {
    const {t, pair, said, press, owner, named, skip} = await tied("first"); same("nothing asked of the dongle", (await pair()).mock, []); same("its battery's level", await t.js(`$("bstat").querySelector(".gg text").textContent === String(power().bat_pct)`), true); same("no owner yet", /No owner/.test(await t.js(`$("mytimers").textContent`)), true);
    // It turns once, for 1.6 s, and a slow computer draws two pictures of that: so the page notes it, as a look now and then may miss it.
    await t.js(`{ window.TURNED = []; new MutationObserver(() => { if ($("pair")?.querySelector(".tim.real.turning > canvas.gl")) TURNED.push($("pair").querySelector(".off img").naturalWidth > 600); }).observe(document.body, {subtree: true, childList: true, attributes: true, attributeFilter: ["class"]}); }`);
    // The page waits half a second for the pictures and then draws the timer itself, which does not turn: here they have come first.
    await t.js("askLooks()"); same("the pictures", await t.js("!!looks"), true); const none = await noWebgl(t); if (none) console.log(`      no WebGL in this browser (${none}): the timer does not turn, only its picture at rest is tested`);
    await press("first"); if (!none) { await until("it comes", () => t.js("TURNED.length > 0")); same("the timer's own picture, which turns", await t.js("TURNED[0]"), true); }
    await said("Is this your timer?"); await until("it stands", () => t.js(`!$("pair").querySelector("canvas.gl")`));
    const mark = () => t.js(`(() => { const c = $("pair").querySelector(".off canvas"), w = c.getBoundingClientRect().width * devicePixelRatio; return [Math.abs(c.width - w) < 2, c.getContext("2d").getImageData(0, 0, c.width, c.height).data.some(v => v > 60), Math.round(w)]; })()`);
    const at = await mark(); same("the logo is drawn for the screen's own pixels", at.slice(0, 2), [true, !none]);
    await t.js(`$("pair").querySelector(".tim").style.width = "150px"`); await until("again at another size", async () => { const m = await mark(); return m[2] < at[2] && m[0] && m[1] === !none; }); await t.js(`$("pair").querySelector(".tim").style.width = ""`); await press("blink"); await said("Same on the timer?"); same("the timer's colours, in its order", (await t.js(`[...document.querySelectorAll("#pair .keys span")].map(e => e.textContent)`)).map(x => x.toLowerCase()), (await pair()).row);
    // Left: neither end goes on with it.
    await t.js(`document.querySelector("[data-nav=signal]").click()`); await until("called off", async () => (await pair()).step === "idle"); same("gone", await t.js(`!!$("pair")`), false);
    await t.js(`location.hash = "settings"`); await until("the card", () => t.js(`!!document.querySelector("[data-tie=first]")`)); await press("first"); await said("Is this your timer?"); await press("blink"); await said("Same on the timer?");
    await t.js(`window.SEEN = []; setInterval(() => { const o = $("pair"), white = o?.querySelector(".mine.on"); if (white) SEEN.push(o.querySelectorAll(".pnow").length); }, 20)`); await press("add"); await until("yours", () => t.js(`!!$("pairown")`)); same("no fault on the way", t.errors, []);
    same("no colour left as the light turns white", await t.js("SEEN.some(n => n)"), false); same("not without a name", await t.js(`$("pairown").querySelector(".go").disabled`), true);
    await owner('Åsa "Å" & co, the owner of it'); same("the timer after its owner", await named(), "Åsa 'Å' + co, the owne's timer"); await said("Lap times in your goggles");
    same("what a name may be: 24 bytes", [(await pair()).owner, Buffer.byteLength((await pair()).owner)], ["Åsa 'Å' + co, the owne", 24]); same("a pilot too", await t.js("people().map(p => p.name)"), ["Åsa 'Å' + co, the owne"]);
    await skip(); await until("said there", () => t.js(`/Owner/.test($("mytimers").textContent) && !!document.querySelector("#mytimers [data-tie=edit][data-id=owner]")`));
    // A search is asked for again when no answer came before it ended, as on a computer with much to do.
    same("all that was sent", (await pair()).mock.map(x => x.do).filter((x, i, all) => x !== "find" || all[i - 1] !== "find"), ["find", "blink", "cancel", "find", "blink", "add", "owner"]);
  },
  async "pairing: every step's field and buttons can be reached, on a wide window and on phones"() {
    const {t, said, press, owner, named} = await tied("reach");
    // What cannot be pressed or typed in where it stands: the page of a step does not scroll.
    const lost = () => t.js(`[...(document.querySelector("#pair .plate") || $("pair")).querySelectorAll("button, input")].filter(e => e.checkVisibility({visibilityProperty: true}) && e.offsetWidth).filter(e => { if (e.closest(".crew")) e.scrollIntoView({block: "nearest", inline: "nearest"}); const r = e.getBoundingClientRect(), hit = document.elementFromPoint(r.x + r.width / 2, r.y + r.height / 2); return r.height < 36 || !hit || !e.contains(hit); }).map(e => (e.textContent || e.placeholder) + " " + JSON.stringify(e.getBoundingClientRect()))`);
    const sizes = async what => { for (const [w, h] of [[390, 844], [320, 568], [844, 390], [1300, 900]]) { await t.phone(w, h); await t.js(`document.querySelectorAll("#pair *").forEach(e => e.getAnimations().forEach(a => a.effect.getTiming().iterations === 1 && a.finish()))`); same(`${what}, ${w} x ${h}`, await lost(), []); } };
    await press("first"); await said("Is this your timer?"); await sizes("is it this one"); await press("blink"); await said("Same on the timer?"); await sizes("the colours"); await t.js(`for (const n of ["Bruno", "Erik", "Tim", "Anna Karin", "Leo", "Sara", "Jonas", "A name as long as it can be"]) addPerson(n)`); await press("add"); await until("yours", () => t.js(`!!$("pairown")`)); await sleep(1500); await sizes("the owner, of eight pilots");
    await t.js(`document.querySelector("[data-tie=ownnew]").click()`); await sizes("the owner, a new name"); await owner("Bruno"); await until("its name", () => t.js(`!!$("pairname")`)); await sizes("the timer's name"); await named(); await said("Lap times in your goggles"); await sleep(1200); await sizes("the goggles");
    await t.js(`sayPhrase($("pairgog"), "The dongle did not answer. Try again.")`); await sizes("the goggles, with a reason");
    const step = async (what, code) => { await t.js(`${code}; 0`); await sleep(300); await sizes(what); }; await step("a phrase saved", "phraseSaved(people()[0].id)"); await step("who flies, of eight", `$("pair").step = "who"; pairForm(crewForm())`); await step("the voice", `{ const N = nameVoice; window.V = {state: "none", got: 0, size: 114e6, why: "", again: true}; nameVoice = () => V; $("pair").step = "voice"; SETUP_SHOW.voice(); }`);
    for (const x of ["fetching", "failed", "here"]) await step(`the voice, ${x}`, `V.state = "${x}"; V.why = "There is no room for it in this browser"; setupVoice()`);
    await step("whose drone, of eight", `$("pair").step = "channel"; prefs.seated = Array(8).fill(""); setupHear(); setTimeout(() => {}, 0)`); same("no fault on the way", t.errors, []);
  },
  async "pairing: the page's colours are in step with the timer's, also when its answers take time"() {
    const {t, set, pair, said, press, lose} = await tied("step", "new", "row_s=60");
    await t.js(`window.SHOWN = []; { let was = -1, last = 0, first = 0; (function look() { const i = [...document.querySelectorAll("#pair .keys span")].findIndex(k => k.classList.contains("pnow")); if (i !== was) SHOWN.push([was = i, Date.now(), first]); first = last; last = Date.now(); requestAnimationFrame(look); })(); }`);
    // How far each thing the page shows is from when the timer shows it: 500 ms dark, then 750 lit and 250 dark for each of four, and dark for the rest
    // of 5 s. A frame that comes late, as on a busy computer, is not the page's doing: what it shows can be from any time since the one before it.
    const timer = ms => { const at = ms - 500, t = at % 5000; return at >= 0 && t < 4000 && t % 1000 < 750 ? Math.floor(t / 1000) : -1; };
    const off = async () => { const all = []; for (let n = 0; n < 9; n++) { const a = Date.now(), {row_ms: ms} = await pair(), b = Date.now(); all.push([b - a, (a + b) / 2 - ms]); } const [, from] = all.sort((x, y) => x[0] - y[0])[0];
      return (await t.js("SHOWN")).slice(1).map(([i, to, since]) => { for (let by = 0; ; by++) for (let ms = since - from - by; ms <= to - from + by; ms += by ? 2 * by + to - since : 1) if (timer(ms) === i) return by; }); }, turned = () => until("a turn and a half", () => t.js("SHOWN.length > 9"), 20000);
    await press("first"); await said("Is this your timer?"); await press("blink"); await said("Same on the timer?"); await turned(); let far = await off(); console.log(`      off by ${far.join(", ")} ms`); same("within 50 ms", far.filter(x => Math.abs(x) > 50), []);
    await press("no"); lose(120); await press("seek"); await said("Is this your timer?"); await press("blink"); await t.js("SHOWN.length = 0"); await said("Same on the timer?"); await turned(); far = await off(); console.log(`      with 120 ms each way: ${far.join(", ")} ms`); same("no further off than an answer is under way", far.filter(x => Math.abs(x) > 120), []);
    await press("no"); lose(); await set("old_row=1"); await press("seek"); await said("Is this your timer?"); await press("blink"); await said("Same on the timer?"); await until("firmware that does not say when it began: each in its order", async () => /0,1,2,3/.test((await t.js("SHOWN")).map(x => x[0]).filter(i => i >= 0).join())); same("no fault on the way", t.errors, []);
  },
  async "pairing: a dongle that is away for a while at any step is waited for, and the page goes on by itself"() {
    const {t, set, pair, said, press, lose, goggles, owner, named, skip} = await tied("away", "new", "row_s=60"), away = () => t.js(`!!document.querySelector("#pair .paway")`), asked = async x => (await pair()).mock.filter(f => f.do === x).length;
    // how: what the dongle does meanwhile. It is said, and not once it is back.
    const gone = async (what, how, act, meanwhile) => { lose(how); await act?.(); await until(`${what}: said`, away); await meanwhile?.(); await sleep(500); lose(); };
    await gone("the search", "refused", () => press("first")); await said("Is this your timer?"); same("said no more", await away(), false);
    await gone("the blink", "deaf", () => press("blink")); await said("Same on the timer?"); same("the row it had made, not another", await asked("blink"), 1);
    const row = (await pair()).row_ms; await gone("the colours", "silent"); await until("back", async () => !await away()); same("the same row goes on", (await pair()).row_ms > row && await t.js(`document.querySelectorAll("#pair .keys").length`), 1);
    await gone("a start while the colours are shown", "refused", null, () => set("restart=1")); await until("blinks again", async () => await asked("blink") === 2); await said("Same on the timer?");
    await gone("the yes", "deaf", () => press("add")); await until("yours", () => t.js(`!!$("pairown")`)); same("added once", await asked("add"), 1);
    await gone("the owner", "silent", () => owner("Bruno"), async () => same("and a way out", await t.js(`!!document.querySelector("#pair .paway [data-tie=land]")`), true)); await until("on to the timer's name", () => t.js(`!!$("pairname")`)); same("told once", await asked("owner"), 1);
    await gone("the timer's name", "deaf", () => named("Devboard")); await said("Lap times in your goggles"); same("it has both", [(await pair()).owner, (await pair()).timers[0].name, await asked("name")], ["Bruno", "Devboard", 1]);
    await gone("the phrase", "deaf", () => t.js(`{ const i = $("pairgog").querySelector("input"); i.value = "a phrase"; i.dispatchEvent(new Event("input", {bubbles: true})); $("pairgog").requestSubmit(); }`)); await said("Saved for Bruno"); await skip(); same("given once", (await goggles()).mock.asked.filter(x => /uid/.test(JSON.stringify(x))).length, 1); same("one pilot", await t.js("prefs.profiles.length"), 1); same("no fault on the way", t.errors, []);
  },
  async "pairing: Skip gets out of the goggles step while the dongle is away, and a dongle with a phrase is not asked for one"() {
    const {t, set, said, press, lose, goggles, owner, named, added, skip} = await tied("skip"), claim = async () => { await press("first"); await added(); await owner("Bruno"); await named(); };
    await claim(); await said("Lap times in your goggles");
    await until("the goggles are drawn", () => t.js(`!!document.querySelector(".goggle") && !document.querySelector(".goggle").getAnimations({subtree: true}).length`)); same("and stay whole", await t.js(`[...document.querySelectorAll(".goggle path")].map(e => { const s = getComputedStyle(e); return s.strokeDasharray + s.opacity; })`), Array(6).fill("none1")); same("no text in them", await t.js(`document.querySelector("#pair .pic").textContent`), "");
    lose("silent"); await t.js(`{ const i = $("pairgog").querySelector("input"); i.value = "a phrase"; i.dispatchEvent(new Event("input", {bubbles: true})); $("pairgog").requestSubmit(); }`); await until("said", () => t.js(`!!document.querySelector("#pair .paway")`));
    await skip(); await until("out", () => t.js(`/Bruno/.test($("mytimers").textContent)`), 4000); lose(); await sleep(1000); same("nothing saved behind it", (await goggles()).pilots, []);
    await fetch(`http://127.0.0.1:${(await t.js("location.port")) - PORT + MOCK}/api/goggles`, {method: "POST", body: "pilot=other-1&uid=1,2,3,4,5,6"}); await t.js("gog = null"); await set("scene=new"); await until("no owner", () => t.js(`/No owner/.test($("mytimers").textContent)`)); await claim(); await until("straight to Settings", () => t.js(`!$("pair") && ties.owner === "Bruno"`)); same("no fault on the way", t.errors, []);
  },
  async "pairing: whose the first timer is, a pilot there is or a club, and what each timer is called"() {
    const {t, set, pair, press, owner, named, added} = await tied("whose"), pilots = () => t.js("prefs.profiles.map(p => p.name)"), names = () => t.js("ties.timers.map(t => tieName(t))"), out = () => until("in Settings", () => t.js(`!$("pair")`));
    await fetch(`http://127.0.0.1:${(await t.js("location.port")) - PORT + MOCK}/api/goggles`, {method: "POST", body: "pilot=other-1&uid=1,2,3,4,5,6"}); await t.js(`addPerson("Erik"); addPerson("Bruno"); askGog()`); await press("first"); await added(); await until("the pilots there are", () => t.js(`!!$("pairown")`)); same("as buttons", await t.js(`[...document.querySelectorAll("#pairown .own button")].map(e => e.textContent)`), ["Erik", "Bruno", "New name"]);
    await t.js(`[...document.querySelectorAll("#pairown [data-tie=own]")].find(e => e.textContent === "Bruno").click()`); same("called after them", await named(), "Bruno's timer"); await out(); same("nobody new", [await pilots(), (await pair()).owner, (await pair()).timers[0].name], [["Erik", "Bruno"], "Bruno", ""]);
    // The next one: no question about the owner.
    await set("scene=fresh"); await until("one", () => t.js(`ties.timers.length === 1 && ties.owner === "Bruno"`)); await press("search"); await press("blink", "0C0C0C0C"); await until("its colours", () => t.js(`document.querySelector("#pair .say h1")?.textContent === "Same on the timer?"`)); await press("add"); same("the second", await named(), "Bruno's timer 2"); await out(); same("both", await names(), ["Bruno's timer", "Bruno's timer 2"]);
    // A club's: an owner, and no pilot.
    await set("scene=new"); await until("nobody's", () => t.js(`!ties.owner && !ties.timers.length`)); await press("first"); await added(); await owner("Kista FPV", true); same("called after the club", await named("Devboard"), "Kista FPV's timer"); await out(); same("no pilot of it", [await pilots(), (await pair()).owner, await names()], [["Erik", "Bruno"], "Kista FPV", ["Devboard"]]); same("no fault on the way", t.errors, []);
  },
  async "pairing: a second timer leaves the laps with the one that counts, and takes them only from one without a link"() {
    const {t, set, pair, said, press, named} = await tied("second", "one"), at = `http://127.0.0.1:${(await t.js("location.port")) - PORT + MOCK}`, line = id => t.js(`[...document.querySelectorAll('.mt:has([data-id="${id}"]) :is(small, .lk)')].map(e => e.textContent).join()`), next = "0C0C0C0C", start = "1A2B3C4D";
    const boot = await t.js("boot()"), add = async () => { await press("search"); await press("blink", next); await said("Same on the timer?"); await press("add"); }; await add(); same("on to its name", await named("Back field"), "Bruno's timer 2"); await until("in Settings", () => t.js(`!$("pair")`));
    same("the first one counts", [(await pair()).id, (await pair()).timers.map(x => [x.name, x.use]), await t.js("[inUse().id, boot(), online()]")], [start, [["", true], ["Back field", false]], [start, boot, true]]); same("both have a line", await line(start), "Counts laps,Connected"); await until("connected", async () => await line(next) === "Not used yet,Connected");
    // The one that counts is off: the new one takes over.
    await set("scene=one"); await until("one again", () => t.js("ties.timers.length === 1 && online()")); await fetch(`${at}/mock/link?up=0`, {method: "POST"}); await until("no link", () => t.js("!online()")); await add(); await named(); await until("the new one counts", async () => (await pair()).id === next && t.js(`inUse().id === "${next}"`)); same("no fault on the way", t.errors, []);
  },
  async "pairing: another owner afterwards, and the pilot who was made by mistake"() {
    const {t, pair, press, goggles} = await tied("mistake", "one"), at = `http://127.0.0.1:${(await t.js("location.port")) - PORT + MOCK}`, tell = (x, body) => fetch(`${at}/api/${x}`, {method: "POST", body}), pilots = () => t.js("people().map(p => p.name)"), says = x => until(x, () => t.js(`$("mytimers").textContent.includes(${JSON.stringify(x)})`));
    // As it is for somebody who typed the timer's name: owner BrunoDev, a pilot of that name with the goggles, and a timer without a name.
    await tell("pair", "do=owner&name=BrunoDev"); const [dev, me] = await t.js(`(() => { const a = addPerson("BrunoDev").id, b = addPerson("Bruno").id; return [a, b]; })()`); await tell("goggles", `pilot=${dev}&uid=1,2,3,4,5,6`); await until("the page knows", () => t.js(`askGog().then(() => gog.pilots.includes(${JSON.stringify(dev)}))`)); await says("BrunoDev's timer");
    const change = async who => { await t.js(`document.querySelector("[data-tie=edit][data-id=owner]").click()`); await t.js(`[...document.querySelectorAll("#mytimers [data-tie=own]")].find(e => e.textContent === ${JSON.stringify(who)}).click()`); };
    await change("Bruno"); await says("Remove the pilot BrunoDev too?"); same("its goggles go along", await t.js(`/Their goggles become Bruno's/.test($("mytimers").textContent)`), true); same("the timer follows", [(await pair()).owner, await t.js("tieName(inUse())")], ["Bruno", "Bruno's timer"]); await press("unsure"); await sleep(300); same("kept", [await pilots(), (await goggles()).pilots], [["BrunoDev", "Bruno"], [dev]]);
    await change("BrunoDev"); await says("Remove the pilot Bruno too?"); await change("Bruno"); await says("Remove the pilot BrunoDev too?"); await press("yes"); await until("moved", async () => (await goggles()).pilots[0] === me); await until("gone", async () => (await pilots()).join() === "Bruno"); same("asked no more", await t.js(`/Remove the pilot/.test($("mytimers").textContent)`), false);
    // Both have goggles: the other one's go, and a club has nobody's.
    await t.js(`addPerson("Erik")`); const erik = await t.js(`pilotNamed("Erik").id`); await tell("goggles", `pilot=${erik}&uid=6,5,4,3,2,1`); await until("the page knows", () => t.js(`askGog().then(() => gog.pilots.includes(${JSON.stringify(erik)}))`)); await change("Erik"); await says("Their goggles are removed too."); await press("yes"); await until("one left", async () => (await goggles()).pilots.join() === erik); same("theirs as they were", (await goggles()).mock.given[erik], "6,5,4,3,2,1"); await until("one pilot", async () => (await pilots()).join() === "Erik");
    await t.js(`document.querySelector("[data-tie=edit][data-id=owner]").click(); document.querySelector("[data-tie=kind][data-id=club]").click(); $("ownform").querySelector("input").value = "Kista FPV"; $("ownform").requestSubmit()`); await says("Remove the pilot Erik too?"); await press("unsure"); same("a club is no pilot", [await pilots(), (await pair()).owner], [["Erik"], "Kista FPV"]); same("no fault on the way", t.errors, []);
  },
  async "pairing: what goes wrong is said, and an unsure pair is not dropped without a question"() {
    const {t, pair, set, said, press} = await tied("wrong"), text = () => t.js(`document.querySelector("#pair .mid").textContent`); await set("fail=exchanging&why=the+timer+does+not+answer");
    await press("first"); await said("Is this your timer?"); await press("blink"); await until("why", async () => /The timer does not answer/.test(await text())); await set("row_s=2"); await press("blink"); await said("Same on the timer?");
    await until("the time ran out", async () => /The time to compare the colours is over/.test(await text())); same("and no light", await t.js(`document.querySelector("#pair .stage").className`), "stage"); await set("row_s=20&fail=adding&why=the+timer+did+not+confirm+it");
    await press("blink"); await said("Same on the timer?"); await press("add"); await said("The timer did not say yes"); same("kept meanwhile", (await pair()).pending, "1A2B3C4D"); await t.js("closePair()");
    await until("said in Settings", () => t.js(`/may have been added/.test($("mytimers").textContent)`)); await press("giveup"); await sleep(300); same("asked first", (await pair()).pending, "1A2B3C4D"); await press("unsure"); await press("again"); await until("added", async () => (await pair()).state === "paired");
    await set("scene=none&find_s=1"); await until("empty", () => t.js(`/No owner/.test($("mytimers").textContent) && online()`)); await press("first"); await said("No timer found"); same("a timer from before pairing", /probably needs new firmware/.test(await text()), true);
  },
  async "pairing: in a browser without WebGL the timer's picture stands still, without its logo, and it is paired as ever"() {
    const {t, said, press} = await tied("nowebgl"); await t.js(`{ const real = HTMLCanvasElement.prototype.getContext; window.ASKED = 0; HTMLCanvasElement.prototype.getContext = function (kind, ...x) { return /webgl/.test(kind) ? (ASKED++, null) : real.call(this, kind, ...x); };
      window.TURNED = 0; new MutationObserver(() => { TURNED += !!document.querySelector(".turning"); }).observe(document.body, {subtree: true, childList: true, attributes: true, attributeFilter: ["class"]}); }`);
    await t.js("askLooks()"); await press("first"); await said("Is this your timer?");
    same("its own picture, which has not turned, and nothing left of the try", await t.js(`(() => { const e = $("pair").querySelector(".tim"), i = e.querySelector(".off img"); return [ASKED > 0, TURNED, e.className, i.naturalWidth > 600 && i.checkVisibility({visibilityProperty: true}), e.querySelectorAll("canvas.gl").length]; })()`), [true, 0, "tim real", true, 0]);
    await press("blink"); await said("Same on the timer?"); await press("add"); await until("added", () => t.js(`!!document.querySelector("#pair .plate .tim.real")`)); await sleep(500); same("no turn there either, and no fault in the page", [await t.js("TURNED"), t.errors], [0, []]);
  },
  async "pairing: without the timer's picture there is a drawing of it"() {
    const {t, set, said, press} = await tied("drawn", "new", "picture=0"), kinds = () => t.js(`[...document.querySelectorAll("#pair .tim")].map(e => e.className + (e.querySelector(".tdraw") ? " drawn" : ""))`);
    await until("it did not come", () => t.js("looksAsked === false")); await press("first"); await said("Is this your timer?"); same("drawn", await kinds(), ["tim drawn"]);
    await set("picture=1"); await press("blink"); await said("Same on the timer?"); await until("its light", () => t.js(`getComputedStyle(document.querySelector("#pair .lit")).opacity > .5`));
    await t.js("closePair()"); await until("called off", () => t.js(`!tieBusy() && !!document.querySelector("[data-tie=first]")`)); await press("first"); await said("Is this your timer?");
    for (let k = 0; k < 5 && (await kinds())[0] !== "tim real"; k++) { await t.js("closePair()"); await until("called off again", () => t.js(`!tieBusy() && !!document.querySelector("[data-tie=first]")`)); await press("first"); await said("Is this your timer?"); }   // it waits half a second for the picture: a busy computer can need more
    same("asked for again the next time", await kinds(), ["tim real"]);
  },
  async "pairing: a timer with older firmware near by, and commands while the radio is used"() {
    const {t, pair, set, said, press} = await tied("older", "one", "older=1&find_s=2"), text = () => t.js(`$("mytimers").textContent`), out = () => until("over", async () => (await pair()).step === "idle" && t.js("!tieBusy()"));
    await press("search"); await until("it searches", async () => (await pair()).step === "finding"); same("not said before it is known", /needs new firmware/.test(await text()), false); same("no command meanwhile", await t.js(`api("/api/cmd", "cmd=power&x=1").then(() => "", e => e.message)`), "a timer is being paired");
    await out(); await until("the way to it", async () => /may be an older timer near.*Bruno's timer can wait while you update it/.test(await text())); await press("home");
    await set("scene=none&find_s=1"); await until("no timer", () => t.js(`!!document.querySelector("[data-tie=first]:not(:disabled)")`)); await press("first"); await said("No timer found"); same("sure of it now", /There may be an older timer near. It needs new firmware first/.test(await t.js(`document.querySelector("#pair .mid").textContent`)), true); await t.js("closePair()");
    // After a start with another timer in use the dongle does not ask the added one by itself: the card stands, and Add again asks.
    await set("scene=pending&older=0"); await until("the card", async () => /may have been added/.test(await text())); same("idle", (await pair()).step, "idle"); await press("again"); await until("added", async () => (await pair()).pending === null && (await pair()).timers.length === 2);
    await set("scene=one&fail=adding&why=the+pair+could+not+be+stored&find_s=1"); await press("search"); await press("blink", "0C0C0C0C"); await said("Same on the timer?"); await press("add"); await said("The timer did not say yes"); same("why it was not stored", /The pair could not be stored/.test(await t.js(`document.querySelector("#pair .mid").textContent`)), true); await t.js("closePair()"); await until("the same card", async () => /may have been added/.test(await text()));
  },
  async "pairing: the timer in use waits while an older one is updated, and that one is then paired"() {
    const {t, pair, set, station, said, press} = await tied("aside", "none", "find_s=1", true), text = () => t.js(`$("mytimers").textContent`), alert = () => t.js(`alerts().map(x => x.id).filter(x => /aside|link|modem/.test(x)).join()`);
    await station("version=9.0.0&id=" + GATE); await set("scene=one&older=1"); await until("the one in use", async () => /In use|Owner/.test(await text())); await t.js("window.sent = []; { const real = api; api = (p, ...a) => { if (a[0]) sent.push(p + ' ' + a[0]); return real(p, ...a); }; }");
    // No answer: it looks, says who waits, and does not call the timer lost.
    await press("search"); await until("found", () => t.js(`!!document.querySelector("[data-tie=aside]:not(:disabled)")`)); await t.js("{ const real = api; let go; window.held = new Promise(r => go = r); window.go = () => { go(); api = real; }; api = async (p, ...a) => { const r = await real(p, ...a); if (p.startsWith('/api/state')) await held; return r; }; } 0");
    await press("aside"); await set("older=0"); await until("it looks", async () => /Looking for the older timer/.test(await text())); same("the status too, before the next answer about the timer", await t.js(`document.querySelector("[data-si=link]").textContent`), "Looking"); await t.js("go()"); same("who waits", /Bruno's timer *Waits, in use again in 5 min/.test(await text()), true); await sleep(2500);
    same("not lost", [await alert(), await t.js(`document.querySelector("[data-si=link]").textContent`)], ["aside", "Looking"]); same("not offered twice", await t.js(`document.querySelectorAll("#mytimers [data-tie=search], #mytimers [data-tie=first]").length`), 0);
    // Back by hand.
    await press("use"); await until("back", async () => (await pair()).aside === null && await t.js("online() && !ties.aside")); same("in use", (await pair()).id, (await pair()).timers[0].id);
    // It answers: nothing is sent to it by itself. Then its update, and the claim.
    await set("scene=one&older=1"); await press("search"); await press("aside"); await until("it answers", () => t.js(`online() && !!ties.aside && !!document.querySelector("#mytimers [data-goto=update]")`)); await t.js(`sent.length = 0; sit(addPerson("Zed").id, 2); toPractice()`); await sleep(2500);
    same("no channel of the other's", await t.js(`sent.filter(x => /cmd=slot|goggles/.test(x))`), []);
    // It gets its update from the page that Update opens. The wait does not run out meanwhile, and the claim opens by itself.
    await set("aside_s=2"); await t.js(`document.querySelector("#mytimers [data-goto=update]").click()`); await until("the update's page", () => t.js(`setPage === "update"`));
    await until("Timer only", () => t.js(`!!document.querySelector("#upbtns [data-act=upget]:enabled, #upbtns [data-act=upstart]:enabled")`)); await t.js(`document.querySelector("#upbtns [data-act=upget], #upbtns [data-act=upstart]").click()`); await until("it is updated", () => t.js("asideUp"), 20000); await until("the claim opens", () => t.js(`!!$("pair")`), 60000); await said("Is this your timer?"); same("the other is in use again", (await pair()).aside, null); await press("blink"); await said("Same on the timer?"); same("no fault", t.errors, []);
    // Nothing is done: it ends by itself.
    await t.js("closePair()"); await until("over", async () => (await pair()).step === "idle" && t.js("!updating()"), 30000); await set("scene=one&older=1&aside_s=300"); await t.js(`$("toast").textContent = ""`); await press("search"); await press("aside"); await until("it waits", () => t.js("!!ties.aside")); await set("aside_over=1"); await until("said", () => t.js(`/is in use again/.test($("toast").textContent)`)); same("in use", !!(await pair()).id, true); same("no claim now", await t.js(`!!$("pair")`), false);
  },
  async "pairing: an older timer and the dongle updated with one press, and the timer that waited is left alone"() {
    const {t, pair, set, press, said, api} = await tied("asideboth", "one", "find_s=1&older=1", true), its = async () => (await api("/api/ota")).timer; const mine = await its();
    await press("search"); await press("aside"); await press2("#mytimers [data-goto=update]"); await press2("#upbtns [data-act=fwboth]:enabled");
    // The timer keeps its part, the dongle is back at the one that waited, starts again with its own, and the page is loaded anew.
    await until("the dongle runs it", async () => (await api("/api/station"))?.firmware?.id === GATE, 60000); await said("Is this your timer?"); same("in use", (await pair()).id, "1A2B3C4D");
    await sleep(6000); same("no update of that one", [(await its()).id, (await api("/api/ota")).active, await t.js("fwChain")], [mine.id, false, null]);
    // The dongle first, or the page loaded anew in the middle: what is left of it is not begun on that one either. Without a timer that waited it goes on.
    await t.js("closePair()"); await until("the update can go on", () => t.js("!!pub && !!stn && !ota?.active && ota?.timer && !tieBusy() && online()"), 30000);
    const goes = (first, aside) => t.js(`{ window.began = 0; upGet = upStart = async () => { began++; }; saveChain({...newChain("wait", ${first}), aside: ${aside}}); tickChain(); const r = [began, !!fwChain]; saveChain(null); r; }`);
    same("not on the other", [await goes(false, true), await goes(true, true)], [[0, false], [0, false]]); same("but on its own", (await goes(false, false))[0], 1);
    async function press2(s) { await until(s, () => t.js(`!!document.querySelector("${s}")`)); await t.js(`document.querySelector("${s}").click()`); }
  },
  async "passes: while a dongle that has started again still reads the older ones, none is called lost"() {
    let t; const i = serve("--gate"), path = "?mode=race&quiet", was = await open("older", {mock: i, path}), sub = () => t.js(`[$("lbsub").textContent, !!$("lbsub").querySelector(".missed")]`), n = () => t.js("passesFrom(0).length");
    await until("the race", () => was.js("!!st.race")); await was.js(`command("cmd=start&delay=0")`); await until("a round with laps", () => was.js(`session().rounds.some(r => passesFrom(r.start).length > 8)`), 60000); const had = await was.js("passesFrom(0).length");
    // A phone that opens the page for the first time: it has no passes of its own.
    await fetch(`http://127.0.0.1:${MOCK + i}/mock/station?restart=1&reading=0&older_s=8`, {method: "POST"}); t = await open("older2", {mock: i, path});
    await until("said as it is", async () => /^Earlier passes are still being read/.test((await sub())[0])); same("nothing lost, and fewer than before", [(await sub())[1], await n() < had], [false, true]);
    await until("all of them", async () => await n() >= had); await until("nothing said", async () => !/Earlier|did not reach/.test((await sub())[0]));
    // Read to the end, and some are gone for good.
    await t.js(`{ const real = api; api = async (path, ...a) => { const r = await real(path, ...a); if (/state/.test(path) && window.OLDER != null) r.older_coming = OLDER; return r; }; window.OLDER = true; }`); await until("being read", () => t.js("st.older_coming === true")); await t.js(`passes.splice(passes.indexOf(passesFrom(shownRound(session()).start)[2]), 2); gapsOf = null; renderTiming()`);
    same("not yet", await sub().then(([text, cut]) => [/^Earlier passes/.test(text), cut]), [true, false]); await t.js("OLDER = false"); await until("then said", async () => (await sub())[1]);
  },
  async "pairing: a timer that is held already is paired again only after its old key is given up, and none past one that is pending"() {
    const {t, pair, set, said, press} = await tied("again", "freed", "find_s=2"), text = () => t.js(`$("mytimers").textContent`), sent = async () => (await pair()).mock.map(x => [x.do, x.alone, x.id].filter(Boolean).join(" "));
    // Its own, which is heard as free: that may be somebody else's word, so it is asked first.
    await until("the list", async () => /Owner/.test(await text())); await press("search"); await press("anew", "1A2B3C4D"); await until("asked", async () => /Its old key here is gone after that/.test(await text())); same("nothing yet", (await sent()).includes("forget 1 1A2B3C4D"), false);
    await press("unsure"); same("still held", (await pair()).timers.length, 1); await press("anew", "1A2B3C4D"); await press("yes"); await said("Same on the timer?"); same("forgotten, found, then blinked", (await sent()).slice(-4), ["find", "forget 1 1A2B3C4D", "find", "blink 1A2B3C4D"]); await press("add"); await until("added", async () => (await pair()).step === "added"); same("one of it", (await pair()).timers.map(x => x.id), ["1A2B3C4D"]);
    await until("the page knows", () => t.js(`!!tieOf("1A2B3C4D")`)); await t.js("closePair()"); same("closed as it was added: at the timers, not in the search", await t.js("tieSub"), ""); await press("search"); await press("home");
    // The dongle's own word, where the page did not know it: back to the list with the way on.
    await set("scene=freed&find_s=2"); await until("its own", async () => (await pair()).timers.length === 1 && t.js("ties.timers.length === 1")); await press("search"); await until("found", () => t.js("tieFound().some(f => f.id === '1A2B3C4D')")); const blinks = async () => (await sent()).filter(x => x === "blink 1A2B3C4D").length, before = await blinks(); await t.js(`TIE.blink("1A2B3C4D")`); await until("refused", async () => await blinks() > before); await until("the list again", () => t.js(`!$("pair") && !!document.querySelector("[data-tie=anew]")`)); await press("home");
    // One that is pending: only it, until it is added or given up.
    await set("scene=pending&find_s=2"); await until("the card", async () => /may have been added/.test(await text())); same("no other way", await t.js(`document.querySelectorAll("[data-tie=search],[data-tie=first]").length`), 0);
    await t.js("seekTimers()"); await until("also in the list", () => t.js(`tieFound().length > 1 && /may have been added/.test($("mytimers").textContent)`)); same("no Blink", await t.js(`document.querySelectorAll("[data-tie=blink]").length`), 0); await press("giveup"); await press("yes"); await press("blink", "0C0C0C0C"); await said("Same on the timer?"); await t.js("closePair()"); await press("home");
    // While a timer is forgotten no command goes: it would reach that one.
    await set("scene=two"); await until("two", () => t.js("ties.timers.length === 2 && online() && !tieBusy()")); await press("row", "5D5D5D5D"); await press("edit", "owner"); await press("forget", "5D5D5D5D"); await press("yes"); await until("held back", () => t.js(`tieStep() === "forgetting" && !online()`)); same("as the dongle does", await t.js(`api("/api/cmd", "cmd=power&x=1").then(() => "", e => e.message)`), "a timer is being forgotten"); await until("over", () => t.js("ties.timers.length === 1 && online()")); same("no fault", t.errors, []);
  },
  async "pairing: several timers, each with its own channels, and one that does not answer when it is forgotten"() {
    const {t, pair, set, press} = await tied("several", "many"), text = () => t.js(`$("mytimers").textContent`), id = "77E0A102", settled = () => until("heard", () => t.js("online() && !!st.slots && !tieBusy()"));
    await settled(); await t.js(`addPasses([{boot: boot(), seat: 0, ms: 5, peak: 9}]); window.WAS = boot(); setInterval(() => { if (inUse()?.id === "${id}" && boot() === WAS && st.timer) window.CARRIED = true; }, 20)`);
    await press("use", id); await until("followed", async () => (await pair()).id === id); await until("its own start", () => t.js("boot() && boot() !== WAS")); same("nothing of the other one shown as its", await t.js("!!window.CARRIED"), false);
    await sleep(500); same("no word of a restart", await t.js(`alerts().some(x => x.id === "restarted")`), false); same("a friend's is its owner's to update", await t.js("tmDiff()"), false); await settled();
    await press("row", id); await press("forget", id); await until("given back, and nothing asked", async () => (await pair()).timers.length === 2);
    await settled(); await set("fail=forgetting"); await press("row", "1A2B3C4D"); await press("edit", "owner"); await press("forget", "1A2B3C4D"); await press("yes"); await until("why, and this end alone?", async () => /The timer does not answer.*Forget it here anyway/.test(await text())); same("asked first", (await pair()).timers.length, 2); await press("yes"); await until("gone", async () => (await pair()).timers.length === 1);
    await set("scene=one"); await until("read", () => t.js("ties.timers.length === 1")); await settled();
    await until("a name", () => t.js(`(e => !!e && (e.click(), true))($("mytimers").querySelector(".pown [data-tie=edit]"))`)); await t.js(`$("tieform").querySelector("input").value = "<b>Start</b>"; $("tieform").requestSubmit()`); await until("as text", () => t.js(`$("mytimers").querySelector(".pown").textContent.includes("<b>Start</b>")`));
  },
  async "pairing: the timer just chosen is connecting everywhere, and not heard only after a while"() {
    const {t, set, press} = await tied("chosen", "two", "", true), id = "5D5D5D5D";
    // The corner, the warnings, its card in Settings, the panel of a round, the TV, the update card and its facts, and the one before it on a course.
    const said = () => t.js(`(() => { const o = ota, c = course, f = followed, words = x => x.replace(/<[^>]+>|&nbsp;/g, " ").replace(/\\s+/g, " ").trim();
      ota = {...o, link: false, timer: null}; const update = words(upHero()), facts = words(upFacts()); ota = o; tv = "dark"; drawTv(); const board = $("tv").querySelector(".tvtime span"), on = [board.textContent, board.className]; tv = null; renderLink();
      course = {timers: [{id: "${id}"}, {id: "1A2B3C4D"}]}; followed = {max: 4, timers: [{id: "1A2B3C4D", why: null, up: false}]}; const before = placeWhy(1)[0]; course = c; followed = f; const link = document.querySelector("[data-si=link]");
      return {corner: [link.textContent, !!link.querySelector(".warn, .bad")], warned: alerts().some(x => x.id === "link"), card: $("mytimers").querySelector('[data-id="${id}"] ~ .lk').textContent, round: noLink(), tv: on, before, update: /The timer [a-z ]+\\./.exec(update)?.[0], timer: /Timer ([A-Z][a-z ]+)/.exec(facts)?.[1].trim(), link: /Link (.*)/.exec(facts)?.[1]}; })()`);
    await until("heard, and new firmware known", () => t.js("online() && !!st.slots && !!ota && stNeeds()")); await set("hear_s=60"); await press("use", id); await until("in use, and asked", () => t.js(`inUse()?.id === "${id}" && st.link.polls > 0 && !st.timer`));
    same("no fault yet", await said(), {corner: ["Connecting", false], warned: false, card: "Connecting", round: "Connecting", tv: ["Connecting", ""], before: "Connecting", update: "The timer is connecting.", timer: "Connecting", link: "Connecting"});
    await t.js("joinAt -= JOIN_MS; 0"); same("then said", await said(), {corner: ["No link", true], warned: true, card: "No link", round: "No link", tv: ["No link", "warn"], before: "No link", update: "The timer does not answer.", timer: "No answer turn timer on", link: "No link"});
    // Back to the other: heard before the time is up, and that is said at once.
    await set("hear_s=1"); await press("use", "1A2B3C4D"); await until("connecting again", () => t.js(`$("live").textContent.endsWith("Connecting")`)); await until("heard", () => t.js("online() && !!st.slots")); same("at once", [await t.js("joining()"), await t.js("linkQuality(st.link).q > 0"), t.errors], [true, true, []]);
  },
  async "pairing: a timer on another channel than the one in use says what helps, until it has moved"() {
    const {t, set, press, follow, again, rows, help} = await apart("full"), id = "00000002", other = async () => (await rows()).filter(x => /channel/.test(x)).length;
    await until("said, without a course", async () => (await help()).length > 0); same("the rest are with the one in use: it is this one that moves", await help(), ["Not heard beside Start gate. Press Count laps here, and it changes channel after 5 minutes without laps. If not, update it."]); same("only of that one", await other(), 1);
    await t.stop(); await press("use", id); await until("in use", () => t.js(`inUse()?.id === "${id}"`)); same("nothing said by what was read of the one before", [await other(), await help()], [0, []]); await t.go();   // before the page has asked again
    await again(); await until("it is alone now", async () => await other() === 7); same("said once", await help(), ["Not heard beside Gate 2. They get the same channel after 5 minutes without laps. If not, update the timers."]);
    // While another one is asked the dongle is on that one's channel, and calls the rest apart.
    await set("key_s=2"); await press("row", id); await press("edit", "owner"); await press("forget", id); await press("yes"); await until("asked", () => t.js(`tieStep() === "forgetting"`)); await again(); await t.js("askFollowed()"); same("no word meanwhile", [await other(), await help()], [0, []]); await until("over", () => t.js("!tieBusy()"));
    await follow("follow=up"); await again(); await t.js("askFollowed()"); await until("it has moved", async () => await other() === 0); same("nothing more to say", await help(), []);
    await follow("follow=channel"); await again(); await until("apart again", async () => (await help()).length === 1); await t.js(`document.querySelector("#mytimers .keeper a").click()`); await until("the way to the update", () => t.js(`setPage === "update"`)); same("no fault on the way", t.errors, []);
  },
  async "pairing: a friend's timer on another channel stays there, and one that a friend uses is left alone"() {
    const {t, set, follow, again, rows, help, press} = await apart("many"), kalles = "77E0A102", said = x => [`Not heard beside ${x}. A friend's timer stays on its channel.`]; await until("the friend's", async () => (await rows()).includes("Not used yet, Other channel")); same("no way to it", await help(), said("Start gate"));
    await t.phone(360, 760); await until("its name on one line, over its button", () => t.js(`{ const r = document.querySelector('.mtw:has([data-id="${kalles}"])'), n = r.querySelector("b").getBoundingClientRect(), k = r.querySelector(".btn").getBoundingClientRect(); n.height < 30 && k.top >= n.bottom && k.right <= r.getBoundingClientRect().right; }`)); await press("row", kalles);
    // One of two does not do what it is asked: said with it, and not with the one in use.
    await set("friend=alone"); await t.js(`tieWhy = "The timer did not answer."; tieWhyAt = "${kalles}"; drawTies(); 0`);
    await until("why", () => t.js(`document.querySelector("#mytimers .note.bad")?.closest(".mtw").querySelector(".mt b").textContent === "Kalle's timer"`)); same("said once", await t.js(`document.querySelectorAll("#mytimers .note.bad").length`), 1);
    await press("use", kalles); await until("in use", () => t.js(`inUse()?.id === "${kalles}"`)); await again(); await until("the other way round", async () => (await rows()).includes("Not used yet, Other channel")); same("nor when it is the one in use", await help(), said("Kalle's timer")); same("the one Ann uses is left alone", (await rows()).filter(x => /^Ann uses it/.test(x)).length, 1); same("no fault on the way", t.errors, []);
  },
  async "the mock: each timer goes on by itself while another is used, and is as it was when it is used again"() {
    const i = serve("--gate"), at = `http://127.0.0.1:${MOCK + i}`, set = q => fetch(`${at}/mock/${q}`, {method: "POST"}), use = id => fetch(`${at}/api/pair`, {method: "POST", body: `do=use&id=${id}`}), told = () => fetch(`${at}/api/state?since=0`).then(r => r.json());
    await until("the mock", () => set("pair?scene=two&hear_s=0").catch(() => null)); await until("laps", async () => (await told()).passes.length > 1, 40000); const a = await told(), of = s => [s.timer_id, s.run, s.timer.boot];
    await fetch(`${at}/api/cmd`, {method: "POST", body: "cmd=slot&seat=0&on=1&mhz=5665&t=3210"}); await use("5D5D5D5D"); const b = await told(); same("another", [b.timer_id, b.run !== a.run, b.timer.boot !== a.timer.boot, b.passes.every(p => p.boot === b.timer.boot), b.slots[0].mhz], ["5D5D5D5D", true, true, true, 5658]);
    const cmd = (id, t) => fetch(`${at}/api/cmd`, {method: "POST", body: `cmd=slot&seat=0&on=1&mhz=5665&t=${t}&timer=${id}`}).then(r => r.status); same("by name", [await cmd("1A2B3C4D", 3333), await cmd("77E0A102", 3000)], [200, 400]); same("this one has not got it", (await told()).slots[0], b.slots[0]);
    await use("1A2B3C4D"); const c = await told(); same("the first as it was", of(c), of(a)); same("its channel", c.slots[0], {on: true, mhz: 5665, t: 3333}); same("its laps", c.passes.slice(0, a.passes.length), a.passes); same("its clock went on", c.timer.now > a.timer.now, true);
    await set("pair?scene=two&hear_s=0&same_boot=1"); await use("5D5D5D5D"); const d = await told(); same("two with the same start number", [d.timer_id, d.timer.boot === c.timer.boot], ["5D5D5D5D", true]);
  },
  async "whose laps: two timers with the same start number, passed at the same times on the same channel"() {
    const w = await twoTimers("whose-1"), [A, B] = w.ids; await w.fly(0, 90000, 100000, 109000); await until("two laps", async () => (await w.laps())[0] === "R1 10000 9000");
    await w.use(B); same("none on the other", await w.laps(), []); await w.fly(0, 90000, 100000, 112000); await until("its own", async () => (await w.laps())[0] === "R1 10000 12000");
    await w.use(A); await until("as before", async () => (await w.laps())[0] === "R1 10000 9000"); await w.use(B); await until("and there", async () => (await w.laps())[0] === "R1 10000 12000"); same("no restart told of", await w.t.js("restartAt === -Infinity"), true); same("no fault", w.t.errors, []);
  },
  async "whose laps: another pilot on the channel at one timer does not take the laps flown at the other"() {
    const w = await twoTimers("whose-2"), [A, B] = w.ids; await w.sit("Anna", 0); await w.fly(0, 90000, 100000, 109000); await until("Anna's", async () => (await w.laps())[0] === "Anna 10000 9000");
    await w.use(B); await w.sit("Bo", 0); await sleep(300); const at = await w.now(); await w.fly(0, at + 100, at + 8100); await until("Bo's", async () => (await w.laps()).includes("Bo 8000"));
    await w.use(A); await until("still Anna's", async () => (await w.laps()).includes("Anna 10000 9000")); same("nobody else has them", (await w.laps()).length, 1);
    const on = await w.now(); await w.fly(0, on + 500, on + 7500); await until("those from now on are Bo's", async () => (await w.laps()).includes("Bo 7000")); same("Anna's stay", (await w.laps()).includes("Anna 10000 9000"), true);
    // A page that is opened now knows it from the dongle.
    await until("handed over", () => w.t.js("!keptLate && !keptBusy && kept.tag === keptTag")); const u = await open("whose-2b", {mock: w.i}); await until("there too", async () => (await lapsOf(u)).sort().join() === "Anna 10000 9000,Bo 7000", 15000);
  },
  async "whose laps: somebody who sat still keeps theirs however often the others change"() {
    const w = await twoTimers("whose-3"); await w.sit("Anna", 0); await w.sit("Bo", 1); await w.fly(0, 90000, 100000); await until("Anna's", async () => (await w.laps())[0] === "Anna 10000");
    await w.t.js(`for (let k = 0; k < 90; k++) sit(k % 2 ? pilotNamed("Bo").id : "", 1)`); const at = await w.now(); await w.fly(0, at + 100, at + 7100); await until("still hers, and the next", async () => (await w.laps())[0] === "Anna 10000 7000"); 
    await until("handed over", () => w.t.js("!keptLate && !keptBusy && kept.tag === keptTag")); const u = await open("whose-3b", {mock: w.i}); await until("there too", async () => (await lapsOf(u)).join() === "Anna 10000 7000", 15000);
  },
  async "whose laps: two pages that seat somebody at almost the same moment, told in the other order"() {
    const w = await twoTimers("whose-4"), text = () => fetch(`${w.at}/api/kept`).then(r => r.text()); await w.sit("Anna", 0); await w.t.js(`addPerson("Bo"); addPerson("Cia"); 0`); await until("handed over", async () => /Cia/.test(await text()) && await w.t.js("!keptLate && !keptBusy && kept.tag === keptTag"));
    const u = await open("whose-4b", {mock: w.i}), at = await w.now(), [bo, cia] = await w.t.js(`["Bo", "Cia"].map(n => pilotNamed(n).id)`); await until("known there", () => u.js(`!!pilotNamed("Cia") && !!flewLog().length`));
    const both = [[w.t, 2000, bo], [u, 3000, cia]], put = ([t, ms, id]) => t.js(`{ noteFlew([${at} + ${ms}, 0, "${id}"]); savePrefs(); }`); await Promise.all(both.map(put));
    for (const [t] of both) await until("both know", () => t.js(`!keptLate && !keptBusy && kept.tag === keptTag && ["${bo}", "${cia}"].every(id => flewLog().some(x => x[2] === id))`), 15000);
    await w.fly(0, at + 4000, at + 12000); for (const [t] of both) await until("whoever sat down last", async () => (await lapsOf(t)).includes("Cia 8000"));
  },
  async "whose laps: Practice pressed at another timer does not leave a race's hold on the channels of the first"() {
    await Promise.all([["press", `document.querySelector("[data-nav=practice]").click()`], ["session", "startSession()"]].map(async ([name, again]) => {
      const w = await twoTimers(`hold-${name}`), [A, B] = w.ids, t = w.t, practice = `document.querySelector("[data-nav=practice]").click()`; await w.sit("Anna", 0); await t.js(`addPerson("Bo"); prefs.heatsSet = "hand"; prefs.heats = [{0: pilotNamed("Anna").id}, {0: pilotNamed("Bo").id}]; savePrefs(); 0`);
      await t.js("toRace()"); same("the channels are the race's", await t.js("raceOwns()"), true);
      await w.use(B); await t.js(practice); await until("Practice there", () => t.js("!prefs.raced")); await w.use(A); await t.js(again); await until("Practice here", () => t.js("!raceOwns()"), 5000);
      const at = await w.now(); await w.fly(0, at + 200, at + 9200); await until("Anna's lap", async () => (await w.laps())[0] === "Anna 9000", 5000);
      const log = await t.js("flewLog().length"); await t.js(practice); await sleep(600); same("a second press notes nothing", await t.js("flewLog().length"), log);
    }));
  },
  async "whose laps: what each timer no longer has comes back from this browser, whichever was used last"() {
    const w = await twoTimers("whose-5"), [A, B] = w.ids, leave = () => w.t.js(`dispatchEvent(new Event("pagehide"))`); await w.fly(0, 90000, 100000); await until("here", async () => (await w.laps())[0] === "R1 10000"); await leave(); await w.set("pass?forget=1");
    await w.use(B); await w.fly(0, 90000, 101000); await until("there", async () => (await w.laps())[0] === "R1 11000"); await leave(); await w.set("pass?forget=1");
    await reloaded(w.t); await until("again", () => w.t.js(`document.readyState === "complete" && !!st?.slots && !!kept`).catch(() => false)); await until("the last one's", async () => (await w.laps())[0] === "R1 11000"); await w.use(A); await until("the first one's", async () => (await w.laps())[0] === "R1 10000");
  },
  async "whose laps: an earlier practice keeps who flew what, and the stops, after the timer started again"() {
    const w = await twoTimers("whose-7", "pair?scene=one&hear_s=0"); await w.sit("Anna", 0); let at = await w.now(); await w.fly(0, at - 21000, at - 11000, at - 2000); await until("Anna's", async () => (await w.laps())[0] === "Anna 10000 9000");
    await w.sit("Bo", 0); at = await w.now(); await w.fly(0, at + 100, at + 8100); await sleep(9000); await w.t.js("stopSession()"); at = await w.now(); await w.fly(0, at + 100, at + 6100); await sleep(7000); await w.t.js("stopSession()"); at = await w.now(); await w.fly(0, at + 100, at + 7100); await until("Bo's", async () => (await w.laps()).includes("Bo 8000 7000"), 15000);
    const was = await w.t.js("boot()"); await w.t.js(`command("cmd=restart")`); await until("again", () => w.t.js(`boot() !== ${was} && online() && earlier().length === 1`), 30000);
    const who = await w.t.js(`practiceOf(earlier()[0]).rows.filter(r => r.lapAt.length).map(r => [r.p.name, ...r.lapAt.map(l => l.ms)].join(" ")).sort()`); same("who flew what", who, ["Anna 10000 9000", "Bo 8000 7000"]);
    same("as a file", await w.t.js(`sessionCsv(earlier()[0]).trim().split(/\\n/).slice(1).map(l => l.split(",").slice(2, 6).join(" "))`), ["Anna R1 1 10.000", "Anna R1 2 9.000", "Bo R1 1 8.000", "Bo R1 2 7.000"]);
  },
  async "whose laps: a trigger set at one timer just before the change goes to that one, and never to the other"() {
    const w = await twoTimers("whose-10"), [A, B] = w.ids, level = () => fetch(`${w.at}/api/state?since=0`).then(r => r.json()).then(s => [s.timer_id, s.slots[1].t]); const was = (await level())[1];
    await w.t.js(`{ window.GOT = []; const f = fetch; window.fetch = (u, o) => { if (/api.cmd/.test(u)) GOT.push(o.body); return f(u, o); }; command("cmd=slot&seat=1&on=1&mhz=5695&t=${was}"); }`); await until("on", () => w.t.js("st.slots[1].on"));
    await w.t.js(`{ setTrigger(1, ${was + 300}, 1500); tieDo("do=use&id=${B}"); 0; }`); await until("the other", () => w.t.js(`inUse()?.id === "${B}" && online() && !!st.slots`)); await sleep(2000);
    same("the other as it was", await level(), [B, was]); same("no edit left here", await w.t.js("Object.keys(sigEdit).length"), 0); await w.use(A); same("the one it was set at", await level(), [A, was + 300]); same("no fault", w.t.errors, []);
  },
  async "whose laps: an answer from before a change of timer is not taken for the new one's"() {
    const w = await twoTimers("whose-11"), [A, B] = w.ids; await w.fly(0, 90000, 100000); await until("A's", async () => (await w.laps())[0] === "R1 10000");
    await w.t.js(`{ const f = fetch; window.fetch = (u, o) => /api.state/.test(u) && window.SLOW ? f(u, o).then(async r => { SLOW = 0; await new Promise(go => setTimeout(go, 1500)); return r; }) : f(u, o); }`);
    await w.t.js(`SLOW = 1; 0`); await sleep(400); await fetch(`${w.at}/api/pair`, {method: "POST", body: `do=use&id=${B}`}); await until("the other", () => w.t.js(`inUse()?.id === "${B}" && online() && !!st.slots`), 20000); await w.fly(0, 90000, 101000); await sleep(2500); same("its own, and nothing of the first", await w.laps(), ["R1 11000"]); same("each with its own", await w.t.js("new Set(passes.map(p => p.boot)).size"), 2); same("no fault", w.t.errors, []);
  },
  async "the dongle reads the timer anew: nothing here says that it is live, or can be sent"() {
    const i = serve("--gate"); await until("the mock", () => fetch(`http://127.0.0.1:${MOCK + i}/mock/pair?scene=one&hear_s=0`, {method: "POST"}).catch(() => null)); const t = await open("anew", {mock: i, path: "?mode=race&quiet"}); await until("live", () => t.js("online() && !!st.race")); const go = () => t.js(`!!$("panel").querySelector("[data-act=start]:enabled")`); same("Start", await go(), true);
    await t.js(`{ const f = fetch; window.fetch = (u, o) => /api.state/.test(u) && window.ANEW ? Promise.resolve(new Response('{"ok":false,"error":"reading the race from the timer","reading":true}', {status: 503})) : f(u, o); ANEW = 1; }`); await until("not live", () => t.js("!online()"), 5000); await sleep(300); same("no Start", await go(), false); same("connecting", await t.js("/Connecting|Reading/.test($('panel').textContent)"), true);
    await t.js("ANEW = 0; 0"); await until("live again", () => t.js("online()")); await sleep(300); same("Start again", await go(), true); same("no fault", t.errors, []);
  },
  async "what waits for the timer ends, also when the dongle is gone"() {
    const i = serve("--gate"), at = `http://127.0.0.1:${MOCK + i}`, t = await open("gone", {mock: i, path: "?mode=race&quiet"}); await until("live", () => t.js("online() && !!st.race"));
    await t.js(`{ window.ENDED = null; watch("seat", () => false, good => { ENDED = good; }, [0]); raceSent = {at: performance.now(), failed: 0, end: new AbortController(), act: "start"}; st.cmd = {...st.cmd, waiting: {what: "the race start", sending: true, ms: 100}}; const f = fetch; window.fetch = (u, o) => /^.api/.test(u) ? Promise.reject(new TypeError("gone")) : f(u, o); }`);
    await until("both have ended", () => t.js("ENDED === false && raceSent === null"), 30000); same("no fault", t.errors, []);
  },
  async "kept in the browser: what is not as it should be is left out, and the rest is used"() {
    const w = await twoTimers("shape"), t = w.t; await w.sit("Anna", 0); await until("handed over", () => t.js("!keptLate && !keptBusy && kept.tag === keptTag")); await t.stop();
    const again = async (what, key, text) => { await t.js(`{ savePrefs = () => {}; saveLineups = () => {}; keepSession = () => {}; storeCopy = () => {}; keepWrite = () => {}; localStorage.setItem(${JSON.stringify(key)}, ${JSON.stringify(text)}); }`); await reloaded(t); await until(what, () => t.js(`document.readyState === "complete" && online() && !!st.slots`).catch(() => false), 15000); same(`${what}: no fault`, [await t.js("fault"), t.errors.splice(0).filter(e => !/api.kept|AudioContext/.test(e))], ["", []]); };
    for (const x of [{profiles: null}, {profiles: [null, 3, {id: "a"}], seated: null}, {heats: [null], heatNext: "x"}, {flew: 3, session: null, race: []}, {callouts: null, minLap: "a"}, {flew: {boot: 1, log: null}, session: {boot: 1, from: null}}]) await again(JSON.stringify(x), "c5gate", JSON.stringify(x));
    same("another setting stays", await (async () => { await again("a good one beside", "c5gate", JSON.stringify({profiles: null, callouts: {rate: 1.5}})); return t.js("prefs.callouts.rate"); })(), 1.5);
    for (const [k, x] of [["c5gate", "[]"], ["c5lineups", '{"1:1":null}'], ["c5races", '{"a":1}'], ["c5races", "[null,{}]"], ["c5passes", '{"boot":1}'], ["c5passes", "[]"], ["c5kept", "[]"]]) await again(`${k} ${x}`, k, x);
    // One damaged row among good ones, of the start the timer is at.
    await t.stop(); await w.fly(0, 90000, 100000, 111000); const S = await t.js("sessKey(session())"), b = await t.js("boot()");
    for (const [k, x] of [["c5passes", {[b]: [null, [0, 90000, "a"]]}], ["c5lineups", {[S]: {at: 1, r: {1: null, 2: {s: {0: null}}}}}]]) await again(`${k} ${JSON.stringify(x)}`, k, JSON.stringify(x));
  },
  async "a lap's sheet closes when the page comes to a timer that is not heard"() {
    const w = await twoTimers("sheet"), [, B] = w.ids; await w.fly(0, 90000, 100000); await until("a lap", async () => (await w.laps()).length === 1); await w.t.js(`openLap(practiceView().rows[0].at.find(x => x.lap) && passId(practiceView().rows[0].at.find(x => x.lap)))`); await until("open", () => w.t.js(`!!$("psheet").firstElementChild && document.querySelector("header").inert`));
    await w.set("pair?hear_s=60"); await fetch(`${w.at}/api/pair`, {method: "POST", body: `do=use&id=${B}`}); await until("the other", () => w.t.js(`inUse()?.id === "${B}" && !st.slots`), 20000); await sleep(500); same("the page can be used", await w.t.js(`[document.querySelector("header").inert, !!$("psheet")?.firstElementChild]`), [false, false]);
    await w.t.js(`openPick({seat: 0}); openPick({h: 0}); 0`); same("nor is a pilot chosen for a channel that is not there", await w.t.js(`[document.querySelector("header").inert, !!$("psheet")?.firstElementChild]`), [false, false]); same("no fault", w.t.errors, []);
  },
  async "a long practice: the best lap and the total never go back"() {
    const w = await twoTimers("long-6"), t = w.t; await t.js(`location.hash = "settings"; 0`); await until("no board to draw so many laps on, which takes WebKit minutes", () => t.js(`view === "settings"`)); await t.stop(); const put = (from, n, gap) => t.js(`{ const b = boot(); addPasses(Array.from({length: ${n}}, (_, k) => ({boot: b, seat: 0, ms: ${from} + k * ${gap}, id: k, peak: 0}))); flownOf = null; const r = practiceView().rows.find(r => r.n); [r.n, r.best]; }`);
    await put(1000, 2, 3500); same("all of them", await put(10000, 7000, 5000), [7001, 3500]);
    await t.js("passes = passes.slice(0, 0); 0"); await put(0, 50100, 5000); same("too many: it says so", await t.js(`alerts().some(x => x.id === "cut")`), true);
  },
  async "a trigger moved again while the first is on its way stays, though that one fails"() {
    const t = await open("trig-13", {mock: serve("--gate"), path: "?mode=practice&quiet"}); await until("on", () => t.js("!!st?.slots?.[0].on"));
    await t.js(`{ window.SENT = []; const real = command; command = (body, ...x) => { SENT.push(body); return SENT.length === 1 ? new Promise((_, no) => setTimeout(no, 700, new Error("lost"))) : real(body, ...x); }; setTrigger(0, 1100, 0); setTimeout(() => setTrigger(0, 1200, 1000), 200); }`);
    await until("the second", () => t.js("SENT.length === 2 && st.slots[0].t === 1200"), 8000); same("no fault", t.errors, []);
  },
  async "kept: Practice at four timers has room on the dongle, goes with a timer that is forgotten, and before people when it is full"() {
    const w = await twoTimers("four-kept", "pair?scene=four&hear_s=0"), t = w.t, text = () => fetch(`${w.at}/api/kept`).then(r => r.text()), of = async () => (await text()).split("\n").map(l => l.split("\t")[0]).filter(k => /^(flew|session)/.test(k)).sort(), ids = ["1A2B3C4D", "5D5D5D5D", "77E0A102", "0C0C0C0C"], calm = () => until("handed over", () => t.js("!keptLate && !keptBusy && kept.tag === keptTag"), 15000);
    await w.sit("Anna", 0); await t.js(`{ const l = Array.from({length: 400}, (_, k) => [1000 * k, k % 8, k % 3 ? prefs.seated[0] : ""]), own = boot(), put = f => Object.fromEntries(${JSON.stringify(ids)}.map(id => { const b = startOf(id, 77); return [sameTimer(b, own) ? own : b, f]; })); prefs.flew = put(l); prefs.session = put({from: 5, stops: [6, 7], out: {"0:123456": 1}}); savePrefs(); }`); await calm();
    same("one of each for each", await of(), ids.flatMap(id => [`flew/${id}`, `session/${id}`]).sort()); const used = JSON.parse((await text()).split("\n")[0]).used; if (used > 9000) throw Error(`They take ${used} bytes`); console.log(`      four timers: ${used} bytes on the dongle`);
    await fetch(`${w.at}/api/pair`, {method: "POST", body: "do=forget&alone=1&id=77E0A102"}); await t.js("tiesNow().then(() => { savePrefs(); return 1; })"); await until("gone with it", async () => !(await text()).includes("77E0A102")); await calm();
    const left = ids.filter(id => id !== "77E0A102").flatMap(id => [`flew/${id}`, `session/${id}`]).sort(), size = async () => JSON.parse((await text()).split("\n")[0]).used, full = async () => fetch(`${w.at}/mock/kept?max=${await size() + 20}`, {method: "POST"});
    await full(); await t.js(`addPerson("Zed with quite a name"); 0`); await until("a new pilot has room", async () => /Zed/.test(await text()), 15000); same("cut short first", await of(), left);
    await full(); await t.js(`addPerson("Somebody with quite a name"); 0`); await until("the new pilot has room", async () => /Somebody/.test(await text()), 15000); same("the one in use stays", await of(), ["flew/1A2B3C4D", "session/1A2B3C4D"]); same("nor lost here", await t.js("Object.keys(prefs.flew).length"), 4); same("no word of it", await t.js(`/room/.test($("toast").textContent)`), false); same("no fault", t.errors, []);
  },
  async "kept: what a page from before several timers wrote reads back the same once this one has been open"() {
    const at0 = Date.now(), old = {"p/anna": {name: "Anna", say: "Ann", at: at0}, "p/bo": {name: "Bo", at: at0}, "p/gone": {name: "Cia", gone: true}, "seat/0": "anna", "seat/3": "bo", lap: {min: 4000, max: 45000}, "call/diff": true, expert: true, mph: true, sim: "bo",
      heats: {h: [{0: "anna", 3: "bo"}], set: true, use: null, out: []}, race: {marker: 1}, flew: {boot: 65001, log: Array.from({length: 60}, (_, k) => [1000 + 2000 * k, k % 2 ? 3 : 0, k < 58 && k % 3 ? "" : k % 2 ? "bo" : "anna"])}, session: {boot: 65001, from: 1000, stops: [40000, 80000], out: {0: "pps0.8s1", 3: "qqq1"}}};
    for (const at of ["another start of the timer", "the same start"]) {
      const i = serve("--gate"), url = `http://127.0.0.1:${MOCK + i}`, items = async () => Object.fromEntries((await (await fetch(`${url}/api/kept`)).text()).split("\n").slice(1).filter(Boolean).map(l => l.split("\t")).map(([k, , v]) => [k, JSON.parse(v)]));
      await until("the mock", () => fetch(`${url}/mock/pair?scene=two&hear_s=0`, {method: "POST"}).catch(() => null)); const now = {...old}; if (at === "the same start") { const {boot} = (await (await fetch(`${url}/api/state`)).json()).timer; for (const k of ["flew", "session"]) now[k] = {...old[k], boot}; }
      const {store} = JSON.parse((await (await fetch(`${url}/api/kept`)).text()).split("\n")[0]); await fetch(`${url}/api/kept?store=${store}`, {method: "POST", body: Object.entries(now).map(([k, v]) => `${k}\t${JSON.stringify(v)}`).join("\n")}); same("written", await items(), now);
      const t = await open(`before-${at === "the same start"}`, {mock: i, path: "?mode=practice&quiet"}); await until("read", () => t.js("!!kept && !!ties?.timers && online()")); await t.js("tiesNow().then(() => { savePrefs(); return 1; })"); await sleep(1500); await until("handed over", () => t.js("!keptLate && !keptBusy && kept.tag === keptTag"));
      const got = await items(), id = await t.js("timerId()"), own = {}; for (const k of ["flew", "session"]) if (at === "the same start") { own[k] = got[`${k}/${id}`]; own[k] &&= {...own[k], boot: own[k].boot % 65536}; } else own[k] = got[k];
      const rest = x => Object.fromEntries(Object.entries(x).filter(([k]) => !/^(flew|session)/.test(k)).sort()); same(`people and settings, ${at}`, rest(got), rest(now)); same(`earlier practice, ${at}`, own, {flew: now.flew, session: now.session}); same("no fault", t.errors, []);
    }
  },
  async "earlier sessions: the channel somebody flew on is known also when it was turned off, and is never today's"() {
    const w = await twoTimers("offseat"), t = w.t, [, B] = w.ids; await w.sit("Anna", 0); await w.fly(0, 90000, 100000); await w.fly(1, 91000, 103000); await until("two laps", async () => (await w.laps()).length === 2); const mhz = await t.js("st.slots[1].mhz");
    await t.js(`command("cmd=slot&seat=1&on=0&mhz=${mhz}&t=90").then(() => 1)`); await until("off", () => t.js("!st.slots[1].on")); await sleep(600); await w.use(B); await until("kept", () => t.js("earlier().length === 1"));
    const row = () => t.js(`{ pastOpen = true; mode = "practice"; view = "timing"; renderTiming(); pastSel = earlier()[0].key; drawPast(); [...document.querySelectorAll("#past ol li")].map(e => e.querySelector(".chip").textContent + " " + e.querySelector("b").textContent); }`), csv = () => t.js(`sessionCsv(earlier()[0]).trim().split("\\n").slice(1).map(l => l.split(",").slice(2, 4).join())`), name = await t.js(`label(${mhz})`);
    same("its channel", (await row())[1], `${name} Unknown pilot`); same("in the CSV", (await csv())[1], `${name},${name}`);
    // One kept by a page that left the channel out.
    await t.js(`keepWrite(ARCHIVE, JSON.stringify(archived().map(d => ({...d, pilots: d.pilots.filter(p => p.seat === 0)})))); older.is = ""; 0`); same("not said as today's", (await row())[1], "Ch 2 Unknown pilot"); same("nor in the CSV", (await csv())[1], "Channel 2,");
    // A step of a trigger level that is still on the page when the timer is not heard.
    await t.js(`{ st = {...st, slots: null}; PRESS.tstep("1", {dataset: {d: "1"}}); }`); same("no fault", t.errors, []);
  },
  async "practice: a pilot changed and changed back before a lap has the laps, here and on the dongle"() {
    const w = await twoTimers("backagain"), t = w.t, kept = async () => (await (await fetch(`${w.at}/api/kept`)).text()).split("\n").map(l => l.split("\t")).find(l => l[0].startsWith("flew/"))?.[2];
    // As the sheet does it while nobody has flown there: from the moment of the one before.
    await t.js(`{ for (const [seat, all] of [["Anna", "Bo", "Anna"], ["Cia", "Dan", "Cia", "Dan"]].entries()) for (const who of all) sit((pilotNamed(who) || addPerson(who)).id, seat, true); }`); await w.fly(0, 90000, 100000); await w.fly(1, 91000, 103000); await until("two laps", async () => (await w.laps()).length === 2); same("theirs", (await w.laps()).sort(), ["Anna 10000", "Dan 12000"]);
    // The laps of now too, given to another one and back.
    await t.js(`{ sit(pilotNamed("Bo").id, 0, true); sit(pilotNamed("Anna").id, 0, true); }`); await until("hers again", async () => (await w.laps()).includes("Anna 10000")); await until("handed over", () => t.js("!keptLate && !keptBusy && kept.tag === keptTag"));
    same("the dongle has it so", await t.js(`{ const {log} = JSON.parse(itemsNow()["flew" + ofStart(boot())]); [0, 1].map(seat => nameOf(satBy({seat, ms: 95000}, log))); }`), ["Anna", "Dan"]); same("as written", await kept(), await t.js(`itemsNow()["flew" + ofStart(boot())]`)); same("no fault", t.errors, []);
  },
  async "kept: Practice that an older page wrote again after it had gone to its timer is taken off the dongle"() {
    const w = await twoTimers("wroteagain", "pair?scene=two&hear_s=0"), t = w.t, keys = async () => (await (await fetch(`${w.at}/api/kept`)).text()).split("\n").map(l => l.split("\t")[0]).filter(k => /^(flew|session)/.test(k)).sort(); await w.sit("Anna", 0); await t.js("setPractice({from: 5, stops: []})"); await until("its own", async () => (await keys()).join() === "flew/1A2B3C4D,session/1A2B3C4D");
    const n = await t.js("startNo(boot())"), was = await t.js("[prefs.flew[boot()], prefs.session[boot()]]"); await fetch(`${w.at}/api/kept?store=${await t.js("kept.store")}`, {method: "POST", body: `flew\t{"boot":${n},"log":[[0,0,"zed"]]}\nsession\t{"boot":${n},"from":9,"stops":[]}`});
    await until("only its own", async () => (await keys()).join() === "flew/1A2B3C4D,session/1A2B3C4D", 8000); same("which is as it was", await t.js("[prefs.flew[boot()], prefs.session[boot()]]"), was); same("no fault", t.errors, []);
  },
  async "kept: two pages with a full list of who flew come to the same, and stop writing"() {
    const i = serve("--gate"), at = `http://127.0.0.1:${MOCK + i}`, path = "?mode=practice&quiet"; await until("the mock", () => fetch(`${at}/mock/pair?scene=two&hear_s=0`, {method: "POST"}).catch(() => null)); const [a, b] = await Promise.all(["full-a", "full-b"].map(n => open(n, {mock: i, path}))), both = f => Promise.all([a, b].map(f));
    await both(t => until("read", () => t.js("!!kept && listRead() && !!ties?.timers"))); await a.js(`{ addPerson("Anna"); addPerson("Bo"); }`); await until("both know them", () => b.js(`!!pilotNamed("Bo")`));
    // Rows of the same moment, as a heat writes them, and more of them than the dongle has room for; each page has some that the other has not.
    await both((t, n) => t.js(`{ const id = [pilotNamed("Anna").id, pilotNamed("Bo").id, ""], rows = []; for (let k = 0; k < 30; k++) for (const s of ${n ? "[7, 5, 3, 1]" : "[1, 3, 5, 7]"}) rows.push([1000 + 2000 * k, s, id[(k + s) % 3]]); rows.push([70000 + ${n}, ${n}, id[0]]); prefs.flew = keepStart(prefs.flew, boot(), rows); savePrefs(); }`));
    const head = async () => JSON.parse((await (await fetch(`${at}/api/kept`)).text()).split("\n")[0]).rev; await sleep(4000); const rev = await head(); await sleep(4000); same("at rest", await head(), rev);
    const what = t => t.js("itemsNow()[`flew${ofStart(boot())}`]"); same("the same on both", await what(a) === await what(b), true); same("with what each wrote last", /\[70000,0,.*\[70001,1,/.test(await what(a)), true);
    // Two rows of the same moment on the same channel: the last one counts, also after the first one was cut.
    same("whose it is stays", await a.js(`{ const all = [[1000, 0, "x"], [5000, 0, "anna"], [5000, 0, "bo"], [9000, 1, "x"]], cut = all.slice(2); JSON.stringify([joinFlew(cut, all), joinFlew(all, cut)].map(l => l.map(x => x[2]).join())); }`), '["x,anna,bo,x","x,anna,bo,x"]'); same("no fault", [a.errors, b.errors], [[], []]);
  },
  async "kept: Practice that names no timer is not written over by that of another start"() {
    const w = await twoTimers("unnamed", "pair?scene=two&hear_s=0"), t = w.t, items = async () => Object.fromEntries((await (await fetch(`${w.at}/api/kept`)).text()).split("\n").slice(1).filter(l => /^(flew|session)/.test(l)).map(l => l.split("\t")).map(([k, , v]) => [k, v])), calm = async () => { await t.js("savePrefs()"); await sleep(400); await until("handed over", () => t.js("!keptLate && !keptBusy && kept.tag === keptTag"), 15000); };
    const old = {flew: `{"boot":501,"log":[[1000,0,"anna"]]}`, session: `{"boot":501,"from":1000,"stops":[40000]}`}; await calm(); await fetch(`${w.at}/api/kept?store=${await t.js("kept.store")}`, {method: "POST", body: Object.entries(old).map(x => x.join("\t")).join("\n")}); await until("read", () => t.js("!!kept.items.flew && !keptBusy"));
    const both = async () => { const {flew, session} = await items(); return {flew, session}; };
    await t.js(`prefs.flew = {60001: [[5, 0, "bo"]], ...prefs.flew}; prefs.session = {60001: {from: 7, stops: []}, ...prefs.session}; 0`); await calm(); same("beside an older one of this browser", await both(), old);
    // One that is not paired: it has a place of its own.
    await w.set("pair?no_id=1"); await until("not named", () => t.js("timerId() === null && online()")); await t.js("setPractice({from: 3, stops: []})"); await calm(); same("beside a timer without a name", await both(), old); same("which is kept too", JSON.parse((await items())["session/00000000"]).from, 3); same("no fault", t.errors, []);
  },
  async "two tabs: one with a page from before several timers changes nothing of who flew when"() {
    const w = await twoTimers("oldtab"), t = w.t; await w.sit("Bo", 0); await w.fly(0, 90000, 100000); await until("his", async () => (await w.laps())[0] === "Bo 10000"); await t.js("setPractice({from: 5, stops: []})"); const was = await t.js("[prefs.flew, prefs.session]");
    await t.js(`{ const x = JSON.stringify({...prefs, mph: true, flew: {boot: 501, log: [[0, 0, "anna"]]}, session: {boot: 0, from: 0, stops: []}}); localStorage.setItem("c5gate", x); dispatchEvent(new StorageEvent("storage", {key: "c5gate", newValue: x})); }`);
    same("its other changes are taken", await t.js("prefs.mph"), true); same("who flew is as it was", await t.js("[prefs.flew, prefs.session]"), was); await t.js("savePrefs()"); same("also after a write", await t.js("[prefs.flew, prefs.session]"), was); same("no fault", t.errors, []);
  },
  async "several timers: how fast the dongle talks with them is one grey word, once there is more than one speed to tell of"() {
    const {t, set, settings, again} = await several("speed", "two"), word = () => t.js(`(e => e.textContent + (e.className && " " + e.className))($("live").querySelector("[data-si=link] small"))`), line = () => t.js(`$("pop").querySelector(".mts .mtn")?.textContent ?? null`), said = () => t.js("alerts().length");
    const wide = [["none", "2 timers", null], ["", "2 timers", null], ["fast", "Fast", null], ["range", "Range", null]], phone = [["fast", "Fast: the timers are near"], ["", null], ["range", "Range: reaches further"], ["none", null]], now = async (speed, what, is) => { await again(`timers?speed=${speed}`); await until(`${speed || "one speed"}: ${what}`, async () => await is() === what, 8000); };
    await t.phone(1300, 900); await until("both heard", async () => await word() === "2 timers"); const quiet = await said(); await t.js("openPop(true); 0");
    for (const [speed, what, row] of wide) { await now(speed, what, word); same("said once", await line(), row); } same("no word of a change", [await said(), await t.js(`$("toast").textContent`)], [quiet, ""]);
    await again("timers?id=5D5D5D5D&up=0"); await until("one is not heard: that goes first", async () => await word() === "1 of 2"); await again("timers?id=5D5D5D5D&up=1"); await until("back", async () => await word() === "Range");
    await t.phone(); for (const [speed, what] of phone) await now(speed, what, line); await now("fast", phone[0][1], line);
    // Without a link there is nothing to tell. One timer alone has the word as well, and in the panel its row has it.
    await set("link?up=0"); await until("no link", () => t.js("!online()"), 15000); await until("nothing", async () => await line() === null); await t.phone(1300, 900); await until("No link goes first", async () => !/Fast|Range/.test(await word())); await set("link?up=1"); await until("a link", async () => await word() === "Fast", 15000);
    await set("pair?scene=one"); await t.js("askTies()"); await until("one timer", () => t.js("ties.timers.length === 1 && online()"), 15000); await until("its word", async () => await word() === "Fast"); await again("timers?speed="); await until("as before", async () => /^(Good|Strong)$/.test(await word())); await t.phone(); await again("timers?speed=range"); await until("its row", () => t.js(`/^Range(, \\d+ ms)?$/.test($("pop").querySelector("[data-sys=link] .v").textContent)`)); same("no fault on the way", t.errors, []);
  },
  async "several timers: a question about one is gone when another one is chosen, and one fault does not make the dongle an older one"() {
    const {t, settings} = await several("asked", "two"); await settings(); await t.js(`showBox("rsconfirm"); showBox("offconfirm")`); await t.js(`tieDo("do=use&id=5D5D5D5D")`); await until("the other", () => t.js(`timerId() === "5D5D5D5D"`)); same("no question about the one before", await t.js(`["rsconfirm", "offconfirm"].map(id => $(id).hidden)`), [true, true]);
    await t.js(`{ const f = fetch; window.fetch = (u, o) => { if (!/api.timers/.test(u)) return f(u, o); window.fetch = f; return Promise.resolve(new Response('{"ok":false,"error":"no memory"}', {status: 500})); }; followedAt = -Infinity; askFollowed().then(() => 1); }`); same("one fault says nothing of it", await t.js("followed !== false"), true); await t.js("followedAt = -Infinity; askFollowed().then(() => 1)"); same("it tells of both", await t.js("followed?.timers?.length > 0"), true); same("no fault", t.errors, []);
  },
  async "kept: Practice that names no timer waits for its own, also when another one is in use at the first opening"() {
    const i = serve("--gate"), at = `http://127.0.0.1:${MOCK + i}`, post = (q, body) => fetch(`${at}/${q}`, {method: "POST", body}), text = async () => (await fetch(`${at}/api/kept`)).text(), keys = async () => (await text()).split("\n").map(l => l.split("\t")[0]).filter(k => /^(flew|session)/.test(k)).sort(), calm = async () => { await t.js("tiesNow().then(() => { savePrefs(); return 1; })"); await sleep(500); await until("handed over", () => t.js("!keptLate && !keptBusy && kept.tag === keptTag"), 15000); };
    await until("the mock", () => post("mock/pair?scene=two&hear_s=0").catch(() => null)); const start = async () => (await (await fetch(`${at}/api/state`)).json()).timer?.boot, boot = await start(), {store} = JSON.parse((await text()).split("\n")[0]), log = [[1000, 0, "anna"], [2000, 3, "bo"]];
    await post(`api/kept?store=${store}`, [["p/anna", {name: "Anna", at: Date.now()}], ["p/bo", {name: "Bo", at: Date.now()}], ["seat/0", "anna"], ["seat/3", "bo"], ["flew", {boot, log}], ["session", {boot, from: 1000, stops: [40000]}]].map(([k, x]) => `${k}\t${JSON.stringify(x)}`).join("\n"));
    await post("api/pair", "do=use&id=5D5D5D5D"); await until("the other one", async () => ![undefined, boot].includes(await start())); const t = await open("waits", {mock: i, path: "?mode=practice&quiet"}); await until("read", () => t.js(`!!kept && timerId() === "5D5D5D5D" && online()`)); await calm();
    same("not the other's", [(await keys()).filter(k => !k.endsWith("5D5D5D5D")), await t.js("practiceIs().stops")], [["flew", "session"], []]);
    await post("api/pair", "do=use&id=1A2B3C4D"); await until("its own", () => t.js(`timerId() === "1A2B3C4D" && online()`), 15000); same("at the start it was at", await start(), boot); await until("taken over", async () => (await keys()).includes("session/1A2B3C4D"), 8000); await calm();
    same("once", (await keys()).filter(k => !k.endsWith("5D5D5D5D")), ["flew/1A2B3C4D", "session/1A2B3C4D"]); same("the same", await t.js("[prefs.flew[boot()].filter(x => x[0] <= 2000 && x[2]).map(x => x.join(' ')), practiceIs()]"), [log.map(x => x.join(" ")), {from: 1000, stops: [40000]}]); same("no fault", t.errors, []);
  },
  async "kept: Practice at a timer goes only when the dongle's list of its timers is without it"() {
    const w = await twoTimers("lists", "pair?scene=two&hear_s=0"), t = w.t, items = async () => (await (await fetch(`${w.at}/api/kept`)).text()).split("\n").map(l => l.split("\t")[0]).filter(k => /^(flew|session)\//.test(k)).sort(), gone = "77E0A102";
    await t.js(`{ const real = api; window.pairSays = () => new Promise(() => {}); api = (p, ...a) => p === "/api/pair" && pairSays ? pairSays(() => real(p, ...a)) : real(p, ...a); } tiesBusy = null; ties = null; 0`);   // read while the page does not know the dongle's timers: what is there then is the page's to remove
    const calm = async () => { await t.js("savePrefs()"); await sleep(400); await until("handed over", () => t.js("!keptLate && !keptBusy && kept.tag === keptTag"), 15000); }, all = [`flew/${gone}`, `session/${gone}`], ofGone = async () => (await items()).filter(k => k.endsWith(gone));
    await fetch(`${w.at}/api/kept?store=${await t.js("kept.store")}`, {method: "POST", body: ["flew", "session"].map(k => `${k}/${gone}\t${JSON.stringify({boot: parseInt(gone, 16) * 65536 + 7, ...(k === "flew" ? {log: [[0, 0, "zed"]]} : {from: 5, stops: []})})}`).join("\n")});
    // No answer yet, none at all, one that says no, one without a list, one of a list it cannot read all of, and one of a dongle that does not name the timer.
    await until("it has read them", () => t.js(`!!kept.as["flew/${gone}"] && !!kept.as["session/${gone}"]`));
    for (const [what, say] of [["not asked yet", "0"], ["no answer", `pairSays = () => Promise.reject(new TypeError("gone"))`], ["503", `pairSays = () => Promise.reject(Object.assign(new Error("busy"), {status: 503}))`], ["no list", "pairSays = f => f().then(({timers, ...x}) => x)"], ["damaged", "pairSays = f => f().then(x => ({...x, damaged: 1}))"]]) {
      await t.js(`tiesBusy = null; ties = null; ${say}; 0`); if (what !== "not asked yet") await t.js("tiesNow().then(() => 1)"); await calm(); same(what, await ofGone(), all);
    }
    await t.js("pairSays = null"); await w.set("pair?no_id=1"); await until("not named", () => t.js("timerId() === null")); await t.js("tiesNow().then(() => 1)"); await calm(); same("a dongle that names no timer", await ofGone(), all);
    await w.set("pair?no_id=0"); await until("named", () => t.js("timerId() !== null")); await t.js("tiesNow().then(() => 1)"); await calm(); same("a list without it", await ofGone(), []); same("no fault", t.errors, []);
  },
  async "passes: a day of them, past the number where they start again, is not told as lost"() {
    const t = await open("day"); await until("read", () => t.js("!!st?.slots"));
    const far = (n, from, less = []) => t.js(`{ const was = passes, b = boot(); passes = Array.from({length: ${n}}, (_, k) => ({boot: b, id: (${from} + k) % 65536, seat: k % 8, ms: 1000 * (k + 1)})).filter((_, k) => !${JSON.stringify(less)}.includes(k)); gapsOf = null; const g = gaps(b); passes = was; gapsOf = null; g; }`);
    same("all there", await far(32769, 1), []); same("all there, as many as the page keeps", await far(50000, 1), []); same("over the end of the numbers", await far(50000, 40000).then(g => g.slice(1)), []);
    same("three are lost", await far(50000, 1, [9, 32800, 49998]), [[9000, 11000], [32800000, 32802000], [49998000, 50000000]]);
    same("saved ones, over the end of the numbers", await t.js(`savedSessions([65534, 65535, 0, 1, 3].map((n, k) => ({at: k, boot: 7, n, seat: 0, ms: 1000 * (k + 1), mhz: 5658})).reverse(), false).map(d => [d.passes.length, d.cut])`), [[5, true]]);
    same("one of those that are all there", await t.js(`{ const recs = Array.from({length: 65540}, (_, k) => ({at: k, boot: 7, n: (k + 1) % 65536, seat: 0, ms: 1000 * (k + 1), mhz: 5658})); savedSessions(recs.reverse(), false).map(d => [d.passes.length, d.cut]); }`), [[65540, false]]);
    same("one told late, the last by its time or not", await t.js(`{ const was = passes, b = boot(); passes = [[1, 1000], [2, 2000], [4, 2500], [3, 3000]].map(([id, ms]) => ({boot: b, id, seat: 0, ms})); gapsOf = null; const g = gaps(b); passes = was; gapsOf = null; g; }`), []);
  },
  async "several timers: what an older page kept of one start goes to one timer only"() {
    const w = await twoTimers("oldpasses"), t = w.t, [A, B] = w.ids, n = await t.js("startNo(boot())"), of = id => t.js(`passes.filter(p => p.boot === ${parseInt(id, 16) * 65536 + n}).map(p => p.ms)`);
    for (const old of [{boot: n, list: [[0, 90000, 1], [0, 100000, 2]]}, {[n]: [[0, 90000, 1], [0, 100000, 2]]}]) {
      await w.use(A); await t.js(`Storage.prototype.setItem.call(localStorage, "c5passes", ${JSON.stringify(JSON.stringify(old))}); keepSession = () => {}; window.KEEPS = ${JSON.stringify(JSON.stringify(old))}; 0`);
      await reloaded(t); await until("again", () => t.js("!!st?.slots && !!kept && timerId() !== null").catch(() => false)); same("the first one's", await of(A), [90000, 100000]);
      await w.use(B); await sleep(500); same("not the other's", (await of(B)).filter(ms => [90000, 100000].includes(ms)), []);
      same("kept under its timer", await t.js(`Object.keys(JSON.parse(localStorage.c5passes)).filter(k => +k < STARTS)`), []);
    }
  },
  async "several timers: who flew at one stays whole on the dongle when another is chosen, while there is room"() {
    const w = await twoTimers("wholelog"), t = w.t, [A, B] = w.ids, log = async () => JSON.parse((await (await fetch(`${w.at}/api/kept`)).text()).split("\n").find(l => l.startsWith(`flew/${A}\t`)).split("\t")[2]).log.length;
    const calm = async () => { await sleep(300); await until("handed over", () => t.js("!keptLate && !keptBusy && kept.tag === keptTag"), 15000); };
    await t.js(`{ for (let k = 0; k < 40; k++) noteFlew([1000 * k, k % 8, "pilot" + k % 16]); savePrefs(); 0; }`); await calm(); const n = await log(); same("all of it", n >= 40, true);
    await w.use(B); await t.js("savePrefs()"); await calm(); same("still all of it", await log() >= n, true);
    const u = await open("wholelog-2", {mock: w.i}); await until("there too", () => u.js(`prefs.flew[${parseInt(A, 16) * 65536} + startNo(boot())]?.length >= 40`));
    // No room any more: who flew at the timers not in use is cut short before anything is refused.
    const used = await t.js(`fetch("/api/kept").then(r => r.text()).then(x => JSON.parse(x.split("\\n")[0]).used)`); await w.set(`kept?max=${used + 20}`); await t.js(`addPerson("Somebody with a long name")`); await calm();
    same("the new pilot is there", /Somebody/.test(await (await fetch(`${w.at}/api/kept`)).text()), true); const short = await log(); same("cut, not gone", short > 4 && short < n, true); same("here it is whole", await t.js(`prefs.flew[${parseInt(A, 16) * 65536} + startNo(boot())]?.length ?? 0`) >= 40, true); 
    // The other page has it whole and may write as much again: they do not go on at each other.
    await u.js("savePrefs()"); await sleep(2500); const head = async () => JSON.parse((await (await fetch(`${w.at}/api/kept`)).text()).split("\n")[0]).rev, rev = await head(); await sleep(3000); same("at rest", await head(), rev); same("no fault", [t.errors, u.errors], [[], []]);
  },
  async "several timers: who flew the rounds at one, and those left out, stay on the dongle when another is chosen"() {
    const w = await twoTimers("rounds-1"), t = w.t, [A, B] = w.ids, rounds = async () => Object.fromEntries((await (await fetch(`${w.at}/api/kept`)).text()).split("\n").filter(l => l.startsWith("round/")).map(l => [l.split("\t")[0], JSON.parse(l.split("\t")[2])]));
    const calm = async p => { await p.js("savePrefs()"); await sleep(400); await until("handed over", () => p.js("!keptLate && !keptBusy && kept.tag === keptTag"), 15000); };
    const flown = (n, off) => t.js(`{ const S = session().session ?? 0, L = {at: Date.now(), r: {}, off: ${JSON.stringify(off)}}; for (let n = 1; n <= ${n}; n++) L.r[n] = {start: 1000 * n, h: 0, l: "Heat 1", s: {0: {id: pilotNamed("Anna").id, name: "Anna", mhz: 5658}}}; lineups[sessKey()] = L; saveLineups(); S; }`);
    await t.js("noteRounds = () => {}; 0");   // the mock's timer has flown none of these
    await w.sit("Anna", 0); const S = await flown(2, {1: true}), key = (id, n) => `round/${id}/${S}.${n}`; await calm(t); const at = await rounds(); same("two rounds, one left out", [Object.keys(at).sort(), at[key(A, 1)]?.off, at[key(A, 2)]?.off], [[key(A, 1), key(A, 2)], true, undefined]);
    await w.use(B); await calm(t); same("still there from the other timer", await rounds(), at);
    await flown(1, {}); await calm(t); same("the same number at both", Object.keys(await rounds()).sort(), [key(A, 1), key(A, 2), key(B, 1)].sort());
    const u = await open("rounds-1b", {mock: w.i}); await until("there too", () => u.js(`!!roundsTold["${key(B, 1)}"]`)); await calm(u); await w.use(A); await until("the first one again", () => u.js(`timerId() === "${A}" && online()`));
    await calm(u); same("another browser knows it is left out", await u.js(`[1, 2].map(n => !!roundsTold[roundKey(${S}, n)]?.off)`), [true, false]); same("nothing went", Object.keys(await rounds()).length, 3);
    // As an older page wrote them, without the timer: one of this start, one of the other timer's.
    const b = await t.js("boot()"), {store} = await t.js("({store: kept.store})"), old = {t: 5000, h: 0, s: {0: "anna"}}; await fetch(`${w.at}/api/kept?store=${store}`, {method: "POST", body: [[key(A, 1)], [key(A, 2)], [key(B, 1)], [`round/${S}.7`, {b, ...old, off: true}], [`round/${S}.8`, {b: parseInt(B, 16) * 65536 + 5, ...old}]].map(([k, v]) => `${k}\t${v ? JSON.stringify(v) : ""}`).join("\n")});
    await until("read", () => u.js(`roundsTold[roundKey(${S}, 7)]?.off === true`)); await calm(u); await calm(t); same("left as they are", Object.keys(await rounds()).filter(k => k.split("/").length < 3).sort(), [`round/${S}.7`, `round/${S}.8`]);
    // No room: the other timer's rounds go before anything of this one is refused, the oldest first.
    await fetch(`${w.at}/api/kept?store=${store}`, {method: "POST", body: [1, 2, 3, 4, 5, 6].map(n => `${key(B, n)}\t${JSON.stringify({b: parseInt(B, 16) * 65536 + 5, ...old})}`).join("\n")}); await until("read", () => u.js(`!!kept.items["${key(B, 6)}"]`)); await calm(u); await calm(t);
    const used = JSON.parse((await (await fetch(`${w.at}/api/kept`)).text()).split("\n")[0]).used; await w.set(`kept?max=${used + 20}`); await u.js(`addPerson("Somebody with a long name"); 0`); await calm(u); const left = Object.keys(await rounds()).filter(k => k.startsWith(`round/${B}`)).sort();
    same("some went, the last one stays", [left.length > 0 && left.length < 6, left.at(-1)], [true, key(B, 6)]); same("the new pilot is there", /Somebody/.test(await (await fetch(`${w.at}/api/kept`)).text()), true); same("no fault", [t.errors, u.errors], [[], []]);
  },
  async "several timers: each has one line in the panel, whatever its name, its state and the page's width, and none is taken for another"() {
    const {t, again} = await several("onelines", "four"); await t.js("openPop(true); 0");
    const LISTS = [["Kvalificeringsbanan", "", "Start and finish 1", "Start and finish 2"], ["Donaudampfschifffahrtsgesellsch1", "Donaudampfschifffahrtsgesellsch2", "The gate by the big old tree 32c", "The gate by the big red tree 32c"], ["", "", "Gate", "Gate"], ["Red gate by trees", ""]];
    const bad = (first = "") => t.js(`(() => { ${first}; renderLink(); const out = [], box = e => e.getBoundingClientRect(), R = [...document.querySelectorAll("#pop .mt")], names = R.map(r => r.querySelector("b"));
      for (const r of R) { const W = box(r), b = r.querySelector("b"), s = r.querySelector("small"); if (box(b).height > 24 || box(s).height > 22) out.push("two lines: " + b.textContent);
        for (const e of r.querySelectorAll("b, small, .lk, .pm, .cab")) if (box(e).right > W.right + 1 || box(e).left < W.left || box(e).bottom > W.bottom + 1) out.push("outside: " + (e.className || e.tagName)); if (box(b).bottom > box(s).top + 3) out.push("one over the other"); }
      if (new Set(names.map(b => Math.round(box(b).left))).size > 1 || new Set(R.map(r => Math.round(box(r).height))).size > 1) out.push("not in line");
      const seen = b => [...b.children].map((e, i) => { const n = [...e.textContent], full = e.scrollWidth <= e.clientWidth; if (full) return e.textContent; const c = document.createElement("span"); c.style.cssText = "position:absolute;visibility:hidden;white-space:pre;font:" + getComputedStyle(e).font + ";letter-spacing:" + getComputedStyle(e).letterSpacing; document.body.append(c); let k = 0; while (k < n.length && (c.textContent = n.slice(0, k + 1).join("") + "…", c.offsetWidth <= e.clientWidth)) k++; c.remove(); return n.slice(0, k).join("") + "…"; }).join("");
      const S = names.map(seen); if (new Set(S).size < S.length) out.push("alike: " + S); if (names.some(b => !b.title)) out.push("no whole name"); return out; })()`);
    for (const [w, h] of [[320, 568], [360, 760], [390, 844], [844, 390], [900, 800], [1100, 800], [1300, 900]]) { await t.phone(w, h); await t.js("openPop(true); 0");
      for (const l of LISTS) { same(`${w} x ${h}, ${l.length}: ${l[0]}`, await bad(`const L = ${JSON.stringify(l)}; window.ALL ??= ties.timers; ties.timers = ALL.slice(0, L.length).map((t, i) => ({...t, name: L[i], mine: true}))`), []); } }
    await t.js("ties.timers = ALL; 0"); for (const q of ["up=0", "resting=1", "charge=fast&source=poe", "low=1&bat_pct=4"]) { await again(`timers?id=5D5D5D5D&${q}`); same(`one line: ${q}`, await bad(), []); }
    const joins = `joinAt = performance.now(); followed = {...followed, timers: followed.timers.map(f => ({...f, up: false}))}; st.link.up = false`; same("Connecting", await bad(joins), []); same("said", await t.js(`{ ${joins}; renderLink(); document.querySelector("#pop .mt small").textContent; }`), "Connecting");
    same("what is typed fits", await t.js(`(tieEdit = ties.timers[0].id, /maxlength="16"/.test(tieNamed(ties.timers[0])))`), true); same("no fault", t.errors, []);
  },
  async "no timer answers: the main view says so in the place of the laps, once, and with laps a card does"() {
    const i = serve("--gate"), set = q => fetch(`http://127.0.0.1:${MOCK + i}/mock/${q}`, {method: "POST"}); await until("the mock", () => set("air?empty=1").catch(() => null)); const t = await open("noanswer", {mock: i, path: "?mode=practice&quiet"});
    await until("nobody", () => t.js(`/^Nobody in the air/.test($("pbody").textContent)`), 20000);
    // The middle of the page is drawn a little after the card's turn, once there is something to say.
    await t.js(`{ const draw = tickPractice; let from = 0; tickPractice = fresh => { const x = alerts().find(x => x.id === "link"); if (x && performance.now() - alertSeen.get(x.id) >= ALERT_HOLD_MS) from ||= performance.now(); if (!from || performance.now() - from > 600) draw(fresh); }; } window.CARDS = 0; new MutationObserver(() => { if (/No timer connected/.test($("banner").textContent)) CARDS++; }).observe($("banner"), {childList: true, subtree: true, characterData: true}); 0`); await set("link?up=0"); const said = sel => t.js(`document.querySelector("${sel} .em")?.textContent ?? ""`);
    await until("said", async () => await said("#pbody") === "No timer connected", 20000); same("in no card as well", await t.js(`[$("banner").textContent, /No timer connected/.test($("pop").textContent)]`), ["", false]); await sleep(600); same("not for a moment either", await t.js("CARDS"), 0); same("nothing asks for a drone", await t.js(`/drone|Find my channel/.test($("main").textContent)`), false);
    await t.js("setMode('race')"); await until("in Race", async () => await said("#rows") === "No timer connected"); same("without a table around it", await t.js(`$("cols").hidden`), true);
    await t.js(`location.hash = "#settings"`); await until("a card elsewhere", () => t.js(`/^No timer connected/.test($("banner").textContent)`)); await t.js(`document.querySelector("[data-nav=practice]").click()`);
    await until("back in Practice", async () => await said("#pbody") === "No timer connected"); await set("link?up=1"); await until("heard again", () => t.js(`/^Nobody in the air/.test($("pbody").textContent)`), 20000);
    await t.js(`{ const now = Math.round(timerNow()); addPasses([20000, 9000].map(d => ({boot: boot(), seat: 0, ms: now - d, peak: 3000}))); setPractice({from: 0, stops: []}); renderTiming(); }`); await until("laps", () => t.js(`!!$("pbody").querySelector(".tile")`)); await set("link?up=0");
    await until("then a card", () => t.js(`/^No timer connected/.test($("banner").textContent)`), 20000); same("the laps stay", await t.js(`!!$("pbody").querySelector(".tile")`), true); same("no fault", t.errors, []);
  },
  async "a dongle that does not say which timer its answers are of: laps, pilots and settings as before"() {
    const w = await twoTimers("noid", "pair?scene=one&hear_s=0&no_id=1"); same("not told", await w.t.js("timerId()"), null); await w.sit("Anna", 0); await w.fly(0, 90000, 100000); await until("hers", async () => (await w.laps())[0] === "Anna 10000");
    await until("handed over", () => w.t.js("!keptLate && !keptBusy && kept.tag === keptTag")); await w.set("pair?no_id=0"); await until("told now", () => w.t.js(`timerId() === "1A2B3C4D"`)); await until("taken over", async () => (await w.laps())[0] === "Anna 10000"); same("one start", await w.t.js("Object.keys(prefs.flew).length"), 1); same("no fault", w.t.errors, []);
  },
  async "several timers: all connected at the same time, with a link for each in the corner, the panel and Settings"() {
    const {t, set, settings, corner, lines, again} = await several("crew", "four"), full = "Counts laps, Connected, ";
    await until("the corner", async () => (await corner())[0].length === 4); await until("all", async () => (await corner())[1] === "4 timers"); same("each is told of", (await corner())[2], "Start gate: Connected, Back field: Connected, Long straight: Connected, Hairpin: Connected");
    await again("timers?id=0C0C0C0C&up=0"); await again("timers?id=77E0A102&snr=-12&loss=20&bat_pct=12&low=1"); same("one without a link, one weak", [(await corner())[0].slice(1), (await corner())[1]], ["310", "3 of 4"]);
    await t.js("openPop(true)"); const panel = () => t.js(`[power().bat_pct].concat([...document.querySelectorAll("#pop .mt")].map(e => [".gg text", "b", "small", ".lk"].map(s => e.querySelector(s).textContent.trim()).filter(Boolean).join(" ")))`); const [charge, ...rows] = await panel(); same("the panel", rows, [`${charge} Start gate Counts laps`, "81 Back field Not used yet", "12 Long straight Weak", "– Hairpin No link"]); same("the rest is the one's that counts", await t.js(`[document.querySelector("#pop .mtn").textContent, !!document.querySelector("#pop [data-sys=link]"), !!document.querySelector("#pop [data-sys=rx]")]`), ["Start gate", false, true]);
    await settings(); same("in the menu", await t.js(`tickSetNav(), document.querySelector("[data-sum=link]").textContent`), "3 of 4 connected"); const both = "Add to course + Count laps here", now = await lines();
    same("the one that counts", now[0].startsWith(`Start gate, ${full}`) && now[0].endsWith(", "), true); same("the others", now.slice(1), [`Back field, Not used yet, Connected, 81, ${both}`, `Long straight, Not used yet, Weak, 12, ${both}`, "Hairpin, Not used yet, No link, –, "]);
    same("whose battery", await t.js(`document.querySelector("#s-battery h2").textContent`), "BatteryStart gate"); same("low is red, no link is not: it has no part yet", await t.js(`[!!document.querySelector("#mytimers .mtw:nth-child(3) .pm.low"), document.querySelector("#mytimers .mtw:nth-child(4) .lk").className]`), [true, "lk wait"]);
    // What it runs on: the mark in the ring, and never one that was not told.
    const mark = async q => { await again(`timers?id=5D5D5D5D&${q}`); return t.js(`(e => [e.querySelector(".gg")?.dataset.mark ?? "cable only", e.querySelector(".pm")?.classList.contains("chg") ?? null])(document.querySelector("#mytimers .mtw:nth-child(2) .mt"))`); };
    same("rests", await mark("resting=1"), ["rest", false]); same("not told whether it rests", await mark("resting="), ["batt", false]); same("charges", await mark("source=usb&charge=fast"), ["cable", true]); same("on a cable, charging not told", await mark("source=usb&charge="), ["cable", false]); same("no battery", await mark("battery=0&bat_pct="), ["cable only", null]); same("nothing told", await mark("battery=&source="), ["unk", false]);
    // One of the course without a link is missed: red.
    await set("course?scene=two"); await t.js("readCourse().then(() => renderLink())"); await again("timers?id=5D5D5D5D&up=0"); await until("missed", async () => (await lines())[1] === "Back field, Split times, No link, –, "); same("in red", await t.js(`document.querySelector("#mytimers .mtw:nth-child(2) .lk").className`), "lk bad");
    same("each by its whole name where two are low", await t.js(`(() => { ties.timers.forEach(x => { x.name = ""; }); followed.timers.forEach(x => { x.up = true; x.low = /^(5D|0C)/.test(x.id); }); return alerts().find(x => x.id === "low").title.replaceAll("&#39;", "'"); })()`), "Bruno's timer 2 and Bruno's timer 4: battery low"); same("no fault on the way", t.errors, []);
  },
  async "several timers: what the dongle does not tell, or told a while ago, is not shown, and one timer is as it was"() {
    const {t, settings, corner, lines, again, set} = await several("crewold", "two"); await settings(); await until("two", async () => (await corner())[1] === "2 timers");
    await again("timers?bare=1"); same("connected, but not how well nor on what", [(await corner())[0].slice(1), (await lines())[1]], ["?", "Back field, Not used yet, Connected, –, Add to course + Count laps here"]);
    await again("timers?bare=0"); await t.js(`{ const real = api; window.back = () => { api = real; }; api = (p, ...a) => p === "/api/timers" ? Promise.reject(new TypeError("gone")) : real(p, ...a); } followedGot -= FOLLOWED_MS; renderLink(); tickSetNav()`); same("told too long ago", [(await lines())[1], (await corner())[0].slice(1), await t.js(`document.querySelector("[data-sum=link]").textContent`)], ["Back field, Not used yet, , –, ", "0", "Start gate"]); await t.js("back(); followedAt = -Infinity; askFollowed()"); same("and again", (await corner())[1], "2 timers");
    // A dongle that follows only the one that counts: the other can be chosen, and nothing is said of its link.
    await again("course?follow=none"); await t.js("followed = null; followedAt = -Infinity; askFollowed()"); await until("an older one", () => t.js("followed === false")); same("the corner as with one", [(await corner())[0], (await corner())[2]], ["", ""]); same("to be chosen", (await lines())[1], "Back field, Not used yet, , –, Add to course + Count laps here");
    await set("pair?scene=one"); await until("one timer", () => t.js("ties.timers.length === 1 && online()")); same("as it was", await t.js(`(() => { renderLink(); return [document.querySelectorAll(".mt, .marks, #mytimers .mtd").length, $("mytimers").querySelector("h2").textContent, $("mytimers").querySelector(".pown").textContent.trim(), !!$("mytimers").querySelector("[data-tie=edit][data-id=owner]"), document.querySelector("#s-battery h2").textContent, $("s-course").hidden, !!document.querySelector("#pop .pmrow"), !!document.querySelector("#pop [data-sys=link]")]; })()`), [0, "Timer", "Bruno's timer", true, "Battery", true, true, true]); same("no fault on the way", t.errors, []);
  },
  async "several timers: Add to course and Count laps here, and then the course begins there"() {
    const {t, set, settings, course, corner, lines, press} = await several("crewcourse", "two"), back = "5D5D5D5D", start = "1A2B3C4D", ids = async () => (await course()).timers.map(x => [x.id, x.m].join(" "));
    await settings(); same("no course yet", await t.js(`$("s-course").hidden`), true); await press("course=more"); await until("on it", async () => (await course()).timers.length === 2); await until("shown", async () => /^Back field, Split times, Connected, 81, Count laps here$/.test((await lines())[1])); same("the course is there", await t.js(`$("s-course").hidden`), false); same("nothing more to add", await t.js(`document.querySelectorAll("[data-course=more], [data-course=new]").length`), 0);
    await t.js(`sendCourse("n=2&id0=${start}&name0=Gate&m0=120&id1=${back}&m1=85")`); await until("its lengths", async () => (await ids()).join() === `${start} 120,${back} 85`);
    // Connected at once: the dongle held its link all the time. The rows stay where they are.
    await set("pair?hear_s=0"); await t.js(`window.told = []; new MutationObserver(() => { if (/The course starts at/.test($("s-course").textContent)) told.push([ties.id, inUse()?.id, course.timers.map(x => x.id).join("+"), courseOut, tiesOut].join()); }).observe($("s-course"), {childList: true, subtree: true, characterData: true})`); await press("tie=use", back); await until("the laps are counted there", async () => /^Back field, Counts laps, Connected/.test((await lines())[1])); await until("the course begins there", async () => (await ids()).join() === `${back} 85,${start} 120`); await until("the other has the split times", async () => /^Start gate, Split times, Connected, 81, Count laps here$/.test((await lines())[0])); await until("shown", () => t.js(`/^Back field/.test(document.querySelector("#s-course .crt input").placeholder)`)); same("nothing to be done about it, at any moment", await t.js(`[/The course starts at/.test($("s-course").textContent), told]`), [false, []]);
    same("the place keeps its name", (await course()).timers.map(x => x.name), ["", "Gate"]); same("the corner says so", (await corner())[1], "2 timers"); same("the battery is that one's", await t.js(`document.querySelector("#s-battery h2").textContent`), "BatteryBack field");
    // And back, with a gap until the other one answers.
    await set("pair?hear_s=60"); await press("tie=use", start); await until("connecting", async () => /^Start gate, Counts laps, Connecting/.test((await lines())[0])); same("not all connected, in words", (await corner())[1], "Connecting"); same("the other goes on", (await lines())[1].split(", ")[2], "Connected");
    await t.js(`{ const real = api; window.read = () => { api = real; }; api = (p, ...a) => p.startsWith("/api/state") ? Promise.reject(Object.assign(new Error("reading"), {reading: true})) : real(p, ...a); } joinAt -= JOIN_MS; 0`); await until("still connecting while the dongle reads", () => t.js("joining()")); await t.js("read(); renderLink()"); same("in the corner too", (await corner())[1], "Connecting"); await until("as it was", async () => (await ids()).join() === `${start} 120,${back} 85`);
    await set("pair?hear_s=0"); await t.js("tieDo('do=use&id=" + back + "')"); await until("chosen elsewhere: the course says so", () => t.js(`/The course starts at Gate/.test($("s-course").textContent)`)); await t.js(`document.querySelector("[data-course=turn]").click()`); await until("turned by hand", async () => (await ids())[0] === `${back} 85`);
    // Opened: its name and its owner. In a round nothing of this can be pressed.
    await press("tie=row", start); same("its name and owner", await t.js(`(e => [!!e.querySelector("[data-tie=edit][data-id='${start}']"), !!e.querySelector("[data-tie=edit][data-id=owner]"), document.querySelectorAll("#mytimers [data-tie=edit][data-id=owner]").length])(document.querySelector("#mytimers .mtw"))`), [true, true, 1]);
    await press("tie=edit", start); await t.js(`$("tieform").querySelector("input").value = "Arch"; $("tieform").requestSubmit()`); await until("renamed", async () => /^Arch, /.test((await lines())[0])); await press("tie=row", start); same("shut", await t.js(`document.querySelectorAll("#mytimers [data-tie=edit][data-id=owner]").length`), 0);
    await until("it answers", () => t.js("online() && !!st.race")); await t.js(`command("cmd=start&delay=0")`); await until("a round", () => t.js("inRound()")); await until("held", async () => /Count laps here off$/.test((await lines())[0])); same("no fault on the way", t.errors, []);
  },
  async "several timers: the course begins at the timer just chosen, also when the dongle's next answers are lost or the last change is still on its way"() {
    for (const how of ["lost", "slow", "unread", "stale"]) {
      const {t, i, settings, course, lines, press} = await several(`crew${how}`, "two"), back = "5D5D5D5D", start = "1A2B3C4D", ids = async () => (await course()).timers.map(x => x.id).join();
      await settings(); let till = 0, n = 0;
      if (how === "lost") {
        await press("course=more"); await until("on it", async () => await ids() === `${start},${back}`); await until("shown", async () => /Split times/.test((await lines())[1]));
        lost[i] = (req, res, ask) => { if (req.url === "/api/pair" && req.method === "GET" && Date.now() < till) return n++, req.socket.destroy(); if (req.url === "/api/pair" && req.method === "POST") till = Date.now() + 1200; ask(r => { res.writeHead(r.statusCode, r.headers); r.pipe(res); }); };
      } else if (how === "stale") {   // what the dongle said before it had the course is read after the course itself
        const late = {"/api/state": 600, "/api/course": 300, "/api/pair": 650}; lost[i] = (req, res, ask) => ask(r => setTimeout(() => { n++; res.writeHead(r.statusCode, r.headers); r.pipe(res); }, req.method === "GET" && late[req.url.split("?")[0]] || 0));
        await press("course=more");
      } else if (how === "unread") {   // the change got there, and the answers that tell what the dongle has now are lost
        lost[i] = (req, res, ask) => { if (req.url === "/api/course" && req.method === "GET" && Date.now() < till) return n++, req.socket.destroy(); if (req.url === "/api/course" && req.method === "POST") till = Date.now() + 900; ask(r => { res.writeHead(r.statusCode, r.headers); r.pipe(res); }); };
        await press("course=more");
      } else {
        lost[i] = (req, res, ask) => ask(r => { res.writeHead(r.statusCode, r.headers); r.pipe(res); }, req.url === "/api/course" && req.method === "POST" ? (n++, 700) : 0);
        await press("course=more");
      }
      await press("tie=use", back); await until("the laps are counted there", async () => /^Back field, Counts laps/.test((await lines())[1])); await until(`the course begins there (${how})`, async () => await ids() === `${back},${start}`); if (!n && how !== "unread") throw Error(`Nothing was ${how}`);
    }
  },
  async "several timers: what is changed on the course while the change before it is on its way keeps both"() {
    const {t, i, settings, course} = await several("crewboth", "three"), is = async () => (await course()).timers.map(x => `${x.id} ${x.m ?? "-"}`).join();
    await settings(); const [a, b, c] = await t.js("ties.timers.map(x => x.id)"); await t.js(`sendCourse("n=3&id0=${a}&id1=${b}&id2=${c}")`); await until("three places", () => t.js("document.querySelectorAll('#s-course .crt input').length === 3"));
    lost[i] = (req, res, ask) => ask(r => { res.writeHead(r.statusCode, r.headers); r.pipe(res); }, req.url === "/api/course" && req.method === "POST" ? 600 : 0);
    const up = `document.querySelector("#s-course [data-course=up][data-at='2']").click()`;
    // The last one goes up, and the length after the one in the middle is typed at once: it follows that timer. Pressed twice, it goes up once.
    await t.js(`{ ${up}; ${up}; const e = document.querySelector("#s-course [data-cfar='1']"); e.value = "50"; e.dispatchEvent(new Event("change", {bubbles: true})); } 0`);
    await until("sent", () => t.js("!courseOut && !courseStep")); await sleep(300); await until("sent", () => t.js("!courseOut && !courseStep")); same("both are there", await is(), `${a} -,${c} -,${b} 50`); same("and shown", await t.js(`[...document.querySelectorAll("#s-course [data-cfar]")].map(e => e.value)`), ["", "", "50"]);
  },
  async "several timers: up to four fit on every screen, and a name that is long"() {
    const {t, set, settings, corner} = await several("crewfit", "four"); await until("four", async () => (await corner())[0].length === 4); await settings(); await t.js(`tieDo("do=name&id=5D5D5D5D&name=Behind the old oak tree")`); await t.js(`document.querySelector("#mytimers [data-tie=row][data-id='5D5D5D5D']").click()`);
    const bad = () => t.js(`(() => { const out = [], box = e => e.getBoundingClientRect(), L = box($("live")); if (document.documentElement.scrollWidth > innerWidth) out.push("wider than the screen");
      for (const e of document.querySelectorAll("[data-si=link] .bars")) { const b = box(e); if (b.left < L.left || b.right > L.right || b.top < L.top || b.bottom > L.bottom) out.push("a link outside the button"); let c = e.parentElement.closest(".si"), k = box(c); if (b.left < k.left - 1 || b.right > k.right + 1 || b.top < k.top - 1 || b.bottom > k.bottom + 1) out.push("a link cut off"); }
      for (const e of document.querySelectorAll("#live .si:not(.no)")) if (box(e).left < L.left || box(e).right > L.right) out.push(e.dataset.si + " outside the button");
      if (narrow.matches) { const row = [$("snd"), $("shr"), $("live")].map(box), w = document.querySelector(".brand .wm"), W = box(w), B = box(w.parentElement); if (row.some((r, i) => i && r.left < row[i - 1].right)) out.push("one button over another"); if (W.width && W.top < B.bottom && W.right > row[0].left) out.push("the name under the sound"); }
      const g = document.querySelector("[data-si=batt] .gg"); if (g && box(g).right > box(document.querySelector("[data-si=link] .bars")).left && box(g).bottom > box(document.querySelector("[data-si=link] .bars")).top) out.push("the ring over the links");
      for (const w of document.querySelectorAll("#mytimers .mtw")) { const W = box(w), parts = [".gg", "b", ".lk", ".mtd"].map(s => w.querySelector(s)).filter(Boolean); for (const e of [...parts, ...w.querySelectorAll(".btn, .pen")]) if (box(e).right > W.right + 1 || box(e).left < W.left) out.push(e.className + " outside its row"); const n = box(w.querySelector(".mt b")), l = box(w.querySelector(".lk")); if (n.right > l.left + 1 && n.bottom > l.top + 1) out.push("the name over the link"); }
      return [...new Set(out)]; })()`);
    await until("packs to share", () => t.js("lastPacks().length > 0"), 40000);
    for (const [lt, touch] of [[0, false], [0, true], [1, true]]) { await set(`laprf?client=${lt}`); await until("LiveTime", () => t.js(`!!st.timer.laprf?.client === ${!!lt}`)); await t.js(`document.documentElement.classList.toggle("touch", ${touch})`);
      for (const [w, h] of [[320, 568], [360, 760], [375, 667], [390, 844], [844, 390], [900, 800], [1100, 800], [1300, 900]]) { await t.phone(w, h); await t.js("renderLink()"); await until(`all four, ${w} x ${h}`, async () => (await corner())[0].length === 4); await until("at rest", () => t.js(`![...document.querySelectorAll(".si")].some(e => e.getAnimations().length)`)); if (w <= 720) same("with the share button", await t.js(`$("shr").checkVisibility()`), true); same(`${w} x ${h}${touch ? ", touch" : ""}${lt ? ", LiveTime" : ""}`, await bad(), []); } }
    await set("laprf?client=0"); await t.js(`document.documentElement.classList.remove("touch")`);
    await t.phone(390, 844); same("the two buttons side by side", await t.js(`(b => b.length === 2 && b[0].getBoundingClientRect().top === b[1].getBoundingClientRect().top)(document.querySelectorAll("#mytimers .mtw:nth-child(3) .mtd .btn"))`), true); await t.phone(1300, 900); same("no fault on the way", t.errors, []);
  },
  async "pairing: the way to give a timer away is behind the owner's pen, and no link is said once"() {
    const {t, pair, press} = await tied("giveaway", "one"), words = () => t.js(`document.body.innerText`), quiet = () => t.js(`document.querySelector("#mytimers .tq")?.textContent || ""`);
    await until("its owner", () => t.js(`/Owner/.test($("mytimers").textContent)`)); same("not beside the name", [await quiet(), await t.js(`!!document.querySelector("#mytimers [data-tie=forget]")`)], ["", false]); await press("edit", "owner"); same("behind the pen", await quiet(), "Remove owner"); await press("edit", "owner"); await until("away again", async () => await quiet() === "");
    await fetch(`http://127.0.0.1:${MOCK - PORT + +await t.js("location.port")}/mock/link?up=0`, {method: "POST"}); await until("no link", () => t.js(`/No link/.test($("mytimers").textContent) && alerts().some(x => x.id === "link")`), 20000); await t.js("alertSeen.set('link', -Infinity); renderLink(); 0"); same("said where the timers are, and not above them", /No timer connected/.test(await words()), false);
    await press("edit", "owner"); same("what can be done then", await quiet(), "Forget this timer"); await press("alone"); await until("asked, and why", () => t.js(`/The timer does not answer.*Its owner must then be removed/.test($("mytimers").textContent)`)); same("still there", (await pair()).timers.length, 1); await press("unsure");
    await t.js(`document.querySelector("[data-nav=practice]").click()`); await until("elsewhere it is said", async () => /No timer connected/.test(await words())); same("no fault on the way", t.errors, []);
  },
  async "the dongle's number: where it will be is said before and after it moves, and what stops it"() {
    const {t, api} = await tied("number", "one"), at = `http://127.0.0.1:${MOCK - PORT + +await t.js("location.port")}`, mock = q => fetch(`${at}/mock/${q}`, {method: "POST"}), text = () => t.js(`$("s-address").innerText`), act = a => t.js(`document.querySelector('#s-address [data-act="${a}"]').click()`);
    const pick = n => t.js(`{ const s = document.querySelector("[data-addr]"); s.value = "${n}"; s.dispatchEvent(new Event("change", {bubbles: true})); }`), chosen = () => t.js(`document.querySelector("[data-addr]").value`);
    await until("asked", () => t.js("!!addr")); same("not on an ordinary day", await t.js(`$("s-address").checkVisibility()`), false); await t.js("flipExpert()"); same("with Expert", await t.js(`$("s-address").checkVisibility()`), true); same("its number", await chosen(), "1");
    await pick(2); same("where it will be", /laptimer-2\.local or 192\.168\.72\.1/.test(await text()), true); await act("addrno"); same("left as it was", [await chosen(), (await api("/api/address")).number], ["1", 1]);
    // Not now, and then not after all.
    await t.js(`api("/api/pair", "do=find")`); await pick(2); await act("addrgo"); await until("why not", async () => /A timer is being paired: finish/.test(await text())); same("still the first", await chosen(), "1"); await t.js(`api("/api/pair", "do=cancel")`);
    await mock("address?refuse=a+round+began"); await pick(3); await act("addrgo"); await until("moves", () => t.js("!!addrGone")); await until("it did not", async () => /A round began\./.test(await text()), 20000); same("the first still", await chosen(), "1");
    // Its answer is lost: it can be at either. Then a page opened anew, and it moves.
    await mock("address"); await pick(2); await act("addrgo"); await until("moved", async () => /number 2 now/.test(await text())); await until("out of reach", () => t.js("!reachable"), 20000);
    same("the way there stays, and nobody calls it lost", [/laptimer-2\.local or 192\.168\.72\.1/.test(await text()), await t.js("alerts().length"), await t.js(`document.querySelector("[data-si=link]").textContent`)], [true, 0, "Moved"]); same("no fault", t.errors, []);
    const u = await tied("numberlost", "one"), there = `http://127.0.0.1:${MOCK - PORT + +await u.t.js("location.port")}`; await until("asked", () => u.t.js("!!addr")); await fetch(`${there}/mock/address?lost=1`, {method: "POST"}); await u.t.js("flipExpert(); pickAddress(2); moveAddress()"); await until("either", () => u.t.js(`/did not answer.*laptimer-2\.local.*still at.*laptimer\.local/s.test($("s-address").innerText)`), 20000);
    const old = await tied("numberold", "one"); await fetch(`http://127.0.0.1:${MOCK - PORT + +await old.t.js("location.port")}/mock/address?old=1`, {method: "POST"}); await old.t.js("addr = null; addrAsked = false; flipExpert(); drawAddress()"); await until("no number", () => old.t.js(`addrAsked && $("s-address").hidden`));
  },
  async "a friend's timer: used with one press, without what is its owner's, until the owner takes it back"() {
    const {t, pair, set, press, station} = await tied("friend", "one", "friend=alone"), at = `http://127.0.0.1:${MOCK - PORT + +await t.js("location.port")}`, mock = q => fetch(`${at}/mock/${q}`, {method: "POST"}), page = () => t.js("document.body.innerText"), nav = v => t.js(v === "settings" ? `location.hash = "settings"; 0` : `document.querySelector("[data-nav=${v}]").click()`), own = "1A2B3C4D", his = "77E0A102";
    await t.js("prefs.expert = true; savePrefs(); renderSettings(); askFollowed(); 0"); await sleep(400); same("nothing of it while one's own answers", /Friends'|Kalle/.test(await page()), false); await t.js("window.WAS = boot(); 0");
    await mock("link?up=0"); await until("in the list", () => t.js(`/Friends' timers.*Kalle's timer.*Free to use/.test($("mytimers").textContent)`)); await nav("practice"); await until("said with a button", () => t.js(`[...document.querySelectorAll("[data-tie=guest]")].some(e => e.offsetParent && e.textContent === "Use Kalle's timer")`)); same("said once", (await page()).match(/Use Kalle's timer/g).length, 1);
    // It does not answer: said, and offered again.
    await set("fail=joining&why=it+did+not+answer"); await press("guest", his); await until("why", () => t.js(`$("toast").textContent === "It did not answer."`)); same("still one's own", (await pair()).id, own);
    await until("offered again", () => t.js(`!!document.querySelector("[data-tie=guest]:not(:disabled)")`)); await press("guest", his); await until("in use", () => t.js("theirs() && online() && !!st.slots"), 20000); same("one press, nothing asked", (await pair()).mock.map(x => x.do), ["guest", "guest"]); same("its own laps", await t.js("boot() !== WAS && passes.every(p => p.boot === boot() || p.boot === WAS)"), true);
    await nav("settings"); await until("no page for what is its owner's", () => t.js(`setPages().map(x => x[0]).join() === "pilots,callouts${SPOTIFY ? ",music" : ""},link,sim,update,channels,race"`)); await press("row", his); same("nor a name, a restart or an off", await t.js(`[!!document.querySelector('[data-tie=edit][data-id="${his}"]'), $("s-restart")?.hidden ?? true, $("s-off").hidden, tmDiff()]`), [false, true, true, false]);
    same("and the dongle would not", await t.js(`api("/api/cmd", "cmd=detect&mode=auto").then(() => "", e => e.message)`), "only its owner may"); await inFront(t); await nav("signal"); await until("its own one is read as well", () => t.js(`!!mates.get("${own}")?.st?.slots`), 20000); same("Sync leaves how it finds passes alone", await t.js(`mates.get("${own}").st.detect.mode = "auto", syncItems("${own}", "${his}", true).filter(x => x.about === "detect").length`), 0);
    // Its owner takes it back: this dongle's own again, and it says so once.
    await nav("practice"); await set("friend=taken"); await until("said", () => t.js(`$("toast").textContent === "Kalle took the timer back. Bruno's timer counts laps now"`)); await until("one's own", () => t.js(`inUse()?.id === "${own}" && !theirs()`)); await nav("settings"); await until("all pages again", () => t.js(`setPages().some(x => x[0] === "detect")`)); same("no fault on the way", t.errors, []);
  },
  async "a friend's timer: found in a search, with why it cannot be used, and for a dongle without one of its own"() {
    const {t, pair, set, press} = await tied("friends", "one", "friend=round&find_s=2"), text = () => t.js(`$("mytimers").textContent`), at = MOCK - PORT + +await t.js("location.port"), up = v => fetch(`http://127.0.0.1:${at}/mock/link?up=${v}`, {method: "POST"});
    await press("search"); await until("why", async () => /Kalle's timer *In a round/.test(await text())); same("no button that does nothing", await t.js(`document.querySelectorAll("#mytimers [data-tie=guest]").length`), 0); await until("over", async () => (await pair()).step === "idle");
    for (const [why, say] of [["old", "Needs an update"], ["own", "Only Kalle can use it"], ["round", "In a round"], ["update", "Is being updated"]]) { await set(`friend=${why}`); await t.js("followedAt = -Infinity; 0"); await until(why, async () => (await text()).includes(`Kalle's timer${say}`)); }
    // It can be used, whoever is there: when its owner flew, or that somebody has it now.
    for (const [q, say] of [["flew_s=20", "Kalle flew just now"], ["flew_s=240", "Kalle flew 4 min ago"], ["used=1&flew_s=240", "Somebody uses it"], ["", "Free to use"]]) { await set(`friend=alone&${q}`); await t.js("followedAt = -Infinity; 0"); await until(say, async () => (await text()).includes(`Kalle's timer${say}`)); same("with its button", await t.js(`document.querySelectorAll("#mytimers [data-tie=guest]").length`), 1); }
    await t.js("followedAt = -Infinity; 0"); await press("guest", "77E0A102"); await until("used from the search", () => t.js("theirs() && online()"), 20000); await until("at the timers", () => t.js("!tieSub"));
    await up(0); await set("scene=none"); await set("friend=alone"); await until("no owner", () => t.js(`!inUse()`)); await t.js(`document.querySelector("[data-nav=practice]").click()`); await until("offered without one of its own", () => t.js(`!!$("out")?.querySelector("[data-tie=guest]")`), 20000); await press("guest", "77E0A102"); await until("its timer", () => t.js("theirs()"), 20000); await up(1); await until("the only one", () => t.js("theirs() && ties.timers.length === 1 && online()"), 20000);
    await t.js(`location.hash = "settings"; 0`); await press("forget", "77E0A102"); await until("done with it", async () => !(await pair()).timers.length); same("no fault on the way", t.errors, []);
  },
  async "one's own timer that a friend uses: who, what it means for the laps, taken back with one press, and a round to its end"() {
    const {t, pair, set, press} = await tied("visitor", "one"), own = "1A2B3C4D", nav = v => t.js(v === "settings" ? `location.hash = "settings"; 0` : `document.querySelector("[data-nav=${v}]").click()`), body = () => t.js("document.body.innerText.replace(/\\s+/g, ' ')"), acts = () => t.js(`[...document.querySelectorAll("[data-tie=take],[data-tie=stop]")].filter(e => e.offsetParent).map(e => e.dataset.tie).join()`), asked = async () => (await pair()).mock.map(x => x.do).join();
    await set("guest=Alex&off=5658,5732"); await until("in the list", () => t.js(`/Alex uses it.*Your laps come when you take it back. R1 and R3 are not counted now./.test($("mytimers").textContent)`)); same("one press", await acts(), "take"); same("not a lost link", await t.js(`alerts().some(x => /guest|link/.test(x.id))`), false);
    await nav("practice"); await until("in place of the laps", async () => /Alex uses the timer ?Your laps come when you take it back. R1 and R3 are not counted now. ?Take it back/.test(await body())); same("said once", (await body()).match(/Alex uses/g).length, 1); await press("take", own); await until("back", () => t.js("!inUse().guest && online()"), 20000); same("asked once", await asked(), "take");
    // In a round: taken back when it is over, or stopped now.
    await set("guest=Alex&round=1&off="); await until("in a round", async () => /Alex is in a round ?Your laps come when you take it back. Some of your channels may not be counted now. ?Take it after the round ?Stop the round/.test(await body())); await until("nothing of one's own runs", async () => JSON.stringify(await t.js(`[$("p-say").textContent, $("p-time").textContent, $("p-dot").hidden, tvView().clock]`)) === '["Not counting","–",true,null]'); same("the same words in the list", await t.js(`[...document.createRange().createContextualFragment(guestBtns(inUse(), "")).querySelectorAll("button")].map(b => b.textContent)`), ["Take it after the round", "Stop the round"]); await press("take", own); await until("it waits", async () => /It is yours when the round is over/.test(await body()) && await acts() === "stop"); same("the round goes on", (await pair()).step, "idle");
    await t.js(`location.hash = "#update"; 0`); await until("nor asked to turn on what a friend uses", async () => /Alex is in a round take it back first/.test(await body()) && !/turn timer on|does not answer/.test(await body())); await nav("practice");
    await set("guest=Alex&round=0"); await until("back after the round", () => t.js("!inUse().guest && online()"), 20000);
    await set("guest=Alex&round=1"); await press("stop", own); await until("asked at once", async () => (await pair()).step === "stopping"); await until("back again", () => t.js("!inUse().guest && online()"), 20000);
    await nav("race"); const start = () => t.js(`[document.querySelector("#panel .main")?.disabled, $("p-state")?.textContent]`); await until("ready", async () => JSON.stringify(await start()) === '[false,"Ready"]'); await set("start=old"); await until("why", async () => JSON.stringify(await start()) === '[true,"Needs an update"]'); await set("start=1"); await until("ready again", async () => (await start())[0] === false); same("no fault on the way", t.errors, []);
  },
  async "a friend's timer: one's pilots get the seats that are not its owner's, and sit as before on one's own afterwards"() {
    const {t, set, press} = await tied("seats", "one", "friend=alone&seats=&empty=1"), at = `http://127.0.0.1:${MOCK - PORT + +await t.js("location.port")}`, his = "77E0A102", cmd = q => fetch(`${at}/api/cmd`, {method: "POST", body: q}), nav = v => t.js(`document.querySelector("[data-nav=${v}]").click()`);
    const on = () => t.js(`[slotsNow().map(s => s.on ? s.mhz : 0), prefs.seated.map(nameOf)]`), sits = async () => (await on())[1].flatMap((n, i) => n ? [n + i] : []).join();
    await t.js(`{ prefs.profiles = []; prefs.seated = Array(8).fill(""); savePrefs(); for (const [n, i] of [["Anna", 0], ["Erik", 1]]) sit(addPerson(n).id, i); } 0`); await nav("practice"); same("at home", await sits(), "Anna0,Erik1"); const mhz = await t.js("[slotsNow()[0].mhz, slotsNow()[1].mhz]");
    const use = async () => { await t.js("tieGo('guest', '77E0A102'); 0"); await until("used", () => t.js("theirs() && online() && !!st.slots && timerId() === ties.id"), 20000); };
    await set("friend=alone"); await t.js("tieDo('do=find')"); await until("near", () => t.js("friends().length > 0"), 20000); await use(); await sleep(1500); same("until the timer has told whose they are, nobody is put anywhere", await t.js("[seatsWait(), !!seatWay, flownBy({seat: 0, ms: timerNow(), boot: boot()}, []) || '']"), [true, false, ""]);
    // Kalle's three: two other channels where Anna and Erik sit at home, and Anna's own on the third.
    for (const [i, f] of [[0, 5740], [1, 5769], [2, mhz[0]]]) await cmd(`cmd=slot&seat=${i}&on=1&mhz=${f}&t=3200&timer=${his}`); await set("seats=7"); await until("they sit", () => t.js("!seatsWait() && !seatWay"), 20000);
    const [slots, who] = await on(), k = who.indexOf("Erik"); same("Anna where her channel is", who[2], "Anna"); same("Erik on a free one, with his channel", [k > 2, slots[k]], [true, mhz[1]]); same("Kalle's as they were", slots.slice(0, 3), [5740, 5769, mhz[0]]);
    await nav("race"); same("the race is theirs, and Kalle's laps go on", await t.js("[raceNeeds(), jobsFor(raceNeeds()).length, racePilots().map(p => p.name)]"), [[2, k], 0, ["Anna", "Erik"]]);
    await set("friend=taken"); await until("one's own", () => t.js("!theirs() && online() && !seatsWait()"), 20000); same("as before", await sits(), "Anna0,Erik1"); same("and their channels", await t.js("[slotsNow()[0].mhz, slotsNow()[1].mhz]"), mhz);
    // All eight are Kalle's: one has to go, and that is said.
    await nav("practice"); await set("friend=alone&seats="); await t.js("followedAt = -Infinity; 0"); await until("near again", () => t.js("friends().length > 0"), 20000); await use(); for (let i = 0; i < 8; i++) await cmd(`cmd=slot&seat=${i}&on=1&mhz=${5740 + 20 * i}&t=3200&timer=${his}`); await set("seats=255"); await until("they sit again", () => t.js("!seatsWait() && !seatWay"), 20000); await until("said", () => t.js(`/No channel was free. Kalle's F\\d and F\\d are not counted now/.test($("toast").textContent)`)); same("each on the own channel", await t.js("prefs.seated.flatMap((id, i) => id ? [slotsNow()[i].mhz] : []).sort()"), [...mhz].sort()); same("no fault on the way", t.errors, []);
  },
  async "a friend's timer that is gone says why, and a round that a restart ended is not only lost"() {
    const {t, set} = await tied("gone", "one", "friend=alone&seats=7"), use = async () => { await until("near", () => t.js("friends().length > 0"), 20000); await t.js("tieGo('guest', '77E0A102'); 0"); await until("used", () => t.js("theirs() && online() && !!st.slots && timerId() === ties.id && !seatsWait()"), 20000); }, back = () => until("one's own", () => t.js("!theirs() && online()"), 20000);
    await t.js("tieDo('do=find')"); await t.js(`document.querySelector("[data-nav=race]").click()`);
    for (const [why, say] of [["other", "Somebody else uses Kalle's timer now"], ["silent", "Kalle's timer did not answer for a long time"], ["restart", "Kalle's timer restarted"]]) { await use(); await set(`friend=${why}`); await until(why, () => t.js(`$("toast").textContent === ${JSON.stringify(`${say}. Bruno's timer counts laps now`)}`)); await back(); await set("friend=alone"); await t.js("followedAt = -Infinity; 0"); }
    await use(); await t.js(`command("cmd=start&delay=0")`); await until("a round", () => t.js("inRound() && roundThere?.id === '77E0A102'"), 20000); await set("friend=restart"); await until("said, with the way back", () => t.js(`/Kalle's timer restarted, and the round ended.*Use Kalle's timer/.test(alerts().filter(x => x.id === "roundcut").map(x => (x.title + x.text).replace(/<[^>]*>/g, "").replaceAll("&#39;", "'")).join())`)); await back(); await use(); await until("over", () => t.js(`!alerts().some(x => x.id === "roundcut")`)); same("no fault on the way", t.errors, []);
  },
  async "only my own timers: one switch, off at first, and which timer has not been told yet"() {
    const {t, pair, set, press} = await tied("onlyown", "two", "friend=alone"), at = `http://127.0.0.1:${MOCK - PORT + +await t.js("location.port")}`, row = () => t.js(`(e => e && [e.getAttribute("aria-checked"), e.closest(".srow").querySelector("small").textContent])(document.querySelector("#mytimers [data-tie=only]"))`);
    await until("off", async () => (await row())?.[0] === "false"); await t.js("tieDo('do=find')"); await until("a friend's near", () => t.js("friends().length === 1"), 20000); await fetch(`${at}/mock/timers?id=5D5D5D5D&up=0`, {method: "POST"});
    await press("only"); await until("on, and one not told", async () => JSON.stringify(await row()) === '["true","Not told yet: Back field"]'); await until("nobody else's", () => t.js("friends().length === 0"), 20000); same("on the dongle", (await pair()).only_own, true);
    await fetch(`${at}/mock/timers?id=5D5D5D5D&up=1`, {method: "POST"}); await until("told", async () => (await row())[1] === "Friends cannot use yours, nor you theirs", 20000); await press("only"); await until("off again", async () => (await row())[0] === "false"); same("no fault on the way", t.errors, []);
  },
  async "setup: from the timer's name to Practice: who flies, whose drone is heard, the goggles and the voice"() {
    const {t, air, said, press, goggles, owner, named, added} = await tied("setup", "new", "", false, {kind: "robot"}); await air("empty=1"); await t.js("performance.now() > NAMES_LATER_MS || 0");
    const su = async (act, id) => { const s = `#pair [data-su="${act}"]${id ? `[data-id="${id}"]` : ""}:not(:disabled)`; await until(`the button ${act}`, () => t.js(`(e => !!e && (e.click(), true))(document.querySelector('${s}'))`)); }, left = () => t.js(`keepRead("c5setup")`), names = () => t.js("people().map(p => p.name)"), all = steps => SPOTIFY ? steps : steps.slice(0, -1), far = () => t.js(`[...document.querySelectorAll(".howfar i")].map(e => +e.classList.contains("was")).join("")`);
    const type = v => t.js(`{ const i = document.querySelector("#setwho input"); i.value = ${JSON.stringify(v)}; 0 }`), words = () => t.js(`[...document.querySelectorAll("#pair .words > :not(h1)")].map(e => e.textContent.trim()).join("|")`);
    await press("first"); await added(); await owner("Bo"); await named(undefined, null); await said("Who else flies?"); same("the first of all", await far(), all("10000")); same("the owner stands there", [await t.js(`document.querySelector("#setwho .crew").textContent`), await t.js(`document.querySelector("#setwho .go").textContent`)], ["Bo", "Only me"]);
    await type(" "); await su("add"); await type("Anna"); await t.js(`$("setwho").requestSubmit()`); await type("Lars"); await su("add"); await until("four words", () => t.js(`document.querySelector("#setwho .go").textContent === "Next"`)); await su("drop", await t.js(`pilotNamed("Anna").id`)); same("one taken away", await names(), ["Bo", "Lars"]); await type("Kim"); await su("crewed");
    await said("Turn on your drone"); same("one typed and not added is not lost", await names(), ["Bo", "Lars", "Kim"]); same("the second", [await far(), await left()], [all("11000"), `channel,goggles,voice${SPOTIFY ? ",spotify" : ""}`]);
    const from = Date.now(); await air("fly=5769"); await said("Who is this?"); console.log(`      asked ${((Date.now() - from) / 1000).toFixed(1)} s after the drone came on`); same("its channel and its colour", await t.js(`[document.querySelector(".heardon").textContent, document.querySelector("#pair .pic.tinted").style.getPropertyValue("--hue") === COLORS[slotsNow().findIndex(s => s.on && s.mhz === 5769)]]`), ["R4", true]);
    await su("nobody"); await said("Turn on your drone"); await sleep(1500); await said("Turn on your drone"); await air("fly=5658"); await said("Who is this?"); same("another one", await t.js(`document.querySelector(".heardon").textContent`), "R1"); await su("seat", await t.js(`pilotNamed("Lars").id`));
    await said("Lap times in your goggles"); same("he sits there", await t.js(`nameOf(prefs.seated[slotsNow().findIndex(s => s.on && s.mhz === 5658)])`), "Lars"); same("whose they are", await t.js(`[...document.querySelectorAll("#pairgog .crew button")].map(e => e.textContent + e.ariaPressed)`), ["Botrue", "Larsfalse", "Kimfalse"]);
    await su("phrase", await t.js(`pilotNamed("Lars").id`)); await t.js(`{ const i = $("pairgog").querySelector("input[aria-label]"); i.value = "a phrase"; i.dispatchEvent(new Event("input", {bubbles: true})); $("pairgog").requestSubmit(); }`); await said("Saved for Lars"); same("his alone", [(await goggles()).pilots, /a phrase/.test(await t.js("document.body.innerHTML + JSON.stringify({...localStorage})"))], [[await t.js(`pilotNamed("Lars").id`)], false]);
    await su("test"); await until("a line sent", async () => (await goggles()).mock.asked.some(x => /test/.test(JSON.stringify(x)))); await su("skip"); await said("Hear your pilots' names"); same("the voice", await far(), all("11110")); same("what it is", await words(), "A natural voice says who it was. 0 MB, once. Needs internet.|Not nowDownload"); same("nothing fetched yet", nameFiles.asked.filter(x => x[0] === "setup"), []);
    try { nameFiles.how.setup = {model: "stuck"}; await su("fetch"); await until("under way", async () => await words() === "|0 of 0 MBKeep this page open|CancelNext"); await t.js(`namesAt = -Infinity; stopNames(); namesNow("none"); 0`); nameFiles.how.setup = refused; await until("offered again", async () => /Download$/.test(await words())); await su("fetch"); await until("why", async () => await words() === "There is no internet.|Not nowTry again"); nameFiles.how.setup = {}; await t.js("namesAt = -Infinity; 0"); await su("fetch"); await said("Ready"); } finally { delete nameFiles.how.setup; }
    same("a name can be heard", await t.js(`!!madeName(nameOffer().p) && document.querySelector(".spoken b").textContent === nameSays(nameOffer().p)`), true); await su("skip"); if (SPOTIFY) { await said("Connect Spotify?"); same("the last", await far(), "11111"); await su("skip"); } await until("ready to fly", () => t.js(`!$("pair") && view === "timing" && mode === "practice" && !location.hash`)); same("nothing left", [await left(), await t.js("setupLeft()")], ["", []]);
    await t.js(`location.hash = "settings"; 0`); await until("Settings", () => t.js(`!!$("finish")`)); await sleep(500); same("and nothing said of it", await t.js(`$("finish").textContent`), ""); same("no fault on the way", t.errors, []);
  },
  async "setup: whoever has it all already is asked for nothing, and one more timer brings only what is missing"() {
    const {t, i, set, said, press, named} = await tied("setall", "one"), at = `http://127.0.0.1:${MOCK + i}`, finish = () => t.js(`$("finish").textContent`), next = "0C0C0C0C", add = async () => { await press("search"); await press("blink", next); await said("Same on the timer?"); await press("add"); };
    // A dongle in use since before there was a setup.
    await t.js(`{ addPerson("Bruno"); addPerson("Anna"); sit(pilotNamed("Anna").id, 0); 0 }`); await fetch(`${at}/api/goggles`, {method: "POST", body: "pilot=other-1&uid=1,2,3,4,5,6"}); await t.js("askGog()"); await sleep(800); same("nothing in Settings", [await finish(), await t.js(`[keepRead("c5setup"), !!$("pair")]`)], ["", [null, false]]);
    await reloaded(t); await until("again", () => t.js(`online() && !!$("finish") && !!document.querySelector("#mytimers .card")`)); same("nor after a reload", [await finish(), await t.js(`!!$("pair")`)], ["", false]);
    await add(); await named("Back field", "who,channel,goggles,voice"); await until("straight to Settings", () => t.js(`!$("pair") && view === "settings"`)); same("nothing left", [await finish(), await t.js("setupLeft()")], ["", []]);
    // Somebody alone, without a phrase: only that is asked for, and Spotify, which nobody had before.
    await t.js(`keepWrite("c5setup", null); 0`); await set("scene=one"); await fetch(`${at}/api/goggles`, {method: "POST", body: "pilot=other-1&forget=1"}); await t.js("gog = null; 0"); await until("one", () => t.js("ties.timers.length === 1")); await add(); await named("Back field", null); await said("Lap times in your goggles"); same("two steps, or one that is not counted", await t.js(`document.querySelectorAll(".howfar i").length`), SPOTIFY ? 2 : 0); await t.js(`document.querySelector('#pair [data-su="skip"]').click(); 0`); if (SPOTIFY) { await said("Connect Spotify?"); await t.js(`document.querySelector('#pair [data-su="skip"]').click(); 0`); }
    await until("Practice", () => t.js(`!$("pair") && view === "timing"`)); same("not asked for again", await t.js("setupLeft()"), []); same("no fault", t.errors, []);
  },
  async "setup: what is left when it is closed half way stands in Settings, also after a reload and in another tab"() {
    const {t, i, air, said, press, owner, named, added} = await tied("sethalf"), finish = x => x.js(`$("finish")?.textContent`), su = (x, act) => x.js(`document.querySelector('#pair [data-su="${act}"]').click(); 0`); await air("empty=1");
    await press("first"); await added(); await owner("Bruno"); await named(undefined, null); await said("Who else flies?"); await su(t, "crewed"); await said("Turn on your drone"); await reloaded(t); await until("again", () => t.js(`online() && !!$("finish")`)); await until("the line", async () => await finish(t) === `Finish setupChannel, goggles${SPOTIFY ? ", Spotify" : ""}`); same("not by itself", await t.js(`!!$("pair")`), false);
    const b = await open("sethalf", {mock: i, path: "?mode=practice&quiet#settings"}); await until("in the other tab too", async () => await finish(b) === `Finish setupChannel, goggles${SPOTIFY ? ", Spotify" : ""}`);
    const h1 = x => x.js(`document.querySelector("#pair .words h1")?.textContent`); await t.js(`document.querySelector("#finish button").click(); 0`); await until("goes on where it was", async () => await h1(t) === "Turn on your drone"); await b.js(`document.querySelector("#finish button").click(); 0`); await until("the same there", async () => await h1(b) === "Turn on your drone");
    await air("fly=5732"); await until("both ask", async () => await h1(t) === "Is this Bruno?" && await h1(b) === "Is this Bruno?"); await su(b, "seat"); await until("both go on", async () => await h1(b) === "Lap times in your goggles" && await h1(t) === "Lap times in your goggles", 20000); same("one seat", await t.js("prefs.seated.filter(Boolean).length"), 1);
    await su(b, "skip"); if (SPOTIFY) { await until("the last there", async () => await h1(b) === "Connect Spotify?"); await su(b, "skip"); } await until("over there", () => b.js(`!$("pair")`)); await t.js(`document.querySelector("[data-nav=signal]").click(); 0`); same("closed", await t.js(`!!$("pair")`), false); await t.js(`location.hash = "settings"; 0`); await until("nothing left here either", async () => await finish(t) === ""); same("no fault", [...t.errors, ...b.errors], []);
  },
  async "setup: a timer that goes silent while the drone is waited for is said, and the step goes on by itself or is skipped"() {
    const {t, i, air, said, press, lose, owner, named, added} = await tied("setquiet"), at = `http://127.0.0.1:${MOCK + i}`, sub = () => t.js(`document.querySelector("#pair .words .sub")?.textContent`), link = q => fetch(`${at}/mock/link?${q}`, {method: "POST"}); await air("empty=1");
    await press("first"); await added(); await owner("Bruno"); await named(undefined, "channel"); await said("Turn on your drone"); await until("it listens", async () => await sub() === "The timer finds its channel.");
    await link("up=0"); await until("silent", async () => await sub() === "The timer is not heard yet.", 20000); await air("fly=5695"); await sleep(1500); same("still the same question", await t.js(`document.querySelector("#pair .words h1").textContent`), "Turn on your drone"); await link("up=1"); await said("Is this Bruno?");
    await link("up=0"); await until("taken back while it is silent", async () => await sub() === "The timer is not heard yet.", 20000); await link("up=1"); await said("Is this Bruno?");
    lose("silent"); await until("the dongle", () => t.js(`!!document.querySelector("#pair .paway")`), 20000); lose(); await until("back", () => t.js(`!document.querySelector("#pair .paway")`), 20000); await link("up=0"); await until("silent again", async () => await sub() === "The timer is not heard yet.", 20000);
    await t.js(`document.querySelector('#pair [data-su="skip"]').click(); 0`); await until("Practice", () => t.js(`!$("pair") && view === "timing"`)); same("nobody was put anywhere", await t.js("prefs.seated.filter(Boolean)"), []); same("no fault", t.errors, []);
  },
  async "setup: Spotify comes last, says what is wrong at the way back, and ends in Practice with the music"() {
    const {t, i, said} = await tied("spot", "one", "", false, {first: IN_FRONT}), s = tunes(i), press = act => t.js(`document.querySelector('#pair [data-su="${act}"]').click(); 0`), sub = () => t.js(`(e => [e.getAttribute("role"), e.textContent])(document.querySelector("#pair .sub"))`).catch(() => []), told = text => until(text, async () => (([role, x]) => role === "alert" && x === text)(await sub()), 20000);
    await reloaded(t); await until("the page", () => t.js(`ties !== null && online() && !!$("finish")`), 20000); await t.js(`addPerson("Bruno"); keepWrite("c5setup", "spotify"); 0`); await until("the line", () => t.js(`$("finish").textContent === "Finish setupSpotify"`)); await t.js(`document.querySelector("#finish button").click(); 0`); await said("Connect Spotify?");
    same("before Connect: who can, and what is kept", [/Premium, and your account added by whoever gave you the timer\.$/.test((await sub())[1]), await agreed(t, "#pair .agree"), s.signin], [true, AGREED, null]);
    s.no = true; await press("spot"); await told("Spotify was not connected: the answer there was no."); same("our app, an address without the code, and another try", [s.signin.client_id, await t.js("location.hash + location.search"), await t.js(`document.querySelector('#pair [data-su="spot"]').textContent`), await agreed(t, "#pair .agree")], [OUR_APP, "#settings", "Try again", AGREED]); s.no = false;
    // Not on the list, in the words of Spotify's pages and in those people have met. Every other 403 is another matter.
    const LIST = "This Spotify account is not added yet. Ask whoever gave you the timer to add it."; for (const [body, want] of [["Check settings on https://developer.spotify.com/dashboard, the user may not be registered.", LIST], [{error: {status: 403, message: "Player command failed: Premium required", reason: "PREMIUM_REQUIRED"}}, "This needs Spotify Premium."], ["User not registered in the Developer Dashboard", LIST], ["Active premium subscription required for the owner of the app.", "Spotify does not allow that right now."]]) { s.barred = body; const n = s.signedIn; await press("spot"); await until("signed in there", () => s.signedIn > n, 20000); await told(want); same("not connected", await t.js("spotIn()"), false); }
    same("after the list Spotify asks who it is", s.signin.show_dialog, "true"); s.barred = ""; s.slow = 600; await press("spot"); await until("meanwhile", () => t.js(`document.querySelector("#pair h1")?.textContent === "Connecting"`).catch(() => false), 20000); await said("Spotify is connected"); s.slow = 0; await press("skip"); await until("Practice", () => t.js(`!$("pair") && view === "timing" && mode === "practice"`));
    await until("what plays, as text", () => t.js(`!$("music").hidden && $("mustitle").textContent === "One <b>bold</b>"`)); same("nothing left, and covers without cookies", [await t.js("setupLeft()"), await t.js(`$("musart").crossOrigin`)], [[], "anonymous"]); same("no fault", t.errors, []);
  },
  async "music: Settings connect, and an account that is taken off the list later is signed out and told"() {
    const {t, i} = await tied("spotset", "one", "", false, {first: IN_FRONT}), s = tunes(i), has = () => t.js(`["connect", "out"].map(a => document.querySelector('[data-mus="' + a + '"]')?.textContent ?? "").concat(document.querySelector("#musbox .agree")?.checkVisibility() ?? false)`), press = act => t.js(`document.querySelector('[data-mus="${act}"]').click(); 0`), alert = () => t.js(`document.querySelector("#musbox [role=alert]").textContent`).catch(() => ""), LIST = "This Spotify account is not added yet. Ask whoever gave you the timer to add it.", kept = () => t.js(`[localStorage, sessionStorage].flatMap(b => Object.keys(b)).filter(k => /^(c5spot|mus)/.test(k)).sort()`);
    await reloaded(t); await until("the page", () => t.js(`ties !== null && online()`), 20000); await t.js(`location.hash = "settings"; 0`); await until("Settings", () => t.js(`!!document.querySelector('[data-goto="music"]')`)); await t.js(`document.querySelector('[data-goto="music"]').click(); 0`); await until("Music", () => t.js(`!!document.querySelector('[data-mus="on"]')`)); await sleep(500); same("nothing is kept for somebody who has not connected", await kept(), []); await press("on");
    same("who can, and what is kept, before Connect", [await has(), await t.js(`/must first be added by whoever gave you the timer/.test($("musbox").textContent)`), await agreed(t, "#musbox .agree")], [["Connect", "", true], true, AGREED]); s.barred = NOT_ADDED; await press("connect"); await until("not on the list", async () => await alert() === LIST, 20000); same("not connected", [await has(), await agreed(t, "#musbox .agree")], [["Connect", "", true], AGREED]);
    s.barred = ""; await press("connect"); await until("connected", () => t.js(`!!document.querySelector('[data-mus="out"]') && $("mustitle").textContent === "One <b>bold</b>"`).catch(() => false), 20000); await t.js(`spot.set("until", 0); musWake(); 0`); await until("renewed", () => s.renewed.length === 1); same("with the same app", [s.renewed[0], await t.js("spotIn()")], [OUR_APP, true]);
    s.barred = NOT_ADDED; await t.js("musWake(); 0"); await until("signed out", async () => !await t.js("spotIn()") && await alert() === LIST); same("the way on", (await has())[0], "Connect"); const n = s.asked; await t.js("musWake(); 0"); await sleep(1500); same("asked no more", s.asked, n); s.barred = "";
    await press("connect"); await until("connected again", () => t.js(`!!document.querySelector('[data-mus="out"]')`).catch(() => false), 20000); same("before Disconnect", await kept(), ["c5spot.access", "c5spot.asked", "c5spot.refresh", "c5spot.set", "c5spot.until"]);
    await t.js(`for (const [k, v] of Object.entries({strikes: 2, wait: Date.now() + 60000, quota: 1, duck: JSON.stringify({tab: "another", own: "another", t: Date.now(), id: "d", from: 60, to: 42, at: 42, sent: 42})})) spot.set(k, v); keepWrite("musTab", "another", true); 0`);
    await press("out"); await until("disconnected", async () => (await has())[0] === "Connect"); await sleep(1500); same("only what was chosen in Settings stays", [await kept(), await t.js("spotIn()")], [["c5spot.set"], false]);
    await t.js(`musDuck = {down: true, there: false, id: "d", from: 60, to: 42, at: 51, sent: 51}; musKeep(); 0`); same("nor from a tab that was turning the music down, and was answered after that", await kept(), ["c5spot.set"]); await t.js("musDuck = null; 0"); same("no fault", t.errors, []);
  },
  async "music: without a Client ID in the page Spotify is nowhere, also for somebody who was signed in"() {
    same("32 letters and digits, or empty", /const SPOT_APP = "([0-9a-f]{32})?";/.test(readFileSync(join(DIR, "../../web/js/spotify.js"), "utf8")), true);
    const {t, i} = await tied("nospot", "one", "", false, {first: IN_FRONT}), s = tunes(i, ""); await t.js(`for (const [k, v] of Object.entries({refresh: "refresh", access: "old", until: 0})) spot.set(k, v); keepWrite("c5setup", null); 0`); await reloaded(t); await until("the page", () => t.js(`ties !== null && online() && !!$("again")?.firstChild`), 20000);
    same("not in Settings, nor in the setup", await t.js(`setupBegin(); [document.querySelector("#setwrap").textContent.includes("Spotify"), !!document.querySelector('[data-goto="music"]'), setupKept().includes("spotify"), $("again").querySelector("small").textContent]`), [false, false, false, "Pilots, channel, goggles, voice"]);
    await t.js("flipExpert(); 0"); same("nor with Expert", await t.js(`!!document.querySelector('[data-goto="music"]')`), false); await t.js("musWake(); goTo('race'); 0"); await sleep(1200); same("nothing in the corner, and nothing asked", [await t.js(`$("music").hidden`), s.signin, s.renewed, s.asked], [true, null, [], 0]); same("no fault", t.errors, []);
  },
  async "setup: gone through again, each step shows what is there, and nothing is changed"() {
    const {t, i, air, goggles, said} = await tied("setagain", "one", "", false, {kind: "robot", first: IN_FRONT}), at = `http://127.0.0.1:${MOCK + i}`; tunes(i); await air("empty=1");
    await reloaded(t); await until("the page", () => t.js(`online() && !!kept && !!$("again")?.firstChild`)); await t.js(`{ for (const p of ["Bruno", "Anna", "Lars"]) addPerson(p); sit(pilotNamed("Bruno").id, 3); sit(pilotNamed("Anna").id, 0); spot.set("refresh", "refresh"); 0 }`);
    const id = await t.js(`pilotNamed("Bruno").id`); await fetch(`${at}/api/goggles`, {method: "POST", body: `pilot=${id}&uid=1,2,3,4,5,6`}); await t.js("askGog()"); await sleep(1500);
    const all = async () => JSON.stringify([await t.js(`[people(), prefs, flewLog(), keepRead("c5setup"), keepRead("c5names"), spot.get("refresh"), slotsNow().map(s => [s.on, s.mhz]), location.hash, mode]`), (await goggles()).pilots]), was = await all();
    const su = act => until(`the button ${act}`, () => t.js(`(e => !!e && (e.click(), true))(document.querySelector('#pair [data-su="${act}"]:not(:disabled)'))`)), words = () => t.js(`[...document.querySelectorAll("#pair .words > :not(h1)")].map(e => e.textContent.trim()).join("|")`), crew = () => t.js(`[...document.querySelectorAll("#pair .crew > *")].map(e => e.textContent)`), begin = () => t.js(`document.querySelector("#again button").click(); 0`), gone = () => until("closed", () => t.js(`!$("pair")`));
    await begin(); await said("Who flies?"); same("who flies, and nobody can be removed here", [await crew(), await t.js(`[document.querySelectorAll("#pair [data-su=drop]").length, document.querySelectorAll(".howfar i").length]`)], [["Bruno", "Anna", "Lars"], [0, 5]]); await su("crewed");
    await said("Channels"); same("who is where", await crew(), [await t.js("label(slotsNow()[0].mhz)") + "Anna", await t.js("label(slotsNow()[3].mhz)") + "Bruno"]); same("not listened for", await t.js("setupHears()"), false); await su("skip");
    await said("Lap times in your goggles"); same("saved, and no field", [await words(), await t.js(`!!document.querySelector("#pair input")`)], ["The phrase is saved.|Bruno✓|ChangeNext", false]); await su("skip");
    await said("Hear your pilots' names"); await su("novoice"); await said("Spotify is connected"); await su("skip"); await gone(); same("as it was", await all(), was);
    // Change, and then Skip or Next there. The dongle's list is read while it opens, as after a load: it opens all the same.
    await t.js(`looks = null; document.querySelector("#again button").click(); keptShown(); 0`); await said("Who flies?"); await su("crewed"); await said("Channels"); await su("hear"); await said("Turn on your drone"); await sleep(1200); await su("skip"); await said("Lap times in your goggles"); await su("phrase"); await until("the field", () => t.js(`$("pairgog")?.querySelector("input").value === ""`)); await su("skip"); await said("Hear your pilots' names"); same("as it was after Change too", await all(), was);
    // Closed half way, with a name typed.
    await t.js(`document.dispatchEvent(new KeyboardEvent("keydown", {key: "Escape", bubbles: true})); 0`); await gone(); await begin(); await said("Who flies?"); await t.js(`{ document.querySelector("#setwho input").value = "Kim"; document.dispatchEvent(new KeyboardEvent("keydown", {key: "Escape", bubbles: true})); 0 }`); await gone(); await sleep(700); same("as it was after closing", await all(), was); same("nothing to finish", await t.js(`$("finish").textContent`), ""); same("no fault", t.errors, []);
  },
  async "setup: gone through again, what is picked is kept, Spotify comes back to it, and a round closes it"() {
    const {t, i, air, said} = await tied("setpick", "one", "", false, {kind: "robot", first: IN_FRONT}), s = tunes(i); await air("empty=1"); const su = act => until(`the button ${act}`, () => t.js(`(e => !!e && (e.click(), true))(document.querySelector('#pair [data-su="${act}"]:not(:disabled)'))`)), begin = () => t.js(`document.querySelector("#again button").click(); 0`), again = () => until("the row", () => t.js(`!!document.querySelector("#again button:enabled")`));
    await reloaded(t); await until("the page", () => t.js(`online() && !!kept && !!$("again")?.firstChild`)); await t.js(`{ addPerson("Bruno"); sit(pilotNamed("Bruno").id, 3); keepWrite("c5setup", "goggles"); 0 }`); await begin(); await said("Who flies?"); await t.js(`document.querySelector("#setwho input").value = "Anna"; 0`); await su("crewed");
    await said("Channel"); await su("hear"); await said("Turn on your drone"); await air("fly=5658"); await said("Who is this?"); await t.js(`[...document.querySelectorAll('#pair [data-su="seat"]')].find(b => b.textContent === "Bruno").click(); 0`); await said("Lap times in your goggles"); same("moved, and nobody else", await t.js(`prefs.seated.flatMap((id, i) => id ? [[nameOf(id), slotsNow()[i].mhz]] : [])`), [["Bruno", 5658]]); same("the field, as there is no phrase", await t.js(`!!$("pairgog")`), true); await su("skip"); await said("Hear your pilots' names"); await su("novoice");
    await said("Connect Spotify?"); await su("spot"); await until("back in it", () => t.js(`document.querySelector("#pair h1")?.textContent === "Spotify is connected"`).catch(() => false), 20000); await su("skip"); await until("Settings", () => t.js(`!$("pair") && view === "settings"`)); same("what was left before still is, and the names can be asked for", await t.js(`[keepRead("c5setup"), keepRead("c5names"), spotIn()]`), ["goggles", null, true]); same("signed in once", s.signedIn, 1);
    // A round closes it, and it cannot be opened until the round is over.
    await again(); await begin(); await said("Who flies?"); await t.js(`command("cmd=start"); 0`); await until("closed by the round", () => t.js(`!$("pair") && racing()`), 20000); await until("not now", () => t.js(`(b => b.disabled && /Not while a race is on/.test(b.textContent))(document.querySelector("#again button"))`)); await t.js(`command("cmd=stop"); 0`); await again(); same("no fault", t.errors, []);
  },
  async "music: from an address that Spotify's answer cannot come back to, the page says which to open"() {
    const {t, i, said} = await tied("elsewhere", "one"), s = tunes(i, OUR_APP, false), there = "http://laptimer.local/#settings"; await reloaded(t); await until("the page", () => t.js(`ties !== null && online() && !!$("finish")`), 20000); await t.js(`addPerson("Bruno"); keepWrite("c5setup", "spotify"); 0`);
    await until("the line", () => t.js(`$("finish").textContent === "Finish setupSpotify"`)); await t.js(`document.querySelector("#finish button").click(); 0`); await said("Connect Spotify?"); same("the way there, and no Connect", await t.js(`[document.querySelector("#pair .words a").href, !!document.querySelector('#pair [data-su="spot"]'), /at laptimer\\.local\\./.test(document.querySelector("#pair .sub").textContent)]`), [there, false, true]);
    await t.js(`document.querySelector('#pair [data-su="skip"]').click(); 0`); await until("Practice", () => t.js(`!$("pair") && view === "timing"`)); await t.js(`location.hash = "settings"; 0`); await until("Settings", () => t.js(`!!document.querySelector('[data-goto="music"]')`)); same("not asked for again", await t.js(`$("finish").textContent`), ""); await t.js(`document.querySelector('[data-goto="music"]').click(); 0`); await until("its switch", () => t.js(`!!document.querySelector('[data-mus="on"]')`)); await t.js(`document.querySelector('[data-mus="on"]').click(); 0`);
    await until("the same in Settings", () => t.js(`document.querySelector("#musbox .note a")?.href === "${there}" && !document.querySelector('[data-mus="connect"]')`)); same("nor by hand", await t.js(`(() => { try { spotConnect(); } catch (e) { return /only be connected at/.test(e.message); } })()`), true); same("nothing asked", s.signin, null); same("no fault", t.errors, []);
  },
  async "music: its buttons, and softer at a race start but not for a lap"() {
    const i = serve(), s = tunes(i), t = await open("tunes", {mock: i, path: "?mode=race&quiet", first: IN_FRONT}), text = x => t.js(`$("${x}").textContent`); await t.js("spotConnect()").catch(() => {});
    await until("connected", () => t.js(`!!$("music") && !$("music").hidden && $("mustitle").textContent === "One <b>bold</b>"`).catch(() => false), 20000); same("Settings, Music", await t.js(`[location.hash, !$("s-music").hidden]`), ["#settings", true]);
    await t.js(`$("musplay").click(); 0`); await until("paused", () => !s.playing); await t.js(`$("musplay").click(); 0`); await until("plays", () => s.playing); await t.js(`$("musnext").click(); 0`); await until("the next", async () => await text("mustitle") === "Two"); same("each once", s.commands.splice(0), ["pause", "play", "next"]);
    await t.js(`location.hash = ""; goTo("race"); 0`); await until("Start", () => t.js(`!!document.querySelector("[data-act=start]:enabled")`), 20000); await sleep(800); await t.js(`document.querySelector("[data-act=start]").click(); 0`); await until("down by 30 %", () => s.vol === 42, 20000); await until("back", () => s.vol === 60, 20000);
    const steps = s.commands.splice(0).map(x => +/\d+$/.exec(x)); same("in small steps, and no other word", [steps.length > 5, steps.every((v, k) => Math.abs(v - (steps[k - 1] ?? 60)) <= 9)], [true, true]); await sleep(3000); same("nothing for the laps", s.commands, []); const kept = () => t.js(`[spot.get("duck"), sessionStorage.getItem("musTab")]`); same("nothing left of it", await kept(), [null, null]);
    await t.js("stopRace(); 0"); await until("Start again", () => t.js(`!!document.querySelector("[data-act=start]:enabled")`), 20000); await t.js(`document.querySelector("[data-act=start]").click(); 0`); await until("on its way down", () => s.vol < 60, 20000); await reloaded(t); same("down when the page goes", s.vol < 60, true);
    await until("back after a reload in the middle of a start", () => s.vol === 60, 30000); await until("nothing left of that either", async () => (await kept()).every(x => x === null)); same("no fault", t.errors, []);
  },
  async "pairing: on the timer's own page"() {
    const i = serve(), set = q => fetch(`http://127.0.0.1:${MOCK + i}/mock/pair?${q}`, {method: "POST"}), t = await open("ownpage", {mock: i}), text = () => t.js(`$("dongles").textContent`), press = (a, id = "") => t.js(`document.querySelector('#dongles [data-tie="${a}"]${id && `[data-id="${id}"]`}').click()`);
    await until("asked", () => t.js("!!ties")); await t.js(`location.hash = "settings"`); await until("its page", () => t.js(`!!document.querySelector("[data-goto=dongle]")`)); await t.js(`document.querySelector("[data-goto=dongle]").click()`); await until("no owner", async () => /No owner/.test(await text()));
    same("the way to pair", await t.js(`$("dongles").querySelector("a.btn").href`), "http://192.168.7.1/#settings"); await set("by=Kalle"); await t.js("askTies()"); await until("the colours here too", () => t.js(`$("dongles").querySelectorAll(".keys span").length === 4`)); await set("add=1"); await until("owned", async () => /Kalle.*Owner/.test(await text()) && t.js(`!!$("dongles").querySelector("[data-id=remove]")`));
    await set("owner=Kalle&guest=Alex"); await t.js("askTies()"); await until("who uses it", async () => /Alex uses it.*Until its owner takes it back/.test(await text())); await press("ask", "remove"); same("asked first", await t.js("ties.state"), "paired"); await press("yes"); await until("nobody's", async () => /No owner/.test(await text()));
  },
  async "splits: a course is set up, and each lap has its stretches, on boards by pilot"() {
    const i = serve("--gate"), at = `http://127.0.0.1:${MOCK + i}`, set = q => fetch(`${at}/mock/${q}`, {method: "POST"}); await until("the mock", () => set("pair?scene=four").catch(() => null)); await set("air?empty=1");
    const t = await open("course", {mock: i}), way = () => fetch(`${at}/api/course`).then(r => r.json()), press = (a, at = "") => t.js(`document.querySelector('[data-course="${a}"]${at && `[data-at="${at}"]`}').click()`), type = (at, v) => t.js(`{ const e = document.querySelector("${at}"); e.focus(); e.value = ${JSON.stringify(v)}; e.dispatchEvent(new Event("change", {bubbles: true})); }`);
    await until("listens", () => t.js("listens() && !!ties")); same("nothing of it without a course", await t.js(`$("splits").innerHTML`), ""); await t.js(`["Anna", "Bo"].forEach(addPerson); command("cmd=detect&mode=auto")`);
    await t.js(`location.hash = "settings"`); await until("offered on each that does not count", () => t.js(`document.querySelectorAll("#mytimers [data-course=more]:enabled").length === 3`)); same("no course to see before there is one", await t.js(`$("s-course").hidden`), true);
    await press("more", "2"); await until("two of them", () => t.js(`course.timers.length === 2 && document.querySelectorAll("#mytimers [data-course=more]:enabled").length === 2`)); await press("more", "1"); await until("all three", async () => (await way()).timers.length === 3 && t.js("course.timers.length === 3")); same("from the one in use", (await way()).timers.map(x => x.id), ["1A2B3C4D", "77E0A102", "5D5D5D5D"]);
    await press("up"); await until("the other way round", async () => (await way()).timers[1].id === "5D5D5D5D"); await until("drawn", () => t.js("course.timers[1].id === '5D5D5D5D'")); await press("less"); await until("two", () => t.js("course.timers.length === 2"));
    await type("[data-cfar='0']", "60,04"); await until("a length", async () => (await way()).timers[0].m === 60); await until("here too", () => t.js("course.timers[0].m === 60")); await type("[data-cfar='0']", "0,2"); same("not taken", await t.js(`[document.querySelector("[data-cfar='0']").value, $("toast").textContent]`), ["60", "A length is 1 to 5000 m"]);
    await type("[data-cplace='1']", 'Tunnel "1" & 2, the long way'); await until("a name of 20 bytes", async () => (await way()).timers[1].name === "Tunnel '1' + 2, the");
    await type("[data-cplace='1']", "Tunnel"); await type("[data-cplace='0']", "Gate"); await type("[data-cplace='0']", ""); await until("all three, right after each other", async () => { const T = (await way()).timers; return T[1].name === "Tunnel" && T[0].name === "" && T[0].m === 60; }); await until("Tunnel", () => t.js("course.timers[1].name === 'Tunnel'")); await press("none"); await until("gone", async () => !(await way()).timers.length); await until("said", () => t.js(`/Course removed/.test($("toast").textContent)`)); await t.js(`$("toast").querySelector("button").click()`); await until("back as it was", async () => (await way()).timers[1]?.m === null && (await way()).timers[0].m === 60);
    await until("drawn again", () => t.js(`!courseOut && !!document.querySelector("[data-cplace='0']")`));
    await t.js(`{ const draw = drawCourse; window.steps = []; drawCourse = () => { steps.push(course?.timers[0]?.name); draw(); }; }`); await t.js(`{ const e = document.querySelector("[data-cplace='0']"); for (const v of ["Gate", "Arch", ""]) { e.value = v; e.dispatchEvent(new Event("change", {bubbles: true})); } }`);
    await until("read back", () => t.js("!courseOut && steps.length > 0")); same("what was written last is never put back", await t.js("steps.filter(n => n !== '').join()"), "");
    await t.js(`{ window.realFetch = fetch; window.fetch = (u, o) => /api.course/.test(u?.url ?? u) ? Promise.reject(new TypeError("gone")) : realFetch(u, o); }`); await type("[data-cplace='0']", "Lost"); await until("said", () => t.js(`/does not answer/.test($("toast").textContent)`)); await t.js("{ window.fetch = realFetch; }"); await until("a name that never arrived is not shown as saved", () => t.js(`course?.timers[0]?.name === "" && document.querySelector("[data-cplace='0']").value === ""`));
    // Two in the air, one of them named after the first lap: the laps before are theirs too.
    await t.js(`location.hash = ""; document.querySelector("[data-nav=practice]").click()`); await set("air?fly=5732&fly=5806&lap=5"); await until("two boards", () => t.js(`document.querySelectorAll(".tops section, .stretches .card").length === 2 && document.querySelectorAll("#splits strong").length === 4`), 60000); await until("and in the list of laps, which is read by itself", () => t.js("[2, 4].every(s => passes.some(p => p.seat === s))"));
    const boards = () => t.js(`[...document.querySelectorAll(".tops section, .stretches .card")].map(c => [c.querySelector("small, h2 span").textContent.replace(/, lap \\d+$/, ", lap"), [...c.querySelectorAll("b")].map(x => x.textContent), /km.h/.test(c.querySelector("strong").textContent)])`);
    await t.js("{ sit(people()[0].id, 2); savePrefs(); arrange(); drawSplits(); }"); let b = await boards(); same("speed where there is a length, else time", b.map(x => [x[0], x[2]]), [["Start gate to Tunnel, 60 m, lap", true], ["Tunnel to Start gate", false]]); same("by who flew", b.every(x => x[1].slice().sort().join() === "Anna,Unknown pilot"), true);
    same("as fast as the dongle says, whole and with how sure", await t.js(`(() => { const top = topSpeed([...splits.laps.values()].filter(l => l.end && l.seat === 2).map(l => l.legs[0])); return [...document.querySelectorAll(".tops :is(.topc,li)")].find(e => /Anna/.test(e.textContent)).querySelector("strong").textContent === Math.round(top.mps * 3.6) + " ± " + Math.max(1, Math.round(top.mps_err * 3.6)) + " km/h"; })()`), true);
    same("in mph for whoever wants it", await t.js(`(() => { const say = () => document.querySelector(".topc strong").textContent, was = say(); prefs.mph = true; drawSplits(); const now = say(); prefs.mph = false; drawSplits(); return [/^\\d+ ± \\d+ mph$/.test(now), Math.abs(parseInt(was) / 1.609 - parseInt(now)) < 1, say() === was]; })()`), [true, true, true]);
    await t.js("render()"); same("the tile", await t.js(`[...document.querySelectorAll(".tile .legs")].map(e => [...e.querySelectorAll("small")].map(x => x.textContent).join())`), ["To Tunnel, 60 m,To Start gate", "To Tunnel, 60 m,To Start gate"]);
    await until("three passes", () => t.js(`{ const legs = tileLegs; tileLegs = r => (window.tileOf = r, legs(r)); render(); tileLegs = legs; } tileOf.at.length > 2 && splits.laps.get(passId(tileOf.at.at(-2)))?.end === tileOf.at.at(-1).ms`)); same("a pass whose lap is not read yet changes nothing", await t.js(`(() => {
      const r = tileOf, end = r.at.at(-1), all = splits.laps, ends = splits.ends, id = passId(r.at.at(-2)), known = new Map(all); known.delete(passId(end)); known.set(id, {...all.get(id), end: null}); splits.laps = known; splits.ends = new Map([...known.values()].filter(l => l.end).map(l => [passId({seat: l.seat, ms: l.end}), l]));
      const now = tileLegs(r), before = tileLegs({...r, at: r.at.slice(0, -1)}); splits.laps = all; splits.ends = ends; return now === before && now !== tileLegs(r); })()`), true);
    const last = await t.js(`passId(flown().get(people()[0].id).findLast(x => x.lap))`); await until("told of", () => t.js(`splits.ends.has("${last}")`));
    await t.js(`{ window.had = splits.ends.get("${last}"); splits.ends.delete("${last}"); openLap("${last}"); }`); same("opened before its stretches are told", await t.js(`document.querySelectorAll(".leglist li").length`), 0); same("there as soon as they are", await t.js(`{ splits.ends.set("${last}", had); tickPractice(); document.querySelectorAll(".leglist li").length; }`), 2); same("no finger meant what moved there", await t.js("performance.now() - lapTurnAt < 2000"), true);
    same("a lap's stretches: tenths, and a speed with its length", await t.js(`[...document.querySelectorAll(".leglist li")].map(e => e.textContent.replace(/\\d+/g, "0"))`), ["Start gate to Tunnel0 ± 0 km/h over 0 m0.0", "Tunnel to Start gate0.0"]); await t.js("closeSheets()");
    let drawn; await until("no stretches on their way", async () => (drawn = await t.js(`(async () => { if (splitsBusy) return null; const real = renderSheet, was = mode; let n = 0; renderSheet = () => { n++; }; mode = "race"; sheetSeat = 2; splits.next = 0; await syncSplits("another"); mode = was; sheetSeat = null; renderSheet = real; return n > 0; })()`)) !== null); same("and a pilot's laps in a race are drawn anew with them", drawn, true);
    // On the TV: a speed that beats another, on a lap that ended just now, and as another number.
    same("a new top speed", await t.js(`(() => { showTv("dark"); topWas = topNow = null; const say = (mps, ago) => { topNow = null; noteTop([{i: 0, fast: true, rows: [{l: {seat: 2, key: people()[0].id, mhz: 5732, end: timerNow() - ago}, top: {mps, mps_err: 1.2}}]}, {i: 1, fast: false, rows: []}]); return topNow?.top.mps ?? null; };
      const all = [say(30, 500), say(35, 500), say(35.05, 500), say(40, 20000), say(45, 500)]; drawTv(); const el = document.querySelector(".tvtopv"), on = [el.classList.contains("on"), el.textContent]; topNow.at -= 7000; drawTv(); all.push(...on, el.classList.contains("on")); topWas = topNow = null; showTv(null); return all; })()`), [null, 35, null, null, 45, true, "AnnaTop speed, Start gate to Tunnel, 60 m162 ± 4 km/h", false]);
    // A pass taken out here is none there either.
    const n = await t.js(`[...splits.laps.values()].filter(l => l.seat === 2 && l.end === ${last.split(":")[1]}).length`); same("a lap ends there", n, 1); await t.js(`takeOut(["${last}"], true)`); await until("none ends there", () => t.js(`![...splits.laps.values()].some(l => l.seat === 2 && l.end === ${last.split(":")[1]})`)); await t.js(`takeOut(["${last}"], false)`); await until("back", () => t.js(`[...splits.laps.values()].some(l => l.seat === 2 && l.end === ${last.split(":")[1]})`));
    await set("air?land=5732&land=5806"); await set("station?restart=1"); await until("read again after the dongle's restart", () => t.js(`online() && splits.laps.size > 1 && document.querySelectorAll("#splits strong").length > 1`), 20000); same("no fault on the way", t.errors, []);
  },
  async "splits: a sure speed is said once, with the pilot's name, and never keeps a lap waiting"() {
    const i = serve("--gate"), at = `http://127.0.0.1:${MOCK + i}`, set = q => fetch(`${at}/mock/${q}`, {method: "POST"}); await until("the mock", () => set("air?empty=1").catch(() => null)); await set("course?scene=two");
    const t = await open("speeds", {mock: i}); await t.tap(); await until("the course", () => t.js("onCourse() && listens()")); await t.js(`command("cmd=detect&mode=auto"); addPerson("Anna"); savePrefs()`); await until("Auto", () => t.js(`st.detect.mode === "auto"`));
    await set("air?fly=5732&lap=6"); await until("seated", () => t.js("(i => i >= 0 && (sit(people()[0].id, i), true))(slotsNow().findIndex(s => s.on && s.mhz === 5732))")); await t.clear();
    const speeds = async () => said(await t.heard()).filter(x => /speed/.test(x)); await until("three speeds", async () => (await speeds()).length >= 3, 60000);
    const got = await speeds(), real = await t.js(`[...splits.laps.values()].flatMap(l => l.legs.filter(g => g.mps_sure).map(g => "Anna, speed " + Math.round(g.mps * 3.6)))`); same("as the dongle has them", got.filter(x => !real.includes(x)), []); same("each once", got.length <= await t.js("[...splits.laps.values()].flatMap(l => l.legs.filter(g => g.mps_sure)).length"), true);
    // Corrected, unsure, old, taken from a race, or switched off.
    await set("air?land=5732"); await until("silence", () => t.js("!queue.length && !calling")); await sleep(9000); await t.clear();
    const say = (leg, more = "") => t.js(`{ const l = {seat: slotsNow().findIndex(s => s.mhz === 5732), start: Math.round(timerNow()) - 3000, legs: [{ms: 2000, sure: true, mps: 28.62, mps_sure: true, ...${JSON.stringify(leg)}}]}; window.LAST = ${more || "l"}; announceSpeeds([LAST]); }`), quiet = async () => { await sleep(300); await until("silence", () => t.js("!queue.length && !calling")); return (await t.heard()).join(" + "); };
    await say({}); same("whole km/h, no chime", await quiet(), "Anna, speed 103"); await t.js("LAST.legs[0].mps = 30; announceSpeeds([LAST])"); same("corrected: not again", await quiet(), "Anna, speed 103"); await t.clear();
    await say({mps_sure: false}); await say({}, "{...l, start: l.start - 9000}"); same("unsure, or old", await quiet(), ""); await t.js("prefs.callouts.speed = false"); await say({}); same("off", await quiet(), "");
    await t.js("prefs.callouts.speed = true; prefs.callouts.name = false"); await say({}); same("without names", await quiet(), "speed 103"); await t.clear(); await t.js("prefs.callouts.name = prefs.mph = true"); await say({}); same("in mph", await quiet(), "Anna, speed 64"); await t.clear();
    await t.js(`{ callout({text: "one"}); announceSpeeds([{seat: LAST.seat, start: LAST.start + 1, legs: LAST.legs}]); callout({text: "two"}); }`); same("a lap goes before", await quiet(), "one + two");
    // Nothing is kept of a stretch whose speed is too old to be said.
    await t.js(`{ const was = spedSaid.size; for (let i = 0; i < 500; i++) announceSpeeds([{...LAST, start: LAST.start - 60000 - i}]); window.MORE = spedSaid.size - was; }`); same("kept of 500 old ones", await t.js("MORE"), 0);
    await t.clear(); await sleep(9000); await say({}); same("kept of those said before", [await quiet(), await t.js("spedSaid.size")], ["Anna, speed 64", 1]);
  },
  async "splits: a dongle that follows several timers says why one of the course gives no times"() {
    const i = serve("--gate"), at = `http://127.0.0.1:${MOCK + i}`, set = q => fetch(`${at}/mock/${q}`, {method: "POST"}); await until("the mock", () => set("air?empty=1").catch(() => null)); await set("course?scene=two&follow=down");
    const t = await open("followed", {mock: i, path: "?quiet"}), text = id => t.js(`$("${id}").textContent`), ask = async q => { await set(`course?follow=${q}`); await t.js("followedAt = -Infinity; 0"); }; await until("the course", () => t.js("onCourse()"));
    await until("out of reach", async () => /Waiting for Tunnel/.test(await text("splits"))); same("no fault of anybody's", /No times yet|not heard/.test(await text("splits")), false);
    await ask("up"); await until("heard", async () => /No times yet/.test(await text("splits"))); same("nothing to wait for", /Tunnel (is|has)|Waiting/.test(await text("splits")), false);
    await t.js(`location.hash = "settings"; 0`); await until("the course in Settings", async () => /Course/.test(await text("s-course"))); const said = async () => (await t.js(`[...document.querySelectorAll("#s-course .crt small, #s-course .crs .note")].map(x => x.textContent).filter(Boolean).join(" | ")`)).replace(/ \| For speeds.*/, "");
    for (const [q, word, all] of [["channel", "Other channel", ""], ["room", "No room", "No room for Tunnel. The dongle hears 4 timers at once. Turn off one that is not on the course."], ["down", "No link", ""]]) { await ask(q); await until(q, async () => (await said()).startsWith(word)); same(q, await said(), [word, all].filter(Boolean).join(" | ")); }
    await ask("up"); await until("nothing to say", async () => !/heard|channel|room/.test(await said())); await t.js("ties.timers = ties.timers.filter(x => x.id !== course.timers[1].id); 0"); await ask("gone"); await until("taken away", async () => /^Not added \| Tunnel is not added\. Add it above/.test(await said()));
    // An older dongle has no such address, and is not asked again.
    await t.js("followed = null; 0"); await ask("none"); await until("as before", () => t.js("followed === false")); await set("course?deaf=1"); await t.js("course.rev = 0; splitTag = null; 0"); await until("not heard", async () => /^No link/.test(await said())); same("no fault on the way", t.errors, []);
  },
  async "splits: a dongle without memory for its course says so, tries again, and lets go of it"() {
    const i = serve("--gate"), at = `http://127.0.0.1:${MOCK + i}`, set = q => fetch(`${at}/mock/${q}`, {method: "POST"}), way = () => fetch(`${at}/api/course`).then(r => r.json()); await until("the mock", () => set("air?empty=1").catch(() => null)); await set("course?scene=two");
    const t = await open("noroom", {mock: i, path: "?quiet"}), text = id => t.js(`$("${id}").textContent`), press = a => t.js(`document.querySelector('#s-course [data-course="${a}"]').click()`), names = async () => (await way()).timers.map(x => x.name), none = "SplitsBetaNot enough memory for your course. Settings"; await until("the course", () => t.js("onCourse() && !!kept?.course"));
    await set("course?room=0"); await until("said where the splits were, with the page open all the time", async () => await text("splits") === none); await reloaded(t); await sleep(500); await until("and to who opens it now", async () => await text("splits") === none);
    await t.js(`document.querySelector("#splits a").click()`); await until("the way there", () => t.js(`view === "settings" && document.querySelector("#s-course")?.getClientRects().length > 0`)); const card = () => t.js(`[...document.querySelectorAll("#s-course b, #s-course button")].map(x => x.textContent)`), said = ["Not enough memory for your course", "Try again", "Remove course"]; same("said once, and no new course over it", await card(), said);
    await press("again"); await until("why not", async () => /^Not enough memory for a course now/.test(await text("toast"))); await until("read back", () => t.js("!courseOut")); same("still there", await card(), said);
    await set("course?room=1"); await press("again"); await until("as it was", () => t.js("onCourse()")); same("with its names", await names(), ["Start", "Tunnel"]); same("nothing more to say", (await card()).includes(said[0]), false);
    await set("course?room=0"); await until("again", async () => (await card())[0] === said[0]);
    // What the dongle says of the course comes late, after its list without one: the card goes by the list.
    await t.js(`{ const f = fetch; window.fetch = async (u, o) => { const r = await f(u, o); if (u === "/api/course" && !o?.body) await new Promise(go => setTimeout(go, 600)); return r; }; window.first = null; (function look() { if (kept.course || courseOut) return setTimeout(look, 1); first = [...document.querySelectorAll("#s-course b, #s-course button")].map(x => x.textContent); })(); }`);
    await press("none"); await until("let go of", () => t.js("!!first")); same("the card goes at once", await t.js("first"), []); await until("a new one can be set up", () => t.js(`!!document.querySelector("#mytimers [data-course=more]:enabled")`)); await until("Undo is offered", () => t.js(`!!document.querySelector("#toast button")`));
    await set("course?room=1"); await t.js(`document.querySelector("#toast button").click()`); await until("Undo", () => t.js("onCourse()")); same("the same one", await names(), ["Start", "Tunnel"]); same("no fault on the way", t.errors, []);
  },
  async "splits: what cannot be told is said, and a record needs company"() {
    const i = serve("--gate"), at = `http://127.0.0.1:${MOCK + i}`, set = q => fetch(`${at}/mock/${q}`, {method: "POST"}); await until("the mock", () => set("air?empty=1").catch(() => null)); await set("course?scene=three&deaf=1"); const t = await open("deaf", {mock: i}), text = () => t.js(`$("splits").textContent`);
    await until("not heard yet", async () => /Tunnel: no link/.test(await text())); await set("air?fly=5732&lap=5"); await until("a lap", () => t.js(`[...splits.laps.values()].some(l => l.end)`), 40000); same("no fault and no time", [/Tunnel: no link/.test(await text()), await t.js(`document.querySelectorAll(".stretches li").length`)], [true, 0]);
    await set("course?deaf=0"); await until("Manual says nothing of speed", async () => /60 m1R3Unknown pilot\d.\dFor speeds, turn on Auto detection/.test(await text()), 20000);
    const top = v => t.js(`topSpeed(${JSON.stringify(v)}.map(mps => ({mps, mps_board: true})))?.mps ?? null`); same("a record needs company", [await top([30]), await top([40, 30, 29]), await top([31, 30]), await top([40, 30]), await top([])], [30, 30, 31, 30, null]);
    same("why there is none", await t.js(`(course.timers[1].heard = null, ["waiting", "none", "unknown", "several", "order", "start", "flying"].map(why => legWhy({why}, 0)))`), ["Tunnel is not heard yet", "Not seen", "Channel then not known", "Seen more than once", "Flown in another order", "From the start tone", ""]);
    await set("course?old=1"); await until("an older dongle: nothing of it", async () => await text() === ""); same("no fault on the way", t.errors, []);
  },
  async "goggles: the UID of a pilot's phrase goes to the dongle, the phrase nowhere, and it is told who flies where"() {
    const i = serve("--gate"), at = `http://127.0.0.1:${MOCK + i}`, tell = body => fetch(`${at}/api/goggles`, {method: "POST", body}).then(r => r.json()), has = () => fetch(`${at}/api/goggles`).then(r => r.json());
    // Another phone's pilot is there already.
    await until("the mock", has);
    same("the other phone", await tell("pilot=other-1&uid=1,2,3,4,5,6"), {ok: true}); await tell("seats=,,,,,,,other-1");
    const t = await open("goggles", {mock: i, path: "?mode=practice&quiet"}); await until("asked", () => t.js("!!gog && online() && !!st.race")); await sleep(1500);
    same("nothing sent without a pilot of its own", (await has()).mock.asked.length, 2);
    const ann = await t.js(`(() => { const p = addPerson("Ann"); sit(p.id, 0); sit(addPerson("Bo").id, 1); return p.id; })()`); const seat = await t.js(`prefs.seated.indexOf(${JSON.stringify(ann)})`);
    await t.js(`location.hash = "settings"`); await until("Settings", () => t.js(`!!document.querySelector('[data-goto=pilots]')`)); await t.js(`document.querySelector('[data-goto=pilots]').click(); document.querySelector('[data-pmore="${ann}"]').click()`);
    same("no card before it is used", await t.js(`$("gogbox").textContent`), "");
    await t.js(`document.querySelector("[data-gog=add]").click()`); const phrase = "sju & sjö = 7", uid = [...createHash("md5").update(`-DMY_BINDING_PHRASE="${phrase}"`).digest().subarray(0, 6)].join();
    const dots = () => t.js(`getComputedStyle($("gogform").querySelector("input")).webkitTextSecurity`), eye = () => t.js(`$("gogform").querySelector("[data-eye]").click(); renderPilots()`);
    await t.js(`$("gogform").querySelector("input").value = "x"`); same("hidden while typed", await dots(), "disc"); await eye(); same("shown when asked for", await dots(), "none"); await eye(); same("and hidden again", await dots(), "disc");
    same("a UID as numbers is left as it is", await t.js(`uidOf(" 1, 2 3.4,5,6 ")`), "1,2,3,4,5,6"); same("nothing typed", await t.js(`uidOf("  ")`), "");
    await t.js(`{ const f = $("gogform"), x = f.querySelector("input"); x.value = ${JSON.stringify(phrase)}; x.dispatchEvent(new Event("change", {bubbles: true})); renderPilots(); gogBusy = true; setTimeout(() => { gogBusy = false; }, 700); f.requestSubmit(); }`);
    await until("the UID there, also sent while the page sends something itself", async () => (await has()).mock.given[ann] === uid); await until("the buttons", () => t.js(`!!document.querySelector("[data-gog=test]")`));
    same("the pilot keeps the name", await t.js(`profile(${JSON.stringify(ann)}).name`), "Ann"); same("the phrase is not in the browser", await t.js(`JSON.stringify({...localStorage, ...sessionStorage}).includes("sju")`), false);
    const seats = id => Array.from({length: 8}, (_, i) => i === 7 ? "other-1" : i === seat ? id : null), names = (what, id) => until(what, async () => JSON.stringify((await has()).seats) === JSON.stringify(seats(id)));
    await names("Ann named, the other phone's pilot left alone", ann); same("the page's lap limits", await t.js("[prefs.minLap, prefs.maxLap]"), await has().then(x => [x.min_lap, x.max_lap]));
    await t.js(`document.querySelector("[data-gog=test]").click()`); await until("the test", async () => (await has()).mock.asked.some(x => x.test && x.pilot === ann)); await until("no more", () => t.js("!gogBusy"));
    await t.js(`document.querySelector('[data-gogrow][data-d="1"]').click(); document.querySelector('[data-gogrow][data-d="1"]').click()`); await until("two lines down", async () => (await has()).row === 6);
    await until("all sent", () => t.js("!gogBusy && !gogFresh")); const calm = (await has()).mock.asked.length; await sleep(2000); same("nothing sent while nothing changes", (await has()).mock.asked.length, calm);
    // Practice stopped and resumed, a new session, and a lap taken out.
    await t.js("stopSession()"); await names("nobody while Practice is stopped", null); await t.js("stopSession()"); await names("Ann again", ann);
    await t.js(`location.hash = ""; mode = "practice"; view = "timing"; renderTiming(); $("p-sessbtn").click()`); await until("a new session", async () => (await has()).mock.asked.some(x => x.fresh === ann));
    // No pass of the mock's own pilot meanwhile, and time for one answer that is lost: then the page sends it again after 20 s.
    await t.js(`{ const t0 = timerNow(); addPasses([[0, 0], [1, 9000], [2, 15000]].map(([n, ms]) => ({boot: boot(), seat: ${seat}, ms: Math.round(t0) + 100 + ms, peak: 0}))); setPractice({from: Math.round(t0)}); flownOf = null; takeOut([\`${seat}:\${Math.round(t0) + 9100}\`], true); window.ADD = addPasses; addPasses = () => []; }`);
    await until("how the pilot stands without it", async () => JSON.stringify((await has()).mock.so_far[ann]?.slice(0, 5)) === "[1,15000,0,0,15000]", 40000); await t.js("addPasses = ADD; 0");
    // The minimum lap, a race with heats, and a radio that failed.
    await t.js(`{ prefs.minLap = 5000; savePrefs(); }`); await until("the minimum lap", async () => (await has()).min_lap === 5000);
    // The two limits cannot pass each other, set here or left so by an earlier version: the dongle would refuse them, and the channels with them.
    const step = (k, d, n) => t.js(`{ const b = document.createElement("button"); b.dataset.cstep = "${k}"; b.dataset.d = "${d}"; document.body.append(b); for (let i = 0; i < ${n}; i++) b.click(); b.remove(); } [prefs.minLap, prefs.maxLap]`);
    await step("minLap", 1, 41); same("the maximum stops above the minimum", await step("maxLap", -1, 9), [25500, 30000]); same("the minimum stops at the maximum", await step("minLap", 1, 30), [30000, 30000]);
    await until("both there", async () => { const x = await has(); return x.min_lap === 30000 && x.max_lap === 30000; });
    same("put in order", await t.js(`{ const kept = keepJson("c5gate", {}); keepWrite("c5gate", JSON.stringify({...kept, minLap: 45000, maxLap: 10000})); savePrefs(); } [prefs.minLap, prefs.maxLap]`), [45000, 50000]);
    await t.js(`{ prefs.minLap = 5000; prefs.maxLap = 60000; savePrefs(); }`); await until("as before", async () => (await has()).max_lap === 60000);
    await t.js("setHeats(2)"); const up = await t.js(`heatWho(prefs.heatNext)[Object.keys(heatWho(prefs.heatNext))[0]].id`), where = await t.js(`+Object.keys(heatWho(prefs.heatNext))[0]`);
    await t.js(`{ mode = "race"; startRace(false); }`); await until("only who flies in this heat", async () => { const x = (await has()).seats; return await t.js("inRound()") && x[where] === (up === ann ? ann : null) && x.filter(y => y === ann).length === +(up === ann) && x[7] === "other-1"; });
    await fetch(`${at}/mock/goggles?error=${encodeURIComponent("the radio did not start")}`, {method: "POST"}); await t.js(`location.hash = "settings"`); await until("its error", () => t.js(`$("gogbox")?.querySelector(".bad")?.textContent === "The radio did not start"`));
    await t.js(`setGog({pilot: ${JSON.stringify(ann)}, forget: 1})`); await until("forgotten", async () => !(await has()).pilots.includes(ann));
    // Older firmware, and the timer itself: no button.
    await fetch(`${at}/mock/goggles?old=1`, {method: "POST"}); await t.js("gog = null"); await until("none", () => t.js("gog === false")); await t.js(`pilotOpen = ${JSON.stringify(ann)}; renderPilots()`); same("no button", await t.js(`[!!document.querySelector("[data-clip=remove]"), !!document.querySelector("[data-gog]")]`), [true, false]);
  },
  async "goggles: what they show is chosen on the pilot's card, three at most, and kept by the dongle"() {
    const i = serve("--gate"), at = `http://127.0.0.1:${MOCK + i}`, set = q => fetch(`${at}/mock/goggles?${q}`, {method: "POST"}), has = () => fetch(`${at}/api/goggles`).then(r => r.json()); await until("the mock", has);
    const t = await open("gogshow", {mock: i, path: "?mode=practice&quiet"}); await until("asked", () => t.js("!!gog && online() && !!st.race"));
    const id = await t.js(`(() => { const p = addPerson("Maximilian von Sturm"); sit(p.id, 0); return p.id; })()`); await t.js(`setGog({pilot: "${id}", uid: "1,2,3,4,5,6"})`);
    await t.js(`location.hash = "settings"`); await until("Settings", () => t.js(`!!document.querySelector('[data-goto=pilots]')`)); await t.js(`document.querySelector('[data-goto=pilots]').click(); document.querySelector('[data-pmore="${id}"]').click()`);
    await until("the card", () => t.js(`!!document.querySelector(".gview")`)); const show = async () => (await has()).show[0], press = bit => t.js(`document.querySelector('[data-gshow="${bit}"]').click()`), rest = () => until("answered", () => t.js("!gogBusy && !gogWant.size"));
    const card = () => t.js(`(() => { const v = document.querySelector(".gview"), all = [...v.querySelectorAll("[data-gshow]")], on = f => all.filter(f).map(b => +b.dataset.gshow).join(); return [v.querySelector(".gsight").textContent, v.querySelector(".gsight + p").textContent, on(b => b.getAttribute("aria-checked") === "true"), on(b => b.disabled), v.querySelector(".gfoot span").textContent, v.querySelector("[data-gog=test]").disabled]; })()`);
    const three = "Three at most: turn one off to choose another."; same("as before until something is chosen", await card(), ["12.34 +0.35", "An example.", "2,4", "", "Up to three.", false]);
    await t.js(`{ document.querySelector('[data-gshow="1"]').click(); window.AT_ONCE = document.querySelector('[data-gshow="1"]').getAttribute("aria-checked"); 0 }`); same("a press shows at once", await t.js("AT_ONCE"), "true");
    await until("the dongle has it", async () => await show() === 7); await rest(); same("three, and no fourth", await card(), ["LAP 7  12.34  +0.35", "An example.", "1,2,4", "8,16", three, false]);
    await press(16); await t.js(`pickShow("${id}", 8)`); await rest(); same("no fourth, however it is asked", await show(), 7);
    await t.js(`for (const x of [2, 4, 8, 16]) document.querySelector('[data-gshow="' + x + '"]').click()`); await until("four quick presses", async () => await show() === 25); await rest(); same("the last of them stands", await card(), ["LAP 7  BEST 11.99  3 IN ROW 36.90", "An example.", "1,8,16", "2,4", three, false]);
    same("the goggles' own, not the browser's", await t.js(`JSON.stringify({...localStorage}).includes("show")`), false);
    // The longest line there is, on a phone and on a computer, and a long name: all of it is seen.
    await set(`pilot=${id}&line=LAP+65535++BEST+3600.00++3+IN+ROW+10800.00&ago=8`); await until("asked anew by itself, and the longest line", async () => { const [line, says] = await card(); return line === "LAP 65535  BEST 3600.00  3 IN ROW 10800.00" && /^Sent \d+ s ago\.$/.test(says); });
    for (const w of [320, 1300]) { await t.phone(w, 900); await until(`all of it at ${w}`, () => t.js(`(() => { const s = document.querySelector(".gsight"), g = document.createRange(); g.selectNodeContents(s.firstElementChild); const x = g.getBoundingClientRect(), b = s.getBoundingClientRect(); return b.width > 200 && x.left >= b.left && x.right <= b.right && x.height < 40 && document.documentElement.scrollWidth <= innerWidth; })()`)); }
    // Goggles that do not answer, and the test.
    const silent = () => t.js(`document.querySelectorAll(".gsilent").length`); same("nothing said while they answer", await silent(), 0); await set(`silent=${id}`); await until("they do not answer", async () => await silent() === 1); await set(""); await until("they answer again", async () => await silent() === 0);
    await press(16); await until("two", async () => await show() === 9); await rest(); await t.js(`document.querySelector("[data-gog=test]").click()`); await until("the test, and the line it sends", () => t.js(`document.body.textContent.includes("Sent. The goggles should show LAP\u00a07\u00a0\u00a0BEST\u00a011.99")`));
    await press(1); await press(8); await until("nothing at all", async () => await show() === 0); await rest(); same("nothing", await card(), ["", "Nothing is shown.", "", "", "Up to three.", true]);
    // Refused: as it was, with the reason.
    await t.js(`{ window.SEND = sendGog; sendGog = async d => { if ("show" in d) throw Object.assign(new Error("not now"), {status: 400}); return SEND(d); }; document.querySelector('[data-gshow="2"]').click(); 0 }`); await until("back, and why", async () => (await card())[2] === "" && await t.js(`document.body.textContent.includes("not now")`)); await t.js("sendGog = SEND; 0");
    // A dongle that has no choice yet: today's card.
    await set("plain=1"); await t.js("askGog()"); await until("an older dongle", () => t.js(`!document.querySelector(".gview") && !!document.querySelector("[data-gog=test]") && !!document.querySelector("[data-gog=forget]")`)); same("nothing went wrong", t.errors, []);
  },
  async "goggles: the page says how a pilot stands when the dongle cannot know, and never for a lap alone"() {
    const i = serve("--gate"), at = `http://127.0.0.1:${MOCK + i}`, set = q => fetch(`${at}/mock/goggles?${q}`, {method: "POST"}), has = () => fetch(`${at}/api/goggles`).then(r => r.json()); await until("the mock", has); await fetch(`${at}/mock/air?empty=1`, {method: "POST"});
    const t = await open("gogstand", {mock: i, path: "?mode=practice&quiet"}); await until("asked", () => t.js("!!gog && online() && !!st.race"));
    // Only the passes given here: the mock's own pilots fly as well.
    await t.js(`{ window.ADD = addPasses; addPasses = () => []; passes.length = 0; flownOf = null; prefs.minLap = 4000; prefs.maxLap = 60000; savePrefs(); 0 }`); await until("an hour of the timer's", () => t.js("timerNow() > 1000"));
    const id = await t.js(`(() => { const p = addPerson("Ann"); prefs.flew = {}; sit(p.id, 0); setPractice({from: 1, stops: []}); window.T0 = Math.round(timerNow()); return p.id; })()`), fly = (...ms) => t.js(`{ ADD(${JSON.stringify(ms)}.map(x => ({boot: boot(), seat: 0, ms: T0 + x, peak: 0}))); flownOf = null; 0 }`);
    const said = async () => (await has()).mock.asked.filter(x => x.so_far && !x.round), last = async () => (await said()).at(-1)?.so_far.split(",").slice(2).map(Number), T0 = await t.js("T0"), stands = (what, ...x) => until(what, async () => { const y = await last(); return y && JSON.stringify([...y.slice(0, 5), y[5] && y[5] - T0, y[6]]) === JSON.stringify(x); });
    await t.js(`setGog({pilot: "${id}", uid: "1,2,3,4,5,6"})`); await stands("told once when they get goggles", 0, 0, 0, 0, 0, 0, 0); const once = (await said()).length;
    const calm = async (what, n) => { await until("on their channel", async () => (await has()).seats[0] === id); await sleep(2500); same(what, (await said()).length, n); };
    await fly(100000, 110000, 122000, 133000); await calm("laps alone say nothing", once);
    await t.js("takeOut([`0:${T0 + 122000}`], true); 0"); await stands("one taken out", 2, 10000, 0, 10000, 23000, 133000, 0).catch(async e => { throw new Error(`${e.message}: ${await last()}`); }); await calm("and said once", once + 1);
    await t.js("takeOut([`0:${T0 + 122000}`], false); 0"); await stands("and put back", 3, 10000, 33000, 12000, 11000, 133000, 0);
    await t.js("takeOut([`0:${T0 + 133000}`], true); 0"); await stands("the last one", 2, 10000, 0, 10000, 12000, 122000, 0); await t.js("takeOut([`0:${T0 + 133000}`], false); 0"); await stands("and put back at the end", 3, 10000, 33000, 12000, 11000, 133000, 0);
    // The dongle has a pass that this page has not: said again when the page has it too, and no word to anybody.
    await set(`counted=${T0 + 143000}`); await t.js("takeOut([`0:${T0 + 122000}`], true); 0"); await until("refused", () => t.js("gogHeld.size === 1")); same("nothing taken from it", (await said()).length, once + 4);
    await fly(143000); await stands("after the next answer", 3, 10000, 43000, 23000, 10000, 143000, 0); same("no word of it", await t.js(`document.body.textContent.includes("a newer pass")`), false); await set("");
    // Practice stopped: number and best go on, the row and the lap are broken. A new session: nothing is left.
    await t.js("setPractice({stops: [T0 + 200000, T0 + 300000]}); 0"); await fly(400000, 412000); await calm("a stop is the dongle's own to know", once + 5);
    await t.js(`location.hash = ""; mode = "practice"; view = "timing"; renderTiming(); $("p-sessbtn").click(); 0`); await until("a new session", async () => (await has()).mock.asked.some(x => x.fresh === id)); await calm("nothing more to say of it", once + 5); same("nothing went wrong", t.errors, []);
  },
  async "the time of day: the page gives it where there is no GPS, and another device's is only replaced when asked"() {
    await Promise.all([[], ["--gate"]].map(async args => {
      const i = serve(...args), at = args[0] || "timer", api = `http://127.0.0.1:${MOCK + i}`, set = q => fetch(`${api}/mock/clock?${q}`, {method: "POST"}), time = () => fetch(`${api}/api/time`).then(r => r.json());
      await until("the mock", () => fetch(`${api}/mock/gps?state=fix`, {method: "POST"}).then(r => r.ok)); const t = await open("clock" + at.replace(/\W/g, ""), {mock: i, path: "?mode=race&quiet"}); await until(`${at}: the race`, () => t.js("!!st.race && !!$('rtabs')")); const session = () => t.js(`roundSel = "session"; renderTiming()`); await session(); const again = () => t.js("clockAt = -Infinity; 0"), says = () => t.js(`drawSessionHead(), clockText() + $("sessfoot").querySelector(".sess-acts").textContent`), tz = await t.js("0 - new Date().getTimezoneOffset()");   // 0 in UTC, where a minus alone gives -0, which Chrome does not hand over
      await until(`${at}: the time zone`, async () => (await time()).tz === tz); same(`${at}: nothing else with a GPS`, (await time()).mock.every(x => Object.keys(x).join() === "tz"), true); if (!/clock: .*\d.*, from the GPS\.Export CSVHold for new session\s*$/.test(await says())) throw Error(await says());
      same(`${at}: known before the dongle's list is read`, await t.js(`{ const had = keptTag; utcOff = null; keptTag = "unread"; watchSession(); keptTag = had; utcOff != null; }`), true);
      await set("gps=0"); await until(`${at}: not known`, () => t.js("st.timer.utc === null")); await t.js("utcOff = null"); if (!/does not know the time of day, so the CSV has its own times/.test(await says())) throw Error(await says());
      await again(); await until(`${at}: from the page`, () => t.js(`st.timer.utc_from === "page" && utcOff != null`)); const asked = Date.now(), utc = (await time()).utc; if (utc < asked - 300 || utc > Date.now() + 300) throw Error(`${at}: ${utc - asked} ms off, asked in ${Date.now() - asked}`);
      if (!/, from this device\./.test(await says())) throw Error(await says());
      // Another device had a clock 100 s ahead: this one is refused, until someone says it is right.
      await t.js(`roundSel = null; renderTiming()`); await set("gps=0&off=100"); await again(); await until(`${at}: refused, with a round shown`, () => t.js("!!clockNo && !clockBusy")); await session(); if (!/, from another device\.[\s\S]*This device's clock is \d+ s behind another device's\. Use this device's clock/.test(await says())) throw Error(await says()); same(`${at}: not taken`, (await time()).utc - Date.now() > 90000, true);
      await t.js(`document.querySelector("[data-act=clock]").click()`); await until(`${at}: taken`, async () => { const asked = Date.now(), utc = (await time()).utc; return utc > asked - 300 && utc < Date.now() + 300; }); await until(`${at}: no more said`, () => t.js(`!clockNo && !document.querySelector("[data-act=clock]")`));
      // A reading without an answer is tried again soon; firmware without /api/time is not.
      const next = async (what, how) => { await t.js(`{ const real = window.fetch; window.fetch = (u, ...x) => u === "/api/time" ? (window.fetch = real, ${how}) : real(u, ...x); } clockAt = -Infinity; 0`); await until(`${at}: ${what}`, () => t.js("clockAt > -Infinity && !clockBusy")); return t.js("Math.round((clockAt + CLOCK_EVERY_MS - performance.now()) / 10000)"); };
      same(`${at}: again in half a minute`, await next("no answer", `Promise.reject(new TypeError("Failed to fetch"))`), 3); same(`${at}: not before the next time`, await next("no such address", `Promise.resolve(new Response("Not found", {status: 404}))`), 60);
      // A clock that is set in the middle of the reading is not used.
      const n = (await time()).mock.length; await t.js(`{ const real = Date.now, t0 = performance.now(); Date.now = () => real() + Math.round((performance.now() - t0) * 1000); }`); await again(); await until(`${at}: read`, () => t.js("clockAt > 0 && !clockBusy")); same(`${at}: nothing sent`, (await time()).mock.length, n); same(`${at}: no fault in the page`, t.errors, []);
    }));
  },
  async "Detection: one choice of three, each with only what it uses, on the timer and over the gate link"() {
    await Promise.all([[], ["--gate"]].map(async args => {
      const i = serve(...args), at = args[0] || "timer", t = await open("modes" + at.replace(/\W/g, ""), {mock: i, path: "?mode=practice&quiet"}); await until("the timer", () => t.js("online() && !!st.detect && !!st.slots"));
      await t.js(`location.hash = "settings"`); await until("Settings", () => t.js(`!!document.querySelector('[data-goto=detect]')`)); await t.js(`showSec("detect")`);
      const shown = () => t.js(`(q => ({mode: q("[data-detmode][aria-pressed=true]").map(e => e.dataset.detmode).join(), levels: q("[data-tstep]").length > 0, calibrate: q("[data-act=calall]").length > 0, follow: q("[data-det=adapt]").length > 0, own: q("[data-own]").length > 0,
        fine: q("[data-dstep]").map(e => e.dataset.dstep).filter((x, i, a) => a.indexOf(x) === i).join()}))(s => [...$("detbox").querySelectorAll(s)])`);
      const pick = async m => { await t.js(`document.querySelector('[data-detmode=${m}]').click()`); same(`${at}: ${m} shows at once`, (await shown()).mode, m); await until(`${at}: ${m} on the timer`, () => t.js(`st.detect.mode === "${m}" && detEdit.mode == null`)); };
      const manual = {mode: "manual", levels: true, calibrate: false, follow: false, own: false, fine: "drop"}; same(`${at}: Manual from the start`, await shown(), manual);
      await pick("auto"); same(`${at}: Auto`, await shown(), {mode: "auto", levels: false, calibrate: false, follow: false, own: false, fine: ""});
      same(`${at}: nobody is known yet`, await t.js(`[...$("detbox").querySelectorAll(".det .vw")].every(e => /Learning|One more pass/.test(e.textContent))`), true);
      await pick("tuned"); await t.js("renderDetect()"); same(`${at}: Auto with tuning`, await shown(), {mode: "tuned", levels: false, calibrate: true, follow: true, own: true, fine: "sens"});
      const meters = () => t.js(`[...document.querySelectorAll(".det .meter")].map(e => Math.round(e.getBoundingClientRect().width))`), wide = await meters(); await t.js(`document.querySelector("[data-own]").click()`); await until(`${at}: settings of one's own`, () => t.js("st.detect.seats[0].own && !!document.querySelector('.detown')"));
      same(`${at}: every meter is there still`, (await meters()).map(w => w > 100), wide.map(() => true)); await t.js(`document.querySelector("[data-own]").click()`); await until(`${at}: shared again`, () => t.js("!st.detect.seats[0].own"));
      await t.js(`document.querySelector("[data-act=calall]").click()`); await until(`${at}: it waits for a fly-through`, () => t.js("detCalibrating()"));
      await until(`${at}: flown through`, () => t.js(`!detCalibrating() && st.detect.seats[0].cal === "done"`), 60000); await t.js("renderDetect()"); same(`${at}: what not to do now`, await t.js(`/Last done .*Don't carry a drone close/.test($("detbox").textContent)`), true);
      await pick("manual"); same(`${at}: back in Manual`, await shown(), manual);
      // Not while a round is staged or runs: the buttons are off, and the timer refuses.
      await t.js(`command("cmd=start&delay=60000")`); await until(`${at}: the round`, () => t.js("racing()")); await t.js("renderDetect()");
      same(`${at}: locked in a round`, await t.js(`[...document.querySelectorAll("[data-detmode]")].every(e => e.disabled)`), true);
      await t.js(`document.querySelector("[data-detmode=auto]").disabled = false; document.querySelector("[data-detmode=auto]").click()`); await until(`${at}: the refusal`, () => t.js("detEdit.mode == null"), 25000); same(`${at}: unchanged`, await t.js("st.detect.mode"), "manual");
      await t.js(`command("cmd=stop")`);
      // Older firmware: only the level set by hand.
      await fetch(`http://127.0.0.1:${MOCK + i}/mock/detect?old=1`, {method: "POST"}); await until(`${at}: older firmware`, () => t.js("(st.detect === undefined || 'detect' in st === false)")); await t.js("renderDetect()");
      same(`${at}: older firmware`, await shown(), {mode: "", levels: true, calibrate: false, follow: false, own: false, fine: ""}); same(`${at}: the menu`, await t.js(`pageSum("detect")`), "Manual");
    }));
  },
  async "Find channel: the drone held near the timer, on the timer and over the gate link"() {
    await Promise.all([[], ["--gate"]].map(async args => {
      const i = serve(...args), at = args[0] || "timer", t = await open("find" + at.replace(/\W/g, ""), {mock: i, path: "?mode=practice&quiet"}), air = q => fetch(`http://127.0.0.1:${MOCK + i}/mock/find?${q}`, {method: "POST"}); await until("the timer", () => t.js("online() && !!st.find && !!st.slots && !!st.race"));
      await t.js(`sit(addPerson("Ann").id, 0)`); const box = () => t.js(`$("huntbox")?.textContent || ""`), press = q => t.js(`document.querySelector('${q}').click()`), says = (what, re) => until(`${at}: ${what}`, async () => re.test(await box())).catch(async e => { throw Error(`${e.message}: ${await box()}`); });
      const on = mhz => t.js(`slotsNow().findIndex(s => s.on && s.mhz === ${mhz})`), over = () => until(`${at}: it no longer looks`, () => t.js(`!hunt && st.find.state === "off"`)), find = () => press("[data-hunt=start]");
      await find(); await says("looking", /^Looking for your drone.*\d s/); await says("a free channel", /^Found R3, 5732 MHzA8, B1 look the same to the timer\.Use R3Use A8Use B1Cancel$/);
      await press('[data-hunt="5732"]'); await until(`${at}: R3 is on`, async () => await on(5732) === 2); await until(`${at}: and the choice of who it is`, () => t.js(`pick?.seat === 2 && /Unknown pilot/.test($("psheet").textContent)`)); await over(); await t.js(`choose(addPerson("Bo").id)`); same(`${at}: Bo is on R3`, await t.js("nameOf(prefs.seated[2])"), "Bo");
      await air("mhz=5740"); await find(); await says("somebody has it", /^Found R3Bo has that channel already.*Done$/); await press("[data-hunt=end]"); await over();
      await air("mhz=5705"); await find(); await says("a channel the timer did not have", /^Found E1/); await press('[data-hunt="5705"]'); await until(`${at}: E1 is on`, async () => await on(5705) >= 0); await over(); same(`${at}: nobody lost theirs`, await t.js("prefs.seated.filter(Boolean).length"), 2); await until(`${at}: asked again`, () => t.js("!!pick")); await t.js("closeSheets()");
      await air("mhz=5769,5880"); await find(); await says("two drones", /^Two drones heard.*Use R4Use R7Cancel$/); await press("[data-hunt=end]"); await over();
      await air("s=2"); await find(); await says("nothing", /^No drone found.*Try againClose$/); await find(); await says("again", /^Looking/); await t.js(`location.hash = "signal"`); await over();
      await t.js(`location.hash = ""; command("cmd=start&delay=60000")`); await until(`${at}: a round`, () => t.js("racing()")); await t.js("tickPractice()"); same(`${at}: not in a round`, await t.js(`!!document.querySelector("[data-hunt]")`), false); await t.js(`command("cmd=stop")`); await until(`${at}: again`, () => t.js(`!racing() && (tickPractice(), !!document.querySelector("[data-hunt=start]"))`));
      await fetch(`http://127.0.0.1:${MOCK + i}/mock/detect?old=1`, {method: "POST"}); await until(`${at}: older firmware`, () => t.js("!st.find")); await t.js("tickPractice()"); same(`${at}: no button`, await t.js(`!document.querySelector("[data-hunt]")`), true); same(`${at}: no fault in the page`, t.errors, []);
    }));
  },
  async "Auto with tuning: a weak fly-through is told of, until the passes are stronger"() {
    const t = await open("weak", {mock: serve(), path: "?mode=practice&quiet"}); await until("the timer", () => t.js("online() && !!st.detect && !!st.slots && !!st.race")); await t.js(`location.hash = "settings"`); await until("Settings", () => t.js(`!!document.querySelector('[data-goto=detect]')`));
    await t.js(`showSec("detect"); command("cmd=detect&mode=tuned&adapt=0")`); await until("the quiet level", () => t.js(`st.detect.mode === "tuned" && !st.detect.adapt && st.detect.seats[0].floor != null`));
    const said = () => t.js(`renderDetect(), [...$("detbox").querySelectorAll(".unsure")].map(e => e.textContent)`), weak = ["Weak fly-through. Fly closer and tune again."];
    // In Auto and Manual a pass of the mock's own pilot moves the top, now and then before the page has read it: then it is set anew.
    const top = async over => { const peak = await t.js(`st.detect.seats[0].floor + ${over}`); let sent = -Infinity; await until(`the top ${over} over`, async () => { if (Date.now() - sent > 3000) { sent = Date.now(); await t.js(`command("cmd=detect&seat=0&peak=${peak}")`); } return t.js(`st.detect.seats[0].peak === ${peak}`); }); };
    same("before any fly-through", await said(), []); await top(800); same("12.5 dB over the quiet level", await said(), weak);
    await t.js(`command("cmd=start&delay=60000")`); await until("a round", () => t.js("racing()")); same("not in a round", await said(), []); await t.js(`command("cmd=stop")`); await until("no round", () => t.js("!racing()")); same("after it", await said(), weak);
    await top(1100); same("17 dB over", await said(), []); await top(800); same("weak again", await said(), weak);
    for (const m of ["auto", "manual"]) { await t.js(`command("cmd=detect&mode=${m}")`); await until(m, () => t.js(`st.detect.mode === "${m}"`)); await top(800); same(`not in ${m}`, await said(), []); }
    same("no fault in the page", t.errors, []);
  },
  async "a trigger under the noise: said on the channel and above the page, and set with one press"() {
    const i = serve(), t = await open("under", {mock: i, path: "?mode=practice&quiet"}); await until("the quiet levels", () => t.js("online() && !!st.slots && pilots().every(p => st.detect?.seats[p.seat].floor != null)"));
    const set = async (seat, lvl) => { await t.js(`command("cmd=slot&seat=${seat}&on=1&mhz=" + st.slots[${seat}].mhz + "&t=${lvl}")`); await until(`the level of ${seat}`, () => t.js(`st.slots[${seat}].t === ${lvl} && st.detect.seats[${seat}].exit === ${lvl} - st.detect.drop`)); };
    const card = () => t.js(`alerts().filter(x => x.id === "under" || x.id === "unsure").map(x => [x.title, x.text.replace(/<[^>]*>/g, "")])`), word = seat => t.js(`(v => [v.word, v.say])(verdict(${seat}, trigOf(${seat})))`), quiet = seat => t.js(`st.detect.seats[${seat}].floor`), sent = () => t.js("SENT.filter(x => /cmd=slot/.test(x)).length");
    await t.js(`{ const send = command; window.SENT = []; command = (body, ...more) => { SENT.push(body); return send(body, ...more); }; }`);
    same("nothing at first", await card(), []); const was = await t.js("st.slots[2].t");
    await set(0, await quiet(0) - 36); await set(1, await quiet(1) - 36); await t.js("SENT.length = 0");
    same("above the page", await card(), [["No laps for 2 pilots", "The trigger is below the noise. Set levels"]]); await until("its card", () => t.js(`!!$("banner").querySelector("[data-act=setlevels]")`)); same("on the channel", await word(0), ["No laps", "Below the noise: no laps are counted."]); same("not on another", (await word(2))[0] !== "No laps", true);
    await fetch(`http://127.0.0.1:${MOCK + i}/mock/detect?unsure=0,1`, {method: "POST"}); await until("the timer unsure too", () => t.js(`st.detect.seats[0].state === "unsure"`)); same("said once", (await card()).length, 1); same("and it says what is wrong", await word(0), ["No laps", "Below the noise: no laps are counted."]);
    await t.js(`location.hash = "settings"`); await until("Settings", () => t.js(`!!document.querySelector('[data-goto=detect]')`)); await t.js(`showSec("detect")`);
    const said = () => t.js(`renderDetect(), [...$("detbox").querySelectorAll(".unsure")].map(e => e.textContent.replace(/[\\d.]+ dB/, "N dB"))`), line = "Below the noise: no laps are counted. Set to +N dB"; same("in Detection", await said(), [line, line]);
    await sleep(1500); same("nothing is set without a press", await sent(), 0);
    await fetch(`http://127.0.0.1:${MOCK + i}/mock/detect?unsure=`, {method: "POST"}); await t.js(`$("banner").querySelector("[data-act=setlevels]").click()`); same("gone at once", await card(), []); await until("both set", () => t.js("[0, 1].every(s => st.slots[s].t - quietOf(s) > 300 && sigEdit[s] == null)")); same("one command for each", await sent(), 2); same("the others as they were", await t.js("st.slots[2].t"), was); same("and still gone", await card(), []);
    await set(0, await quiet(0) + 60); same("over the noise, but its end is not", (await word(0))[0], "No laps"); await t.js(`command("cmd=detect&drop=16")`); await until("a shorter end", () => t.js("st.detect.drop === 16")); same("both over it", (await word(0))[0], "Too low");
    await set(0, await quiet(0) - 36); same("under the noise again", await t.js("underNoise(0)"), true); await t.js("hist[0] = Array.from({length: 30}, () => ({at: performance.now(), v: 100})); 0"); same("the lower quiet level counts", await t.js("[quietOf(0), underNoise(0), quietFix(0)]"), [100, false, 484]); await t.js(`command("cmd=detect&drop=640")`); await until("a long way down", () => t.js("st.detect.drop === 640")); same("and the end still clears it", await t.js("[quietFix(0), underNoise(0, quietFix(0))]"), [868, false]); await t.js(`command("cmd=detect&drop=160")`); await until("back", () => t.js("st.detect.drop === 160"));
    await set(1, await quiet(1) - 36); await t.js(`command("cmd=detect&mode=auto")`); await until("Auto", () => t.js(`st.detect.mode === "auto"`)); same("not in Auto", await card(), []); same("no fault in the page", t.errors, []);
  },
  async "Auto: a first pass that comes late counts, and is not read out as if it were new"() {
    const i = serve(), t = await open("late", {mock: i, path: "?mode=practice"}); await t.tap(); await until("the timer", () => t.js("online() && !!st.detect")); await t.js(SEAT("Anna"));
    await t.js(`window.SINCE = timerNow(); command("cmd=detect&mode=auto")`); await until("Auto", () => t.js(`st.detect.mode === "auto"`)); await t.clear();   // from when it was asked for: the first pass can come before the page has heard of Auto
    await until("a pass held back", () => t.js("st.detect.seats.some(s => s.held === 1)"), 25000); await until("the first channel known", () => t.js(`st.detect.seats[0].state === "ok"`), 40000);
    await fetch(`http://127.0.0.1:${MOCK + i}/mock/detect?weak=0`, {method: "POST"}); await until("a weak pass is told of", () => t.js(`(v => v.word === "Ready" && /may still count/.test(v.say))(verdict(0, trigOf(0)))`));
    const at = await t.js("passes.filter(p => p.seat === 0 && p.ms > SINCE).map(p => p.ms)"); if (at.length < 2 || at[1] - at[0] < 5000) throw Error(`the passes: ${at}`);
    await until("the lap", async () => said(await t.heard()).some(x => /Anna/.test(x))); await sleep(2500);
    const own = said(await t.heard()).filter(x => /Anna/.test(x)); same("read out once, with the lap", [own.length, /\d/.test(own[0].replace("Anna", ""))], [1, true]);
    same("counted as a lap", await t.js(`flown().get([...flown().keys()].find(k => flown().get(k).some(x => x.seat === 0))).filter(x => x.ms === ${at[1]})[0].lap`), at[1] - at[0]);
  },
  async "a session of 40 rounds: those the timer no longer keeps count, and where they are missing it is said"() {
    const t = await open("forty", {mock: serve(), path: "?mode=race&quiet"}); await until("the race", () => t.js("!!st.race")); await until("no answer on its way", () => t.js("!refreshing && (refreshing = true, clearTimeout(loopT), true)"));
    // One lap each round, for whoever flies channel 1 and 2: the quickest in round 1, an even quicker one in the discarded round 2.
    await t.js(`{ ${HEATS(["Ann", "Bo", "Cy", "Di"], [0, 1])} passes.length = 0; flownOf = null;
      window.ALL = []; window.show = n => { st.race = {...st.race, state: "idle", format: {...st.race.format, rank: "best"}, rounds: ALL.slice(0, n).slice(-32)}; noteRounds(); keepSession(); };
      roundSeen = {key: sessKey(), n: 0};
      for (let n = 1; n <= 40; n++) { const start = 1000 + n * 20000, ms = n === 1 ? 5000 : n === 2 ? 4000 : 9000 + n; addPasses([0, 1].map(seat => ({boot: boot(), seat, ms: start + ms + seat * 100, peak: 0})));
        ALL.push({n, final: false, end_by: "laps", laps: 1, mins: 10, holeshot: false, min_lap_ms: 0, start, end_ms: start + ms + 100}); show(n); if (n === 2) discardRound(2, true); } renderTiming(); }`);
    const look = () => t.js(`(() => { const v = sessionView(); return [v.rounds, v.rows[0].p.name, v.rows[0].best, v.rows.map(r => r.rounds).join()]; })()`);
    const first = await t.js("lineups[sessKey()].r[1].s[0].name"), all = [39, first, 5000, "20,20,19,19"]; same("the session", await look(), all);
    same("the CSV", await t.js(`(L => [L.length - 1, L[1].split(",").slice(0, 3).join()])(sessionCsv(sessionData()).trim().split("\\n"))`), [78, `1,0,${first}`]);
    same("the final has the quickest", await t.js(`Object.values(finalWho()).some(p => p.name === ${JSON.stringify(first)})`), true); same("nothing missing", await t.js("lostRounds(session())"), "");
    await t.js(`roundSel = 1; renderTiming()`); same("round 1 can be opened", await t.js(`[$("lbh").textContent, document.querySelectorAll("#rows .row").length]`), ["Round 1", 2]);
    await t.js("roundSel = 2; renderTiming(); document.querySelector('[data-off]').click()"); same("round 2 counts again", (await look()).slice(0, 3), [40, await t.js("lineups[sessKey()].r[2].s[0].name"), 4000]);
    // Another browser, that never saw them.
    await t.js(`localStorage.removeItem(ARCHIVE); older.is = ""; roundSel = "session"; renderTiming()`); same("said", await t.js(`$("lbsub").querySelector(".missed").textContent`), "Rounds 1–8 are not in this browser and not counted."); same("counted", (await look())[0], 32);
  },
  async "each lap: every combination of the switches, in the browser's voice and the backup voice"() {
    // Switches on: what is said of a first lap, of a slower one, and of a new best that is the fastest of all.
    const ALL = {
      "": ["", "", ""],
      "name": ["Bruno", "Bruno", "Bruno"],
      "time": ["12 4", "12 7", "12 4"],
      "diff": ["12 4", "plus 0 3", "minus 0 3"],
      "best": ["fastest lap", "", "fastest lap"],
      "name time": ["Bruno, 12 4", "Bruno, 12 7", "Bruno, 12 4"],
      "name diff": ["Bruno, 12 4", "Bruno, plus 0 3", "Bruno, minus 0 3"],
      "name best": ["Bruno, fastest lap", "", "Bruno, fastest lap"],
      "time diff": ["12 4", "12 7, plus 0 3", "12 4, minus 0 3"],
      "time best": ["12 4, fastest lap", "12 7", "12 4, fastest lap"],
      "diff best": ["12 4, fastest lap", "plus 0 3", "minus 0 3, fastest lap"],
      "name time diff": ["Bruno, 12 4", "Bruno, 12 7, plus 0 3", "Bruno, 12 4, minus 0 3"],
      "name time best": ["Bruno, 12 4, fastest lap", "Bruno, 12 7", "Bruno, 12 4, fastest lap"],
      "name diff best": ["Bruno, 12 4, fastest lap", "Bruno, plus 0 3", "Bruno, minus 0 3, fastest lap"],
      "time diff best": ["12 4, fastest lap", "12 7, plus 0 3", "12 4, minus 0 3, fastest lap"],
      "name time diff best": ["Bruno, 12 4, fastest lap", "Bruno, 12 7, plus 0 3", "Bruno, 12 4, minus 0 3, fastest lap"],
    }, LAPS = [[12400], [12400, 12700], [12700, 12400]];
    const clips = words => words.replaceAll(",", "").replace("Bruno", "pilot_1").replace("fastest lap", "fastest_lap").replace(/\b([0-9]+) ([0-9])\b/g, "n_$1 t_$2");
    const [voice, pack] = await Promise.all([open("switches"), open("packswitches", {voice: false})]);
    await Promise.all([voice, pack].map(async t => {
      await t.tap(); await until("ready", () => t.js(`performance.now() > 1500 && ac?.state === "running"${t === pack ? " && !!pack" : ""}`));
      for (const [on, want] of Object.entries(ALL)) for (const [i, laps] of LAPS.entries())
        same(`${t === pack ? "backup: " : ""}${on || "none"}, lap ${laps.length} of ${laps}`, await lapSaid(t, on, laps), !want[i] ? "chime" : t === pack ? `backup ${clips(want[i])} + chime` : `chime + ${want[i]}`);
    }));
    // The pilot's own best, not the fastest of all.
    same("own best", await lapSaid(voice, "name time diff best", [12700, 12400], {rival: 9000}), "chime + Bruno, 12 4, minus 0 3, personal best"); same("own best alone", await lapSaid(voice, "best", [12700, 12400], {rival: 9000}), "chime + personal best");
    same("first, not the fastest", await lapSaid(voice, "name best", [12700], {rival: 9000}), "chime"); same("backup: own best", await lapSaid(pack, "diff best", [12700, 12400], {rival: 9000}), "backup minus n_0 t_3 personal_best + chime");
    await pack.js("delete pack.meta.clips.minus; delete pack.meta.clips.personal_best"); same("a pack that lacks the words", await lapSaid(pack, "name time diff best", [12700, 12400], {rival: 9000}), "backup pilot_1 n_12 t_4 + chime");
    await voice.js("prefs.callouts.chime = false"); same("no chime", await lapSaid(voice, "name best", [12400, 12700]), "");
  },
  async "the backup voice is fetched once the first laps are shown"() {
    const t = await open("packlate"), asked = await t.js(`performance.getEntriesByType("resource").map(e => [new URL(e.name).pathname, e.startTime, e.responseEnd])`);
    const at = asked.find(x => x[0] === "/voice/pack.json")?.[1]; same("after the first answer", at > asked.find(x => x[0] === "/api/state")[2], true); same("loaded", await t.js("!!pack"), true);
    same("not while more laps wait", await t.js(`{ refreshing = true; clearTimeout(loopT); pack = null; packTriedAt = 0; loadingPack = behind = true; tendPack(); const was = packTriedAt; behind = false; tendPack(); [was, packTriedAt > 0]; }`), [0, true]);
  },
  async "each lap: how the difference is counted"() {
    const t = await open("difference"); await t.tap(); await until("a second", () => t.js("performance.now() > 1500")); const said = (...x) => lapSaid(t, ...x);
    same("to the best, not the last", await said("time diff", [12400, 13000, 12700]), "chime + 12 7, plus 0 3"); same("as the times are said", await said("time diff", [12449, 12451]), "chime + 12 5, plus 0 1");
    same("better by a hair", await said("diff", [12420, 12410]), "chime + minus 0 0"); same("the best was taken out", await said("diff", [9000, 12400, 12700], {dropped: [0]}), "chime + plus 0 3");
    same("a lap with a stop", await said("name time diff", [12400, 45000]), "chime + Bruno, 45 0"); same("a lap with a stop, only the difference", await said("name diff", [12400, 45000]), "chime");
  },
  async "each lap: the switches in Settings, what the test says, and what an earlier version kept"() {
    const t = await open("lapset", {mock: serve(), path: "?quiet#settings"}); await t.tap(); await until("the settings", () => t.js("!!$('lbr') || !!st?.slots")); await t.js("openPage('callouts')"); await until("the switches", () => t.js("document.querySelectorAll('.says [data-call]').length === 4"));
    const now = () => t.js("[$('lapnote').textContent, pageSum('callouts')]"), flip = k => t.js(`document.querySelector('.says [data-call=${k}]').click()`);
    const test = async () => { await until("silence", () => t.js("!queue.length && !calling && !trying")); await t.clear(); await t.js("document.querySelector('[data-act=saytest]').click()"); await sleep(300); await until("silence", () => t.js("!queue.length && !calling && !trying")); return said(await t.heard()).join(" + "); };
    same("at first", await now(), ["Anna, 12.4, fastest lap", "Name, lap time, new best"]); same("its test", await test(), "Anna, 12 4, fastest lap");
    await flip("name"); await flip("time"); await flip("diff"); same("two", await now(), ["minus 0.3, fastest lap", "Gap to best, new best"]); same("their test", await test(), "minus 0 3, fastest lap");
    await flip("diff"); await flip("best"); same("none", await now(), ["Only the chime", "Only the chime"]); same("its test", await test(), "");
    same("kept", await t.js("(c => [c.name, c.time, c.diff, c.best])(JSON.parse(localStorage.c5gate).callouts)"), [false, false, false, false]);
    for (const [time, want] of [[true, [true, true, false, true]], [false, [true, false, false, false]]]) {
      await t.js(`window.old = 1; savePrefs = () => {}; localStorage.c5gate = JSON.stringify({callouts: {on: true, time: ${time}, voice: "", rate: 1, chime: true, dsp: false, decGapMs: 30, pauseMs: 120}}); setTimeout(() => location.reload(), 0)`);
      await until("the page again", async () => await t.js("!window.old && !!st?.slots").catch(() => false)); same(`lap times ${time} before`, await t.js("(c => [c.name, c.time, c.diff, c.best])(prefs.callouts)"), want);
    }
  },
  async "each lap in a race: with its number, the difference within the round, and the last lap"() {
    const race = async (host, on) => {
      const t = await open(host, {mock: serve(), path: "?mode=race"}); await t.tap(); await t.js(switched(on)); await t.js(SEAT("Anna"));
      for (let i = 1; i < 8; i++) await t.js(`command("cmd=slot&seat=${i}&on=0&mhz=" + st.slots[${i}].mhz + "&t=" + st.slots[${i}].t)`);
      await t.js(`command("cmd=format&end_by=laps&laps=3&holeshot=0&min_lap_ms=3000&delay_min=2&delay_max=2&auto=0")`); await sleep(800); await t.clear(); await t.js("startRace(false)");
      await until("the result", async () => (await t.heard()).some(x => /Race finished/.test(x)), 70000);
      const heard = await t.heard(), from = heard.findIndex(x => /^go$|^tone$/i.test(x));
      return [heard.slice(from + 1).filter(x => /lap|plus|minus|^Anna/.test(x) && !/Race finished/.test(x)), await t.js("roundView(session().rounds.at(-1)).rows[0].laps")];
    };
    const [[all, laps], [few, laps2]] = await Promise.all([race("raceall", "name time diff best"), race("racefew", "diff best")]);
    const time = l => `${Math.floor(Math.round(l / 100) / 10)} ${Math.round(l / 100) % 10}`, last = i => i === 1 ? ", last lap" : "";
    const more = (l, i, of) => { const b = Math.min(...of.slice(0, i)), d = Math.abs(Math.round(l / 100) - Math.round(b / 100)); return `${i && d < 100 ? `, ${l < b ? "minus" : "plus"} ${Math.floor(d / 10)} ${d % 10}` : ""}${l < b ? ", fastest lap" : ""}`; };
    same("all", all, laps.map((l, i) => `Anna, lap ${i + 1}, ${time(l)}${more(l, i, laps)}${last(i)}`));
    same("difference and new best", few, laps2.map((l, i) => `${i ? "" : `, ${time(l)}`}${more(l, i, laps2)}${last(i)}`.slice(2)).filter(Boolean));
  },
  async "the screen is kept on by a film while laps are called, and not otherwise"() {
    const t = await open("film", {mock: serve()}), playing = on => until(on ? "the film" : "no film", () => t.js(on ? "!!film && film.isConnected && !film.paused && film.currentTime > 0" : "!film || !film.isConnected || film.paused"), 5000);
    await inFront(t); await t.js("passes.length = 0; setPractice({from: 0, stops: []}); stopSession()"); await t.tap(); await sleep(600); await playing(false); same("https", await t.js("isSecureContext"), false);
    await t.js("setPractice({from: Math.round(timerNow()), stops: []})"); await playing(true);
    same("muted, and large enough for Chrome", await t.js("[film.muted, film.loop, film.clientHeight >= innerHeight * .9]"), [true, false, true]); same("under the page", await t.js("document.elementsFromPoint(700, 450).includes(film)"), false);
    await until("its length", () => t.js("film.duration > 50")); await t.js("film.currentTime = film.duration - .3"); await until("its second round", () => t.js("film.currentTime < 20 && !film.paused"));
    await t.js("flipCallouts()"); await playing(false); await t.js("flipCallouts()"); await playing(true);
    await t.js("stopSession()"); await playing(false);
    await t.js("setPractice({from: Math.round(timerNow() - CALM_MS) - 9e6, stops: []}); passes.length = 0; refreshing = true; tendScreen()"); same("left on for long", await t.js("callsLaps()"), false); await t.js("refreshing = false; loop()");
    await t.js(`mode = "race"; startRace(false)`); await playing(true); await t.js("stopRace()"); await playing(false);
    await t.js(`window.BEHIND = true; setPractice({from: Math.round(timerNow()), stops: []}); mode = "practice"`); await sleep(600); await playing(false);
    await t.js("window.BEHIND = false; ranAt -= 60000"); await playing(true); await until("the word of it", () => t.js(`/slept for 6[0-9] s: no callouts/.test(document.body.textContent)`), 3000);
  },
  async "the screen: in Safari the film has its silent sound and mixes with music; with https the browser's own lock"() {
    const s = await open("safari"), n = await open("lock"); await inFront(s); await inFront(n); await s.js(`Object.defineProperty(navigator, "audioSession", {value: {type: "auto"}}); film?.remove(); film = null; setPractice({from: Math.round(timerNow()), stops: []})`); same("before a tap", await s.js("film"), null);
    await s.tap(); await until("the film", () => s.js("!!film && !film.paused && film.currentTime > 0")); same("sound", await s.js("[film.muted, navigator.audioSession.type]"), [false, "ambient"]);
    await n.js(`{ noWakeLock = false; window.LOCKS = []; Object.defineProperty(navigator, "wakeLock", {value: {request: async () => { LOCKS.push("on"); const l = {release: async () => { LOCKS.push("off"); l.onrelease(); }}; return l; }}}); setPractice({from: Math.round(timerNow()), stops: []}); }`);
    await sleep(900); same("held once", await n.js("LOCKS"), ["on"]); await n.js("prefs.callouts.on = false"); await sleep(600); same("let go", await n.js("LOCKS"), ["on", "off"]);
    await n.js(`prefs.callouts.on = true; navigator.wakeLock.request = async () => { throw Error("low battery"); }`); await n.tap(); await sleep(600); await n.tap(); await until("the film instead", () => n.js("!!film && !film.paused && film.currentTime > 0"));
  },
  async "each lap: a best lap that was taken out by hand"() {
    const t = await open("takenout"); await t.tap(); await until("a second", () => t.js("performance.now() > 1500 && !trying"));
    const go = async n => { await t.clear(); await t.js(`{ refreshing = true; clearTimeout(loopT); prefs.profiles = [{id: "one", name: "Bruno"}]; prefs.seated[0] = "one"; prefs.flew = {}; ${switched("name time diff")}; const now = Math.round(timerNow()) - 100;
      passes.splice(0, passes.length, ...[34100, 25100, 12700, 0].map(d => ({boot: boot(), seat: 0, ms: now - d, n: 0, peak: 0}))); flownOf = null; setPractice({from: 0, stops: []});
      if (${n} != null) takeOut([passId(passes[${n}])], true); realAnnounce([passes.at(-1)]); }`); await until("silence", () => t.js("!queue.length && !calling")); return (await t.heard()).join(" + "); };
    same("all laps", await go(null), "chime + Bruno, 12 7, plus 3 7"); same("without the first pass", await go(0), "chime + Bruno, 12 7, plus 0 3"); same("without the second", await go(1), "chime + Bruno, 12 7, minus 8 7");
  },
  async "a channel without a pilot is called nothing, and a name chosen is said from the next lap"() {
    const voice = await open("unnamed"), pack = await open("unnamed-pack", {voice: false}); for (const t of [voice, pack]) { await t.tap(); await until("a second", () => t.js("performance.now() > 1500 && !trying")); }
    const none = {who: null}, tim = {who: {name: "Tim"}}, say = {who: {name: "Tim", say: "Timmy"}}, laps = [12700, 12400];
    same("the time", await lapSaid(voice, "name time", laps, none), "chime + 12 4"); same("only the name", await lapSaid(voice, "name", laps, none), "chime"); same("the start", await lapSaid(voice, "name time", [], none), "chime");
    same("with a name", await lapSaid(voice, "name time", laps, tim), "chime + Tim, 12 4"); same("only that name", await lapSaid(voice, "name", laps, tim), "chime + Tim"); same("as it is to be said", await lapSaid(voice, "name time", laps, say), "chime + Timmy, 12 4");
    same("backup", await lapSaid(pack, "name time", laps, none), "backup n_12 t_4 + chime"); same("backup, only the name", await lapSaid(pack, "name", laps, none), "chime"); same("backup, a pilot", await lapSaid(pack, "name time", laps, tim), "backup pilot_1 n_12 t_4 + chime");
    // A pilot from another browser's round is known by the name kept with it.
    same("called", await voice.js(`[calledAs({id: "", name: "Pilot 3"}), calledAs({id: "gone", name: "Eva"}), calledAs({id: "one", name: "old"})]`), ["", "Eva", "Timmy"]);
    await voice.js(`prefs.profiles = []`); same("a sample before there are pilots", await voice.js(`${switched("name time")}, sampleNote()`), "Anna, 12.4");
  },
  async "one pilot alone: the end of the race is said once"() {
    const t = await open("race", {mock: serve(), path: "?mode=race"}); await t.tap();
    for (let i = 1; i < 8; i++) await t.js(`command("cmd=slot&seat=${i}&on=0&mhz=" + st.slots[${i}].mhz + "&t=" + st.slots[${i}].t)`);
    await t.js(`command("cmd=format&end_by=laps&laps=1&holeshot=0&min_lap_ms=3000&delay_min=2&delay_max=2&auto=0")`);
    await sleep(800); await t.clear(); await t.js("startRace(false)");
    await until("the result", async () => (await t.heard()).some(x => /Race finished/.test(x)), 40000); await sleep(1500);
    const heard = said(await t.heard()); same("finished", heard.join(". ").match(/finished/g).length, 1);
    same("a channel is no name", heard.join(". ").match(/pilot|channel|wins/gi), null);
  },
  async "auto-start with heats: the next heat is named once"() {
    const t = await open("heats", {mock: serve(), path: "?mode=race"}); await t.tap();
    await t.js(`${HEATS("Anna Erik Tim Leo Sara Jonas Maja Olle".split(" "), [0, 1, 3, 6])}`);
    await t.js(`command("cmd=format&end_by=laps&laps=1&holeshot=0&min_lap_ms=3000&delay_min=2&delay_max=2&auto=11")`);
    await sleep(800); await t.clear(); await t.js("startRace(false)");
    await until("the second start", async () => (await t.js("TIMES")).filter(x => x[0] === "tone").length > 1, 50000);
    const heard = said(await t.heard()); same("heat A", heard.filter(x => /heat A/i.test(x)).length, 1);
    same("heat B", heard.filter(x => /heat B/i.test(x)).length, 1);
    const times = await t.js("TIMES"), tone = times.findLastIndex(x => x[0] === "tone");
    same("the call for auto-start", times[tone - 2][0], "In less than 2."); inTime(times.slice(tone - 2, tone + 1), 2);
  },
  async "practice: the name on a card opens who flies there, whether the drone flies, has landed or its channel is off"() {
    const t = await people("nametap", "?mode=practice&quiet"); await t.phone(1300, 900);
    await t.js(`{ ["Ann", "Bo", "Cy"].forEach((name, i) => sit(addPerson(name).id, i)); st.air.heard = [{mhz: slotsNow()[0].mhz, db: 60, ago: 0, since: Math.round(timerNow()) - 60000, also: []}]; st.slots[2].on = false; flownOf = null; tickPractice(true); 0 }`);
    const names = [["Ann", "flies", "0"], ["Bo", "has landed", "1"], ["Cy", "is off", "2"]], title = () => t.js(`document.querySelector("#psheet .sh-head > b")?.textContent ?? ""`);
    const each = async (kind, list) => { for (const [name, state, seat] of list) {
      const b = `.${kind} [data-who="${seat}"]`; await t.touch(b).catch(e => { throw new Error(`${name}, who ${state}, ${kind}: ${e.message}`); }); await until(`who flies on ${name}'s channel`, async () => await title() === name);
      await t.js(`closeSheet(); 0`); same(`${name}: a hand over it`, await t.js(`(() => { const r = document.querySelector('${b}').getBoundingClientRect(); return getComputedStyle(document.elementFromPoint(r.left + r.width / 2, r.top + r.height / 2)).cursor; })()`), "pointer");
    } };
    same("one flies, one has landed, one is off", await t.js(`[...document.querySelectorAll(".tile")].map(e => [e.classList.contains("away"), e.classList.contains("off")].join())`), ["false,false", "true,false", "true,true"]);
    await each("tile", names); await t.touch(".tile .t-open"); await until("Ann large", () => t.js(`document.querySelectorAll(".mini").length === 2`)); await sleep(400); await each("mini", names.slice(1));
    await t.touch(".mini .t-open"); await until("the small card itself takes the large one's place", () => t.js(`document.querySelector(".tile .t-ch b").textContent === "Bo" && document.querySelectorAll(".mini").length === 2`)); same("nothing went wrong", t.errors, []);
  },
  async "practice: in a row on a phone the name opens who flew, and the rest of the row makes it large"() {
    const t = await people("nametap2", "?mode=practice&quiet"); await t.js(`{ st.timer.now = 300000; gotAt = performance.now(); window.T = 300000; ["Ann", "Bo", "Cy", "Di"].forEach((name, i) => sit(addPerson(name).id, i)); 0 }`);
    for (const i of [0, 1, 2, 3]) await t.fly(i, [60000, 40000 - i * 100, 20000], "T"); await t.js(`{ st.timer.now = timerNow() + 1000; gotAt = performance.now(); sit("", 1); tickPractice(true); 0 }`);
    const title = () => t.js(`document.querySelector("#psheet .sh-head > b")?.textContent ?? ""`), row = name => t.js(`(() => { document.querySelectorAll("[data-row]").forEach(e => delete e.dataset.row); const e = [...document.querySelectorAll(".prow")].find(e => e.querySelector(".pwho b").textContent === "${name}"); e.dataset.row = 1; e.scrollIntoView({block: "center"}); return e.classList.contains("away"); })()`);
    for (const w of [390, 320]) { await t.phone(w, 844); await until("rows", () => t.js(`document.querySelectorAll(".prow").length >= 4`)); await sleep(400);
      for (const [name, left] of [["Ann", false], ["Bo", true], ["Di", false]]) {
        await row(name); same(`${w}: ${name}'s name is easy to hit, and inside its row`, await t.js(`(() => { const e = document.querySelector("[data-row] .t-ch"), r = e.getBoundingClientRect(), R = document.querySelector("[data-row]").getBoundingClientRect(), grown = -parseFloat(getComputedStyle(e, "::before").top); return [r.height + 2 * grown >= 40, r.top - grown >= R.top - 1, r.bottom + grown <= R.bottom + 1, document.documentElement.scrollWidth <= innerWidth]; })()`), [true, true, true, true]);
        await t.touch("[data-row] .t-ch"); await until(`${w}: the menu of ${name}`, async () => await title() === name); same(`${w}: ${name}'s laps`, await t.js(`[...document.querySelectorAll("#psheet p")][0].textContent`), left ? "Whose are the 2 laps?" : `${name} keeps the 2 laps. Who flies here now?`);
        same(`${w}: the choices fit`, await t.js(`[...document.querySelectorAll("#psheet .whow button")].every(e => e.scrollWidth <= e.clientWidth)`), true); await t.js("closeSheet(); 0"); await sleep(300);
      }
      await row("Bo"); const hit = await t.js(`(() => { const r = document.querySelector("[data-row] .lst").getBoundingClientRect(); return document.elementFromPoint(r.left + r.width / 2, r.top + r.height / 2).className; })()`); same(`${w}: beside the name the row itself is pressed`, hit, "t-open"); await t.js(`document.querySelector("[data-row] .t-open").click()`); await until(`${w}: Bo large`, () => t.js(`document.querySelector(".tile .t-head b")?.textContent === "Bo"`)); same(`${w}: and no menu`, await title(), ""); await t.js(`document.querySelector(".tile .t-open").click()`); await until(`${w}: all again`, () => t.js(`document.querySelectorAll(".prow").length >= 4`));
    }
    same("no fault", t.errors, []);
  },
  async "people: a name chosen in Practice takes the laps already flown, and a new channel moves the person"() {
    const t = await people("who", "?mode=practice&quiet"), laps = () => t.js(`Object.fromEntries([...flown()].map(([k, l]) => [profile(k) ? nameOf(k) : k, l.filter(x => x.lap).length]))`);
    await t.fly(0, [30000, 20000, 10000]); same("nobody yet", await laps(), {s0: 2});
    await t.js(`sit(addPerson("Anna").id, 0)`); same("Anna's, from the first pass", await laps(), {Anna: 2}); same("on R1", await t.seated(), "Anna,,,,,,,");
    await t.fly(2, [9000, 1000]); same("a new channel is nobody's", await laps(), {Anna: 2, s2: 1});
    await t.js(`sit(addPerson("anna ").id, 2)`); same("one Anna", await t.js("prefs.profiles.map(p => p.name)"), ["Anna"]);
    same("moved, not swapped", await t.seated(), ",,Anna,,,,,"); same("her laps on both", await laps(), {Anna: 3});
    // Somebody else flies there from now on, or did all the time.
    await t.js(`sit(addPerson("Cia").id, 2, true)`); same("these laps too", await laps(), {Anna: 2, Cia: 1});
    await t.js(`sit(addPerson("Bo").id, 2, false)`); same("from now", await laps(), {Anna: 2, Cia: 1}); same("Bo is on R3", await t.seated(), ",,Bo,,,,,");
    await t.js(`sit("", 2)`); same("not flying", await t.seated(), ",,,,,,,"); same("the laps stay", await laps(), {Anna: 2, Cia: 1}); same("and are still shown", await t.js("practiceView().rows.filter(r => r.n).map(r => r.p.name).sort()"), ["Anna", "Cia"]);
  },
  async "people: without a name it is an unknown pilot everywhere, whole on every screen, and a press gives the name"() {
    const i = serve("--gate"), set = q => fetch(`http://127.0.0.1:${MOCK + i}/mock/${q}`, {method: "POST"}); await until("the mock", () => set("air?empty=1").then(r => r.ok).catch(() => false)); await set("air?fly=5658&fly=5695&fly=5732&fly=5769&fly=5806&fly=5843&fly=5880&fly=5917&lap=6");
    const t = await open("unknown", {mock: i, path: "?mode=practice&quiet"}); await until("eight on the air", () => t.js("practiceView().rows.length === 8 && practiceView().rows.some(r => r.n)"), 45000);
    const seen = (what, width, q, word, n) => until(`${what} at ${width}`, () => t.js(`(() => { const all = [...document.querySelectorAll(${JSON.stringify(q)})]; return all.length === ${n} && all.every(e => ${JSON.stringify([word].flat())}.includes(e.innerText.trim()) && e.scrollWidth <= e.clientWidth); })()`)).catch(async e => { throw Error(`${e.message}: ${await t.js(`JSON.stringify([...document.querySelectorAll(${JSON.stringify(q)})].map(e => [e.innerText, e.scrollWidth, e.clientWidth]))`)}`); });
    const arrows = q => t.js(`[...document.querySelectorAll("${q}")].filter(e => !["none", "normal"].includes(getComputedStyle(e, "::after").content)).length`);
    await t.phone(1300, 900); await seen("tiles", 1300, ".tile .t-head b", "Unknown pilot", 8); await t.js(`document.querySelector(".tile .t-open").click()`); for (const [w, word] of [[1500, "Unknown pilot"], [1300, ["Unknown pilot", "Unknown"]], [1010, "Unknown"], [900, ["Unknown pilot", "Unknown"]], [730, "Unknown"]]) { await t.phone(w, 900); await seen("small cards", w, ".mini .t-head > b", word, 7); } same("a small card shows it can be pressed", await arrows(".mini .t-head > b"), 7); await t.js(`document.querySelector(".tile .t-open").click()`);
    // Beside the latest pass the second word goes when the time leaves no room for it, whole. What is cut: [the time, of the name's words those that are neither whole nor gone].
    const cut = () => t.js(`(() => { const s = document.querySelector("#spot"), n = s.querySelector("[data-f=nm]"), tm = s.querySelector("[data-f=tm]"), was = tm.textContent, out = [];
      for (const x of ["8.88", "48.88", "1:48.88"]) { tm.textContent = x; const b = n.getBoundingClientRect(), [one, two] = [n.firstChild, n.querySelector(".unk-p").firstChild].map(e => { const r = document.createRange(); r.selectNodeContents(e); return [...r.getClientRects()].at(-1); });
        const gone = two.top - one.top >= 40 && b.height <= 44; if (one.right > b.right + .5 || !(gone || two.top === one.top && two.right <= b.right + .5) || tm.getBoundingClientRect().right > s.getBoundingClientRect().right) out.push([x, Math.round(b.width), Math.round(one.width), two.top - one.top]); } tm.textContent = was; return out; })()`);
    for (const [w, row] of [[600, "Unknown pilot"], [441, "Unknown pilot"], [390, "Unknown"], [375, "Unknown"], [360, "Unknown"], [320, "Unknown"]]) { await t.phone(w, 800); await seen("rows", w, ".prow .who b", row, 8); same(`the latest pass at ${w}`, await cut(), []); }
    same("a row shows it can be pressed", await arrows(".prow .who"), 8); await t.js(`document.querySelector(".prow .t-open").click()`); await until("the choice", () => t.js(`document.querySelector("#psheet .sh-head b")?.textContent === "Unknown pilot"`));
    await t.js(`document.querySelector("#pickform input").value = "Ann"; document.querySelector("#pickform button").click()`); await until("Ann", () => t.js(`[...document.querySelectorAll(".prow .pwho :is(.who,.t-ch) > b")].filter(e => e.textContent === "Ann").length === 1`)); same("seven are left unknown", await arrows(".prow .who"), 7);
    await t.phone(1300, 900); await t.js(`document.querySelector("[data-tv]").click()`); await until("on a TV too, and not its channel twice", () => t.js(`[...document.querySelectorAll("#tv .tvwho b")].map(e => e.textContent).sort().join() === ["Ann", ...Array(7).fill("Unknown pilot")].join()`)); await t.js(`tvTap("leave"); 0`);
    await t.js(`setMode("race")`); await until("the heat", () => t.js(`[...document.querySelectorAll(".heat li b span")].filter(e => e.textContent === "Unknown pilot").length === 7`)); same("no fault", t.errors, []);
  },
  async "people: the picker proposes who flew the channel last, and seats nobody by itself"() {
    const t = await people("pick", "?mode=practice&quiet");
    await t.js(`{ sit(addPerson("Anna").id, 0); sit(addPerson("Bo").id, 1); addPerson("Cia"); sit("", 0); sit("", 1); }`);
    same("Bo first on R2", await t.js("nameOf(peopleFor(1)[0].id)"), "Bo"); same("Anna first on R1", await t.js("nameOf(peopleFor(0)[0].id)"), "Anna"); same("everybody", await t.js("peopleFor(3).length"), 3);
    await t.fly(2, [20000, 10000]); same("a pass seats nobody", await t.seated(), ",,,,,,,"); same("called by the channel", await t.js("practiceView().rows.find(r => r.n).p.name"), "R3");
  },
  async "people: a strong drone does not put somebody on the channels beside its own"() {
    const t = await people("beside", "?mode=practice&quiet"), hear = (...list) => t.js(`{ const now = Math.round(timerNow()); st.air.heard = ${JSON.stringify(list)}.map(([mhz, came, ago = 0]) => ({mhz, db: 40, ago, since: now - came, also: []})); 0 }`);
    const rows = () => t.js("practiceView().rows.map(r => [r.p.name, r.n]).sort()"), asked = seat => t.js(`{ const e = document.createElement("div"); e.innerHTML = askNames({seat: ${seat}}); [...e.querySelectorAll("[data-pick]")].map(x => x.textContent).join() }`);
    await hear([5658, 60000]); await t.js("window.flownAt = timerNow(); 0"); await t.fly(0, [50000, 40000, 30000], "flownAt"); await t.fly(1, [49400, 40600, 29950], "flownAt"); same("only the one that is heard", await rows(), [["R1", 2]]);
    await t.fly(2, [5000]); same("nor for a pass alone", await rows(), [["R1", 2]]);
    await hear([5658, 60000], [5695, 26000]); await t.fly(1, [24000, 12000]); same("one who comes there has the laps since then", await rows(), [["R1", 2], ["R2", 1]]);
    await hear([5658, 60000]); same("gone, and the laps stay", await rows(), [["R1", 2], ["R2", 1]]);
    // A frequency by hand, a few MHz beside the channel, is that seat's.
    await t.js("st.slots[2].mhz = 5738; 0"); await hear([5732, 9000]); same("a seat beside the channel", await t.js("heardNow(2)"), true);
    // Anna went silent on R1 as somebody came on R3: asked first. Not while she is heard.
    await t.js(`{ sit(addPerson("Anna").id, 0); addPerson("Bo"); addPerson("Cia"); 0 }`); await hear([5658, 60000], [5732, 5000]); same("still heard", (await asked(2)).includes("Anna"), false);
    await hear([5658, 60000, 9], [5732, 5000]); same("changed channel?", (await asked(2)).split(",")[0], "Anna"); same("only asked", await t.js("nameOf(prefs.seated[0])"), "Anna");
  },
  async "people: the channel a pilot moved from is let go at once, until somebody is heard there after the move"() {
    // The drone changes channel in the air: the timer lists the old one for 90 s.
    const i = serve("--gate"), post = q => fetch(`http://127.0.0.1:${MOCK + i}/mock/${q}`, {method: "POST"}); await until("the mock", () => post("air?empty=1").catch(() => null)); const t = await open("moved", {mock: i, path: "?mode=practice&quiet"});
    const rows = () => t.js(`practiceView().rows.map(r => r.p.mhz + " " + r.p.name + " " + r.n).sort().join()`), at = mhz => t.js(`slotsNow().findIndex(s => s.on && s.mhz === ${mhz})`), listed = mhz => t.js(`!!st.air?.heard.some(h => h.mhz === ${mhz})`);
    await post("air?fly=5769&lap=600"); await until("on R4", async () => await at(5769) >= 0); const r4 = await at(5769); await t.js(`sit(addPerson("Anna").id, ${r4}); 0`); const now = await t.js("Math.round(timerNow())"); await post(`pass?seat=${r4}&ms=${now - 11000},${now - 6000},${now - 1000}`);
    await post("air?land=5769&fly=5658&lap=600"); await until("on R1, and two laps", async () => await rows() === "5658 R1 0,5769 Anna 2", 20000); const r1 = await at(5658);
    await t.js(`sit(pilotNamed("Anna").id, ${r1}); 0`); same("the timer still lists R4", await listed(5769), true); same("nobody is there, and the laps are hers", await rows(), "5658 Anna 2");
    await sleep(2500); same("nor a little later", [await listed(5769), await rows()], [true, "5658 Anna 2"]);
    const again = await open("moved", {mock: i, path: "?mode=practice&quiet"}); await until("read again", () => again.js(`!!st && listens() && prefs.seated.includes(pilotNamed("Anna")?.id)`)); same("nor on a page just opened", [await again.js("practiceView().rows.map(r => r.p.name).join()"), await listed(5769)], ["Anna", true]); await again.stop();
    await post("air?fly=5769&lap=600"); await until("somebody is there now", async () => await rows() === "5658 Anna 2,5769 R4 0", 15000); same("no fault", t.errors, []);
  },
  async "people: a drone that goes on where a pilot was moved from is there without a name"() {
    const t = await people("goeson", "?mode=practice&quiet"), hear = (...list) => t.js(`{ st.timer.now = timerNow(); gotAt = performance.now(); const now = Math.round(st.timer.now); st.air.heard = ${JSON.stringify(list)}.map(([mhz, came, ago = 0]) => ({mhz, db: 40, ago, since: now - came, also: []})); 0 }`), rows = () => t.js("practiceView().rows.map(r => r.p.name).sort()");
    await t.js(`sit(addPerson("Anna").id, 3); 0`); await hear([5769, 60000], [5658, 5000]); await t.js(`sit(pilotNamed("Anna").id, 0); 0`); same("just moved", await rows(), ["Anna"]);
    await sleep(2300); await hear([5769, 62300, 2], [5658, 7300]); same("last heard at the move", await rows(), ["Anna"]); await hear([5769, 62300], [5658, 7300]); same("heard after it", await rows(), ["Anna", "R4"]);
    // The strong drone sets off the old channel while the timer lists it: no laps there.
    await t.js(`{ sit(addPerson("Bo").id, 3); sit(pilotNamed("Bo").id, 2); 0 }`); await hear([5769, 62300, 5], [5658, 7300], [5732, 7300]); const at = await t.js("window.flownAt = timerNow() + 30000"); await t.fly(0, [20000, 10000, 1000], "flownAt"); await t.fly(3, [19900, 10100, 900], "flownAt"); same("nobody on it", await rows(), ["Anna", "Bo"]);
  },
  async "people: a move counts from when the radio named the channel"() {
    const t = await people("told", "?mode=practice&quiet"), laps = () => t.js("practiceView().rows.map(r => `${r.p.mhz} ${r.p.name} ${r.laps.join('+')}`).sort().join()"), log = () => t.js("JSON.stringify(prefs.flew[boot()].filter((x, k, all) => !all.some((y, j) => j < k && y.slice(0, 3).join() === x.slice(0, 3).join())).map(([ms, i, id]) => [ms - told, i, id && nameOf(id)]))");
    const hear = (...list) => t.js(`{ st.timer.now = timerNow(); gotAt = performance.now(); st.air.heard = ${JSON.stringify(list)}.map(([mhz, last = 0]) => ({mhz, db: 40, ago: last && Math.floor((st.timer.now - told - last) / 1000), since: 0, also: []})); 0 }`);
    // Anna on R4 with two laps, a stranger on R1 with one. Then her radio names R1: his stay his, and her laps there count from that moment.
    await until("a minute on the timer's clock", () => t.js("timerNow() > 60000"), 70000); await t.js(`window.told = Math.round(timerNow()) - 20000; sit(addPerson("Anna").id, 3); 0`); await t.fly(3, [30000, 20000, 10000], "told + 9000"); await t.fly(0, [15000, 8000], "told"); await t.fly(0, [0, 6000], "told + 9000");
    await t.js(`{ prefs.flew = {[boot()]: [[0, 3, pilotNamed("Anna").id]]}; pilotNamed("Anna").at = 0; flownOf = null; sit(pilotNamed("Anna").id, 0, false, told); 0 }`); same("both from that moment", await log(), JSON.stringify([[-await t.js("told"), 3, "Anna"], [0, 0, "Anna"], [0, 3, ""]]));
    same("she is on R1", await t.seated(), "Anna,,,,,,,"); same("her laps, and none of the stranger's", await laps(), "5658 Anna 10000+10000+6000,5658 R1 7000");
    // The drone leaves R4 a little after the word. Whoever goes on there is somebody else.
    await hear([5658], [5769, 5000]); same("R4 heard 5 s after it", (await laps()).includes("5769"), false); await hear([5658], [5769]); same("R4 still heard", (await laps()).includes("5769 R4"), true);
    // Chosen by hand after the word: that stands, for the pilot, for the channel and for the one left.
    const again = (who, seat, ms) => t.js(`{ const was = JSON.stringify([prefs.seated, prefs.flew]); sit((pilotNamed("${who}") || addPerson("${who}")).id, ${seat}, false, told + ${ms}); JSON.stringify([prefs.seated, prefs.flew]) === was }`);
    await t.js(`sit(pilotNamed("Anna").id, 1); 0`); same("an older word moves nobody", await again("Anna", 2, 5000), true); await t.js(`sit(addPerson("Bo").id, 2); sit("", 2); 0`); same("nor to a channel emptied since", await again("Cia", 2, 5000), true);
    await t.js(`sit("", 1); 0`); same("nor one who was taken off a channel", await again("Anna", 3, 5000), true);
    await t.js(`sit(addPerson("Di").id, 3); 0`); same("nor one who was put on one, from its first lap on", [await again("Di", 1, 5000), await again("Cia", 3, 5000)], [true, true]);
    same("a newer one does", [await again("Di", 0, 60000), await t.seated()], [false, "Di,,,,,,,"]); same("no fault", t.errors, []);
  },
  async "people: what the page did by itself does not hold a radio's word back"() {
    const t = await people("told2", "?mode=practice&quiet"), DAY = 20 * 3600000, laps = () => t.js("practiceView().rows.map(r => `${r.p.mhz} ${r.p.name} ${r.laps.join('+')}`).sort().join()");
    await until("half a minute on the timer's clock", () => t.js("timerNow() > 30000"), 40000); await t.js(`{ st.air.heard = []; window.told = Math.round(timerNow()) - 10000; const real = noteAir; noteAir = () => { st.air.heard = []; real(); }; 0 }`);
    // Who sits where from the timer's start, by hand a second after it, and how long ago each was last chosen or flew.
    const from = seats => t.js(`{ prefs.flew = {[boot()]: []}; prefs.seated.fill(""); for (const [i, name, ago] of ${JSON.stringify(seats)}) { const p = pilotNamed(name) || addPerson(name); prefs.flew[boot()].push([0, i, p.id, 1000]); prefs.seated[i] = p.id; p.at = Date.now() - ago; } st.air.heard = []; flownOf = null; 0 }`);
    const word = (who, seat, ms = 0) => t.js(`{ sit(pilotNamed("${who}").id, ${seat}, false, told + ${ms}); 0 }`), home = () => t.js("{ st.air.heard = []; arrange(); 0 }");
    await from([[3, "Anna", DAY]]); await home(); same("she had gone home", await t.seated(), ",,,,,,,"); await word("Anna", 0); same("she is here again", await t.seated(), "Anna,,,,,,,");
    await from([[0, "Ada", DAY], [3, "Anna", 3600000]]); await home(); same("only Ada had", await t.seated(), ",,,Anna,,,,"); await word("Anna", 0); same("Anna takes her channel", await t.seated(), "Anna,,,,,,,");
    await from([[3, "Anna", 3600000]]); await t.fly(3, [-5000], "told"); await home(); await word("Anna", 0); same("a pass on the old channel after the word", await t.seated(), "Anna,,,,,,,");
    for (const words of [[["Anna", 0, 0], ["Bo", 3, 5000]], [["Bo", 3, 5000], ["Anna", 0, 0]]]) { await from([[0, "Bo", 3600000], [3, "Anna", 3600000]]); for (const w of words) await word(...w); same(`two who swap, ${words[0][0]}'s word first`, await t.seated(), "Anna,,,Bo,,,,"); }
    await from([[3, "Anna", 3600000]]); await word("Anna", 1, 5000); await word("Anna", 0); same("her own older word comes late", await t.seated(), ",Anna,,,,,,");
    // Another computer's clock is an hour ahead of this one: nothing was chosen after the word for that.
    await from([[3, "Anna", -3600000]]); await word("Anna", 0); same("a clock that goes ahead", await t.seated(), "Anna,,,,,,,");
    // Gone home from when she left: her laps stay hers.
    await from([[3, "Anna", DAY]]); await t.js(`{ const p = passes.filter(x => x.boot === boot() && x.seat === 3).map(x => x.ms); window.leftMs = Math.max(...p); const now = Date.now, add = 5 * 3600000; st.timer.now += add; Date.now = () => now() + add; st.air.heard = []; goneHome(); st.timer.now -= add; Date.now = now; 0 }`);
    same("gone after her last pass, not when it was found out", await t.js(`{ const x = flewLog().at(-1); [x[1], x[2], x[0] > leftMs, x[0] - (timerNow() + 3600000) < 1000] }`), [3, "", true, true]); same("no fault", t.errors, []);
  },
  async "people: two pages that follow the same radio write the same"() {
    const mock = serve("--gate"), path = "?mode=practice&quiet", a = await open("told-a", {mock, path}), b = await open("told-b", {mock, path}), both = f => Promise.all([a, b].map(f)), rows = t => t.js("JSON.stringify(flewLog())");
    await both(t => until("read", () => t.js("!!kept && listRead() && !!st?.slots"))); await a.js(`{ sit(addPerson("Anna").id, 3); 0 }`); await until("both have her there", () => b.js(`prefs.seated[3] === pilotNamed("Anna")?.id`)); await sleep(1500);
    const told = await a.js("Math.round(timerNow())"); await sleep(1200); await both(t => t.js(`{ sit(pilotNamed("Anna").id, 0, false, ${told}); 0 }`)); const want = await rows(a); same("at once", await rows(b), want);
    await until("both handed over", async () => (await both(t => t.js("!keptLate && !keptBusy && kept.tag === keptTag"))).every(Boolean)); await sleep(6000); same("and after that", await both(rows), [want, want]); same("she sits there", await both(t => t.js(`prefs.seated.indexOf(pilotNamed("Anna").id)`)), [0, 0]);
    // One page hears of it late, when somebody has chosen by hand on the other.
    const next = await a.js("Math.round(timerNow())"); await sleep(1200); await a.js(`{ sit(pilotNamed("Anna").id, 2); 0 }`); await until("the other has it", () => b.js(`prefs.seated[2] === pilotNamed("Anna").id`)); await b.js(`{ sit(pilotNamed("Anna").id, 1, false, ${next}); 0 }`); await sleep(3000);
    same("the hand stands", await both(t => t.js(`prefs.seated.indexOf(pilotNamed("Anna").id)`)), [2, 2]); same("the same in both", await rows(a), await rows(b)); await both(async t => same("no fault", t.errors, []));
  },
  async "people: two channels that are heard as one are said, and one is turned off with a press"() {
    const i = serve("--gate"), post = q => fetch(`http://127.0.0.1:${MOCK + i}/mock/${q}`, {method: "POST"}); await until("the mock", () => post("air?empty=1").catch(() => null)); const t = await open("near", {mock: i, path: "?mode=practice&quiet"});
    const says = () => t.js(`$("p-off").textContent.trim()`), on = () => t.js("slotsNow().filter(s => s.on).map(s => s.mhz).sort().join()"), slot = (seat, mhz) => t.js(`command("cmd=slot&seat=${seat}&on=1&mhz=${mhz}&t=2500").then(() => 0)`), press = mhz => t.js(`document.querySelector('#p-off [data-chanoff="' + slotsNow().findIndex(s => s.on && s.mhz === ${mhz}) + '"]').click()`);
    await until("it listens", () => t.js("!!st && listens()")); await slot(3, 5769); await until("R1 and R4", async () => await on() === "5658,5769"); same("far apart", await says(), ""); await slot(4, 5789); await until("20 MHz apart", async () => await on() === "5658,5769,5789"); same("far enough", await says(), "");
    await slot(4, 5785); await until("said", async () => await says() === "R4 and A5 are heard as one. Turn R4 off Turn A5 off");
    await post("air?fly=5769&lap=600"); await until("the one that is heard stays", async () => await says() === "R4 and A5 are heard as one. Turn A5 off", 15000); await press(5785); await until("off", async () => await on() === "5658,5769"); same("and no more said", await says(), "");
    // Another drone there, heard before the press: it stays off, on another page too. One that comes after it has its channel again.
    await slot(4, 5785); await post("air?fly=5785&lap=600"); await until("two drones", () => t.js("st.air.heard.length === 2"), 15000); await t.js(`sit(addPerson("Anna").id, 4); 0`); await until("either", async () => /Turn R4 off Turn A5 off$/.test(await says())); await press(5785); await until("off again", async () => await on() === "5658,5769"); same("she flies nowhere", await t.js("sitting().length"), 0);
    const b = await open("near-b", {mock: i, path: "?mode=practice&quiet"}); await until("it listens", () => b.js("!!st && listens() && listRead()")); await sleep(6000); same("left off", await on(), "5658,5769"); await b.stop();
    await post("air?gone=1&land=5785"); await until("gone", () => t.js("st.air.heard.length === 1")); await post("air?fly=5785&lap=600"); await until("back", async () => await on() === "5658,5769,5785", 20000); same("no fault", t.errors, []);
    await t.js(`location.hash = "settings"; showSec("pilots"); 0`); await until("in Channels", () => t.js(`document.querySelector("#chbox .clashnote")?.textContent === "R4 and A5 are heard as one. Turn one off."`)); same("it can be sent all the same", await t.js(`{ draft[0].on = false; renderPilots(); document.querySelector("#chbox [data-act=savech]").disabled }`), false);
  },
  async "people: F1 and F3 are not offered, whoever is heard there gets R3 and R4, and an old one keeps its name until it is off"() {
    const i = serve("--gate"), post = q => fetch(`http://127.0.0.1:${MOCK + i}/mock/${q}`, {method: "POST"}); await until("the mock", () => post("air?empty=1").catch(() => null)); const t = await open("nof", {mock: i, path: "?mode=practice&quiet"});
    const on = () => t.js("slotsNow().filter(s => s.on).map(s => label(s.mhz)).sort().join()"), slot = (seat, mhz, is = 1) => t.js(`command("cmd=slot&seat=${seat}&on=${is}&mhz=${mhz}&t=2500").then(() => 0)`); await until("it listens", () => t.js("!!st && listens() && listRead()")); await slot(0, 5658, 0); await until("none on", async () => await on() === "");
    await t.js(`{ const p = addPerson("Anna"); p.mhz = 5780; p.at = 5; savePrefs(); 0 }`); await post("air?fly=5780&lap=600"); await until("R4", async () => await on() === "R4", 15000); await post("air?fly=5740&lap=600"); await until("and R3", async () => await on() === "R3,R4", 15000); await sleep(5500); same("and no more", await on(), "R3,R4"); same("both are heard there", await t.js("slotsNow().flatMap((s, i) => s.on ? [heardNow(i)] : [])"), [true, true]); same("she is the first to ask for on R4", await t.js(`(addPerson("Bo"), peopleFor(slotsNow().findIndex(s => s.on && s.mhz === 5769))[0].name)`), "Anna");
    await t.js(`{ sit(pilotNamed("Anna").id, slotsNow().findIndex(s => s.on && s.mhz === 5769)); 0 }`); same("a new channel, and the rest of her as it was", await t.js(`(p => [p.name, p.mhz])(pilotNamed("Anna"))`), ["Anna", 5769]);
    // One from before, set by hand or by LiveTime.
    const free = await t.js("slotsNow().findIndex(s => !s.on)"); await slot(free, 5780); await until("its name", async () => await on() === "F3,R3,R4"); await t.js(`location.hash = "settings"; showSec("channels"); 0`); const list = k => t.js(`[...document.querySelector('#chbox [data-mhz="${k}"]').options].map(o => o.textContent.replace(/ +/, " ")).filter(x => /^F/.test(x))`); await until("Channels", () => t.js(`!!document.querySelector('#chbox [data-mhz="0"]') && draft[${free}].on`));
    const F = ["F2 5760", "F4 5800", "F5 5820", "F6 5840", "F7 5860", "F8 5880"]; same("not in the list", await list(free ? 0 : 1), F); same("but where it is on", [await list(free), await t.js(`document.querySelector('#chbox [data-mhz="${free}"]').selectedOptions[0].textContent.slice(0, 2)`)], [["F2 5760", "F3 5780", ...F.slice(1)], "F3"]);
    const flip = () => t.js(`document.querySelector('#chbox [data-chon="${free}"]').click(); 0`); await flip(); same("off", await t.js(`[draft[${free}].on, label(draft[${free}].mhz)]`), [false, "F3"]); await flip(); same("and on again it is R4", await t.js(`[draft[${free}].on, label(draft[${free}].mhz)]`), [true, "R4"]); await flip(); await t.js(`document.querySelector("#chbox [data-act=savech]").click(); 0`); await until("off on the timer", async () => await on() === "R3,R4"); same("a race does not turn it on", await t.js(`mhzFor([${free}])[${free}]`), 5769); same("old laps keep their name", await t.js("[label(5740), label(5780), label(5760)]"), ["F1", "F3", "F2"]); same("no fault", t.errors, []);
  },
  async "people: a timer that rests is not nobody in the air: it is said, and can be woken"() {
    const i = serve("--gate"), at = `http://127.0.0.1:${MOCK + i}/mock/`, set = q => fetch(at + q, {method: "POST"}); await until("the mock", () => set("air?empty=1").catch(() => null)); const t = await open("rests", {mock: i, path: "?mode=practice&quiet"}), says = () => t.js(`document.querySelector("#pbody .empty")?.textContent`);
    await until("nobody", async () => await says() === "Nobody in the airTurn a drone on and it shows up here."); await set("rest?on=1"); await until("it rests", async () => await says() === "The timer restsA drone that is turned on wakes it. Wake it now");
    await t.js(`document.querySelector("[data-act=wake]").click()`); same("it is on its way", await t.js(`document.querySelector("[data-act=wake]")?.textContent ?? "Waking"`), "Waking"); await until("awake", async () => /^Nobody/.test(await says())); same("it listens", await t.js("listens() && !resting()"), true);
  },
  async "people: who the timer still lists as heard gets a channel, however long ago that was by the clock"() {
    const t = await people("longago", "?mode=practice&quiet"), on = () => t.js("st.slots.some(s => s.on && s.mhz === 5880)"); same("no seat on it", await on(), false);
    await t.js(`{ st.air.heard = [{mhz: 5880, db: 30, ago: 200, since: Math.round(timerNow()) - 400000, also: []}]; listenAt = -Infinity; listen(); }`); await until("a seat", async () => { await t.js(`api("/api/state?since=0").then(s => { st = {...st, slots: s.slots}; return 1; })`); return on(); });
  },
  async "people: what a strong drone sets off beside its own channel has no splits, no top speed, and is not said"() {
    const t = await people("ghost", "?mode=practice&quiet"); await t.js(`{ const now = window.flownAt = Math.round(timerNow()); st.air.heard = [{mhz: 5658, db: 60, ago: 0, since: now - 60000, also: []}]; 0 }`); await t.fly(0, [50000, 40000, 30000, 3000], "flownAt"); await t.fly(1, [49500, 40400, 29800, 2700], "flownAt");
    await t.js(`{ course = {rev: 1, timers: [{id: "a", name: "Start", m: 60, heard: 1}, {id: "b", name: "Tunnel", heard: 1}]}; for (const x of passes) splits.laps.set(passId(x), {seat: x.seat, start: x.ms, end: x.ms + 10000, legs: [{ms: 2000, sure: true, mps: 30 + x.seat, mps_sure: true, mps_board: true}, {ms: 8000, sure: true}]}); 0 }`);
    same("only the laps of the drone itself", await t.js("splitLaps().map(l => l.seat).join()"), "0,0,0,0"); await t.js("setPractice({stops: (at => [at + 2000, at + 4000])(passes[1].ms)}); 0"); same("nor a lap over a pause", await t.js("splitLaps().length"), 3); await t.js("prefs.session.stops = []; 0"); await t.clear();
    await t.js("prefs.callouts.on = true; announceSpeeds([...splits.laps.values()].slice(-1)); 0"); await sleep(600); same("not said", (await t.heard()).join(), "");
    await t.js("announceSpeeds([...splits.laps.values()].filter(l => !l.seat).slice(-1).map(l => ({...l, start: Math.round(timerNow()) - 3000}))); 0"); await until("the drone's own is", async () => /speed 108/.test((await t.heard()).join()));
  },
  async "people: a heat that is set up is changed only on the Race page"() {
    const t = await people("setup", "?mode=race&quiet"), heats = () => t.js("prefs.heats.map(h => Object.entries(h).map(([s, id]) => `${nameOf(id)}@${+s + 1}`).join(' '))");
    await t.js(`{ ["Anna", "Bo"].forEach((n, i) => sit(addPerson(n).id, i)); }`); same("one heat follows Practice", await heats(), ["Anna@1 Bo@2"]);
    await t.js(`sit(profile(prefs.seated[0]).id, 2)`); same("also to a new channel", await heats(), ["Bo@2 Anna@3"]);
    await t.js(`{ sit(profile(prefs.seated[2]).id, 0); prefs.raceUse = [0, 1]; for (const n of ["Cia", "Dan"]) addPerson(n); setHeats(2); [[0, 0], [0, 1], [1, 0], [1, 1]].forEach(([h, s], i) => putInHeat(prefs.profiles[i].id, h, s)); }`);
    const set = ["Anna@1 Bo@2", "Cia@1 Dan@2"]; same("set up", await heats(), set); same("no seat in Practice from a heat", await t.seated(), "Anna,Bo,,,,,,");
    await t.js(`{ const [a, b] = prefs.profiles; sit("", 0); sit("", 1); sit(a.id, 1); sit(b.id, 0); }`); same("two change channel in Practice", await heats(), set);
    await t.js(`sit("", 0)`); same("one stops in Practice", await heats(), set);
    await t.js(`sit(addPerson("Eva").id, 3)`); same("no free place: nobody moves", await heats(), set); same("the race's channels are its own", await t.js("raceSeats()"), [0, 1]);
    const before = await t.seated(); await t.js(`putInHeat(prefs.profiles[0].id, 1, 0)`); same("a move in the heats", await heats(), ["Cia@1 Bo@2", "Anna@1 Dan@2"]); same("moves nobody in Practice", await t.seated(), before);
    await t.js(`dropPerson(prefs.profiles[2].id)`); await until("Cia gone", async () => (await heats())[0] === "Bo@2"); await t.js(`dropPerson(prefs.profiles[1].id)`);
    await until("an emptied heat keeps its letter", async () => (await heats()).length === 2); same("the other is still B", (await heats())[1], "Anna@1 Dan@2");
    await t.js(`sit(profile(prefs.seated[3]).id, 3); sit(addPerson("Fia").id, 1)`); same("a free place is taken, on the own channel", (await heats())[0].includes("Fia@2"), true);
  },
  async "people: laps follow the person through a new name, and keep it when the person is deleted"() {
    const t = await people("names", "?mode=race&quiet"); await t.air("fly=5658&fly=5695&lap=4");
    await t.js(`{ sit(addPerson("Ana").id, 0); sit(addPerson("Bo").id, 1); }`); await t.js(`command("cmd=format&end_by=laps&laps=2&holeshot=0&min_lap_ms=3000&delay_min=0&delay_max=0&auto=0")`); await until("the format", () => t.js("st.race.format.laps === 2"));   // two: the first one through does not end it alone
    await t.js("startRace(false)"); await until("the round", () => t.js("st.race.rounds.length === 1 && st.race.rounds[0].end_ms != null && session().state === 'idle'"), 60000);
    const names = () => t.js(`[roundView(session().rounds[0]).rows.map(r => r.p.name).sort(), sessionView().rows.map(r => r.p.name).sort(), [...new Set(sessionCsv(sessionData()).trim().split("\\n").slice(1).map(l => l.split(",")[2]))].sort()]`);
    same("refused", await t.js(`renamePerson(prefs.profiles[0].id, " bo ")`), false); same("unchanged", await t.js("prefs.profiles[0].name"), "Ana");
    await t.js(`renamePerson(prefs.profiles[0].id, "Anna")`); same("the round, the session and the CSV", await names(), Array(3).fill(["Anna", "Bo"]));
    const id = await t.js("prefs.profiles[0].id"); await t.js(`dropPerson("${id}")`); await until("deleted", () => t.js(`!prefs.seated.includes("${id}")`));
    same("the laps keep the name", await names(), Array(3).fill(["Anna", "Bo"])); same("out of the picker", await t.js("peopleFor(0).map(p => p.name)"), ["Bo"]);
    same("typed again: the same person", await t.js(`addPerson("anna").id`), id); same("in the picker", await t.js("peopleFor(0).map(p => p.name).sort()"), ["Anna", "Bo"]);
  },
  async "people: what a browser had saved before is kept"() {
    const mock = serve(), a = await open("before", {mock, path: "?mode=race&quiet"});
    await a.js(`localStorage.setItem("c5gate", JSON.stringify({names: ["Anna", "Pilot 2", "Bo", ...Array(5).fill("Pilot 4")], profiles: [{id: "a", name: "Anna", here: true, seat: 0}, {id: "b", name: "Bo", here: true, seat: 2}, {id: "c", name: "Cia", here: false, seat: 0}], seatProfiles: ["a", "", "b", "", "", "", "", ""], clipSeats: ["a", "", "b", "", "", "", "", ""], heats: [{0: "a"}, {0: "b"}], heatsByHand: true, raceUse: [0]})), savePrefs = () => {}, 1`);
    const b = await open("before", {mock, path: "?mode=race&quiet"}); await until("read", () => b.js("!!prefs.seated"));
    same("seats", await b.js("prefs.seated"), ["a", "", "b", "", "", "", "", ""]); same("heats", await b.js("prefs.heats"), [{0: "a"}, {0: "b"}]); same("people", await b.js("prefs.profiles.map(p => p.name)"), ["Anna", "Bo", "Cia"]);
    same("who flew here last", await b.js("peopleFor(2)[0].id"), "b");
  },
  async "kept: two pages on one dongle show the same, and each keeps what the other changed"() {
    const mock = serve("--gate"), path = "?mode=practice&quiet", a = await open("kept-a", {mock, path}), b = await open("kept-b", {mock, path});
    const names = t => t.js(`prefs.profiles.filter(p => !p.gone).map(p => p.name).sort().join()`), both = (what, want, get) => Promise.all([a, b].map((t, i) => until(`${what}, page ${i + 1}`, async () => await get(t) === want, 4000)));
    await a.js(`addPerson("Anna")`); await both("Anna", "Anna", names); await Promise.all([a.js(`addPerson("Bo")`), b.js(`addPerson("Cia")`)]); await both("all three", "Anna,Bo,Cia", names);
    // Different things at the same moment, then the same thing.
    await Promise.all([a.js(`sit(pilotNamed("Anna").id, 0)`), b.js(`sit(pilotNamed("Bo").id, 1)`), b.js(`renamePerson(pilotNamed("Cia").id, "Cilla")`)]);
    await both("the seats", "Anna,Bo,,,,,,", t => t.js("prefs.seated.map(id => id && nameOf(id)).join()")); await both("the name", "Anna,Bo,Cilla", names);
    await a.js(`sit(pilotNamed("Cilla").id, 0)`); await sleep(1500); await b.js(`sit(pilotNamed("Anna").id, 0)`); await both("the last one", "Anna", t => t.js("nameOf(prefs.seated[0])"));
    await a.js("prefs.expert = prefs.mph = true; savePrefs()"); await both("the choices too", "true,true", t => t.js("[prefs.expert, prefs.mph].join()")); same("all that is written is read", await a.js("Object.keys(itemsNow()).filter(k => !isMine(k))"), []);
    const got = await fetch(`http://127.0.0.1:${MOCK + mock}/api/kept`).then(r => r.text()); same("nothing secret, and no name twice", [/uid|phrase|key"/i.test(got), got.match(/Anna/g).length], [false, 1]);
  },
  async "kept: a recording stays on the dongle for every page, and is played for its pilot alone"() {
    const mock = serve("--gate"), at = `http://127.0.0.1:${MOCK + mock}`, path = "?mode=practice&quiet", a = await open("rec-a", {mock, path});
    // A silent WAV of so many ms, 8 kHz and 8 bits, chosen in the settings.
    const give = (t, name, ms) => t.js(`{ const n = ${ms * 8}, b = new Uint8Array(44 + n).fill(128), v = new DataView(b.buffer), w = (o, x) => [...x].forEach((c, i) => b[o + i] = c.charCodeAt()); w(0, "RIFF"); v.setUint32(4, 36 + n, true); w(8, "WAVEfmt "); v.setUint32(16, 16, true); v.setUint16(20, 1, true); v.setUint16(22, 1, true); v.setUint32(24, 8000, true); v.setUint32(28, 8000, true); v.setUint16(32, 1, true); v.setUint16(34, 8, true); w(36, "data"); v.setUint32(40, n, true); changeClip(pilotNamed("${name}").id, new File([b], "x.wav")); }`);
    const plays = (t, name) => t.js(`(async p => Math.round((await clipOf({id: p.id, name: p.name, seat: prefs.seated.indexOf(p.id)}))?.duration * 1000) || 0)(pilotNamed("${name}"))`), hears = (t, name, ms) => until(`${name}: ${ms}`, async () => await plays(t, name) === ms, 6000);
    const there = async () => Promise.all([0, 1, 2, 3, 4, 5].map(async i => { const r = await fetch(`${at}/api/voice/pilot/${i}`); return r.ok ? ((await r.arrayBuffer()).byteLength - 44) / 8 : 0; }));
    await a.js(`{ sit(addPerson("Anna").id, 0); addPerson("Bo"); addPerson("Cia"); 0 }`); await give(a, "Anna", 200); await until("on the dongle", async () => (await there())[0] === 200);
    // A browser that was never here has none itself: that is no reason to take it away.
    const b = await open("rec-b", {mock, path}); await until("the list", () => b.js(`!!pilotNamed("Anna") && prefs.seated[0] === pilotNamed("Anna").id`)); await hears(b, "Anna", 200); await sleep(1500); same("still there", await there(), [200, 0, 0, 0, 0, 0]);
    // It puts another pilot on that channel, and Anna on a new one.
    await b.js(`{ sit(pilotNamed("Bo").id, 0); sit(pilotNamed("Anna").id, 2); 0 }`); await until("the other page knows", () => a.js(`prefs.seated[2] === pilotNamed("Anna").id`)); await sleep(1500);
    for (const t of [a, b]) { same("not Anna's for Bo", await plays(t, "Bo"), 0); same("Anna keeps hers", await plays(t, "Anna"), 200); }
    // Bo gets one, in the place of his channel. The browser that has Anna's puts it in hers.
    await give(b, "Bo", 300); await until("both are there", async () => (await there()).join() === "300,0,200,0,0,0"); await hears(a, "Bo", 300); await hears(b, "Anna", 200);
    await give(b, "Bo", 400); await hears(a, "Bo", 400);
    // What lies there without a word in the list is nobody's.
    await fetch(`${at}/api/voice/pilot/4`, {method: "PUT", body: new Uint8Array(99)}); await b.js(`{ sit(pilotNamed("Cia").id, 4); 0 }`); const c = await open("rec-c", {mock, path}); await until("the list", () => c.js(`prefs.seated[4] === pilotNamed("Cia")?.id`)); await hears(c, "Bo", 400); await hears(c, "Anna", 200); same("nobody's", await plays(c, "Cia"), 0);
    // A page whose first read is lost reads it again a little later.
    const d = await open("rec-d", {mock, path, first: `{ const f = fetch; window.LOST = 0; window.fetch = (u, o) => /voice.pilot/.test(u) && !LOST++ ? Promise.reject(TypeError("gone")) : f(u, o); }`}); await until("lost once", () => d.js("LOST > 0")); await until("Bo: 400 there too", async () => await plays(d, "Bo") === 400, 12000);
    // Taken away where it was made, and with its pilot.
    await b.js(`changeClip(pilotNamed("Bo").id, null)`); await hears(a, "Bo", 0); await hears(c, "Bo", 0); same("Anna's stays", (await there())[2], 200);
    await c.js(`dropPerson(pilotNamed("Anna").id)`); await until("gone with Anna", async () => (await there())[2] === 0); await sleep(1500); same("and stays away", (await there()).slice(0, 4), [0, 0, 0, 0]);
  },
  async "kept: an empty dongle, one of a friend's, and one that lost its power"() {
    const mock = serve("--gate"), at = `http://127.0.0.1:${MOCK + mock}`, path = "?mode=practice&quiet", post = q => fetch(`${at}/mock/kept?${q}`, {method: "POST"}), text = () => fetch(`${at}/api/kept`).then(r => r.text());
    const head = async () => JSON.parse((await text()).split("\n")[0]), put = async body => fetch(`${at}/api/kept?store=${(await head()).store}`, {method: "POST", body});
    const t = await open("kept-one", {mock, path}), names = () => t.js(`prefs.profiles.filter(p => !p.gone).map(p => p.name).sort().join()`);
    await t.js(`addPerson("Anna")`); await until("handed over", async () => /Anna/.test(await text()));
    // What was not saved when the power went comes back from the page.
    await post("save=1"); await t.js(`addPerson("Bo")`); await until("Bo", async () => /"Bo"/.test(await text())); await post("restart=1"); await until("Bo again", async () => /"Bo"/.test(await text()));
    // A friend's dongle: theirs is shown, and nothing of mine goes there.
    await post("wipe=1"); await put(`p/zed\t{"name":"Zed"}`); await until("Zed alone", async () => await names() === "Zed"); await sleep(1500); same("nothing of mine", /Anna|Bo/.test(await text()), false);
    // An erased one: never by itself.
    await post("wipe=1"); await sleep(3000); same("still empty", (await head()).rev, 0);
    // No room: said, and what was there stays.
    await post("wipe=1&max=60"); await put(`p/zed\t{"name":"Zed"}`); await until("Zed again", async () => await names() === "Zed"); await t.js(`addPerson("A name that is long")`);
    await until("said", () => t.js(`/no room/.test(document.body.innerText)`)); same("Zed stays", /Zed/.test(await text()), true); await post("max=12000");
    // An older dongle: the page goes on with the browser's own list.
    await post("old=1"); await t.js(`addPerson("Dan")`); same("Dan", /Dan/.test(await names()), true);
  },
  async "kept: the offer to put a list back is there after a reload"() {
    const mock = serve("--gate"), at = `http://127.0.0.1:${MOCK + mock}`, t = await open("kept-1", {mock}); const text = () => fetch(`${at}/api/kept`).then(r => r.text());
    await t.js(`addPerson("Anna")`); await until("handed over", async () => /Anna/.test(await text()));
    await fetch(`${at}/mock/kept?wipe=1`, {method: "POST"}); await until("the offer", () => t.js("!!offerSay()"));
    await reloaded(t); await until("back", () => t.js("online() && !!kept").catch(() => false)); await sleep(1500); same("after a reload", await t.js("/Put back 1 pilot/.test(offerSay())"), true);
    await t.js("putBack(false)"); same("not wanted", await t.js("offerSay()"), ""); await reloaded(t); await sleep(500); await until("back again", () => t.js("online() && !!kept").catch(() => false)); await sleep(1500); same("nor asked again", await t.js("offerSay()"), "");
  },
  async "kept: the offer stays when another page writes a switch to the erased dongle"() {
    const mock = serve("--gate"), at = `http://127.0.0.1:${MOCK + mock}`, t = await open("kept-2", {mock}); const text = () => fetch(`${at}/api/kept`).then(r => r.text());
    await t.js(`addPerson("Anna")`); await until("handed over", async () => /Anna/.test(await text()));
    await fetch(`${at}/mock/kept?wipe=1`, {method: "POST"}); await until("the offer", () => t.js("!!offerSay()")); const {store} = JSON.parse((await text()).split("\n")[0]);
    await fetch(`${at}/api/kept?store=${store}`, {method: "POST", body: "call/diff\ttrue"}); await until("read", () => t.js("prefs.callouts.diff")); same("still offered", await t.js("/Put back 1 pilot/.test(offerSay())"), true);
    await t.js("putBack(true)"); await until("Anna is there again", async () => /Anna/.test(await text())); same("with the switch", await t.js("prefs.callouts.diff"), true);
  },
  async "kept: a full dongle is not asked again and again"() {
    const mock = serve("--gate"), at = `http://127.0.0.1:${MOCK + mock}`, t = await open("kept-3", {mock, path: "?mode=race&quiet"}); const text = () => fetch(`${at}/api/kept`).then(r => r.text());
    await t.js(`addPerson("Anna")`); await until("handed over", async () => /Anna/.test(await text())); await fetch(`${at}/mock/kept?max=60`, {method: "POST"});
    await t.js(`{ window.POSTS = 0; const f = fetch; window.fetch = (u, o) => { if (/api.kept/.test(u) && o?.method === "POST") POSTS++; return f(u, o); }; lineups[sessKey()] = {at: Date.now(), r: {1: {start: 1, ran: true, h: null, s: {0: {id: prefs.profiles[0].id, name: "Anna", mhz: 5658}}}}}; addPerson("Somebody with a name"); }`);
    await sleep(3000); const n = await t.js("POSTS"); await t.js(`prefs.profiles.pop(); lineups = {}; savePrefs()`); same("few tries", n < 8 || n, true);
  },
  async "kept: two pages name two pilots at the same moment, and both have their laps"() {
    const mock = serve("--gate"), path = "?mode=practice&quiet", a = await open("kept-4a", {mock, path}), b = await open("kept-4b", {mock, path});
    await a.js(`addPerson("Anna"); addPerson("Bo")`); await until("both", () => b.js("prefs.profiles.length === 2")); await sleep(1500);
    await Promise.all([a.js(`sit(pilotNamed("Anna").id, 0)`), b.js(`sit(pilotNamed("Bo").id, 1)`)]); await sleep(4000);
    for (const t of [a, b]) same("who had which channel", await t.js(`[0, 1].map(s => nameOf(flewLog().findLast(x => x[1] === s)?.[2]))`), ["Anna", "Bo"]);
  },
  async "kept: a change sent just after the dongle lost its power does not hide what it lost"() {
    const mock = serve("--gate"), at = `http://127.0.0.1:${MOCK + mock}`, t = await open("kept-5", {mock}); const text = () => fetch(`${at}/api/kept`).then(r => r.text());
    await t.js(`addPerson("Zed")`); await until("Zed", async () => /Zed/.test(await text())); await fetch(`${at}/mock/kept?save=1`, {method: "POST"});
    await t.js(`addPerson("Anna")`); await until("Anna", async () => /Anna/.test(await text())); await sleep(500);
    await t.js(`fetch("/mock/kept?restart=1", {method: "POST"}).then(() => { addPerson("Bo"); return 1; })`); await until("Bo", async () => /Bo/.test(await text())); await sleep(3000); same("Anna is back", /Anna/.test(await text()), true);
  },
  async "kept: what somebody else wrote beside the same change is read"() {
    const mock = serve("--gate"), at = `http://127.0.0.1:${MOCK + mock}`, t = await open("kept-6", {mock}); const text = () => fetch(`${at}/api/kept`).then(r => r.text());
    await t.js(`addPerson("Zed")`); await until("Zed", async () => /Zed/.test(await text())); await sleep(500);
    await t.js(`fetch("/api/kept?store=" + kept.store, {method: "POST", headers: {"Content-Type": "text/plain"}, body: "call/diff\\ttrue\\nexpert\\ttrue"}).then(() => { prefs.expert = true; savePrefs(); return 1; })`); await sleep(3000); same("the other switch", await t.js("prefs.callouts.diff"), true);
  },
  async "kept: a newer page's field in a pilot stays when this one renames them"() {
    const mock = serve("--gate"), at = `http://127.0.0.1:${MOCK + mock}`, t = await open("kept-7", {mock}); const text = () => fetch(`${at}/api/kept`).then(r => r.text());
    await t.js(`addPerson("Zed")`); await until("Zed", async () => /Zed/.test(await text())); const id = await t.js("prefs.profiles[0].id"), {store} = JSON.parse((await text()).split("\n")[0]);
    await fetch(`${at}/api/kept?store=${store}`, {method: "POST", body: `p/${id}\t{"name":"Zed","club":"X"}`}); await sleep(2000); await t.js(`renamePerson("${id}", "Zeb")`); await until("Zeb", async () => /Zeb/.test(await text())); same("the club", /"club":"X"/.test(await text()), true);
  },
  // The browser's storage takes one of the two, what the page works with (c5gate) or the list it came from (c5kept), and refuses the other.
  async "kept: in a browser whose storage is full, what others wrote stays on the dongle after a reload"() {
    await Promise.all(["c5gate", "c5kept"].map(async full => {
      const mock = serve("--gate"), at = `http://127.0.0.1:${MOCK + mock}`, t = await open(`kept-full-${full}`, {mock}); const text = () => fetch(`${at}/api/kept`).then(r => r.text());
      await t.js(`addPerson("Zed")`); await until("Zed", async () => /Zed/.test(await text())); await sleep(500); const {store} = JSON.parse((await text()).split("\n")[0]), put = body => fetch(`${at}/api/kept?store=${store}`, {method: "POST", body});
      await t.js(`{ const set = Storage.prototype.setItem; Storage.prototype.setItem = function (k, v) { if (k === "${full}") throw new DOMException("full", "QuotaExceededError"); return set.call(this, k, v); }; }`);
      await put(`p/new1\t{"name":"Ylva"}\np/new2\t{"name":"Olle"}\np/new3\t{"name":"Tor"}`); await until("read", () => t.js(`!!pilotNamed("Ylva") && !!pilotNamed("Olle")`)); same("it says so", await t.js("keepBad"), "full");
      await t.js(`prefs.mph = true; savePrefs()`); await until("sent", async () => /^mph/m.test(await text())); await sleep(300);
      await t.js("window.fetch = () => new Promise(() => {}); 0"); await sleep(300); await put(`p/new2\t{"name":"Olof"}\np/new3\t{"name":"Tor","gone":true}`);   // while this page is away
      await reloaded(t); await until("read again", () => t.js("!!kept && online()").catch(() => false)); await sleep(1500);
      const now = Object.fromEntries((await text()).split("\n").slice(1).filter(l => /^p\/new/.test(l)).map(l => [l.split("\t")[0], JSON.parse(l.split("\t")[2])]));
      same(`${full} refused`, now, {"p/new1": {name: "Ylva"}, "p/new2": {name: "Olof"}, "p/new3": {name: "Tor", gone: true}}); same("and Zed", /Zed/.test(await text()), true);
      same("nothing refused any more", [await t.js(`people().map(p => p.name).sort().join()`), await t.js("prefs.mph")], ["Olof,Ylva,Zed", true]);
    }));
  },
  async "kept: a round left out by one page and counted again by the other"() {
    const mock = serve("--gate"), path = "?mode=race&quiet", a = await open("kept-8a", {mock, path}), b = await open("kept-8b", {mock, path});
    await a.js(`{ sit(addPerson("Ana").id, 0); sit(addPerson("Bo").id, 1); }`); await a.js(`command("cmd=format&end_by=laps&laps=1&holeshot=0&min_lap_ms=3000&delay_min=0&delay_max=0&auto=0")`); await until("the format", () => a.js("st.race.format.laps === 1"));
    await a.js("startRace(false)"); await until("the round", () => a.js("st.race.rounds.length === 1 && st.race.rounds[0].end_ms != null && session().state === 'idle'"), 90000); await sleep(1500);
    const off = t => t.js("discarded(session().rounds[0])"); await a.js("discardRound(1, true)"); await until("left out on both", async () => await off(b), 6000); await b.js("discardRound(1, false)"); await sleep(4000); same("both", [await off(a), await off(b)], [false, false]);
  },
  async "kept: a page opened for the first time after a round goes on, and its own fault is not a dongle that is away"() {
    const t = await open("kept-11", {mock: serve("--gate"), path: "?mode=practice&quiet"}); await until("read", () => t.js("!!kept && online()"));
    await t.stop(); same("no heats of its own yet", await t.js(`{ const was = st; st = {...st, race: {...st.race, rounds: [{n: 1, start: 1000, end_ms: 2000}]}}; prefs.heats = null; prefs.heatsSet = false; let r; try { arrange(); r = [prefs.heatsSet, prefs.heats.length]; } catch (e) { r = e.message; } st = was; r; }`), ["flown", 1]);
    await t.js(`{ window.real = noteStart; noteStart = () => { throw Error("on purpose"); }; }`); await t.go(); const ids = () => t.js("alerts().map(x => x.id).filter(x => /fault|server/.test(x)).join()"); await until("said", async () => await ids() === "fault"); same("still there", await t.js("[reachable, online()]"), [true, true]);
    await t.js("noteStart = real; 0"); await until("over", async () => await ids() === "");
  },
  async "kept: a phone that wakes with an old list sends nobody home before it has read the new one"() {
    const mock = serve("--gate"), path = "?mode=practice&quiet", a = await open("kept-12a", {mock, path}), b = await open("kept-12b", {mock, path}); await fetch(`http://127.0.0.1:${MOCK + mock}/mock/air?empty=1`, {method: "POST"});
    await a.js(`sit(addPerson("Gus").id, 7)`); const gus = t => t.js("nameOf(prefs.seated[7])"); await until("on both", async () => await gus(b) === "Gus"); await sleep(1000);
    // Asleep for five hours: what it has is from before. Meanwhile somebody else flew, and wrote.
    await b.stop(); await b.js(`{ const p = pilotNamed("Gus"), k = "p/" + p.id; p.at -= 5 * 3600000; prefsWas = copy(prefs); keepWrite("c5gate", JSON.stringify(prefs)); kept.as[k] = itemsNow()[k]; kept.items[k][1] = kept.as[k]; storeCopy(); }`);
    await a.js(`addPerson("Eva")`); await sleep(1000); await b.js(`{ const f = fetch; window.fetch = async (u, o) => { if (/api.kept/.test(u) && !o?.method) await new Promise(r => setTimeout(r, 1500)); return f(u, o); }; }`); await b.go();
    await until("it has read it", () => b.js(`!!pilotNamed("Eva")`)); await sleep(2500); same("Gus sits there still, on both", [await gus(a), await gus(b)], ["Gus", "Gus"]);
  },
  async "kept: an answer that a phone slept over is not taken for the dongle's list of now"() {
    const mock = serve("--gate"), t = await open("kept-22", {mock, path: "?mode=practice&quiet"}); await fetch(`http://127.0.0.1:${MOCK + mock}/mock/air?empty=1`, {method: "POST"}); await until("read", () => t.js("!!kept && online()"));
    await t.js(`sit(addPerson("Gus").id, 7)`); await until("sent", () => t.js(`Object.keys(kept.as).some(k => k.startsWith("p/")) && !keptBusy`)); await t.stop();
    // Asked, then five hours asleep, then the answer.
    await t.js(`{ const f = fetch, now = Date.now; window.fetch = async (u, o) => { const r = await f(u, o); if (/api.state/.test(u)) { window.fetch = f; Date.now = () => now() + 5 * 3600000; } return r; }; }`);
    const gus = () => t.js("refresh().then(() => nameOf(prefs.seated[7]))"); same("he sits there still", await gus(), "Gus"); same("until it has asked now", await gus(), "");
  },
  async "kept: news of the list in the answer to a question that was kept: read first, then what the page does by itself"() {
    const mock = serve("--gate"), path = "?mode=practice&quiet", a = await open("kept-23a", {mock, path}), b = await open("kept-23b", {mock, path}); await until("both have the list", async () => await a.js("!!kept && listRead()") && await b.js("!!kept && listRead()"));
    // What b knows each time it sets out to do something by itself: whether the list it has is the one the answer names, whether it believes so, and whether the dongle kept the question.
    await b.js(`{ window.ACTS = []; let tag = null, kept4 = false; const f = fetch, act = arrange; window.fetch = async (u, o) => { if (/api.kept/.test(u) && !o?.method) await new Promise(r => setTimeout(r, 1000)); const r = await f(u, o); if (/api.state/.test(u)) { tag = r.headers.get("X-Kept"); kept4 = r.headers.get("X-Ask") === "0"; } return r; }; arrange = () => { if (tag != null) ACTS.push([kept.tag === tag, listRead(), kept4].join()); return act(); }; }`);
    await until("b has done something before", () => b.js("ACTS.at(-1) === 'true,true,true' && ACTS.splice(0, ACTS.length - 1).length > -1")); await a.js(`addPerson("Eva")`); await until("b has read it", () => b.js(`!!pilotNamed("Eva")`)); await sleep(600);
    const acts = await b.js("ACTS"), turns = acts.filter((x, i) => x !== acts[i - 1]); same("the list, before, while it is read and after", turns, ["true,true,true", "false,false,true", "true,true,true"]); same("no fault", [a.errors, b.errors], [[], []]);
  },
  async "kept: with heats, two pages know the same pilots in a round, also one that learns of the next heat first"() {
    const mock = serve("--gate"), path = "?mode=race&quiet", a = await open("kept-13a", {mock, path}), b = await open("kept-13b", {mock, path}); await until("read", () => a.js("!!kept"));
    await a.js(HEATS(["Anna", "Bo"], [0])); await until("two heats on both", () => b.js("prefs.heats?.length === 2 && prefs.heatsSet === 'hand'")); await a.js(`command("cmd=format&end_by=laps&laps=1&holeshot=0&min_lap_ms=3000&delay_min=4&delay_max=4&auto=0")`); await until("the format", () => b.js("st.race.format.laps === 1")); await sleep(1000);
    await b.stop(); await a.js("startRace(false)"); await until("the next heat is up", () => a.js("prefs.heatNext === 1")); same("not begun", await a.js("st.race.state === 'running'"), false); await sleep(1000);
    await b.js("readKept().then(() => 1)"); await b.go(); const flies = t => t.js("lineupOf(session().rounds.at(-1))?.s[0]?.id").then(id => id ? t.js(`nameOf("${id}")`) : ""); await until("it knows the round", async () => !!await flies(b)); same("who flies", [await flies(a), await flies(b), await b.js("prefs.heatNext")], ["Anna", "Anna", 1]);
    await until("it runs", () => a.js("session().state === 'running'"), 20000); await sleep(2000); const text = await fetch(`http://127.0.0.1:${MOCK + mock}/api/kept`).then(r => r.text()), id = await a.js(`pilotNamed("Anna").id`); same("nobody wrote another", /^round.*$/m.exec(text)?.[0].includes(id), true);
    await a.js("stopRace()"); await until("over", () => a.js("session().state === 'idle'"));
  },
  async "kept: with heats, the page that started a round is right about who flies, also when the other one hears of it first"() {
    const mock = serve("--gate"), path = "?mode=race&quiet", a = await open("kept-21a", {mock, path}), b = await open("kept-21b", {mock, path}); await until("read", () => a.js("!!kept"));
    await a.js(HEATS(["Anna", "Bo", "Cia"], [0])); await until("three heats on both", () => b.js("prefs.heats?.length === 3 && prefs.heatsSet === 'hand'")); await a.js(`command("cmd=format&end_by=laps&laps=1&holeshot=0&min_lap_ms=3000&delay_min=5&delay_max=5&auto=0")`); await until("the format", () => b.js("st.race.format.delay_min === 5")); await sleep(1000);
    // Bo's heat is chosen and started here, and the word of it takes long: the other page still has Anna's as the next.
    await a.js(`{ const f = fetch; window.fetch = async (u, o) => { if (/api.kept/.test(u) && o?.method) await new Promise(r => setTimeout(r, 2000)); return f(u, o); }; prefs.heatNext = 1; savePrefs(); startRace(false); }`);
    const flies = t => t.js("nameOf(lineupOf(session().rounds.at(-1))?.s[0]?.id)"); await until("noted there", async () => !!await flies(b)); same("before it heard", await flies(b), "Anna"); await until("Bo on both", async () => await flies(a) === "Bo" && await flies(b) === "Bo", 9000);
    await sleep(2500); same("and Cia next, on both", [await flies(a), await flies(b), await a.js("prefs.heatNext"), await b.js("prefs.heatNext")], ["Bo", "Bo", 2, 2]); await a.js("stopRace()");
  },
  async "kept: a start that is called off gives its heat back on both pages"() {
    const mock = serve("--gate"), path = "?mode=race&quiet", a = await open("kept-14a", {mock, path}), b = await open("kept-14b", {mock, path}); await until("read", () => a.js("!!kept"));
    await a.js(HEATS(["Anna", "Bo"], [0])); await until("two heats on both", () => b.js("prefs.heats?.length === 2 && prefs.heatsSet === 'hand'")); await a.js(`command("cmd=format&end_by=laps&laps=1&holeshot=0&min_lap_ms=3000&delay_min=8&delay_max=8&auto=0")`); await until("the format", () => b.js("st.race.format.delay_min === 8")); await sleep(500);
    const next = async () => [await a.js("prefs.heatNext"), await b.js("prefs.heatNext")].join(); await a.js("startRace(false)"); await until("Bo's is next", async () => await next() === "1,1"); await a.js("stopRace()"); await until("Anna's again", async () => await next() === "0,0"); await sleep(1500); same("and it stays so", await next(), "0,0");
    same("no round is kept", /^round/m.test(await fetch(`http://127.0.0.1:${MOCK + mock}/api/kept`).then(r => r.text())), false);
  },
  async "kept: a round of the timer's start before does not take the place of the one started now"() {
    const mock = serve("--gate"), at = `http://127.0.0.1:${MOCK + mock}`, a = await open("kept-23", {mock, path: "?mode=race&quiet"}); await until("read", () => a.js("!!kept"));
    await a.js(HEATS(["Anna", "Bo", "Cia"], [0])); await a.js(`command("cmd=format&end_by=laps&laps=1&holeshot=0&min_lap_ms=3000&delay_min=2&delay_max=2&auto=0")`); await until("the format", () => a.js("st.race.format.delay_min === 2 && !keptBusy")); await sleep(500);
    // Another page writes the old round just before this one writes its own.
    await a.js(`{ const f = fetch, key = roundKey(session().session ?? 0, 1); window.fetch = async (u, o) => { if (/api.kept/.test(u) && o?.body?.includes(key)) { window.fetch = f; await f("/api/kept?store=" + kept.store, {method: "POST", headers: {"Content-Type": "text/plain"}, body: key + "\\t" + JSON.stringify({b: boot() - 1, t: 5000, h: 2, s: {0: pilotNamed("Cia").id}})}); } return f(u, o); }; planRound = () => {}; startRace(false); }`);   // as when somebody else pressed Start
    await until("it runs", () => a.js("session().state === 'running'"), 20000); await sleep(1500);
    const text = await fetch(`${at}/api/kept`).then(r => r.text()), round = JSON.parse(/^round\S+\t\d+\t(.*)$/m.exec(text)[1]); same("the round of now, and the next heat", [round.b === await a.js("boot()"), round.s[0] === await a.js(`pilotNamed("Anna").id`), await a.js("prefs.heatNext"), await a.js("nameOf(lineupOf(session().rounds.at(-1))?.s[0]?.id)")], [true, true, 1, "Anna"]); await a.js("stopRace()");
  },
  async "kept: a dongle that cannot hand out its list is told of, and until then nobody is put on another channel"() {
    const mock = serve("--gate"), at = `http://127.0.0.1:${MOCK + mock}`, set = q => fetch(`${at}/mock/${q}`, {method: "POST"}), t = await open("kept-24", {mock, path: "?mode=practice&quiet"}); await set("air?empty=1"); await until("read", () => t.js("!!kept && online()")); await t.js(`addPerson("Ann")`); await until("sent", () => t.js("!keptBusy && !!Object.keys(kept.as).length"));
    const says = () => t.js(`alerts().filter(x => x.id === "list").map(x => x.title).join()`), list = async () => (await (await fetch(`${at}/api/kept`)).text()).split("\n")[0], {store} = JSON.parse(await list()); same("nothing to tell", await says(), "");
    await t.js(`{ window.asks = 0; const f = fetch; window.fetch = (u, o) => { if (/api.kept/.test(u) && !o?.method) asks++; if (/api.cmd/.test(u)) sent.push(o.body); return f(u, o); }; window.sent = []; }`); await set("kept?fail=1"); await fetch(`${at}/api/kept?store=${store}`, {method: "POST", body: `p/zed\t{"name":"Zed"}`}); await until("it knows", () => t.js("!listRead()")); await t.js("sent.length = 0"); await set("air?fly=5917");
    await until("told", async () => await says() === "The pilots cannot be read from the dongle", 15000); await until("the drone is heard", () => t.js("st.air.heard.length > 0")); await sleep(6000); const asks = await t.js("asks"); if (asks > 8) throw new Error(`asked ${asks} times`);
    same("no channel is touched", await t.js("sent"), []); await set("kept?fail=0"); await until("read", () => t.js(`!!pilotNamed("Zed")`), 12000); same("over", await says(), ""); await until("a channel for the drone", () => t.js("slotsNow().some(s => s.on && s.mhz === 5917)"), 15000);
  },
  async "kept: a list that comes damaged is told of, and the goggles hear nothing of who flies before a list is read"() {
    const mock = serve("--gate"), at = `http://127.0.0.1:${MOCK + mock}`, post = (q, body) => fetch(`${at}/${q}`, {method: "POST", body}); await until("the mock", () => post("mock/air?empty=1").catch(() => null)); const t = await open("kept-25", {mock, path: "?mode=practice&quiet"}); await until("read", () => t.js("!!kept && online() && !!gog"));
    const ann = await t.js(`{ sit(addPerson("Ann").id, 7); savePrefs(); pilotNamed("Ann").id; }`); await post("api/goggles", `pilot=${ann}&uid=1,2,3,4,5,6`); await t.js("askGog()"); await until("they know her channel", () => t.js(`gog?.seats[7] === "${ann}" && !gogBusy && !keptBusy`), 15000);
    await t.js(`{ const f = fetch; window.told = []; window.fetch = (u, o) => { if (/api.goggles/.test(u) && o?.body) told.push(o.body); return f(u, o); }; }`); await post("mock/kept?fail=damaged"); await post(`api/kept?store=${await t.js("kept.store")}`, `p/zed\t{"name":"Zed"}`); await until("it knows", () => t.js("!listRead()"));
    await t.js("{ told.length = 0; gog.seats = Array(8).fill('zed'); }"); await until("told", () => t.js(`alerts().some(x => x.id === "list")`), 15000); await sleep(2000); same("nothing to the goggles", await t.js("told"), []);
    await post("mock/kept?fail=0"); await until("read", () => t.js(`!!pilotNamed("Zed")`), 12000); await until("now they hear", () => t.js("told.some(x => /seats=/.test(x))"), 8000); same("no warning any more", await t.js(`alerts().some(x => x.id === "list")`), false);
  },
  async "a timer that does not wake is told of, and can be woken again"() {
    const mock = serve("--gate"), set = q => fetch(`http://127.0.0.1:${MOCK + mock}/mock/${q}`, {method: "POST"}), say = () => t.js(`document.querySelector("[data-act=wake]")?.textContent`); await until("the mock", () => set("air?empty=1").catch(() => null)); const t = await open("wake", {mock, path: "?mode=practice&quiet"}); await until("listens", () => t.js("listens()")); await set("rest?on=1"); await until("rests", async () => await say() === "Wake it now", 15000);
    await t.js(`{ const real = command; command = b => { command = real; return Promise.resolve({}); }; document.querySelector("[data-act=wake]").click(); }`); same("on its way", await say(), "Waking"); await until("again", async () => await say() === "Wake it now", 15000); same("told", await t.js(`$("toast").textContent`), "The timer did not wake. Try again.");
  },
  async "kept: a name given after the round comes to the other page's round too"() {
    const mock = serve("--gate"), path = "?mode=race&quiet", a = await open("kept-15a", {mock, path}), b = await open("kept-15b", {mock, path}); await Promise.all([a, b].map(t => until("read", () => t.js("!!kept && !!st.race"))));
    const round = await a.js(`({start: Math.round(timerNow()) - 60000, f: false, h: null, l: null, ran: true, end: Math.round(timerNow()) - 30000, s: {6: {id: "", name: "R7", mhz: 5880}}})`); for (const t of [a, b]) await t.js(`{ lineups[sessKey()] = {at: Date.now(), r: {1: ${JSON.stringify(round)}}}; saveLineups(); }`); await sleep(1500);
    await a.js(`sit(addPerson("Anna").id, 6)`); const who = t => t.js("lineups[sessKey()].r[1].s[6].name"); same("here", await who(a), "Anna"); await until("there", async () => await who(b) === "Anna", 6000);
  },
  async "kept: a name being typed stays when another page changes the list"() {
    const mock = serve("--gate"), path = "?mode=practice&quiet", a = await open("kept-16a", {mock, path}), b = await open("kept-16b", {mock, path}); await Promise.all([a, b].map(t => until("read", () => t.js("!!kept"))));
    await b.js(`{ openPick({seat: 5}); const i = document.querySelector("#pickform input"); i.focus(); i.value = "Kajs"; i.setSelectionRange(2, 2); }`); await a.js(`addPerson("Eva")`); await until("Eva", () => b.js(`!!pilotNamed("Eva")`)); await sleep(500);
    same("typed, and the place in it", await b.js(`{ const i = document.querySelector("#pickform input"); [i?.value, i === document.activeElement, i?.selectionStart]; }`), ["Kajs", true, 2]);
  },
  async "kept: a list of this browser's own keeps its pilot beside a deleted namesake"() {
    const mock = serve("--gate"), at = `http://127.0.0.1:${MOCK + mock}`; await until("the mock", () => fetch(`${at}/mock/kept?old=1`, {method: "POST"})); const t = await open("kept-17", {mock, path: "?mode=practice&quiet"}); await until("up", () => t.js("online() && !!prefs.heats")); await t.js(`addPerson("Anna"); addPerson("Zed")`);
    const {store} = JSON.parse((await fetch(`${at}/mock/kept?old=0`, {method: "POST"}).then(() => fetch(`${at}/api/kept`)).then(r => r.text())).split("\n")[0]); await fetch(`${at}/api/kept?store=${store}`, {method: "POST", body: `p/old\t{"name":"Anna","gone":true}\np/zed\t{"name":"Zed"}`});
    await until("they meet", () => t.js("!!kept && prefs.store === kept.store")); await sleep(1500); same("both", await t.js("[people().map(p => p.name).sort().join(), people().some(p => p.id === 'zed'), people().some(p => p.id === 'old')]"), ["Anna,Zed", true, false]);
  },
  async "kept: many passes taken out go to the dongle, and what does not fit leaves what is there"() {
    const mock = serve("--gate"), path = "?mode=practice&quiet", a = await open("kept-18a", {mock, path}), b = await open("kept-18b", {mock, path}); await Promise.all([a, b].map(t => until("read", () => t.js("!!kept"))));
    const out = (n, step) => a.js(`takeOut(Array.from({length: ${n}}, (_, i) => (i % 8) + ":" + (36000000 + i * ${step})), true)`), have = t => t.js("Object.keys(takenOut()).length"), item = () => fetch(`http://127.0.0.1:${MOCK + mock}/api/kept`).then(r => r.text()).then(x => /^session.*$/m.exec(x)?.[0] || "");
    await out(300, 1237); await until("on the other page", async () => await have(b) === 300); same("the same ones", await b.js("Object.keys(takenOut()).sort().join()") === await a.js("Object.keys(takenOut()).sort().join()"), true); const was = await item();
    await out(3000, 1237); await sleep(1500); same("as it was", await item(), was); same("and said", await a.js(`/no room for the last change/.test($("toast").textContent)`), true); same("here all of them", await have(a), 3000);
  },
  async "kept: two pilots who are one, both with goggles, leave one on the dongle"() {
    const mock = serve("--gate"), at = `http://127.0.0.1:${MOCK + mock}`, t = await open("kept-19", {mock}); await until("read", () => t.js("!!gog")); for (const p of ["one", "two"]) await fetch(`${at}/api/goggles`, {method: "POST", body: `pilot=${p}&uid=1,2,3,4,5,6`});
    await t.js("askGog()"); await t.js(`sameAs("one", "two")`); await until("one", async () => (await fetch(`${at}/api/goggles`).then(r => r.json())).pilots.filter(p => /one|two/.test(p)).join() === "two");
  },
  async "kept: a page that has not read the other's change is refused, reads it and sends its own again"() {
    const mock = serve("--gate"), path = "?mode=practice&quiet", a = await open("kept-20a", {mock, path}), b = await open("kept-20b", {mock, path}), names = t => t.js("people().map(p => p.name).sort().join()"); await Promise.all([a, b].map(t => until("read", () => t.js("!!kept"))));
    await b.stop(); await b.js(`{ window.real = syncKept; syncKept = tag => tag === undefined ? real() : undefined; window.said = []; const f = fetch; window.fetch = async (u, o) => { const r = await f(u, o); if (/api.kept/.test(u)) said.push((o?.method || "GET") + " " + r.status); return r; }; }`);
    await a.js(`addPerson("Eva")`); await until("Eva is there", async () => /Eva/.test(await fetch(`http://127.0.0.1:${MOCK + mock}/api/kept`).then(r => r.text()))); await b.js(`api("/api/state?since=0").then(() => { addPerson("Kaj"); return 1; })`); await until("both here", async () => await names(b) === "Eva,Kaj");
    await until("both there", async () => await names(a) === "Eva,Kaj"); same("refused once", await b.js("said.join()"), "POST 409,GET 200,POST 200");
    // What the timer's answers say of the list was kept from it, also an answer that was on its way.
    // At the same moment, many times over: nothing of either is lost.
    await b.js("syncKept = real; 0"); await b.go(); for (let i = 0; i < 6; i++) await Promise.all([a, b].map((t, k) => t.js(`addPerson("${"AB"[k]}${i}")`))); await until("all of them on both", async () => await names(a) === await names(b) && (await names(a)).split(",").length === 14, 8000);
  },
  async "kept: a change that did not get through is sent again by itself"() {
    const mock = serve("--gate"), at = `http://127.0.0.1:${MOCK + mock}`, t = await open("kept-9", {mock}); const text = () => fetch(`${at}/api/kept`).then(r => r.text());
    await t.js(`addPerson("Zed")`); await until("Zed", async () => /Zed/.test(await text())); await sleep(500);
    await t.js(`{ const f = fetch; let n = 0; window.fetch = (u, o) => /api.kept/.test(u) && o?.method === "POST" && !n++ ? Promise.reject(Error("gone")) : f(u, o); addPerson("Anna"); }`); await until("Anna", async () => /Anna/.test(await text()), 5000);
  },
  async "kept: a change made while the dongle's answers say nothing of its list goes in with the next one that does"() {
    const mock = serve("--gate"), at = `http://127.0.0.1:${MOCK + mock}`, t = await open("kept-31", {mock}), text = () => fetch(`${at}/api/kept`).then(r => r.text()); await until("read", () => t.js("!!kept && listRead() && !keptBusy"));
    const bare = on => t.js(`{ window.realFetch ??= fetch; window.fetch = !${on} ? realFetch : async (u, o) => { const r = await realFetch(u, o); return /api.state/.test(u) ? new Response(await r.text(), {status: r.status}) : r; }; 0 }`);
    await bare(true); await until("no list", () => t.js("keptTag === null")); await t.js(`addPerson("Zed"); 0`); await bare(false); await until("Zed", async () => /Zed/.test(await text()), 5000);
    // Also one made while another is on its way, and the answer without the list comes in between.
    await until("sent", () => t.js("!keptBusy && !keptAgain && listRead()")); await t.js(`{ const f = fetch; let n = 0; window.fetch = async (u, o) => { const r = await f(u, o); if (/api.kept/.test(u) && o?.method === "POST" && !n++) { addPerson("Anna"); syncKept(null, Date.now()); } return r; }; addPerson("Bo"); } 0`);
    await until("Anna", async () => /Bo/.test(await text()) && /Anna/.test(await text()), 5000); await until("and it is over", () => t.js("!keptBusy && !keptAgain && !keptLate"), 3000);
  },
  async "kept: a change that the dongle has no memory for just now is told once and sent again by itself"() {
    const mock = serve("--gate"), at = `http://127.0.0.1:${MOCK + mock}`, t = await open("kept-24", {mock, path: "?mode=practice&quiet"}), text = () => fetch(`${at}/api/kept`).then(r => r.text()); await until("read", () => t.js("!!kept && listRead() && !keptBusy"));
    await t.js(`{ window.POSTS = []; window.TOLD = []; const f = fetch, say = toast; toast = (m, ...a) => { TOLD.push(m); return say(m, ...a); }; window.fetch = (u, o) => { if (!/api.kept/.test(u) || o?.method !== "POST") return f(u, o); POSTS.push(performance.now()); if (POSTS.length < 3) syncKept(keptTag, performance.now());   /* another answer of the dongle comes meanwhile */ return POSTS.length > 2 ? f(u, o) : Promise.resolve(new Response('{"ok":false,"error":"no memory"}', {status: 503})); }; addPerson("Anna"); }`);
    await until("Anna", async () => /Anna/.test(await text()), 12000); const posts = await t.js("POSTS"), gaps = posts.slice(1).map((x, i) => x - posts[i]);
    if (posts.length !== 3 || gaps.some(g => g < 2900 || g > 4500)) throw Error(`Sent again after ${gaps.map(Math.round)} ms`); same("told once", await t.js("TOLD"), ["The dongle did not take the change: no memory."]); await sleep(600); same("and it is over", [await t.js("POSTS.length"), await t.js("keptLate"), t.errors], [3, false, []]);
  },
  async "kept: a dongle erased between a read and a write is read before it is written to"() {
    const mock = serve("--gate"), at = `http://127.0.0.1:${MOCK + mock}`, t = await open("kept-10", {mock}); const text = () => fetch(`${at}/api/kept`).then(r => r.text());
    await t.js(`addPerson("Zed")`); await until("Zed", async () => /Zed/.test(await text())); await sleep(500);
    // The page does not hear of it: it asks nothing meanwhile.
    await t.stop(); await t.js(`{ window.POSTS = 0; const f = fetch; window.fetch = (u, o) => { if (/api.kept/.test(u) && o?.method === "POST") POSTS++; return f(u, o); }; f("/mock/kept?wipe=1", {method: "POST"}).then(() => addPerson("Anna")); 1; }`);
    await until("the offer", () => t.js("!!offerSay()")); same("one try", await t.js("POSTS"), 1); await t.go(); same("nothing went in", /Zed|Anna/.test(await text()), false); await t.js("putBack(true)"); await until("both", async () => /Zed/.test(await text()) && /Anna/.test(await text()));
  },
};
Object.assign(TESTS, randomPresses({open, serve, until, sleep, lost, MOCK, PUB, chrome: !SAFARI && !FIREFOX}));
function same(what, got, want) { if (JSON.stringify(got) !== JSON.stringify(want)) throw Error(`${what}: ${JSON.stringify(got)}, expected ${JSON.stringify(want)}`); }

const wanted = process.argv[3];   // part of a test's name: run only those
let failed = 0;
try {
  if (FIREFOX) await foxStart(); else if (!SAFARI) await until("Chrome", () => fetch(`http://127.0.0.1:${DEBUG}/json`).then(r => r.ok));
  // Chrome gives sound to 28 pages at most: twelve tests at a time (LANES= for another number), each closing its pages, the longest (the last) first.
  // Playwright's WebKit has no finger that is held or lands late, no notch, and on Linux no film. Those tests are Chrome's alone.
  // Firefox plays nothing at all without a sound card, so what is to be heard is left to the two others.
  const [part, parts] = (process.env.PART || "1/1").split("/").map(Number);
  const left = Object.entries(TESTS).filter(([name, test]) => name.includes(wanted || "") && !(FIREFOX && !SOUND && /heard|HEARD|TIMES|inTime|lapSaid|racer\(/.test(test) && !console.log(`skip  ${name}`)) && !((SAFARI || FIREFOX) && /^the screen|^a phone|^a finger(?!: a double tap)/.test(name) && !console.log(`skip  ${name}`))).filter((x, i) => i % parts === part - 1);
  if (!Object.keys(TESTS).some(name => name.includes(wanted || "")) || !(part >= 1 && part <= parts)) { failed++; console.log(`FAIL  nothing to run: ${wanted || ""} ${process.env.PART || ""}`); }
  // Those with a film, a finger or a movement that is waited for go before them, one by one: Chrome loads no film in a tab behind the others, and draws it
  // seldom, so that a finger is heard late, and gives its page one timer a second. A window of its own is no help while other tests open tabs in it.
  const alone = left.filter(([name, test]) => /^the screen|^pairing: without|^pairing: the page's colours|^a dongle that keeps/.test(name) || /\.phone\(|stickAt|press\("add"\)|added\(\)/.test(test)), rest = left.filter(x => !alone.includes(x));
  for (const [list, n] of [[alone, 1], [rest, +process.env.LANES || 12]]) await Promise.all(Array.from({length: n}, async () => {
    for (let next; (next = list.pop());) await opened.run(Object.assign([], {test: String(next[1]), alone: list === alone, mocks: []}), async () => {
      const [name, test] = next;
      let late; const limit = new Promise((_, no) => { late = setTimeout(async () => no(Error(`No end after ${TEST_MS / 60000} minutes. Asked last: ${opened.getStore().asked}${FIREFOX ? `. ${await foxStill()}` : ""}`)), TEST_MS); });
      try { await Promise.race([test(), limit]); console.log(`ok    ${name}`); } catch (e) { failed++; console.log(`FAIL  ${name}\n      ${e.message}`); }
      clearTimeout(late);
      await Promise.race([sleep(10000), (async () => { await Promise.all(opened.getStore().map(t => t.close())); await (await opened.getStore().context)?.close(); if (opened.getStore().user) await fox.send("browser.removeUserContext", await opened.getStore().user); })()]);
      await stopMocks(opened.getStore().mocks);
    });
  }));
  const stay = mocksUp().length - 1; if (stay) { failed++; console.log(`FAIL  ${stay} mocks still run after their tests`); }   // all but the shared one
  console.log(`${mocks.length} mocks, at most ${mostMocks} at the same time`);
} finally {
  servers.forEach(s => { s.close(); s.closeAllConnections(); }); await tidy();
}
console.log(failed ? `${failed} failed` : "All page tests passed"); process.exit(failed ? 1 : 0);
