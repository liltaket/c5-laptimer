// The whole way in a browser: the timer's own page over its mock, the uploader and page/view.js in it, the server, and a
// friend's phone. Needs Chrome (CHROME: another path) and the two free ports after PORT. Silent.
//   node test/browser.mjs
import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import { chromium } from "playwright-core";

const port = Number(process.env.PORT ?? 8290), site = `http://127.0.0.1:${port}`, home = `http://127.0.0.1:${port + 1}`;
const proto = spawn("node", [new URL("../prototype/run.mjs", import.meta.url).pathname, "127.0.0.1", String(port)], {stdio: ["ignore", "ignore", "inherit"], env: {...process.env, WRANGLER_HIDE_BANNER: "true"}});
const until = async (what, f, ms = 15000) => { const t = Date.now(); let last; for (;;) { try { last = await f(); if (last) return last; } catch (e) { last = e; } if (Date.now() - t > ms) assert.fail(`${what}: ${last}`); await new Promise(r => setTimeout(r, 150)); } };
let browser;
try {
  await until("the prototype starts", async () => (await fetch(`${home}/links`)).ok, 40000);
  browser = await chromium.launch({executablePath: process.env.CHROME ?? "/usr/bin/google-chrome", args: ["--mute-audio"]});
  const errors = [], watch = (p, who) => { p.on("pageerror", e => errors.push(`${who}: ${e}`)); p.on("console", m => { if (m.type() === "error" && !/Failed to load resource/.test(m.text())) errors.push(`${who}: ${m.text()}`); }); return p; };
  const pilot = watch(await (await browser.newContext({viewport: {width: 1440, height: 900}})).newPage(), "pilot");
  await pilot.goto(`${home}/pilot`);
  await until("the timer's page has laps", async () => +(await pilot.textContent("#p-laps")) >= 8);
  await pilot.click("#shr-b");
  const url = await until("a link", () => pilot.evaluate(() => JSON.parse(localStorage.c5share || "{}").url));
  assert.match(url, new RegExp(`^${site}/l#[\\w-]{22}$`));
  const friend = watch(await (await browser.newContext({viewport: {width: 390, height: 844}, isMobile: true, hasTouch: true})).newPage(), "friend");
  await friend.goto(url);

  // Both pages say the same of every pilot.
  const mine = () => pilot.evaluate(() => Object.fromEntries([...document.querySelectorAll(".tile")].map(t => [t.querySelector(".t-head > b").textContent, ["last", "n", "best"].map(k => t.querySelector(`[data-f=${k}]`).textContent).join(" ")])));
  const theirs = () => friend.evaluate(() => Object.fromEntries([...document.querySelectorAll(".row")].map(r => [r.querySelector(".who b").textContent, [r.querySelector(".last").textContent, r.querySelector(".end").textContent.replace("Laps", ""), r.querySelector(".best").textContent.replace("Best", "")].join(" ")])));
  const same = async what => { await until(what, async () => { const [a, b] = [await mine(), await theirs()]; return Object.keys(a).length === 4 && Object.keys(a).every(k => a[k] === b[k]); }); console.log("ok ", what); };
  await same("a friend sees what the pilot sees");
  assert.equal((await friend.textContent("#status")).trim(), "Live");

  await pilot.click(".cov"); const before = await theirs();
  await until("laps wait", async () => /Waiting for coverage/.test(await pilot.textContent("#shr-p")) && +(await pilot.textContent("#shr-p")).match(/(\d+) laps? kept/)?.[1] >= 2);
  assert.deepEqual(await theirs(), before);
  await pilot.click(".cov"); await same("laps kept without coverage come afterwards");

  await pilot.evaluate(() => document.querySelector(".t-open").click()); await pilot.waitForTimeout(400);
  const laps = async () => +(await friend.evaluate(() => [...document.querySelectorAll(".row")].find(r => r.querySelector(".who b").textContent === "Ada").querySelector(".end").textContent.replace("Laps", "")));
  await pilot.locator(".tile .t-laps li button[data-lap]").nth(1).click(); await pilot.locator("[data-join]").first().click();
  assert.equal(await pilot.evaluate(() => Object.keys(JSON.parse(localStorage.c5gate).session.out ?? {}).length), 1);
  await pilot.keyboard.press("Escape"); await same("a pass the pilot took out changes the friend's laps too"); assert.ok(await laps() > 0);

  const evil = `<img src=x onerror="document.title='broken'">`;
  await pilot.evaluate(name => { const p = JSON.parse(localStorage.c5gate); p.names[1] = name; p.profiles[1].name = name; localStorage.c5gate = JSON.stringify(p); }, evil); await pilot.reload();
  await until("a name stays text", () => friend.evaluate(name => [...document.querySelectorAll(".who b")].some(b => b.textContent === [...name].slice(0, 24).join("")), evil));
  assert.equal(await friend.evaluate(() => document.querySelectorAll("main img").length), 0); await until("the page is back", async () => +(await pilot.textContent("#p-laps")) >= 8); console.log("ok  a pilot's name is only text, and a reload goes on with the same link");
  assert.equal(await pilot.evaluate(() => JSON.parse(localStorage.c5share).url), url);

  await pilot.click('[data-nav="race"]'); await pilot.locator('[data-act="start"]').first().click();
  await until("the round is on the friend's page", async () => /Round 1/.test(await friend.textContent("h1")), 25000);
  await until("with its laps", async () => (await friend.evaluate(() => [...document.querySelectorAll(".row .last")].filter(x => /\d/.test(x.textContent)).length)) >= 2, 40000); console.log("ok  a round, with its laps");

  if (!await pilot.locator(".shr.open").count()) await pilot.click("#shr-b");
  await pilot.click('[data-shr="end"]'); await until("ended", async () => /^\s*Ended \d/.test(await friend.textContent("#status")));
  assert.ok((await friend.locator(".row").count()) >= 3); console.log("ok  ended, and still there to read");
  await pilot.click('[data-shr="erase"]'); await pilot.click('[data-shr="erase"]');
  await until("deleted here", () => pilot.evaluate(() => !localStorage.c5share));
  await friend.reload(); await until("gone", async () => /This link is gone/.test(await friend.textContent("main"))); console.log("ok  deleted");
  assert.deepEqual(errors, []);
} finally { await browser?.close(); proto.kill("SIGTERM"); }
