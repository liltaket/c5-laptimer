// Browser test of the spoken callouts: each is heard once. It runs web/index.html in headless Chrome against
// mock_server.py, with a stand-in for the browser's speech that behaves as Chrome's was measured to: tabs are
// played one after the other, and a voice that needs the internet gives no event at all without it.
//
//     node firmware/webui-dev/test_callouts.mjs [another index.html [part of a name]]     (Node 22 or later, Google Chrome)
//
// The page is served as http://<name>.test, not localhost: like on the timer, without what browsers keep for https.
import {spawn} from "node:child_process";
import {mkdtempSync, readFileSync, rmSync} from "node:fs";
import http from "node:http";
import {tmpdir} from "node:os";
import {join, resolve} from "node:path";

const DIR = import.meta.dirname, PORT = 20000 + process.pid % 1000 * 10, MOCK = PORT + 4, DEBUG = PORT + 8;
const page = readFileSync(resolve(process.argv[2] || join(DIR, "../../web/index.html")), "utf8");
const end = page.lastIndexOf("}\n</script>");   // the page's script is one block: a way in for the test
const PAGE = page.slice(0, end) + "window.X = c => eval(c); if (/quiet/.test(location.search)) { window.realAnnounce = announce; announce = () => {}; }\n" + page.slice(end);
const sleep = ms => new Promise(r => setTimeout(r, ms));
const profile = mkdtempSync(join(tmpdir(), "callouts-"));
const mocks = [0, 1, 2, 3].map(i => spawn("python3", ["-I", join(DIR, "mock_server.py"), "--port", String(MOCK + i)], {stdio: "ignore"}));
// The page under test before each mock; its ETag changes with the firmware, as on the real servers.
const tags = mocks.map(() => "one");
const servers = mocks.map((_, i) => http.createServer((req, res) => {
  if (req.url === "/" || req.url.startsWith("/?")) return res.writeHead(200, {"Content-Type": "text/html; charset=utf-8", ETag: `"${tags[i]}"`, "Cache-Control": "no-cache"}).end(PAGE);
  req.pipe(http.request({port: MOCK + i, host: "127.0.0.1", path: req.url, method: req.method, headers: req.headers}, r => { res.writeHead(r.statusCode, r.headers); r.pipe(res); }).on("error", () => res.destroy()));
}).listen(PORT + i, "127.0.0.1"));
const chrome = spawn(process.env.CHROME || "google-chrome", ["--headless=new", "--no-sandbox", "--mute-audio", "--no-first-run", `--remote-debugging-port=${DEBUG}`,
  `--user-data-dir=${profile}`, "--host-resolver-rules=MAP *.test 127.0.0.1", "--disable-background-timer-throttling", "--disable-renderer-backgrounding",
  "--disable-backgrounding-occluded-windows", "--window-size=1300,900", "about:blank"], {stdio: "ignore"});
async function until(what, f, ms = 15000) {
  let why = "";
  for (const t = Date.now(); Date.now() - t < ms; await sleep(100)) { const v = await Promise.resolve().then(f).catch(e => { why = e.message; }); if (v) return v; }
  throw Error(`Timed out: ${what} ${why}`.trim());
}

// kind: ok, silent (no event at all), noend (starts, never ends), cut (fails after its start), fails (at once).
const SPEECH = (kind, local) => `{
  const heard = window.HEARD = []; window.CANCELS = 0;
  class Speech extends EventTarget {
    speaking = false; pending = false; paused = false; q = [];
    getVoices() { return [{name: "Google US English", voiceURI: "Google US English", lang: "en-US", localService: false}, ${local ? `{name: "Basic", voiceURI: "basic", lang: "en-US", localService: true}` : ""}]; }
    speak(u) { this.q.push(u); if (!this.speaking) this.run(); }
    run() {
      const u = this.q[0]; this.speaking = !!u; if (!u) return;
      const kind = u.voice?.localService ? "ok" : ${JSON.stringify(kind)}, next = f => { if (this.q[0] !== u) return; this.q.shift(); f(); this.run(); };
      if (kind === "silent") return;
      if (kind === "fails") return setTimeout(next, 50, () => u.onerror?.({error: "network"}));
      setTimeout(() => {
        if (this.q[0] !== u) return;
        if (u.volume) heard.push(u.text); u.onstart?.({});
        if (kind === "cut") setTimeout(next, 200, () => u.onerror?.({error: "network"}));
        else if (kind === "ok" || !u.volume) setTimeout(next, 40 * u.text.length, () => u.onend?.({}));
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
  const items = audioItems, play = playAudio, ring = chime, call = callout; window.CALLED = [];
  audioItems = (list, pack) => { const keys = list.map(x => x[0]).filter(k => typeof k === "string"); if (keys.length) HEARD.push("backup " + keys.join(" ")); return items(list, pack); };
  playAudio = (list, ...rest) => { for (const x of list) if (x[0] !== pack?.buffer) HEARD.push("recording"); return play(list, ...rest); };
  chime = t => { HEARD.push("chime"); return ring(t); };
  callout = (job, age) => { if (!job.text) CALLED.push(job.name + " " + job.ms); return call(job, age); };
}`;
async function open(host, {kind = "ok", local = false, mock = 0, path = "?mode=practice&quiet"} = {}) {
  const url = `http://${host}.test:${PORT + mock}/${path}`;
  const target = await until("Chrome", () => fetch(`http://127.0.0.1:${DEBUG}/json/new?about:blank`, {method: "PUT"}).then(r => r.json()));
  const ws = new WebSocket(target.webSocketDebuggerUrl); await new Promise(r => ws.onopen = r);
  let id = 0; const waiting = new Map(), errors = [];
  const cdp = (method, params = {}) => new Promise(r => { waiting.set(++id, r); ws.send(JSON.stringify({id, method, params})); });
  ws.onmessage = ({data}) => {
    const m = JSON.parse(data);
    if (m.id) waiting.get(m.id)(m);
    else if (m.method === "Runtime.exceptionThrown") errors.push(m.params.exceptionDetails.exception?.description);
  };
  const js = async code => {
    const m = await cdp("Runtime.evaluate", {expression: `window.X(${JSON.stringify(code)})`, awaitPromise: true, returnByValue: true});
    if (m.result.exceptionDetails) throw Error(m.result.exceptionDetails.exception?.description);
    return m.result.result.value;
  };
  await cdp("Runtime.enable"); await cdp("Page.enable");
  await cdp("Page.addScriptToEvaluateOnNewDocument", {source: SPEECH(kind, local)});
  await until("the mock", () => fetch(`http://127.0.0.1:${MOCK + mock}/`).then(r => r.ok));
  await cdp("Page.navigate", {url});
  await until("the page", () => js("!!st?.slots")).catch(e => { throw Error(`${e.message} ${errors}`); });
  await js(LISTEN); await js("initialAudio.then(() => 1)");
  return {js, errors, heard: () => js("HEARD"), clear: () => js("HEARD.length = 0"),
    tap: async () => { for (const type of ["mousePressed", "mouseReleased"]) await cdp("Input.dispatchMouseEvent", {type, x: 700, y: 2, button: "left", clickCount: 1}); },
    close: () => { ws.close(); return fetch(`http://127.0.0.1:${DEBUG}/json/close/${target.id}`); }};
}
const lap = `{seat: 0, id: "", name: "Bruno", ms: 12400, key: "lap"}`;
const said = list => list.filter(x => x !== "chime");

const TESTS = {
  async "two tabs: every pass once, from one of them"() {
    const path = "?mode=practice", a = await open("tabs", {path}), b = await open("tabs", {path}), tabs = [a, b];
    for (const t of tabs) { await t.tap(); await t.clear(); await t.js("CALLED.length = 0"); }
    await sleep(16000);
    const heard = (await Promise.all(tabs.map(t => t.heard()))).map(said), called = new Set((await Promise.all(tabs.map(t => t.js("CALLED")))).flat());
    if (called.size < 3) throw Error(`Only ${called.size} passes: too few to tell`);
    if (heard.flat().length !== called.size) throw Error(`${called.size} passes, heard ${JSON.stringify(heard)}`);
    same("the tab last tapped speaks", heard[0].length, 0);
  },
  async "another tab takes over when the one that speaks is closed, or stops answering"() {
    const [a, b, c] = [await open("close"), await open("close"), await open("close")], n = async t => said(await t.heard()).length;
    for (const t of [a, b, c]) { await t.tap(); await t.clear(); }
    const all = (key, tabs) => Promise.all(tabs.map(t => t.js(`callout({...${lap}, key: "${key}"})`)));
    await all("one", [a, b, c]); same("all open", [await n(a), await n(b), await n(c)], [0, 0, 1]);
    await c.close(); await sleep(600);
    await all("two", [a, b]); same("one closed", await n(a) + await n(b), 1);
    const [dead, left] = await n(a) ? [a, b] : [b, a];
    await dead.js("chan.onmessage = null"); await left.js(`callout({...${lap}, key: "three"})`);
    same("no answer", await n(left), 1);
  },
  async "a pass said just before another tab was tapped is not said there"() {
    const a = await open("moved"), b = await open("moved");
    for (const t of [a, b]) { await t.tap(); await t.clear(); }
    await b.js(`callout(${lap})`); await a.tap(); await a.js(`callout(${lap})`);
    same("heard", said([...await a.heard(), ...await b.heard()]).length, 1);
  },
  async "a voice that needs the internet, without it: the backup says each callout once, in time"() {
    const t = await open("offline", {kind: "silent"}); await t.tap(); await t.clear();
    await t.js(`callout(${lap})`); await t.js(`callout({text: "Race stopped", parts: ["race_stopped"], key: "stop"})`);
    same("heard", said(await t.heard()), ["backup pilot_1 n_12 n_4", "backup race_stopped"]);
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
    await t.js(`callout({...${lap}, id: "rec"})`); same("heard", (await t.heard()).sort(), ["backup n_12 n_4", "chime", "recording"]);
  },
  async "a tab with nothing to say does not cut off another page's speech"() {
    const t = await open("hush"); await t.js("queue.length = 0; speaking.clear(); CANCELS = 0; hush()"); same("cancelled", await t.js("CANCELS"), 0);
  },
  async "a pass flown before the page was opened is not said"() {
    const t = await open("reload");
    const old = await t.js(`{ const p = {boot: boot(), seat: 0, ms: Math.round(timerNow() - performance.now() - 200), n: 0, peak: 0}, age = timerNow() - p.ms; passes.splice(0, passes.length, p); CALLED.length = 0; realAnnounce([p]); age < MAX_AGE_MS ? CALLED.length : "too old to tell" }`);
    same("said", old, 0);
  },
  async "a tab left open over a firmware update takes the new page"() {
    const t = await open("update", {mock: 3}); await t.js("window.before = 1; typeof openedTag === 'undefined' || openedTag"); await sleep(600);
    tags[3] = "two"; await t.js("run = -1"); await until("the new page", async () => !await t.js("window.before").catch(() => 1), 5000);
  },
  async "one pilot alone: the end of the race is said once"() {
    const t = await open("race", {mock: 1, path: "?mode=race"}); await t.tap();
    for (let i = 1; i < 8; i++) await t.js(`command("cmd=slot&seat=${i}&on=0&mhz=" + st.slots[${i}].mhz + "&t=" + st.slots[${i}].t)`);
    await t.js(`command("cmd=format&end_by=laps&laps=1&holeshot=0&min_lap_ms=3000&delay_min=2&delay_max=2&auto=0")`);
    await sleep(800); await t.clear(); await t.js("startRace(false)");
    await until("the result", async () => (await t.heard()).some(x => /Race finished/.test(x)), 40000); await sleep(1500);
    const heard = said(await t.heard()); same("finished", heard.join(". ").match(/finished/g).length, 1);
    same("Pilot 1", heard.join(". ").match(/Pilot 1|Pilots? \d/g)?.length, 1);
  },
  async "auto-start with heats: the next heat is named once"() {
    const t = await open("heats", {mock: 2, path: "?mode=race"}); await t.tap();
    await t.js(`{ prefs.profiles = []; prefs.heats = [{}]; prefs.parked = {}; for (const n of "Anna Erik Tim Leo Sara Jonas Maja Olle".split(" ")) addPilot(n); savePrefs(); arrange(); }`);
    await t.js(`command("cmd=format&end_by=laps&laps=1&holeshot=0&min_lap_ms=3000&delay_min=2&delay_max=2&auto=11")`);
    await sleep(800); await t.clear(); await t.js("startRace(false)");
    await until("the second start", async () => said(await t.heard()).filter(x => /ilots ready/.test(x)).length > 1, 50000);
    const heard = said(await t.heard()); same("heat A", heard.filter(x => /heat A/i.test(x)).length, 1);
    same("heat B", heard.filter(x => /heat B/i.test(x)).length, 1);
  },
};
function same(what, got, want) { if (JSON.stringify(got) !== JSON.stringify(want)) throw Error(`${what}: ${JSON.stringify(got)}, expected ${JSON.stringify(want)}`); }

const wanted = process.argv[3];   // part of a test's name: run only those
let failed = 0;
try {
  await until("Chrome", () => fetch(`http://127.0.0.1:${DEBUG}/json`).then(r => r.ok));
  await Promise.all(Object.entries(TESTS).filter(([name]) => name.includes(wanted || "")).map(async ([name, test]) => {
    try { await test(); console.log(`ok    ${name}`); } catch (e) { failed++; console.log(`FAIL  ${name}\n      ${e.message}`); }
  }));
} finally {
  const gone = new Promise(r => chrome.once("exit", r)); chrome.kill(); mocks.forEach(m => m.kill()); servers.forEach(s => { s.close(); s.closeAllConnections(); }); await gone;
  rmSync(profile, {recursive: true, force: true, maxRetries: 5, retryDelay: 200});
}
console.log(failed ? `${failed} failed` : "All callout tests passed"); process.exit(failed ? 1 : 0);
