// return/ in a browser, behind a server that answers as GitHub Pages does (2026-12-26): under a path, with no header of ours. The timer's and everybody else's addresses are played by
// this test, and nothing leaves this computer. Needs Chrome (CHROME: another path) and a free port (PORT).
// BROWSER: firefox or webkit instead, as `npx playwright-core install` gets them.
//   node test/return.mjs
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { createServer } from "node:http";
import { after, before, test } from "node:test";
import * as browsers from "playwright-core";

const kind = process.env.BROWSER ?? "chromium", port = Number(process.env.PORT ?? 8390), origin = `http://127.0.0.1:${port}`, home = `${origin}/c5-laptimer/return/`;
const R = "Ab3_-Ab3_-Ab3_-Ab3_-", FROM = "http://accounts.example/", LOST = /does not know which timer/, EMPTY = /answer is missing/;
const TYPES = {html: "text/html; charset=utf-8", js: "application/javascript; charset=utf-8", css: "text/css; charset=utf-8"};
const server = createServer((req, res) => {
  const {pathname, search} = new URL(req.url, origin), at = pathname.replace(/\/$/, "/index.html"), name = /^\/c5-laptimer\/return\/([a-z]+\.(html|js|css))$/.exec(at);
  if (pathname === "/c5-laptimer/return") return res.writeHead(301, {Location: `${home}${search}`}).end();
  let body = null; try { body = name && readFileSync(new URL(`../return/site/${name[1]}`, import.meta.url)); } catch { /* no such file */ }
  if (!body) return res.writeHead(404, {"Content-Type": TYPES.html, "Content-Security-Policy": "default-src 'none'; style-src 'unsafe-inline'; img-src data:; connect-src 'self'"}).end("<title>Site not found</title>");
  res.writeHead(200, {"Content-Type": TYPES[name[2]], "Cache-Control": "max-age=600", "Access-Control-Allow-Origin": "*"}).end(body);
});
let browser;
before(async () => {
  await new Promise((ok, no) => server.once("error", no).listen(port, "127.0.0.1", ok));
  browser = await browsers[kind].launch(kind === "chromium" ? {executablePath: process.env.CHROME ?? "/usr/bin/google-chrome"} : {});
});
after(async () => { await browser?.close(); server.closeAllConnections(); server.close(); });

/** Opens the page as Spotify would, from another page, and says where the pilot ends and what was asked for on the way. */
async function come(query, {settle = 400, from = home, ...options} = {}) {
  const context = await browser.newContext(options), page = await context.newPage(), asked = [], faults = [];
  // The page has no icon and lets none be loaded, and Firefox says so.
  page.on("pageerror", e => faults.push(String(e))); page.on("console", m => { if (m.type() === "error" && !/favicon\.ico/.test(m.text())) faults.push(m.text()); });
  await context.route(url => url.origin !== origin, async route => { asked.push({url: route.request().url(), referer: (await route.request().allHeaders()).referer}); await route.fulfill({contentType: "text/html", body: "<title>There</title>"}); });
  try {
    await page.goto(FROM); asked.length = 0;
    await page.evaluate(to => { location.href = to; }, from + query).catch(() => {});
    await page.waitForURL(url => !url.href.startsWith(FROM)); await page.waitForTimeout(settle);
    const at = page.url(), own = at.startsWith(origin), text = async s => own ? (await page.textContent(s)).trim() : null;
    const seen = {at, asked: [...asked], say: await text("#say"), about: own && await page.isVisible("#about"), link: own && await page.isVisible("#go")};
    await page.goBack().catch(() => {}); await page.waitForTimeout(100);
    return {...seen, back: page.url(), faults};
  } finally { await context.close(); }
}
/** Six at a time: a small computer has no room for more pages at once. */
async function each(all, f) { const left = [...all]; await Promise.all(Array.from({length: 6}, async () => { while (left.length) await f(left.shift()); })); }
const query = o => `?${new URLSearchParams(o)}`;

test("every address of a dongle and a timer gets its answer, and nobody else is asked", async () => {
  const two = [2, 3, 4, 5, 6, 7, 8, 9], hosts = ["laptimer.local", "192.168.7.1", "timer.local", "192.168.4.1", ...two.map(n => `laptimer-${n}.local`), ...two.map(n => `192.168.7${n}.1`)];
  await each(hosts, async host => {
    const state = `${host}~${R}`, r = await come(query({code: "AQ-code_1", state})), to = new URL(r.at);
    assert.equal(to.origin + to.pathname + to.search, `http://${host}/`); assert.ok(to.hash.startsWith("#spotify?"));
    assert.deepEqual(Object.fromEntries(new URLSearchParams(to.hash.slice(9))), {code: "AQ-code_1", state});
    assert.deepEqual(r.asked, [{url: `http://${host}/`, referer: undefined}]);   // the code is after #, so not even the timer's server is sent it
    assert.equal(r.back, FROM); assert.deepEqual(r.faults, []);
  });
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
  assert.equal(r.at, home, q); assert.match(r.say, says, q); assert.deepEqual(r.asked, [], q); assert.ok(r.about && !r.link, q); assert.deepEqual(r.faults, [], q);
};
test("unknown addresses and look-alikes get a line, and go nowhere", async () => {
  const hosts = ["evil.example", "laptimer.local.evil.example", "evil.example/laptimer.local", "laptimer.local@evil.example", "evil.example#laptimer.local", "evil.example?laptimer.local", "laptimer.local:8080", "laptimer.local.", "LAPTIMER.LOCAL", " laptimer.local", "laptimer.local\n", "laptimer.local\\@evil.example",
    "xlaptimer.local", "laptimer-1.local", "laptimer-10.local", "laptimer-02.local", "l\u0430ptimer.local", "timer.local.example", "192.168.7.10", "192.168.7.1.example", "192.168.71.1", "192.168.80.1", "192.168.8.1", "192.168.007.1", "3232237313", "0xC0A80701", "127.0.0.1", "localhost", "http://laptimer.local", "//evil.example", "javascript:alert(1)", "", "constructor", "__proto__"];
  await each(hosts, h => staysPut(query({code: "c", state: `${h}~${R}`}), LOST));
});
test("a state that is missing, or not as the timer's page makes it", async () => {
  await each([{code: "c"}, {code: "c", state: ""}, {code: "c", state: "laptimer.local"}, {code: "c", state: R}, {code: "c", state: "laptimer.local~"}, {code: "c", state: "laptimer.local~short"}, {code: "c", state: `laptimer.local~${R}~${R}`}, {code: "c", state: `laptimer.local~${R}"`}, {code: "c", state: `laptimer.local~${"a".repeat(65)}`}, {error: "access_denied"}, {to: "http://evil.example/"}], o => staysPut(query(o), LOST));
  await staysPut(`?code=c&state=evil.example~${R}&state=laptimer.local~${R}`, LOST);
});
test("an answer with neither a code nor a fault", async () => { await each([{}, {code: ""}, {error: ""}, {Code: "c"}], o => staysPut(query({...o, state: `laptimer.local~${R}`}), EMPTY)); });

test("opened by itself it says what it is for, also without scripts", async () => {
  for (const options of [{}, {javaScriptEnabled: false}]) {
    const context = await browser.newContext(options), page = await context.newPage(); await page.goto(home);
    assert.ok(await page.isVisible("#about")); assert.ok(!await page.isVisible("#say")); assert.ok(!await page.isVisible("#go")); await context.close();
  }
});

test("with the slash missing, or with the file's name", async () => {
  for (const from of [home.slice(0, -1), `${home}index.html`]) {
    const state = `laptimer.local~${R}`, r = await come(query({code: "c", state}), {from}); assert.equal(new URL(r.at).origin, "http://laptimer.local", from); assert.equal(r.back, FROM); assert.deepEqual(r.faults, []);
  }
  const r = await come(query({code: "c", state: `evil.example~${R}`}), {from: `${home}index.html`}); assert.equal(r.at, `${home}index.html`); assert.match(r.say, LOST);
});

test("inside another page it goes nowhere", async () => {
  const context = await browser.newContext(), page = await context.newPage(), asked = [];
  await context.route(url => url.origin !== origin, async route => { asked.push(route.request().url()); await route.fulfill({contentType: "text/html", body: "There"}); });
  const outer = `${origin}/outer`, inner = (home + query({code: "c", state: `laptimer.local~${R}`})).replaceAll("&", "&amp;");   // of the same origin, so that no rule of the browser's stops the frame first
  await context.route(outer, route => route.fulfill({contentType: "text/html", body: `<iframe src="${inner}"></iframe>`})); await page.goto(outer);
  const frame = page.frameLocator("iframe"); await frame.locator("#say").filter({hasText: "inside another page"}).waitFor({timeout: 9000}); await page.waitForTimeout(300);
  assert.deepEqual(asked, []); assert.equal(page.frames()[1].url(), home); assert.ok(!await frame.locator("#go").isVisible()); await context.close();
});

test("the policy stands before anything that loads, and holds", async () => {
  const html = await (await fetch(home)).text(), policy = html.indexOf("<meta http-equiv=\"Content-Security-Policy\" content=\"default-src 'none'; script-src 'self'; style-src 'self'; base-uri 'none'; form-action 'none'\">");
  assert.ok(policy > 0 && policy < html.search(/<(link|script|style|img)/)); assert.match(html, /<meta name="referrer" content="no-referrer">/); assert.match(html, /<meta name="robots" content="noindex, nofollow">/);
  assert.doesNotMatch(html, /(href|src)="\//);   // under a path, so never from the top of the host
  const context = await browser.newContext(), page = await context.newPage(), asked = []; await context.route(url => url.origin !== origin, async route => { asked.push([route.request().url(), (await route.request().allHeaders()).referer]); await route.fulfill({contentType: "text/html", body: "There"}); });
  await page.goto(home); assert.equal(await page.evaluate(() => new Promise(done => { const s = document.createElement("script"); s.textContent = "window.ran = true"; document.body.append(s); const i = new Image(); i.onload = () => done("loaded"); i.onerror = () => done(String(window.ran)); i.src = "http://evil.example/x.png"; })), "undefined"); assert.deepEqual(asked, []);
  await page.click('a[href*="spotify.com"]'); await page.waitForURL(/spotify\.com/); assert.deepEqual(asked, [["https://www.spotify.com/account/apps/", undefined]]); await context.close();
});
