// The clickable prototype: the real server and friends' page (wrangler dev), the real timer page over a mocked timer
// with a history put into it, and invented pilots. node prototype/run.mjs [address] [first port of two]
import { execFileSync, spawn } from "node:child_process";
import { randomUUID } from "node:crypto";
import { readFileSync, writeFileSync } from "node:fs";
import http from "node:http";
import { feed, rounds, seasons, solo } from "./feed.mjs";
import { packHash } from "../site/laps.js";

const host = process.argv[2] ?? "127.0.0.1", port = Number(process.argv[3] ?? 8084), CLOUD = `http://${host}:${port}`, HERE = port + 1, MOCK = port + 1000, root = new URL("..", import.meta.url).pathname;
const CODE = "only-for-the-prototype", kids = [];
const run = (cmd, args, opt = {}) => { const k = spawn(cmd, args, {cwd: root, stdio: ["ignore", "ignore", "inherit"], detached: true, ...opt}); kids.push(k); k.on("exit", code => { console.error(`${cmd} stopped (${code})`); stop(1); }); };
let stopping = false;
function stop(code = 0) { if (stopping) return; stopping = true; for (const k of kids) try { process.kill(-k.pid); } catch { /* gone already */ } process.exit(code); }
process.on("SIGINT", () => stop()); process.on("SIGTERM", () => stop());

// Everybody here comes from one address, so the rate limits are wider, and the secret is made up at each start; nothing else differs.
writeFileSync(`${root}/wrangler.prototype.jsonc`, readFileSync(`${root}/wrangler.jsonc`, "utf8").replace(/"limit": \d+/g, `"limit": 1000`).replace(/^\s*"secrets":.*$/m, "").replace(`"HISTORY": ""`, `"HISTORY": "open"`).replace(`"ROOM": "1"`, `"ROOM": "100", "CODES": "${randomUUID()}", "OPENING": "${CODE}"`));
run("node_modules/.bin/wrangler", ["dev", "--config", "wrangler.prototype.jsonc", "--ip", host, "--port", String(port), "--inspector-port", "0", "--persist-to", `.wrangler/prototype-${port}`, "--show-interactive-dev-session=false", "--log-level", "warn"]);
run("python3", ["-I", "../firmware/webui-dev/mock_server.py", "--gate", "--port", String(MOCK)]);
for (let i = 0; ; i++) { try { await fetch(`${CLOUD}/`); await fetch(`http://127.0.0.1:${MOCK}/api/state`); break; } catch (e) { if (i > 60) throw e; await new Promise(r => setTimeout(r, 500)); } }

const links = {
  solo: feed(CLOUD, CODE, solo(0)), round: feed(CLOUD, CODE, rounds()),
  quiet: feed(CLOUD, CODE, solo(2, 1), {silent: 20_000}), ended: feed(CLOUD, CODE, solo(1, 2, false), {ends: 15_000}),
};
const past = await seasons(CLOUD);
let dongle = {};   // what the dongle would keep: the history's id and key
const pack = [13020, 12710, 12480, 12630, 14790, 12390, 12220, 12080, 12410, 11920, 12150, 13380, 12260, 12040];
const report = `${CLOUD}/r#${packHash({name: "Ada", ch: "R1", c: 0, at: Date.now() - 600_000, laps: pack})}`;

const read = f => readFileSync(new URL(f, import.meta.url), "utf8");
const bare = js => js.replace(/^export /gm, "");
const seed = JSON.stringify({link: CLOUD, profiles: [["ada", "Ada", 0], ["nils", "Nils", 1], ["kim", "Kim", 3], ["sam", "Samira", 6]].map(([id, name, seat]) => ({id, name, seat, here: true})), seatProfiles: ["ada", "nils", "", "kim", "", "", "sam", ""], names: ["Ada", "Nils", "Pilot 3", "Kim", "Pilot 5", "Pilot 6", "Samira", "Pilot 8"], callouts: {on: false}});
// Coverage can be turned off: what the page asks the server for then fails, and nothing else does.
const cover = `{ const real = fetch.bind(window); let on = true; window.fetch = (...a) => on || !String(a[0]).startsWith(${JSON.stringify(CLOUD)}) ? real(...a) : Promise.reject(new TypeError("no coverage"));
addEventListener("DOMContentLoaded", () => { const b = document.body.appendChild(document.createElement("button")); b.className = "cov"; const say = () => { b.textContent = "Prototype: coverage " + (on ? "on" : "off"); }; say(); b.onclick = () => { on = !on; say(); if (on) dispatchEvent(new Event("online")); }; }); }`;
const look = `.cov{position:fixed;right:14px;bottom:14px;z-index:60;height:40px;padding:0 14px;border:1px dashed var(--ink-3);border-radius:20px;background:var(--bg);font-size:13px;color:var(--ink-2)} @media (max-width:720px){.cov{bottom:calc(76px + env(safe-area-inset-bottom))}}`;
/** The timer's page with its own live link, to this server without https, and the history, which it has no place for yet. */
function pilotPage() {
  const page = execFileSync("python3", [`${root}/../firmware/tools/page_join.py`, "-"], {encoding: "utf8", maxBuffer: 1 << 24}), end = page.lastIndexOf("}\n</script>"), parts = page.slice(0, end).split('const LINK_BY = "https:"');
  if (end < 0 || parts.length !== 2) throw new Error("the timer's page has another end, or says in another way which addresses it takes, than expected");
  const history = `(() => {\nconst CLOUD = ${JSON.stringify(CLOUD)};\n${bare(read("../page/share.js"))}\n${bare(read("../page/view.js"))}\n${read("history-ui.js")}\n})();\n`;
  return parts.join('const LINK_BY = "http:"').replace("<script>", `<style>${look}</style><script>if (!localStorage.getItem("c5gate")) localStorage.setItem("c5gate", ${JSON.stringify(seed)}); localStorage.setItem("c5share-code", ${JSON.stringify(JSON.stringify({base: CLOUD, code: CODE}))});\n${cover}</script>\n<script>`) + `\n${history}` + page.slice(end);
}
http.createServer((req, res) => {
  const path = new URL(req.url, "http://x").pathname, send = (type, body) => { res.writeHead(200, {"Content-Type": type, "Cache-Control": "no-store"}); res.end(body); };
  try {
    if (path === "/") return send("text/html; charset=utf-8", read("start.html"));
    if (path === "/pilot") return send("text/html; charset=utf-8", pilotPage());
    if (path === "/dongle") {   // the dongle's part, which does not exist yet: read and written over USB only
      if (req.method !== "POST") return send("application/json", JSON.stringify(dongle));
      let text = ""; req.on("data", d => { text += d; }); req.on("end", () => { dongle = JSON.parse(text); send("application/json", "{}"); }); return;
    }
    if (path === "/links") return send("application/json", JSON.stringify({solo: links.solo.url, round: links.round.url, quiet: links.quiet.url, ended: links.ended.url, report, history: past.url, cloud: CLOUD}));
    req.pipe(http.request({host: "127.0.0.1", port: MOCK, path: req.url, method: req.method, headers: req.headers}, r => { res.writeHead(r.statusCode, r.headers); r.pipe(res); }).on("error", e => { console.error(e.message); res.destroy(); }));
  } catch (e) { console.error(e); res.writeHead(500); res.end(String(e)); }
}).listen(HERE, host, () => console.log(`Prototype: http://${host}:${HERE}/`));
