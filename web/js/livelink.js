// ---------- the live link ----------
// The pilot presses Share, and friends follow the laps on a page of the server's (cloud/README.md). This browser sends them; nothing
// on this page waits for that. The server's address is pasted in Settings and is one of the dongle's items, so that every page on it has it: with
// none there is no Share here, and nothing is asked over the internet. The code that came with it opens links, and stays in the browser it was given to.
const PACK_AT = "https://liltaket.github.io/c5-laptimer/pack/";   // the pack report: files only, told all of it after the #
const LINK_BY = "https:", LINK_CODE = "c5share-code";
function linkAt(line) { try { const u = new URL(`${line}`.trim()); return u.protocol === LINK_BY ? {base: u.origin, host: u.host, code: u.hash.slice(1)} : null; } catch { return null; } }
// From cloud/page/share.js, as it is there: what is sent, and when. test_page_cut.mjs compares them.
// The live link, as the timer's page uses it: keeps what the page shows on the server, and says how that goes.
// Laps wait in this browser while there is no coverage, and go up later, once each, in the order they were flown.
// No request here is waited for by anything else on the page. README.md has the contract.

/** @typedef {{id: string, p: string, ms: number, at: number, r?: string, unsure?: boolean}} Lap  `at`: the end of the lap on the timer's clock,
 *   `unsure`: the timer doubts a pass that it begins or ends with, and nobody has kept it: it is nobody's best */
/** @typedef {{s: string, boot: string|number, now: number, kind: "practice"|"race", max: number, pilots: {k: string, name: string, ch: string, c: number}[],
 *   rounds: {k: string, n: number, final: boolean, by: "laps"|"mins", laps: number, mins: number, heat: string, start: number, end: number|null, who: string[]}[], laps: Lap[],
 *   age?: number, holes?: [number, number][], track?: {k: string, name: string, place: number}|null}} View  `holes`: from when to when the page may lack passes, on the timer's clock,
 *   `age`: how long ago the timer said this (ms), `boot`: which start of which timer. Two timers can have the same number for theirs: the timer's id goes with it */
/** @typedef {{step: "off"|"opening"|"live"|"ending"|"ended"|"erasing"|"stopped", waiting: boolean, since: number, left: number, url: string,
 *   qr: {n: number, rows: string[]}|null, ends: number, watching: number, why: string, code: boolean, lost: number, old: {id: string, gone: number, erasing: boolean}[]}} State
 *   `code`: whether this browser has the code that opens a link. `lost`: laps that never got to the link before it ended, `old`: earlier links the server still has, and until when */

const BATCH = 100, ROUNDS = 100, CLOCKS = 16, GAP_MS = 1000, LEASE_MS = 15000, LOOK_MS = 5000, TIMEOUT_MS = 10000;
const WAITS = [2, 4, 8, 15, 30];   // s between tries
const ASKS = 1800, DAY_MS = 86400000;   // requests of one browser in a day (UTC), whatever goes wrong: an evening with 8 pilots takes half as many
/** Why no link is opened: nobody asks again by itself. */
const REFUSED = /** @type {Record<string, string>} */ ({"full today": "today", "too many links": "links", closed: "closed"});

/** Draws the code from the server: the path of an SVG whose viewBox is `0 0 n n`.
 * @param {{n: number, rows: string[]}} qr */
const qrPath = ({n, rows}) => rows.map((row, y) => [...BigInt("0x" + row).toString(2).padStart(n, "0")].map((dot, x) => dot === "1" ? `M${x} ${y}h1v1h-1z` : "").join("")).join("");

/** `base`: the server that new links are opened on. One that was opened stays with its own, wherever new ones go. `kind`: a live link, or the pilot's history. `gap`: a batch at most this often (ms). `beat`: how often the server hears from a page with nothing new, 0 for never.
 * `now` is the time of day, which somebody may set; what has passed since is measured with `tick`.
 * @param {{base: string, kind?: "links"|"history", gap?: number, beat?: number, read: (key: string) => string|null, write: (key: string, text: string|null) => void, say: (s: State) => void,
 *   ask?: typeof fetch, now?: () => number, tick?: () => number, later?: (fn: () => void, ms: number) => unknown}} o */
function makeShare({base, kind = "links", gap = GAP_MS, beat = 60000, read, write, say, ask = (...a) => fetch(...a), now = Date.now, tick = () => performance.now(), later = setTimeout}) {
  const KEY = kind === "links" ? "c5share" : "c5history", TAB = Math.random().toString(36).slice(2), LEASE = `${KEY}-tab`, CODE = `${KEY}-code`, ASKED = `${KEY}-day`;
  // Kept in the browser: the link and its key, what the server has been told or is about to be (known: lap id -> [session, what it says, its start and end on the timer's clock]),
  // what still has to go up (put, del, sets), the batch on its way (out), which stays the same until it is answered, what the server has been told
  // of each session (says), how many laps were left when the link ended and why it did (lost, cut), until when there is no use in asking (hold),
  // which server has the link (base), and the keys of earlier links, with theirs (old).
  const fresh = (/** @type {{id: string, key: string, gone: number, base: string, erase?: boolean}[]} */ old = []) => ({base, since: 0, step: /** @type {State["step"]} */ ("off"), hold: 0, id: "", key: "", url: "", qr: /** @type {State["qr"]} */ (null), ends: 0, gone: 0, n: 0, why: "",
    clocks: /** @type {{boot: string|number, base: number}[]} */ ([]), known: /** @type {Record<string, [string, string, number, number]>} */ ({}), put: /** @type {Record<string, any>} */ ({}),
    del: /** @type {{id: string, s: string, p: string}[]} */ ([]), sets: /** @type {any[]} */ ([]), says: /** @type {Record<string, string>} */ ({}), out: /** @type {any} */ (null), lost: 0, cut: "", old});
  let asked = {day: "", n: 0};   // also here, for a browser that keeps nothing
  let seen = /** @type {string|null} */ (null), k = load(), busy = false, soon = false, tries = 0, since = 0, sentAt = -Infinity, watching = 0, timer = 0, heard = /** @type {{boot: string|number, timer: number, at: number, on: number, age: number}|null} */ (null);
  let wish = /** @type {(() => boolean)|null} */ (null);   // what the pilot asked for in this tab; it answers true while it is not done

  function load() { seen = read(KEY); try { const x = {...fresh(), ...JSON.parse(seen || "{}")}; x.old = x.old.filter((/** @type {any} */ o) => o.gone > now()); return x; } catch { return fresh(); } }
  const keep = () => { if (holds()) write(KEY, seen = k.step === "off" && !k.old.length ? null : JSON.stringify(k)); };
  const left = () => Object.keys(k.put).length + (k.out?.put.length || 0);
  /** For how long the server need not be asked (ms). A clock that was set back does not make it longer than a day. */
  const held = () => { const ms = k.hold - now(); return ms > 0 && ms <= DAY_MS + 120000 ? ms : 0; };
  /** The code is for one server, and goes to no other. */
  const code = () => { try { const x = JSON.parse(read(CODE) || "null"); return x?.base === base ? `${x.code}` : ""; } catch { return ""; } };
  const tell = () => say({step: k.step, waiting: tries > 0 || active() && held() > 0, since: since || (held() ? k.since : 0), code: !!code(), left: left(), url: k.url, qr: k.qr, ends: k.ends, watching, why: k.step === "ended" ? k.cut : k.why, lost: k.lost, old: k.old.map((/** @type {any} */ o) => ({id: o.id, gone: o.gone, erasing: !!o.erase}))});
  const active = () => ["opening", "live", "ending", "erasing"].includes(k.step) || k.old.some((/** @type {any} */ o) => o.erase);
  /** The keys of earlier links, with this one's: the pilot can delete it as long as the server has it. */
  const retired = () => kind === "links" && k.id ? [...k.old, {id: k.id, key: k.key, gone: k.gone, base: k.base}] : k.old;

  // One tab of a browser sends, and only that one writes what is kept. The others look, and take over when it is gone or
  // put to sleep, or when the pilot does something in one of them.
  function holder() { try { return JSON.parse(read(LEASE) || "null"); } catch { return null; } }
  const holds = () => holder()?.tab === TAB;
  function lease() {
    const l = holder();
    if (l?.tab !== TAB) { if (l && !wish && Math.abs(now() - l.at) < LEASE_MS) return false; k = load(); }   // another tab may have written since
    write(LEASE, JSON.stringify({tab: TAB, at: now()}));
    if (wish && !wish()) wish = null;
    return true;
  }
  /** What another tab has done is shown here too. */
  function follow() { if (read(KEY) !== seen) { k = load(); tell(); } }
  /** Another tab sends now. */
  function look() { k = load(); tries = 0; since = 0; tell(); plan(LOOK_MS); }
  /** The pilot does something here. It is done again, should a tab that has not noticed yet write over it. @param {() => boolean} f */
  function act(f) { wish = f; tries = 0; soon = true; lease(); keep(); tell(); plan(active() ? 0 : 1000); }
  /** @param {number} ms */
  function plan(ms) { const t = ++timer; later(() => { if (t === timer) pump(); }, ms); }

  /** What has not gone up never will: the link has ended. */
  function drop() { k.lost += left(); Object.assign(k, {put: {}, del: [], sets: [], out: null}); }
  /** Ends the link without the laps that wait: the server always takes that. @param {string} cut */
  function cutOff(cut) { console.error("Ended without the last laps:", cut, left()); drop(); Object.assign(k, {step: "ending", cut, out: {n: k.n + 1, tag: tag(), set: null, put: [], del: [], end: true}}); }
  const bare = () => k.out.end && !k.out.set && !k.out.put.length && !k.out.del.length;

  /** One more request today. False: this browser has asked enough, however it came to that, and only `last` things are asked for. @param {boolean} last */
  function counted(last) {
    const day = new Date(now()).toISOString().slice(0, 10); let was; try { was = JSON.parse(read(ASKED) || "null"); } catch { /* counted from here */ }
    const n = Math.max(was?.day === day ? was.n || 0 : 0, asked.day === day ? asked.n : 0); if (n >= ASKS + (last ? 20 : 0)) return false;
    asked = {day, n: n + 1}; write(ASKED, JSON.stringify(asked)); return true;
  }
  /** @param {string} at whose server @param {string} path @param {object} body @param {boolean} [last] */
  async function post(at, path, body, last = false) {
    if (!counted(last)) throw Object.assign(new Error("This browser has asked too often today"), {why: "today", error: "full today", wait: Math.ceil((DAY_MS - now() % DAY_MS) / 1000)});
    // Plain text makes it a simple request: no second one before it to ask whether it may be sent.
    const r = await ask(`${at}/api/${kind}${path}`, {method: "POST", body: JSON.stringify({v: 1, ...body}), headers: {"Content-Type": "text/plain"}, signal: AbortSignal.timeout(TIMEOUT_MS)});
    const data = await r.json().catch(() => null);   // a network's own login page, say: no answer from the server
    if (!data || r.status >= 500 || r.status === 429) throw Object.assign(new Error(`HTTP ${r.status}`), {why: !data ? "" : data.error === "full today" ? "today" : "busy", error: data?.error, wait: Number(r.headers.get("Retry-After")) || 0});
    return {status: r.status, data};
  }

  /** The clock of a start of a timer: what to add to it for the time of day. */
  const clockOf = (/** @type {string|number|undefined} */ boot) => k.clocks.find((/** @type {{boot: string|number, base: number}} */ c) => c.boot === boot);
  const tag = () => Math.random().toString(36).slice(2, 12);
  function nextBatch() {
    // A history gets one session at a time, with its pilots' names each time: one who was deleted there may have flown since.
    const all = Object.values(k.put).sort((a, b) => a.at - b.at), s = kind === "links" ? null : (all[0] ?? k.del[0] ?? k.sets[0]).s, of = (/** @type {{s: string}} */ x) => s === null || x.s === s;
    const put = all.filter(of).slice(0, BATCH), del = k.del.filter(of).slice(0, BATCH), set = k.sets.find(of);
    for (const l of put) delete k.put[l.id];
    k.del = k.del.filter((/** @type {any} */ d) => !del.includes(d));
    const rest = Object.keys(k.put).length + k.del.length > 0;
    if (s === null || ![...Object.values(k.put), ...k.del].some(of)) k.sets = k.sets.filter((/** @type {any} */ x) => x !== set);
    k.out = {n: k.n + 1, tag: tag(), set, put, del, end: k.step === "ending" && !rest && !k.sets.length};
    keep();
  }

  async function pump() {
    if (busy) return;
    if (!active() && !wish) { follow(); if (!active()) return plan(LOOK_MS); }
    if (!lease()) return look();
    if (!active() || held()) { keep(); tell(); return plan(Math.min(held() || LOOK_MS, LOOK_MS)); }
    busy = true; soon = false;
    const me = k, sends = k.step === "live" || k.step === "ending"; let wait = LOOK_MS;   // renews the lease, and sees when a beat is due
    const old = sends && tries % 2 ? undefined : k.old.find((/** @type {any} */ o) => o.erase);   // after a failure every second try goes to the laps
    try {
      if (old) {
        const {status, data} = await post(old.base, `/${old.id}/erase`, {key: old.key}, true);
        if (!holds()) return;
        if (status === 200 || status === 404) k.old = k.old.filter((/** @type {any} */ o) => o.id !== old.id);
        else { wish = null; for (const o of k.old) if (o.id === old.id) delete o.erase; if (k.step === "erasing") stop(data.error); else console.error("Not deleted:", data.error); }
        if (k.step === "erasing" && !k.old.some((/** @type {any} */ o) => o.erase)) k = fresh(k.old);
        wait = 0;
      } else if (k.step === "opening") {
        const mine = code(), {status, data} = kind === "links" && !mine ? {status: 403, data: {error: "code"}} : await post(k.base = base, "", {code: mine});
        if (k !== me || !holds()) return;   // called off meanwhile: the empty link ends by itself
        if (status === 201) { Object.assign(k, {step: "live", id: data.id, key: data.key, url: data.url, qr: data.qr, ends: data.ends, gone: data.gone}); wait = 0; }
        else { if (data.error === "code") write(CODE, null); stop(data.error); }
      } else if (sends) {
        if (!k.out && (k.sets.length || k.del.length || Object.keys(k.put).length || k.step === "ending" || beat && tick() - sentAt >= beat)) nextBatch();
        if (k.out) {
          const {n, tag: t, set, put, del, end} = k.out, clock = clockOf(heard?.boot);   // `tick` may stand still while the computer sleeps: an age is what the clock that says most says
          // A history takes the time of day: laps may wait until the computer has slept, and only the day has to be right.
          const {status, data} = await post(k.base, `/${k.id}`, {key: k.key, n, tag: t, now: Math.round(kind === "links" && heard && clock ? clock.base + heard.timer + tick() - heard.at : now()), ...(heard ? {age: Math.round(heard.age + Math.max(tick() - heard.at, now() - heard.on))} : {}), set, put, del, end}, bare());
          if (k !== me || !holds()) return;   // deleted meanwhile, or another tab goes on: this answer changes nothing
          if (status === 200) { k.n = n; k.out = null; k.ends = data.ends; watching = data.watching; sentAt = tick(); if (end && k.step === "ending") k.step = "ended"; wait = Object.keys(k.put).length >= BATCH ? GAP_MS : gap; }
          else if (status === 409) { k.n = data.n; k.out.n = data.n + 1; wait = 0; }   // another tab has sent meanwhile; a lap that goes up again only takes its own place
          else if (status === 410) { if (!bare()) k.cut = "time"; drop(); k.step = "ended"; }   // twelve hours are over; what waited is counted
          else if (status === 413 && kind === "links" && !bare()) { cutOff("full"); wait = 0; }   // friends are told, and a new link has room
          else stop(data.error);
        }
      }
      tries = 0; since = 0; if (k.step !== "stopped") k.why = "";
    } catch (e) {
      const {why = "", error = "", wait: s = 0} = /** @type {any} */ (e);
      if (k === me && holds() && k.step === "opening" && !old && REFUSED[error]) stop(REFUSED[error]);   // the pilot may press again
      else if (k === me && holds() && error === "full today" && k.step === "ending" && k.out && !bare()) { cutOff("room"); wait = 0; }   // no more room today, but friends are not to wait for that
      else if (k === me && holds()) {
        if (!tries) console.warn("Live link:", e);
        since ||= now(); k.why = why; k.since = since; if (s) k.hold = now() + s * 1000;   // a reload and another tab wait for it too
        wait = WAITS[Math.min(tries++, WAITS.length - 1)] * 1000;
      }
    } finally {
      busy = false;
      if (!holds() && !wish) look(); else { keep(); tell(); plan(!active() && !wish ? LOOK_MS : soon || k !== me ? 0 : wait); }
    }
  }
  /** @param {string} why */
  function stop(why) { console.error("Live link stopped:", why); if (why === "gone") drop(); k.step = "stopped"; k.why = why; wish = null; }

  plan(active() ? 0 : LOOK_MS);
  return {
    /** A new link, unless one is live. The one before stays as it is on the server, and its key here for as long.
     * `code`: what the pilot typed to be let in. This browser keeps it until the server says that it is wrong. @param {string} [code] */
    start(code) { if (code) write(CODE, JSON.stringify({base, code})); act(() => { if (!["opening", "live", "ending"].includes(k.step)) k = {...fresh(retired()), step: "opening"}; return false; }); },
    /** A history that exists: the dongle has its id and key. @param {string} id @param {string} key */
    use(id, key) {
      const is = () => k.id === id && k.key === key && k.step === "live"; if (holds() && is()) return;
      act(() => { if (is()) return false; k = k.id === id ? {...k, key, step: "live", why: ""} : {...fresh(), step: "live", id, key}; return true; });
    },
    /** What opens it. To show nobody, only to keep on the dongle. */
    keys: () => ({id: k.id, key: k.key}),
    /** The recovery link is saved elsewhere: not kept here any longer. */
    saved() { act(() => { const had = !!k.url; k.url = ""; return had; }); },
    /** What the page shows now. Call it after every change, as often as you like: only what differs goes up.
     * Never with a view that is not read yet: a lap missing from it, outside its holes, is taken out of the link.
     * @param {View} v */
    sync(v) {
      const on = () => k.step === "live" || k.step === "opening";
      if (!busy && !holds()) follow();
      const was = k; if (!on() || !lease()) return;
      if (k !== was) { tell(); if (!on()) return; }
      // A timer's clock starts at 0 with the timer. It is moved to the time of day once for each start, and never again, also when another timer is shown in between.
      const clock = clockOf(v.boot) ?? {boot: v.boot, base: Math.round(now() - v.now)}; if (!k.clocks.includes(clock)) k.clocks = [...k.clocks.slice(1 - CLOCKS), clock];
      heard = {boot: v.boot, timer: v.now, at: tick(), on: now(), age: v.age ?? 0};
      const t = (/** @type {number} */ ms) => Math.round(ms + clock.base), here = new Set(), who = new Set(v.pilots.map(p => p.k));
      // A history has a session for each date flown on: a timer may be left on overnight, and over years its starts get the same number again.
      const sOf = (/** @type {Lap} */ l) => { if (kind === "links") return v.s; const d = new Date(t(l.at)); return `${v.s}.${d.getFullYear()}-${`${d.getMonth() + 1}`.padStart(2, "0")}-${`${d.getDate()}`.padStart(2, "0")}`; };
      const ours = (/** @type {string} */ s) => kind === "links" ? s === v.s : s.startsWith(`${v.s}.`), days = kind === "links" ? new Set([v.s]) : new Set(v.laps.map(sOf));
      const body = {kind: v.kind, ...(v.track ? {track: v.track} : {}), ...(kind === "links" ? {} : {start: {k: `${v.boot}`, at: clock.base}}), max: v.max, pilots: v.pilots, rounds: v.rounds.slice(-ROUNDS).map(r => ({...r, start: t(r.start), end: r.end == null ? null : t(r.end)}))};
      // Where the page lacks passes it cannot tell a lap that was taken out from one it does not see.
      const sure = (/** @type {[string, string, number, number]} */ l) => !(v.holes || []).some(([from, to]) => l[2] < to && l[3] > from);
      const by = (/** @type {[string, string, number, number]} */ l) => l[1].split(" ")[0];
      let news = false;
      const queue = (/** @type {string} */ s) => { k.sets = [...k.sets.filter((/** @type {any} */ x) => x.s !== s), {s, ...body}]; news = true; }, says = JSON.stringify(body);
      for (const s of days) if (k.says[s] !== says) queue(s);
      k.says = Object.fromEntries([...days].map(s => [s, says]));
      for (const l of v.laps) {
        const s = sOf(l), is = `${l.p} ${l.ms} ${l.r || ""}${l.unsure ? " ?" : ""}`, was = k.known[l.id]; here.add(l.id);
        if (was && was[0] === s && (was[1] === is || !sure([s, is, l.at - l.ms, l.at]))) continue;
        if (was && (kind === "links" ? was[0] !== s || by(was) !== l.p : was[0] === s && by(was) !== l.p)) k.del.push({id: l.id, s: was[0], p: by(was)});   // it was somebody else's, or another session's
        k.known[l.id] = [s, is, l.at - l.ms, l.at]; k.put[l.id] = {id: l.id, s, p: l.p, ms: l.ms, at: t(l.at), r: l.r || "", ...(l.unsure ? {unsure: true} : {})}; k.del = k.del.filter((/** @type {any} */ d) => d.id !== l.id || d.s !== s || d.p !== l.p); news = true; if (kind !== "links") queue(s);
      }
      for (const id in k.known) if (!ours(k.known[id][0])) { if (kind !== "links" && !k.put[id]) delete k.known[id]; }   // years of laps are not kept here
        else if (!here.has(id) && who.has(by(k.known[id])) && sure(k.known[id])) { k.del.push({id, s: k.known[id][0], p: by(k.known[id])}); delete k.known[id]; delete k.put[id]; news = true; }
      if (!news) return;
      keep(); tell();
      if (!busy && !tries) plan(Math.max(0, sentAt + gap - tick()));   // after a failure the next try is already planned
    },
    /** Friends keep the result, nothing more goes up. Waits for coverage like a lap does. */
    end() { const {id} = k; if (k.step === "opening") return this.forget(); act(() => k.id === id && (k.step === "live" ? (k.step = "ending", k.hold = 0, true) : k.step === "ending")); },
    /** Deletes a link and everything in it from the server: this one, or an earlier one. @param {string} [id] */
    erase(id = k.id) {
      if (!id) return this.forget();
      act(() => { if (k.id === id) k = {...fresh([...k.old, {id, key: k.key, gone: k.gone, base: k.base}]), step: "erasing"}; const o = k.old.find((/** @type {any} */ o) => o.id === id); if (o) { o.erase = true; k.hold = 0; } return !!o; });
    },
    /** Back to nothing shared, in this browser only. The key of a link stays among the earlier ones; that of a history does not. */
    forget() { const {id} = k; act(() => { const is = k.id === id && k.step !== "off"; if (is) k = fresh(retired()); return is; }); },
    /** Coverage may be back: try now. */
    retry() { if (!active()) return; soon = true; if (!busy) { tries = Math.min(tries, 1); plan(0); } },
    tell,
  };
}
// From cloud/page/view.js, as it is there.
function shareView() {
  if (!st?.slots || reading || behind) return null;
  // Heard through the gate link the timer may be silent though the base station answers.
  const age = Math.round((direct() ? 0 : st.link?.age ?? 0) + performance.now() - gotAt);
  const b = boot(), first = passes.find(x => x.boot === b)?.ms ?? timerNow(), holes = [[0, first], ...gaps(b)], pilot = p => ({k: p.key, name: p.name, ch: label(p.mhz), c: p.seat});
  if (mode === "practice") {
    const {rows} = practiceView();
    return {s: `p${b}.${sessionFrom()}`, boot: b, now: timerNow(), age, kind: "practice", max: prefs.maxLap, holes, rounds: [], pilots: rows.map(r => pilot(r.p)).sort((x, y) => x.c - y.c),
      laps: rows.flatMap(r => r.at.filter(x => x.lap).map(x => ({id: `${b}.${passId(x)}`, p: r.p.key, ms: x.lap, at: x.ms, unsure: x.unsure})))};
  }
  const S = session(), views = S.rounds.filter(r => Number.isFinite(r.start) && !r.pending && !discarded(r)).map(rd => roundView(rd)), who = new Map(racePilots().map(p => [p.key, p]));
  if (S.rounds[0]?.n > 1) holes.push([0, S.rounds[0].start]);   // the timer keeps the last 32 rounds
  for (const v of views) for (const r of v.rows) who.set(r.p.key, r.p);
  return {s: `r${b}.${S.session ?? 0}`, boot: b, now: timerNow(), age, kind: "race", max: 600000, holes, pilots: [...who.values()].map(pilot),
    rounds: views.map(({rd, rows}) => ({k: `${rd.n}`, n: rd.n, final: !!rd.final, by: rd.end_by, laps: rd.laps, mins: rd.mins, heat: lineupOf(rd)?.l || "", start: rd.start, end: rd.end_ms ?? null, who: rows.map(r => r.p.key)})),
    laps: views.flatMap(({rd, rows}) => rows.flatMap(r => r.lapAt.map(l => ({id: `${b}.${rd.n}.${r.p.seat}:${l.at}`, p: r.p.key, ms: l.ms, at: l.at, r: `${rd.n}`, unsure: l.unsure}))))};
}

let shared = {step: "off", old: []}, shareSure = "", shareSaid = "";   // shared: as makeShare tells it; shareSure: what is pressed once more to delete, "erase" or "old"
let share = null, shareBase = "", linkPasted = false;   // shareBase: the address that share was made with; linkPasted: here, just now
// Made when there is an address, or none any more but a link that is still kept. For another address the page loads again, once nobody flies by it.
function meetLink() {
  const base = linkAt(prefs.link)?.base ?? "";
  if (share) { if (base !== shareBase && !racing() && (linkPasted || document.hidden || $("shcard").hidden && !flownJust())) location.reload(); return; }
  if (!base && !keepRead("c5share")) return;
  shareBase = base; share = makeShare({base, read: k => keepRead(k), write: (k, text) => keepWrite(k, text), say: shareTold}); share.tell();
}
function shareTold(s) {
  const was = shared.step; shared = s;
  shareAlone(() => { if (["live", "ending"].includes(was) && (s.step === "stopped" || s.step === "ended" && s.why)) toast("The live link has ended", {ms: 6000}); drawShare(); drawLink(); });
}
function shareAlone(f) {   // a fault here ends neither the page's polling nor the sending; the same one is logged once
  try { f(); shareSaid = ""; } catch (e) { if (shareSaid !== `${e}`) console.error(shareSaid = `${e}`, e); }
}
function tendShare() {
  shareAlone(meetLink);
  if (share) shareAlone(() => { if (["opening", "live"].includes(shared.step)) { const v = shareView(); if (v) share.sync(v); } if (!$("shcard").hidden) drawShare(); }); else shareAlone(drawShare);
}
const SHARE_ICON = icon(`<path d="M12 15V3.500M8 7.500l4-4 4 4M7 11H6a1.500 1.500 0 0 0-1.500 1.500v6.500A1.500 1.500 0 0 0 6 20.500h12a1.500 1.500 0 0 0 1.500-1.500v-6.500A1.500 1.500 0 0 0 18 11h-1"/>`);
const BIN = icon(`<path d="M4.500 7h15M9.500 7V4.500h5V7M6.500 7l.8 12.500h9.400L17.500 7M10.200 10.500v5.500M13.800 10.500v5.500"/>`, 20, 1.6);
const notOpened = () => shared.step === "stopped" && ["code", "today", "links", "closed"].includes(shared.why);   // there is no link that has stopped
const lapsSay = n => `${n} lap${n === 1 ? "" : "s"}`;
function shareSays() {   // in a word, and a line about it
  const s = shared, n = s.left;
  if (s.waiting) return [{busy: "The server is busy", today: "The server takes more tomorrow"}[s.why] ?? "Waiting for coverage", n ? `${lapsSay(n)} wait${n === 1 ? "s" : ""} here.` : "New laps wait here.", "warn"];
  switch (s.step) {
  case "opening": return ["Opening", ""];
  case "live": return ["Live", `${s.watching} watching`, "live"];
  case "ending": return ["Ending", ""];
  case "erasing": return ["Deleting", ""];
  case "stopped": if (notOpened()) return [...{code: ["Wrong code", "Type it again."], today: ["No more links today", "Try again tomorrow."], links: ["Too many links are live", "Try again when one has ended."], closed: ["Closed for now", "The server opens no new links."]}[s.why], "warn"];
    return ["The link has stopped", n ? `${lapsSay(n)} did not get there.` : shareBase ? "Share again for a new one." : "", "warn"];
  case "ended": return ["Ended", `${{time: "Twelve hours are over. ", full: "The link is full. ", room: "The server takes no more today. "}[s.why] ?? ""}${s.lost ? `${lapsSay(s.lost)} did not get there. ` : ""}Friends can read it for 7 days.`, s.why || s.lost ? "warn" : ""];
  }
  return ["Share your laps", "Friends follow live, and see everyone on the timer by name."];
}
function drawShare() {
  const s = shared, [word, line, cls = ""] = shareSays(), on = ["opening", "live", "ending", "erasing"].includes(s.step), b = $("shr"), n = s.waiting ? s.left : s.step === "live" ? s.watching : 0, dead = s.step === "stopped" && !notOpened(),
    bare = !shareBase && s.step === "off" && !s.old.length;   // bare: nothing here but pack reports, which need no server
  b.hidden = bare && !lastPacks().length; if (b.hidden) return openShare(false);
  morph(b, `${SHARE_ICON}${on || dead ? `<i class="${s.waiting || dead ? "warn" : ""}">${n > 99 ? "99+" : n || ""}</i>` : ""}`);
  b.title = bare ? "Pack report" : s.step === "off" ? "Share laps" : `${word}${s.step === "live" ? `, ${line}` : ""}`; b.setAttribute("aria-label", b.title);
  const c = $("shcard"); if (c.hidden) return; c.setAttribute("aria-label", bare ? "Pack report" : "Share laps");
  const btn = (act, text, of = "", off = false) => `<button class="btn ${of}" data-share="${act}" ${off ? "disabled" : ""}>${text}</button>`, sure = act => shareSure === act;
  const bin = s.url && s.step !== "erasing" ? `<button class="btn bin ${sure("erase") ? "sure" : ""}" data-share="erase" aria-label="Delete the link" title="Delete the link">${sure("erase") ? "Delete?" : BIN}</button>` : "";
  const again = s.step === "off" || notOpened() ? "Share" : "Share again", asks = shareBase && !s.code && !on;   // the code, once in each browser
  const acts = s.step === "live" ? btn("copy", "Copy link", "dark") + btn("end", "End") + bin : s.step === "opening" ? btn("cancel", "Cancel") : s.step === "ending" ? btn("copy", "Copy link") + bin
    : s.step === "erasing" ? "" : (shareBase && s.code ? btn("start", again, "dark") : "") + (s.step === "ended" ? btn("copy", "Copy link") : "") + bin;
  const old = s.old.filter(o => !o.erasing), packs = lastPacks();
  morph(c, `${s.qr && ["live", "ending"].includes(s.step) ? `<svg class="shqr" viewBox="-4 -4 ${+s.qr.n + 8} ${+s.qr.n + 8}" role="img" aria-label="Code to scan" shape-rendering="crispEdges"><path d="${qrPath(s.qr)}"/></svg>` : ""}${bare ? "" : `<p role="status"><b class="${cls}">${word}</b>${line}</p>`}${asks ? `<form id="shcode">${phraseBox("inp", "Code", "", 200)}<button class="btn dark">${again}</button><small>${esc(linkAt(prefs.link)?.host ?? "")}</small></form>` : ""}${acts ? `<div class="shacts">${acts}</div>` : ""}
    ${old.length && s.step !== "live" ? `<div class="shold"><span>${old.length} earlier link${old.length > 1 ? "s" : ""}</span>${btn("old", sure("old") ? "Delete?" : "Delete")}</div>` : ""}
    ${packs.length ? `<div class="shpack">Pack report<span>${packs.map(({p, laps, end, unsure}) => `<a target="_blank" rel="noreferrer" title="${esc(p.name)}, ${lapsSay(laps.length)}" aria-label="${esc(p.name)}, ${lapsSay(laps.length)}" href="${PACK_AT}#${esc(packHash(p, laps, end, unsure))}">${chip(p.seat, p.mhz)}<b>${given(p) || UNKNOWN}</b><small>${lapsSay(laps.length)}</small>${CHEV}</a>`).join("")}</span></div>` : ""}`);
}
// Each pilot's last pack: the laps since they last landed, for a page that is told all of it in its address and asks for nothing.
const lastPacks = () => mode !== "practice" || !st?.slots ? [] : practiceView().rows.map(({p, at}) => ({p, pack: at.slice(at.findLastIndex(x => !x.lap) + 1), end: at.at(-1)?.ms})).map(({pack, ...x}) => ({...x, laps: pack.map(l => l.lap), unsure: pack.map(l => l.unsure)})).filter(x => x.laps.length > 2).sort((a, b) => a.p.seat - b.p.seat);
const packHash = (p, laps, end, unsure) => String(new URLSearchParams({n: p.name, h: label(p.mhz), c: p.seat, t: Math.round((Date.now() - timerNow() + end) / 1000).toString(36), l: laps.map((l, i) => Math.round(l).toString(36) + (unsure[i] ? "?" : "")).join(".")}));
function openShare(open) {
  const c = $("shcard"), b = $("shr"); if (open === !c.hidden) return;
  if (!open && c.contains(document.activeElement)) b.focus({preventScroll: true});
  c.hidden = !open; b.setAttribute("aria-expanded", open); shareSure = ""; if (!open) return;
  phraseSeen = false; drawShare(); motion(c, [{opacity: 0, transform: "translateY(-6px) scale(.97)"}, {opacity: 1, transform: "none"}], 220); c.querySelector("input,button,a")?.focus({preventScroll: true});
}
function shareTwice(act, go) {   // what cannot be undone is pressed twice
  if (shareSure === act) { shareSure = ""; return go(); }
  const draw = () => { if (share) drawShare(); drawLink(); }; shareSure = act; draw(); setTimeout(() => { if (shareSure === act) { shareSure = ""; draw(); } }, 4000);
}
const SHARE = {
  start: () => share.start(), end: () => share.end(), cancel: () => share.end(), erase: () => shareTwice("erase", () => share.erase()), old: () => shareTwice("old", () => shared.old.forEach(o => share.erase(o.id))),
  copy() { const ok = copyText(shared.url); $("shcard").querySelector("[data-share=copy]")?.focus({preventScroll: true}); toast(ok ? "Link copied" : shared.url, {ms: ok ? 2200 : 9000}); }};
function shareCoded(text) {   // the code alone, or the whole line with the address
  const at = linkAt(text); if (at && at.base !== shareBase) return toast("That line is for another address. Paste it in Settings.", {ms: 6000});
  phraseSeen = false; share.start(at ? at.code : text.trim());
}
// In Settings: the line to paste, and then which server it is.
const linkSection = () => `<section class="sec xp" id="s-share"><h2>Live link</h2><div class="card" id="linkset"></div></section>`;
let linkSaid = "";   // why the line was not taken
function drawLink() {
  const c = $("linkset"), at = linkAt(prefs.link); if (!c) return;
  morph(c, at ? srow(esc(at.host), (share && shared.code) ? "Share your laps with the button at the top." : "Share asks for the code in this browser.", `<button class="btn ${shareSure === "link" ? "danger" : ""}" data-share="unlink">${shareSure === "link" ? "Remove?" : "Remove"}</button>`)
    : `${srow("Address", "Paste the whole line you were given. The code in it stays in this browser.", "")}<form id="linkform" novalidate>${phraseBox("inp", "https://…", "", 200)}<button class="btn dark">Save</button><p class="note bad pwhy" role="alert">${esc(linkSaid)}</p></form>`);
}
function linkGiven(line) {
  const at = linkAt(line); if (!at) { linkSaid = line.trim() ? `It has to begin with ${LINK_BY}//` : ""; return drawLink(); }
  linkSaid = ""; phraseSeen = false; if (at.code) keepWrite(LINK_CODE, JSON.stringify({base: at.base, code: at.code}));
  prefs.link = at.base; linkPasted = true; savePrefs(); meetLink(); share.tell();
}
SHARE.unlink = () => shareTwice("link", () => { prefs.link = ""; linkPasted = true; savePrefs(); keepWrite(LINK_CODE, null); meetLink(); drawLink(); });
addEventListener("online", () => share?.retry()); shareAlone(meetLink);

