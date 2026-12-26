// return/ in a browser, with the headers Cloudflare gives it (wrangler dev). The timer's and everybody else's addresses are played by
// this test, and nothing leaves this computer. Needs Chrome (CHROME: another path) and a free port (PORT).
// BROWSER: firefox or webkit instead, as `npx playwright-core install` gets them.
//   node test/return.mjs
import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import { once } from "node:events";
import { after, before, test } from "node:test";
import * as browsers from "playwright-core";

const kind = process.env.BROWSER ?? "chromium", port = Number(process.env.PORT ?? 8390), home = `http://127.0.0.1:${port}`, here = new URL("..", import.meta.url).pathname;
const R = "Ab3_-Ab3_-Ab3_-Ab3_-", FROM = "http://accounts.example/", LOST = /does not know which timer/, EMPTY = /answer is missing/;
let server, browser;
before(async () => {
  server = spawn("node_modules/.bin/wrangler", ["dev", "--config", "return/wrangler.jsonc", "--ip", "127.0.0.1", "--port", String(port), "--inspector-port", "0"], {cwd: here, stdio: "ignore", env: {...process.env, WRANGLER_SEND_METRICS: "false"}});
  for (const until = Date.now() + 40000;;) { try { if ((await fetch(home)).ok) break; } catch { /* not yet */ } assert.ok(server.exitCode === null && Date.now() < until, "wrangler dev did not start"); await new Promise(r => setTimeout(r, 200)); }
  browser = await browsers[kind].launch(kind === "chromium" ? {executablePath: process.env.CHROME ?? "/usr/bin/google-chrome"} : {});
});
after(async () => { await browser?.close(); if (server?.exitCode === null) { server.kill(); await once(server, "exit"); } });

/** Opens the page as Spotify would, from another page, and says where the pilot ends and what was asked for on the way. */
async function come(query, {settle = 400, ...options} = {}) {
  const context = await browser.newContext(options), page = await context.newPage(), asked = [], faults = [];
  // The page has no icon and lets none be loaded, and Firefox says so.
  page.on("pageerror", e => faults.push(String(e))); page.on("console", m => { if (m.type() === "error" && !/favicon\.ico/.test(m.text())) faults.push(m.text()); });
  await context.route(url => url.origin !== home, async route => { asked.push({url: route.request().url(), referer: (await route.request().allHeaders()).referer}); await route.fulfill({contentType: "text/html", body: "<title>There</title>"}); });
  try {
    await page.goto(FROM); asked.length = 0;
    await page.evaluate(to => { location.href = to; }, `${home}/${query}`).catch(() => {});
    await page.waitForURL(url => !url.href.startsWith(FROM)); await page.waitForTimeout(settle);
    const at = page.url(), own = at.startsWith(home), text = async s => own ? (await page.textContent(s)).trim() : null;
    const seen = {at, asked: [...asked], say: await text("#say"), about: own && await page.isVisible("#about"), link: own && await page.isVisible("#go")};
    await page.goBack().catch(() => {}); await page.waitForTimeout(100);
    return {...seen, back: page.url(), faults};
  } finally { await context.close(); }
}
const query = o => `?${new URLSearchParams(o)}`;

test("every address of a dongle and a timer gets its answer, and nobody else is asked", async () => {
  const two = [2, 3, 4, 5, 6, 7, 8, 9], hosts = ["laptimer.local", "192.168.7.1", "timer.local", "192.168.4.1", ...two.map(n => `laptimer-${n}.local`), ...two.map(n => `192.168.7${n}.1`)];
  await Promise.all(hosts.map(async host => {
    const state = `${host}~${R}`, r = await come(query({code: "AQ-code_1", state})), to = new URL(r.at);
    assert.equal(to.origin + to.pathname + to.search, `http://${host}/`); assert.ok(to.hash.startsWith("#spotify?"));
    assert.deepEqual(Object.fromEntries(new URLSearchParams(to.hash.slice(9))), {code: "AQ-code_1", state});
    assert.deepEqual(r.asked, [{url: `http://${host}/`, referer: undefined}]);   // the code is after #, so not even the timer's server is sent it
    assert.equal(r.back, FROM); assert.deepEqual(r.faults, []);
  }));
});

test("a No at Spotify is passed on too", async () => {
  const state = `laptimer.local~${R}`, r = await come(query({error: "access_denied", state}));
  assert.deepEqual(Object.fromEntries(new URLSearchParams(new URL(r.at).hash.slice(9))), {error: "access_denied", state});
});

test("what is in the code cannot change where it goes", async () => {
  for (const code of ["a#b", "a&state=evil.example~x", "//evil.example/", "@evil.example", "\r\nLocation: http://evil.example", "\"><script>1</script>"]) {
    const r = await come(query({code, state: `192.168.7.1~${R}`}), {settle: 200}), to = new URL(r.at);
    assert.equal(to.origin, "http://192.168.7.1"); assert.equal(new URLSearchParams(to.hash.slice(9)).get("code"), code); assert.equal(r.asked.length, 1);
  }
});

const staysPut = async (q, says) => {
  const r = await come(q, {settle: 250});
  assert.equal(r.at, `${home}/`, q); assert.match(r.say, says, q); assert.deepEqual(r.asked, [], q); assert.ok(r.about && !r.link, q); assert.deepEqual(r.faults, [], q);
};
test("unknown addresses and look-alikes get a line, and go nowhere", async () => {
  const hosts = ["evil.example", "laptimer.local.evil.example", "evil.example/laptimer.local", "laptimer.local@evil.example", "evil.example#laptimer.local", "evil.example?laptimer.local", "laptimer.local:8080", "laptimer.local.", "LAPTIMER.LOCAL", " laptimer.local", "laptimer.local\n", "laptimer.local\\@evil.example",
    "xlaptimer.local", "laptimer-1.local", "laptimer-10.local", "laptimer-02.local", "l\u0430ptimer.local", "timer.local.example", "192.168.7.10", "192.168.7.1.example", "192.168.71.1", "192.168.80.1", "192.168.8.1", "192.168.007.1", "3232237313", "0xC0A80701", "127.0.0.1", "localhost", "http://laptimer.local", "//evil.example", "javascript:alert(1)", "", "constructor", "__proto__"];
  await Promise.all(hosts.map(h => staysPut(query({code: "c", state: `${h}~${R}`}), LOST)));
});
test("a state that is missing, or not as the timer's page makes it", async () => {
  await Promise.all([{code: "c"}, {code: "c", state: ""}, {code: "c", state: "laptimer.local"}, {code: "c", state: R}, {code: "c", state: "laptimer.local~"}, {code: "c", state: "laptimer.local~short"}, {code: "c", state: `laptimer.local~${R}~${R}`}, {code: "c", state: `laptimer.local~${R}"`}, {code: "c", state: `laptimer.local~${"a".repeat(65)}`}, {error: "access_denied"}, {to: "http://evil.example/"}].map(o => staysPut(query(o), LOST)));
  await staysPut(`?code=c&state=evil.example~${R}&state=laptimer.local~${R}`, LOST);
});
test("an answer with neither a code nor a fault", async () => { await Promise.all([{}, {code: ""}, {error: ""}, {Code: "c"}].map(o => staysPut(query({...o, state: `laptimer.local~${R}`}), EMPTY))); });

test("opened by itself it says what it is for, also without scripts", async () => {
  for (const options of [{}, {javaScriptEnabled: false}]) {
    const context = await browser.newContext(options), page = await context.newPage(); await page.goto(home);
    assert.ok(await page.isVisible("#about")); assert.ok(!await page.isVisible("#say")); assert.ok(!await page.isVisible("#go")); await context.close();
  }
});

test("headers, and nothing else at the address", async () => {
  for (const path of ["/", "/return.js", "/return.css"]) {
    const {status, headers} = await fetch(home + path); assert.equal(status, 200);
    assert.equal(headers.get("content-security-policy"), "default-src 'none'; script-src 'self'; style-src 'self'; base-uri 'none'; form-action 'none'; frame-ancestors 'none'");
    assert.deepEqual(["referrer-policy", "cache-control", "x-content-type-options", "x-robots-tag"].map(h => headers.get(h)), ["no-referrer", "no-store", "nosniff", "noindex, nofollow"]);
  }
  for (const path of ["/_headers", "/wrangler.jsonc", "/x", "/api/state"]) assert.equal((await fetch(home + path)).status, 404, path);
});
