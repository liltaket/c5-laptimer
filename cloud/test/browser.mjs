// The whole way in a browser: the timer's own page over its mock, the uploader and page/view.js in it, the server, and a
// friend's phone. Needs Chrome (CHROME: another path) and free ports from PORT on. Silent. SHOTS: where to put pictures of a failure.
// BROWSER: firefox or webkit instead, as `npx playwright-core install` gets them. HOST: this computer's address on the network, where a
// browser gives a page less than on 127.0.0.1. PARTS: only these, all but 4 for the live link.
//   node test/browser.mjs
import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import { rmSync } from "node:fs";
import * as browsers from "playwright-core";
import { packHash } from "../site/laps.js";

const kind = process.env.BROWSER ?? "chromium", host = process.env.HOST ?? "127.0.0.1", only = process.env.PARTS?.split(",").map(Number), first = Number(process.env.PORT ?? 8290), errors = []; let ran = 0;
const until = async (what, f, ms = 15000) => { const t = Date.now(); let last; for (;;) { try { last = await f(); if (last) return last; } catch (e) { last = e; } if (Date.now() - t > ms) assert.fail(`${what}: ${last}`); await new Promise(r => setTimeout(r, 150)); } };
const watch = (p, who) => { p.on("pageerror", e => errors.push(`${who}: ${e}`)); p.on("console", m => { if (m.type() === "error" && !/Failed to load resource/.test(m.text())) errors.push(`${who}: ${m.text()}`); }); return p; };
// The browsers find no sound server, sound card or system voice, so no test is heard: --mute-audio does not cover Chrome's speech, and WebKit has no such switch.
const NOWHERE = "/nonexistent", env = {...process.env, PULSE_SERVER: `unix:${NOWHERE}`, PIPEWIRE_REMOTE: NOWHERE, SPEECHD_ADDRESS: `unix_socket:${NOWHERE}`, ALSA_CONFIG_PATH: NOWHERE};
const browser = await browsers[kind].launch({env, ...(kind === "chromium" ? {executablePath: process.env.CHROME ?? "/usr/bin/google-chrome", args: ["--mute-audio"]} : kind === "firefox" ? {firefoxUserPrefs: {"media.volume_scale": "0.0"}} : {})});

/** A pilot who shares, and a friend with the link: each part has its own timer and server, so the parts run side by side. */
async function part(nr, name, f) {
  if (only && !only.includes(nr)) return; ran++;
  const port = first + nr * 2, site = `http://${host}:${port}`, home = `http://${host}:${port + 1}`;
  const proto = spawn("node", [new URL("../prototype/run.mjs", import.meta.url).pathname, host, String(port)], {stdio: ["ignore", "ignore", "ignore"]}), gone = new Promise(ok => proto.once("exit", ok)); let there = true; gone.then(() => { there = false; });
  const pages = [];
  try {
    await until("the prototype starts", async () => !there || (await fetch(`${home}/links`)).ok, 40000); assert.ok(there, "the prototype stopped");
    const pilot = watch(await (await browser.newContext({viewport: {width: 1440, height: 900}})).newPage(), "pilot"); pages.push(pilot);
    await pilot.goto(`${home}/pilot`);
    const flying = () => until("the timer's page has laps", async () => +(await pilot.textContent("#p-laps")) >= 8);
    await flying(); await pilot.click("#shr");
    assert.match(await pilot.textContent("#shcard"), /everyone on the timer by name/); assert.equal(await pilot.evaluate(() => localStorage.c5share ?? null), null);   // said before there is a link
    await pilot.click('[data-share="start"]');
    const url = await until("a link", () => pilot.evaluate(() => JSON.parse(localStorage.c5share || "{}").url));
    assert.match(url, new RegExp(`^${site}/l#[\\w-]{22}$`));
    const friend = watch(await (await browser.newContext({viewport: {width: 390, height: 844}, isMobile: kind !== "firefox", hasTouch: true})).newPage(), "friend"); pages.push(friend);
    await friend.goto(url);
    // What each page says of every pilot: last lap, laps, best lap.
    const mine = () => pilot.evaluate(() => Object.fromEntries([...document.querySelectorAll(".tile")].map(t => [t.querySelector(".t-head b").textContent, ["last", "n", "best"].map(k => t.querySelector(`[data-f=${k}]`).textContent).join(" ")])));
    const theirs = () => friend.evaluate(() => Object.fromEntries([...document.querySelectorAll(".row")].map(r => [r.querySelector(".who b").textContent, [r.querySelector(".last").textContent, r.querySelector(".end").textContent.replace("Laps", ""), r.querySelector(".best").textContent.replace("Best", "")].join(" ")])));
    const same = what => until(what, async () => { const [a, b] = [await mine(), await theirs()]; return Object.keys(a).length === 4 && Object.keys(a).every(k => a[k] === b[k]); });
    await same("a friend sees what the pilot sees");
    await f({site, home, pilot, friend, url, mine, theirs, same, flying});
    console.log("ok  ", name);
  } catch (e) {
    if (process.env.SHOTS) for (const [i, p] of pages.entries()) await p.screenshot({path: `${process.env.SHOTS}/failed-${nr}-${i}.png`});
    console.log("FAIL", name, "\n", e.message); process.exitCode = 1;
  } finally { for (const p of pages) await p.context().close(); proto.kill("SIGTERM"); await gone; rmSync(new URL(`../.wrangler/prototype-${port}`, import.meta.url), {recursive: true, force: true}); }
}

await Promise.all([
  part(0, "laps flown without coverage come afterwards", async ({pilot, friend, theirs, same}) => {
    assert.equal((await friend.textContent("#status")).trim(), "Live");
    assert.equal((await friend.textContent("#status")).trim(), "Live"); const share = async () => { if (await pilot.locator("#shcard[hidden]").count()) await pilot.click("#shr"); return pilot.textContent("#shcard"); };
    await pilot.click(".cov"); await pilot.waitForTimeout(500); const before = await theirs();
    await until("laps wait", async () => /Waiting for coverage/.test(await share()) && +(await share()).match(/(\d+) laps? waits? here/)?.[1] >= 2, 25000);
    assert.deepEqual(await theirs(), before);
    await pilot.click(".cov"); await same("all laps are there");
  }),
  part(1, "a pass taken out on the timer's page changes the friend's laps too", async ({pilot, same}) => {
    await pilot.evaluate(() => document.querySelector(".t-open").click());
    // The page takes no click just after the choices have turned under the finger (TURN_MS), and a new lap of this pilot turns them: so Practice is
    // stopped first, and the time is counted by the page itself, from when it has drawn them.
    await pilot.click("#p-stop"); await pilot.locator(".tile .t-laps li button[data-lap]").nth(1).click();
    await pilot.evaluate(() => new Promise(ok => setTimeout(() => setTimeout(ok, 750))));
    await pilot.locator("[data-join]").first().click();
    await until("one pass is out", () => pilot.evaluate(() => Object.values(JSON.parse(localStorage.c5gate).session).flatMap(s => Object.keys(s.out ?? {})).length === 1), 5000);
    await pilot.evaluate(() => document.querySelector(".t-open[aria-expanded=true]").click());   // back to all four
    await same("the friend's laps follow");
  }),
  part(2, "a pilot's name is only text, and a reload goes on with the same link", async ({home, pilot, friend, url, flying}) => {
    const evil = `<img src=x onerror="document.title='broken'">`;
    await pilot.evaluate(() => { location.hash = "settings"; }); await pilot.locator('[data-goto="pilots"]').first().evaluate(b => b.click()); const name = pilot.locator("[data-pilot] [data-field=name]").nth(1);
    await name.evaluate((e, name) => { e.value = name; e.dispatchEvent(new Event("change", {bubbles: true})); }, evil); await until("the dongle has it", async () => (await (await fetch(`${home}/api/kept`)).text()).includes("onerror")); await pilot.goto(`${home}/pilot`);
    await flying(); const shown = await pilot.evaluate(() => [...document.querySelectorAll(".t-head b")].map(b => b.textContent).find(t => t.includes("<")));
    assert.ok(shown); await until("the name", () => friend.evaluate(name => [...document.querySelectorAll(".who b")].some(b => b.textContent === name), shown.slice(0, 24).trim()), 30000);   // the page takes over from the one before the reload after LEASE_MS, 15 s
    assert.equal(await friend.evaluate(() => document.querySelectorAll("main img").length), 0); assert.notEqual(await friend.title(), "broken");
    assert.equal(await pilot.evaluate(() => JSON.parse(localStorage.c5share).url), url);
  }),
  part(5, "two timers whose starts have the same number: a switch, a restart in the middle, and a dongle that does not name them", async ({home, pilot, friend, theirs, same}) => {
    const ask = (path, body) => fetch(home + path, {method: "POST", body}).then(async r => { assert.ok(r.ok, `${path} ${r.status}`); return r; }), told = () => fetch(`${home}/api/state?since=0`).then(r => r.json()), use = id => ask("/api/pair", `do=use&id=${id}`);
    const shown = () => pilot.evaluate(() => { const k = JSON.parse(localStorage.c5share); return {of: Object.keys(k.says)[0].slice(1).split(".")[0], laps: k.known, clocks: k.clocks}; }), start = s => `${parseInt(s.timer_id, 16) * 65536 + s.timer.boot}`;
    const at = async (what, of) => { await until(what, async () => { const k = await shown(); return k.of === of && Object.values(k.laps).filter(l => l[0].slice(1).startsWith(`${of}.`)).length >= 4; }, 60000); await same(`${what}, for a friend too`); };
    await ask("/mock/pair?scene=two&hear_s=0&same_boot=1"); const a = await told(), A = start(a); await at("the first timer's laps", A); const before = Object.entries((await shown()).laps).filter(([id]) => id.startsWith(`${A}.`));
    await use("5D5D5D5D"); const b = await told(), B = start(b); assert.equal(b.timer.boot, a.timer.boot); assert.notEqual(b.timer_id, a.timer_id); await at("the second timer's laps", B);
    await use(a.timer_id); await at("the first timer's again", A); const k = await shown(); for (const [id, l] of before) assert.deepEqual(k.laps[id], l);
    assert.deepEqual(k.clocks.map(c => `${c.boot}`).filter(x => x === A || x === B), [A, B]);
    await ask("/api/cmd", `cmd=restart&timer=${a.timer_id}`); const c = await until("it has started again", async () => { const s = await told(); return s.timer?.boot && s.timer.boot !== a.timer.boot && s; }, 30000);
    await ask("/mock/station?restart=1");   // the mock counts a new start's passes from 1 without saying so, which a dongle does not
    await at("its new laps", start(c));
    await ask("/mock/pair?no_id=1"); await at("a dongle that does not name its timer", `${c.timer.boot}`); assert.ok(Object.keys(await theirs()).length); assert.equal((await friend.textContent("#status")).trim(), "Live");
  }),
  part(6, "a pass the timer doubts, in Practice and in a round: marked for friends and in the pack report too, taken out, put back and kept", async ({home, pilot, friend}) => {
    const SEAT = 0; let race = false;
    // The laps of this pilot, the latest first, as each page has them on the screen: the time, the word beside it, and whether it is marked.
    const lists = async () => [await pilot.evaluate(race => [...document.querySelectorAll(race ? ".lapl li:not(.struck,.brk)" : ".tile .t-laps li:not(.struck,.brk)")].filter(li => !li.querySelector(".two"))
      .map(li => [li.querySelector(race ? ".t:not(.ln,.d)" : "b").textContent, li.querySelector(race ? ".d" : "em").textContent, li.classList.contains("unsure")].join(" ")), race),
      await friend.evaluate(() => [...document.querySelectorAll(".laps li:not(.brk)")].map(li => [li.querySelector("b").textContent, li.querySelector("em").textContent, li.classList.contains("unsure")].join(" ")))];
    const facts = async () => [await pilot.evaluate(race => (race ? [1, 3, 2, 0].map(i => document.querySelectorAll(".sh-stats b")[i]) : ["best", "best3", "avg", "n"].map(k => document.querySelector(`.tile:has(.t-open[aria-expanded=true]) [data-f=${k}]`))).map(e => e.textContent).join(" "), race),
      await friend.evaluate(() => ["best", "three", "avg", "n"].map(k => document.querySelector(`.facts .${k}`).textContent).join(" "))];
    const alike = async (what, is) => until(what, async () => { const [a, b] = await lists(), [c, d] = await facts(); return a.length && `${a}` === `${b}` && c === d && is(a) && a; }, 30000);
    const marks = a => a.filter(x => x.endsWith("? true")).length, press = (act, id) => pilot.evaluate(([act, id]) => document.querySelector(`[data-${act}="${id}"]`).click(), [act, id]), turn = () => pilot.waitForTimeout(800);   // the page takes no click right after something has turned under the finger
    const doubt = async () => {   // one pass too many, in the middle of a lap: the timer says that it doubts it
      const ms = await until("the middle of a lap", async () => { const {timer, passes} = await (await fetch(`${home}/api/state?since=0`)).json(), on = timer.now - passes.findLast(p => p.seat === SEAT).ms; return (await lists())[1].length && on > 5300 && on < 6300 && Math.round(timer.now); }, 60000);
      const r = await fetch(`${home}/mock/pass?seat=${SEAT}&ms=${ms}&doubt=1`, {method: "POST"}); assert.ok(r.ok); return `${SEAT}:${ms}`;
    };
    // The pack report, opened at the address the timer's page gives: the laps since the last landing, with the same marks.
    const report = async () => {
      await pilot.evaluate(() => { if (document.querySelector("#shcard").hidden) document.querySelector("#shr").click(); });
      const [href, laps] = await until("a pack with both marks in it", () => pilot.evaluate(() => { const a = [...document.querySelectorAll(".shpack a")].find(a => a.title.startsWith("Ada")), all = [...document.querySelectorAll(".tile .t-laps li:not(.struck)")], end = all.findIndex(li => li.className === "brk");
        return a?.getAttribute("href").split("%3F").length === 3 && [a.href, all.slice(0, end < 0 ? all.length : end).reverse().map(li => `${li.querySelector("b").textContent} ${li.classList.contains("unsure")}`)]; }));
      const page = watch(await friend.context().newPage(), "report"); await page.goto(href); await page.locator(".report").waitFor();
      assert.deepEqual(await page.evaluate(() => [...document.querySelectorAll(".laps li")].map(li => `${li.querySelector("b").textContent} ${li.classList.contains("unsure") && li.querySelector("em").textContent === "?"}`)), laps);
      const sure = laps.filter(l => l.endsWith("false")).map(l => +l.split(" ")[0]); assert.equal(await page.textContent(".big"), sure.length ? Math.min(...sure).toFixed(2) : "–");
      assert.equal(await page.evaluate(() => [...document.querySelectorAll(".chart text")].filter(t => t.textContent === "?").length), 2); await page.close(); await pilot.evaluate(() => document.querySelector("#shr").click());
    };
    const steps = async where => {
      const id = await doubt(); await alike(`${where}: the lap that ends with it is marked`, a => marks(a) === 1 && a[0].endsWith("? true"));
      assert.deepEqual(await friend.evaluate(() => [document.querySelector(".say").textContent, document.querySelector(".big").textContent === document.querySelector(".laps b").textContent]), ["?", true]);
      const was = await alike(`${where}: and the one after it`, a => marks(a) === 2), i = was.findIndex(x => x.endsWith("? true")), time = x => +x.split(" ")[0]; if (!race) await report();
      await press("cut", id); const out = await alike(`${where}: taken out`, a => marks(a) === 0); const rest = out.length - (was.length - i - 2) - 1; assert.ok(Math.abs(time(out[rest]) - time(was[i]) - time(was[i + 1])) < .015, `${was} | ${out}`); await turn();
      await press("putback", id); await alike(`${where}: put back`, a => marks(a) === 2 && a.slice(-(was.length - i)).map(time).join() === was.slice(i).map(time).join()); await turn();
      await press("keep", id); await alike(`${where}: kept`, a => marks(a) === 0 && time(a[a.length - was.length + i + 1]) === time(was[i + 1]));
    };
    await pilot.locator(".tile", {hasText: "Ada"}).locator(".t-open").evaluate(b => b.click()); await friend.locator(".row", {hasText: "Ada"}).click(); await steps("Practice");
    const told = await fetch(`${home}/api/cmd`, {method: "POST", body: "cmd=format&end_by=laps&laps=20"}); assert.ok(told.ok);   // more laps than a slow computer needs
    const flown = () => friend.evaluate(() => +document.querySelector(".facts .n").textContent), before = await flown();   // in Practice: at least five by now
    await until("a long round", async () => (await (await fetch(`${home}/api/state?since=0`)).json()).race.format.laps === 20);
    await pilot.click('[data-nav="race"]'); await pilot.locator('[data-act="start"]').first().click(); race = true;
    await until("the round's laps", async () => { const n = await flown(); return n >= 1 && n < before; }, 60000); await pilot.locator("#rows .row", {hasText: "Ada"}).evaluate(b => b.click()); await steps("a round");
  }),
  part(4, "a history: kept on the dongle, opened in another computer, with a new key and a recovery link", async ({pilot, home, site}) => {
    const panel = p => p.locator("#hst-p"), h = (p, act) => p.locator(`[data-h="${act}"]`), laps = id => fetch(`${site}/api/history/${id.id}/look`, {method: "POST", body: JSON.stringify({key: id.key})}).then(r => r.json()).then(d => (d.sessions ?? []).flatMap(s => s.pilots.map(p => [p.name, s.track, p.runs.flat().length])));
    const dongle = () => fetch(`${home}/dongle`).then(r => r.json());
    await pilot.click("#hst-b"); await h(pilot, "start").click(); await until("the key on the dongle", async () => (await dongle()).id);
    const first = await dongle(), recovery = await pilot.inputValue("#hst-u"); assert.ok(!recovery.includes(first.key)); await h(pilot, "saved").click();
    assert.deepEqual(await laps(first), []);   // nobody is kept before somebody is chosen
    await pilot.locator('[data-h="who"][data-n="Ada"]').click(); await until("Ada's laps", async () => (await laps(first))[0]?.[2] >= 1);
    await pilot.selectOption("#hst-t", "+"); await pilot.fill("#hst-p [name=name]", "Backyard"); await pilot.keyboard.press("Enter"); await until("the track", async () => (await laps(first))[0]?.[1]);
    // Another computer, with the same dongle.
    const other = watch(await (await browser.newContext()).newPage(), "other"); await other.goto(`${home}/pilot`); await until("its laps", async () => +(await other.textContent("#p-laps")) >= 2);
    await other.click("#hst-b"); await until("it asks first", async () => /This dongle has a history/.test(await panel(other).textContent())); assert.equal(await other.evaluate(() => JSON.parse(localStorage.c5history ?? "{}").id || ""), "");
    await h(other, "use").click(); await until("it knows the track", async () => /Backyard/.test(await panel(other).textContent()));
    assert.deepEqual([...new Set((await laps(first)).map(x => x[0]))], ["Ada"]);
    // A new key: the old one stops, and the first computer is told.
    assert.equal(await h(other, "key").count(), 0); await h(other, "more").click(); await h(other, "key").click(); await h(other, "key").click(); await until("a new key", async () => (await dongle()).key !== first.key);
    await until("the old one stops", async () => (await fetch(`${site}/api/history/${first.id}/look`, {method: "POST", body: JSON.stringify({key: first.key})})).status === 403);
    // A friend's dongle in the first computer: nobody is kept there before somebody is chosen, and no track is brought along.
    const friends = await fetch(`${site}/api/history`, {method: "POST", body: JSON.stringify({v: 1})}).then(r => r.json()), ours = await dongle(), plug = d => fetch(`${home}/dongle`, {method: "POST", body: JSON.stringify(d)});
    await pilot.reload(); await until("the first computer has the new key", async () => pilot.evaluate(key => { const k = JSON.parse(localStorage.c5history); return k.key === key && k.step === "live"; }, ours.key), 30000);
    for (let i; (i = errors.indexOf("pilot: Live link stopped: key")) >= 0;) errors.splice(i, 1);   // it may have sent with the old one in between, and is meant to say so
    await plug({id: friends.id, key: friends.key}); await pilot.reload(); await pilot.click("#hst-b"); await until("another history", async () => /This dongle has a history/.test(await panel(pilot).textContent()));
    await until("its own laps have gone up", () => pilot.evaluate(() => { const k = JSON.parse(localStorage.c5history); return !k.out && !Object.keys(k.put).length; }), 40000); await h(pilot, "use").click();   // before that it would not be let go of
    await until("nobody is chosen", async () => /Choose whose laps to keep/.test(await panel(pilot).textContent())); await pilot.waitForTimeout(6000);
    assert.deepEqual(await laps(friends), []); assert.equal(await pilot.locator('[data-h="who"][aria-pressed="true"]').count(), 0); assert.doesNotMatch(await panel(pilot).textContent(), /Backyard/);
    // The friend deletes it, with laps waiting here: a new one can be started, and its key takes the dead one's place on the dongle.
    await pilot.locator('[data-h="who"][data-n="Nils"]').click(); await until("Nils' laps", async () => (await laps(friends)).length); await fetch(`${site}/api/history/${friends.id}/erase`, {method: "POST", body: JSON.stringify({key: friends.key})});
    await until("told that it is deleted", async () => /The history is deleted/.test(await panel(pilot).textContent()), 75000);
    const said = errors.indexOf("pilot: Live link stopped: gone"); assert.ok(said >= 0); errors.splice(said, 1);   // the page logs it, and here it is meant to
    await h(pilot, "start").click(); await until("the new key on the dongle", async () => { const d = await dongle(); return d.id && d.id !== friends.id; }); await until("it is open here", async () => /Save this link/.test(await panel(pilot).textContent()));
    await plug(ours);
    // The recovery link opens the page, which takes the key out of its address.
    const page = watch(await (await browser.newContext({viewport: {width: 390, height: 844}})).newPage(), "history"); await page.goto(recovery);
    await until("the history", async () => /Backyard/.test(await page.textContent("main"))); assert.equal(new URL(page.url()).hash, "");
    await page.reload(); await until("also after a reload", async () => /Backyard/.test(await page.textContent("main")));
    // One day of one pilot is deleted, and another pilot's of the same day stays.
    const now = Date.now(), who = [["ada", "Ada"], ["kim", "Kim"]].map(([k, name], c) => ({k, name, ch: "R1", c})); await until("two pilots in one session", async () => (await fetch(`${site}/api/history/${ours.id}`, {method: "POST", body: JSON.stringify({v: 1, key: ours.key, n: (await fetch(`${site}/api/history/${ours.id}`, {method: "POST", body: JSON.stringify({v: 1, key: ours.key, n: 999999, tag: "a", now, put: [], del: []})}).then(r => r.json())).n + 1, tag: `b${now}`, now, set: {s: "old", kind: "practice", max: 60000, rounds: [], pilots: who, track: {k: "t2", name: "Garden", place: 1}}, put: who.map(({k}, i) => ({id: `x:${i}`, s: "old", p: k, ms: 15000 + i, at: now - 5 * 864e5 + i, r: ""})), del: []})})).ok);
    await page.reload(); await page.getByRole("button", {name: "Kim", exact: true}).click(); await page.locator(".days li:not(.heads) button").first().click(); await page.getByRole("button", {name: "Delete", exact: true}).click(); await page.getByText("Delete Kim's laps this day?").click();
    await until("only Kim's are gone", async () => { const l = await laps(ours); return !l.some(x => x[0] === "Kim") && l.some(x => x[0] === "Ada" && x[1] === "t2"); });
    await page.click("footer .quiet"); await page.getByText("Shut out all other keys").click(); await page.getByText("Go on?").click();
    await until("the dongle is shut out", async () => (await fetch(`${site}/api/history/${first.id}/look`, {method: "POST", body: JSON.stringify(await dongle())})).status === 403);
    await page.getByText("Delete the history").click(); await page.getByText("Delete everything for good?").click(); await until("deleted", async () => /This history is deleted/.test(await page.textContent("main")));
    for (const p of [other, page]) await p.context().close();
  }),
  part(3, "a round with its laps; ended, still there to read; deleted", async ({pilot, friend, url, site}) => {
    const opened = async () => { if (await pilot.locator("#shcard[hidden]").count()) await pilot.click("#shr"); };
    await pilot.click('[data-nav="race"]'); await pilot.locator('[data-act="start"]').first().click();
    await until("the round is on the friend's page", async () => /Round 1/.test(await friend.textContent("h1")), 25000);
    await until("with its laps", async () => (await friend.evaluate(() => [...document.querySelectorAll(".row .last")].filter(x => /\d/.test(x.textContent)).length)) >= 2, 40000);
    await opened();
    await pilot.click('[data-share="end"]'); await until("ended", async () => /^\s*Ended \d/.test(await friend.textContent("#status")));
    assert.ok((await friend.locator(".row").count()) >= 3);
    // Shared again: the first link is still there to read, and can still be deleted from here.
    await pilot.click('[data-share="start"]'); await until("a second link", () => pilot.evaluate(old => { const k = JSON.parse(localStorage.c5share); return k.step === "live" && k.url !== old; }, url));
    await friend.reload(); await until("the first is there", async () => /^\s*Ended \d/.test(await friend.textContent("#status")));
    await opened(); await pilot.click('[data-share="end"]');   // the card tells of earlier links when none is live
    await until("told of", async () => /1 earlier link/.test(await pilot.textContent("#shcard"))); await pilot.click('[data-share="old"]'); await pilot.click('[data-share="old"]');
    await until("the first is deleted", () => pilot.evaluate(() => { const k = JSON.parse(localStorage.c5share); return k.step === "ended" && !k.old.length; }));
    await friend.reload(); await until("gone", async () => /This link is gone/.test(await friend.textContent("main")));
    await opened();
    await pilot.click('[data-share="erase"]'); await pilot.click('[data-share="erase"]'); await until("nothing is left here", () => pilot.evaluate(() => !localStorage.c5share));
    // The widest name there is makes no page wider than the phone.
    const wide = String.fromCodePoint(0xFDFD).repeat(24), post = (path, body) => fetch(site + path, {method: "POST", body: JSON.stringify({v: 1, ...body})}).then(async r => { assert.ok(r.ok, `${path} ${r.status}`); return r.json(); }), now = Date.now();
    const set = {s: "a", kind: "practice", max: 60000, rounds: [], pilots: ["a", "b"].map((k, c) => ({k, name: wide + c, ch: "R1", c}))}, put = ["a", "b"].flatMap((p, c) => [1, 2, 3].map(n => ({id: `${c}:${n}`, s: "a", p, ms: 12000 + n, at: now - 60000 + n * 12000 + c, r: ""})));
    const l = await post("/api/links", {code: "only-for-the-prototype"}), h = await post("/api/history", {}); await post(`/api/links/${l.id}`, {key: l.key, n: 1, tag: "a", now, age: 0, set, put, del: []}); await post(`/api/history/${h.id}`, {key: h.key, n: 1, tag: "a", now, set, put, del: []});
    for (const [address, there] of [[l.url, ".row"], [h.url, ".days"], [`${site}/r#${packHash({name: wide, ch: "R1", c: 0, at: now, laps: [12000, 12500, 12300]})}`, ".report"]]) {
      await friend.goto("about:blank"); await friend.goto(address); await friend.locator(there).first().waitFor();
      assert.ok(await friend.evaluate(() => document.documentElement.scrollWidth <= innerWidth && [...document.querySelectorAll("main *")].every(e => e.getBoundingClientRect().right <= innerWidth + 1 || e.closest(".rounds, .chart") || getComputedStyle(e.parentElement).overflowX !== "visible")), `a wide name on ${there}`);
    }
  }),
  part(7, "a friend's page that gets no connection asks less and less often, and stops", async ({site}) => {
    // A whole day of the page's own time, over a server that is only played here. What it does: `on` is told of each connection.
    const day = async (what, on, most, word) => {
      const page = watch(await (await browser.newContext()).newPage(), what); let n = 0;
      try {
        await page.clock.install({time: Date.UTC(2026, 11, 26)}); await page.routeWebSocket(/\/live$/, ws => { n++; on(ws); }); await page.goto(`${site}/l#${"A".repeat(22)}`);
        for (let i = 0; i < 24 * 60; i++) { await page.clock.runFor(30_000); await page.clock.runFor(30_000); }
        assert.ok(n > 3 && n <= most, `${what}: ${n} connections in a day`); assert.match(await page.textContent("#status"), word, what); console.log(`      ${what}: ${n} connections in a day`);
      } finally { await page.context().close(); }
    };
    const all = ws => ws.send(JSON.stringify({t: "all", now: Date.UTC(2026, 11, 26), off: 0, seen: 0, ended: null, set: null, laps: []}));
    await Promise.all([
      day("full", ws => ws.close({code: 4429}), 7, /Not connected/),
      day("cut off at once", ws => ws.close({code: 1011}), 100, /Not connected/),
      day("cut off after the first answer", ws => { all(ws); setTimeout(() => ws.close({code: 1011}), 5); }, 100, /Not connected/),
      day("silent", () => {}, 100, /Not connected/),
    ]);
  }),
]);
await browser.close(); assert.ok(ran, "no such part");
if (errors.length) { console.log("FAIL errors on the pages\n", errors.join("\n ")); process.exitCode = 1; }
