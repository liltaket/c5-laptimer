// The pack report in a browser, behind a server that answers as GitHub Pages does. Nothing leaves this computer: a request to any other
// host is caught here, and fails the test. Needs a browser (test/like-pages.mjs) and a free port (PORT). SHOTS: where to put pictures.
//   node test/pack.mjs
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { createServer } from "node:net";
import { after, before, test } from "node:test";
import { packHash } from "../site/pack.js";
import { PAGES } from "../tools/pages-files.mjs";
import { browse, kind, likePages } from "./like-pages.mjs";

const FILES = PAGES.pack.files, ADA = {name: "Ada", ch: "R1", c: 0, at: Date.UTC(2026, 11, 27, 9, 30), laps: [12340, 11980, 12610, 14020, 12100]}, PHONE = {width: 390, height: 844};
const SIZES = {small: {width: 320, height: 568}, phone: PHONE, across: {width: 844, height: 390}, tablet: {width: 768, height: 1024}, computer: {width: 1280, height: 800}};
let browser, pages, home;
before(async () => { pages = await likePages("pack", Number(process.env.PORT ?? 8391)); home = pages.home; browser = await browse(); });
after(async () => { await browser?.close(); pages?.stop(); });

/** A browser of its own on a page, gone after `f`. Whatever it asks another host for is caught and held against it, and so is every fault. */
async function open(at, f, {blocked = false, ...options} = {}) {
  const context = await browser.newContext(options), page = await context.newPage(), others = [], faults = [], from = pages.asked.length; context.setDefaultTimeout(9000);
  page.on("pageerror", e => faults.push(String(e))); page.on("console", m => { if (m.type() === "error" && !/favicon\.ico/.test(m.text())) faults.push(m.text()); });   // it has no icon and lets none be loaded, and Firefox says so
  await context.route(url => url.origin !== pages.origin && url.protocol !== "blob:", route => { others.push(route.request().url()); return route.abort(); });
  try {
    await page.goto(at); await page.locator("main h1, main .report").first().waitFor(); await f(page);
    assert.deepEqual(others, []); if (!blocked) assert.deepEqual(faults, []);
    return pages.asked.slice(from);
  } finally { await context.close(); }
}
const report = (p, f, options) => open(`${home}#${packHash(p)}`, f, options);
const texts = (page, s) => page.locator(s).allTextContents();
/** Three at a time. */
async function each(all, f) { const left = [...all]; await Promise.all(Array.from({length: 3}, async () => { while (left.length) await f(left.shift()); })); }

test("it asks this folder for the listed files and nobody for anything else, and the laps are in no request", async () => {
  const p = {...ADA, name: "Zebra"}, asked = await report(p, async page => {
    await page.evaluate(() => document.fonts.ready); assert.ok(await page.evaluate(() => document.fonts.check("600 40px Geist")));
    const [saved] = await Promise.all([page.waitForEvent("download"), page.click("button.act")]); await saved.path(); await page.locator("summary").click(); await page.setViewportSize(PHONE); await page.waitForTimeout(300);
  });
  const names = new Set(asked.map(a => a.url.replace("/c5-laptimer/pack/", "") || "index.html"));
  assert.deepEqual([...names].sort(), Object.keys(FILES).filter(n => n !== "fonts/LICENSE.txt").sort());
  for (const a of asked) { assert.equal(a.method, "GET"); assert.ok(!a.referer, a.referer); assert.doesNotMatch(a.url, /[?#]|zebra|9ix/i); }
});

test("no file names another host, or anything of ours", () => {
  for (const [name, file] of Object.entries(FILES)) {
    if (/\.woff2$/.test(name)) continue;
    const text = readFileSync(new URL(`../${file}`, import.meta.url), "utf8"); if (name === "fonts/LICENSE.txt") { assert.match(text, /SIL OPEN FONT LICENSE Version 1\.1/); continue; }
    assert.deepEqual(text.match(/\b(https?|wss?):[^\s"'`)]+/g) ?? [], name === "dom.js" ? ["http://www.w3.org/2000/svg"] : [], name);   // that one is the name of the drawing's kind, and is not asked for
    assert.doesNotMatch(text, /["'(]\/\/|(href|src)="\/|url\(["']?\/|\.dev\b|\.local\b|\/home\/|\bfetch\(|sendBeacon|XMLHttp|WebSocket|EventSource|localStorage|cookie|<img|iframe/i, name);
    for (const [, to] of text.matchAll(/(?:\bfrom |\bimport\()"([^"]+)"/g)) if (!/^\.\.\/worker\//.test(to)) assert.ok(Object.hasOwn(FILES, to.replace(/^\.\//, "")), `${name}: ${to}`);
  }
});

test("the policy stands before anything that loads, and holds", async () => {
  const html = await (await fetch(home)).text(), policy = html.indexOf("<meta http-equiv=\"Content-Security-Policy\" content=\"default-src 'none'; script-src 'self'; style-src 'self'; font-src 'self'; base-uri 'none'; form-action 'none'\">");
  assert.ok(policy > 0 && policy < html.search(/<(link|script|style|img)/)); assert.match(html, /<meta name="referrer" content="no-referrer">/); assert.match(html, /<meta name="robots" content="noindex, nofollow">/);
  let calls = 0; const other = createServer(s => { s.on("error", () => {}); s.on("data", () => { calls++; s.destroy(); }); }); await new Promise(ok => other.listen(0, "127.0.0.1", ok));   // somebody else, who counts what is said to it. Chrome opens a connection for the frame, and then says nothing
  await report(ADA, async page => {   // what a fault of ours could try. All of it is stopped before it is asked for
    const got = await page.evaluate(async port => {
      const at = `http://127.0.0.1:${port}/x`, out = {}, tag = (name, set) => new Promise(done => { const e = Object.assign(document.createElement(name), set); e.onload = () => done("loaded"); e.onerror = () => done("no"); document.body.append(e); setTimeout(() => done("no"), 1500); });
      const no = f => { try { return Promise.resolve(f()).then(() => "asked", () => "no"); } catch { return "no"; } };
      [out.fetch, out.own, out.img, out.script, out.style, out.font, out.frame] = await Promise.all([no(() => fetch(at)), no(() => fetch("index.html")), tag("img", {src: at}), tag("script", {src: at}), tag("link", {rel: "stylesheet", href: at}), no(() => new FontFace("X", `url(${at})`).load()), tag("iframe", {src: at}).then(() => "no")]);
      navigator.sendBeacon(at, "x"); try { new WebSocket(at.replace("http", "ws")); } catch { /* stopped */ } try { new EventSource(at); } catch { /* stopped */ }
      const s = document.createElement("script"); s.textContent = "window.ran = true"; document.body.append(s); out.inline = window.ran ? "ran" : "no"; await new Promise(r => setTimeout(r, 400)); return out;
    }, other.address().port);
    assert.deepEqual(got, {fetch: "no", own: "no", img: "no", script: "no", style: "no", font: "no", frame: "no", inline: "no"});
  }, {blocked: true}); other.close(); assert.equal(calls, 0);
});

test("it says what the laps come to", async () => {
  await report(ADA, async page => {
    assert.deepEqual(await texts(page, ".who > :not(time)"), ["R1", "Ada"]); assert.equal(await page.textContent(".big"), "11.98"); assert.notEqual(await page.textContent(".who time"), "");
    assert.deepEqual(await texts(page, ".facts b"), ["5", "12.61", "±0.27", "3.15"]); assert.equal(await page.textContent(".card p"), "Lap 4 cost the most.");
    assert.deepEqual(await page.locator(".laps li").evaluateAll(a => a.map(li => [...li.children].map(e => e.textContent).join(" "))), ["Lap 1 +0.36 12.34", "Lap 2 best 11.98", "Lap 3 +0.63 12.61", "Lap 4 +2.04 14.02", "Lap 5 +0.12 12.10"]);
    assert.equal(await page.locator(".chart g").count(), 5);
  }, {timezoneId: "Europe/Stockholm"});
});
test("laps the timer doubts are marked, and are nobody's best", async () => {
  await report({...ADA, unsure: [false, true, false, true, false]}, async page => { assert.equal(await page.textContent(".big"), "12.10"); assert.deepEqual(await texts(page, ".laps em"), ["+0.24", "?", "+0.51", "?", "best"]); assert.equal(await page.locator(".chart .v", {hasText: /^\?$/}).count(), 2); });
  await report({...ADA, laps: [9000], unsure: [true]}, async page => { assert.equal(await page.textContent(".big"), "–"); });
});
test("a link as the timer's page of today makes it", async () => {   // letter for letter, with the time in it that page had
  await open(`${home}#n=Ada+B%C3%A5t&h=R8&c=7&t=tnkjqw&l=9ix.99b%3F.9qc`, async page => { assert.deepEqual(await texts(page, ".who > :not(time)"), ["R8", "Ada Båt"]); assert.deepEqual(await texts(page, ".laps b"), ["12.35", "12.00", "12.61"]); });
});

test("a link without laps, and one with odd ones, says so", async () => {
  await each(["", "#", "#l=", "#l=!!", "#l=zz.-1", "#n=Ada&h=R1", "#l=zzzzzzzzz"], hash => open(home + hash, async page => { assert.equal(await page.textContent("h1"), "No laps in this link", hash); assert.equal(await page.locator("button").count(), 0); }));
});
test("a name is only text", async () => {
  await report({...ADA, name: "<img src=x onerror=a()>", ch: "<b>x"}, async page => { assert.deepEqual(await texts(page, ".who > :not(time)"), ["<b>x", "<img src=x onerror=a()>"]); assert.equal(await page.locator("main img").count(), 0); });
});
test("another link in the same tab, the slash missing, and the file's name", async () => {
  await report(ADA, async page => { await page.evaluate(h => { location.hash = h; }, packHash({...ADA, name: "Bo", laps: [9000, 9500, 9100]})); await page.locator(".big", {hasText: "9.00"}).waitFor(); assert.equal(await page.textContent(".who b"), "Bo"); });
  for (const at of [home.slice(0, -1), `${home}index.html`]) await open(`${at}#${packHash(ADA)}`, async page => { assert.equal(await page.textContent(".big"), "11.98"); });
});

test("no wider than the screen, from a small phone to a computer, with the widest name and 200 laps", async () => {
  const many = {...ADA, name: String.fromCodePoint(0xFDFD).repeat(24), laps: Array.from({length: 200}, (_, i) => 61000 + i * 7919 % 9000)};
  await each(Object.entries(SIZES).flatMap(s => [ADA, many, {...ADA, laps: [3_600_000, 3_599_990]}].map(p => [...s, p])), ([size, viewport, p]) => report(p, async page => {
    await page.locator("summary").click(); await page.evaluate(() => document.fonts.ready);
    const out = await page.evaluate(() => [document.documentElement.scrollWidth - innerWidth, ...[...document.querySelectorAll("header, main *")].filter(e => !e.closest("svg") && !e.closest(".who b") && e.getBoundingClientRect().right > innerWidth + 1).map(e => e.outerHTML.slice(0, 80))]);
    assert.deepEqual(out, [Math.min(out[0], 0)], `${size}, ${p.laps.length} laps`);
    const button = await page.locator("button.act").boundingBox(); assert.ok(button.height >= 44 && button.x >= 0, size);
  }, {viewport}));
});
test("SHOTS", {skip: !process.env.SHOTS}, async () => {
  for (const [size, viewport] of Object.entries(SIZES)) for (const colorScheme of ["light", "dark"]) await report({...ADA, name: "Ada Lovelace"}, async page => { await page.evaluate(() => document.fonts.ready); await page.screenshot({path: `${process.env.SHOTS}/${kind}-${size}-${colorScheme}.png`}); }, {viewport, colorScheme, blocked: true});   // Safari's engine is given a style for the picture, and says that the policy refuses it
});

test("the picture is 1080 by 1350, has the laps in it, and is saved or shared", async () => {
  await report(ADA, async page => {
    const [saved] = await Promise.all([page.waitForEvent("download"), page.click("button.act")]), png = readFileSync(await saved.path()); if (process.env.SHOTS) await saved.saveAs(`${process.env.SHOTS}/${kind}-picture.png`);
    assert.equal(await page.textContent("button.act"), "Save picture"); assert.equal(saved.suggestedFilename(), "pack-2026-12-27.png"); assert.equal(png.toString("latin1", 1, 4), "PNG"); assert.deepEqual([png.readUInt32BE(16), png.readUInt32BE(20)], [1080, 1350]); assert.ok(png.length > 20000, `${png.length}`);
  });
  const context = await browser.newContext({viewport: PHONE}), page = await context.newPage();   // a phone, which can share: played here, as no browser on this computer can
  await page.addInitScript(() => { navigator.canShare = o => o.files.length === 1; navigator.share = async o => { window.shared = [o.files[0].name, o.files[0].type, o.files[0].size > 20000, Object.keys(o).join()]; }; });
  await page.goto(`${home}#${packHash(ADA)}`); await page.locator("button.act", {hasText: "Share picture"}).click(); await page.waitForFunction(() => window.shared); assert.deepEqual(await page.evaluate(() => window.shared), ["pack-2026-12-27.png", "image/png", true, "files"]); await context.close();
});
