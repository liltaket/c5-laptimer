// The live link, as the timer's page uses it: keeps what the page shows on the server, and says how that goes.
// Laps wait in this browser while there is no coverage, and go up later, once each, in the order they were flown.
// No request here is waited for by anything else on the page. README.md has the contract.

/** @typedef {{id: string, p: string, ms: number, at: number, r?: string}} Lap  `at`: the end of the lap on the timer's clock */
/** @typedef {{s: string, boot: string|number, now: number, kind: "practice"|"race", max: number, pilots: {k: string, name: string, ch: string, c: number}[],
 *   rounds: {k: string, n: number, final: boolean, by: "laps"|"mins", laps: number, mins: number, heat: string, start: number, end: number|null, who: string[]}[], laps: Lap[],
 *   age?: number, holes?: [number, number][], track?: {k: string, name: string, place: number}|null}} View  `holes`: from when to when the page may lack passes, on the timer's clock,
 *   `age`: how long ago the timer said this (ms) */
/** @typedef {{step: "off"|"opening"|"live"|"ending"|"ended"|"erasing"|"stopped", waiting: boolean, since: number, left: number, url: string,
 *   qr: {n: number, rows: string[]}|null, ends: number, watching: number, why: string, old: {id: string, gone: number, erasing: boolean}[]}} State
 *   `old`: earlier links the server still has, and until when */

const BATCH = 100, ROUNDS = 100, GAP_MS = 1000, LEASE_MS = 15000, LOOK_MS = 5000, TIMEOUT_MS = 10000;
const WAITS = [2, 4, 8, 15, 30];   // s between tries

/** Draws the code from the server: the path of an SVG whose viewBox is `0 0 n n`.
 * @param {{n: number, rows: string[]}} qr */
export const qrPath = ({n, rows}) => rows.map((row, y) => [...BigInt("0x" + row).toString(2).padStart(n, "0")].map((dot, x) => dot === "1" ? `M${x} ${y}h1v1h-1z` : "").join("")).join("");

/** `kind`: a live link, or the pilot's history. `gap`: a batch at most this often (ms). `beat`: how often the server hears from a page with nothing new, 0 for never.
 * `now` is the time of day, which somebody may set; what has passed since is measured with `tick`.
 * @param {{base: string, kind?: "links"|"history", gap?: number, beat?: number, read: (key: string) => string|null, write: (key: string, text: string|null) => void, say: (s: State) => void,
 *   ask?: typeof fetch, now?: () => number, tick?: () => number, later?: (fn: () => void, ms: number) => unknown}} o */
export function makeShare({base, kind = "links", gap = GAP_MS, beat = 60000, read, write, say, ask = (...a) => fetch(...a), now = Date.now, tick = () => performance.now(), later = setTimeout}) {
  const KEY = kind === "links" ? "c5share" : "c5history", TAB = Math.random().toString(36).slice(2), LEASE = `${KEY}-tab`;
  // Kept in the browser: the link and its key, what the server has been told or is about to be (known: lap id -> [session, what it says, its start and end on the timer's clock]),
  // what still has to go up (put, del, sets), the batch on its way (out), which stays the same until it is answered, and the keys of earlier links (old).
  const fresh = (/** @type {{id: string, key: string, gone: number, erase?: boolean}[]} */ old = []) => ({step: /** @type {State["step"]} */ ("off"), id: "", key: "", url: "", qr: /** @type {State["qr"]} */ (null), ends: 0, gone: 0, n: 0, why: "",
    clock: {boot: /** @type {string|number} */ (""), base: 0}, known: /** @type {Record<string, [string, string, number, number]>} */ ({}), put: /** @type {Record<string, any>} */ ({}),
    del: /** @type {{id: string, s: string, p: string}[]} */ ([]), sets: /** @type {any[]} */ ([]), told: "", out: /** @type {any} */ (null), old});
  let k = load(), busy = false, soon = false, tries = 0, since = 0, sentAt = -Infinity, watching = 0, timer = 0, heard = /** @type {{timer: number, at: number, on: number, age: number}|null} */ (null);
  let wish = /** @type {(() => boolean)|null} */ (null);   // what the pilot asked for in this tab; it answers true while it is not done

  function load() { try { const x = {...fresh(), ...JSON.parse(read(KEY) || "{}")}; x.old = x.old.filter((/** @type {any} */ o) => o.gone > now()); return x; } catch { return fresh(); } }
  const keep = () => { if (holds()) write(KEY, k.step === "off" && !k.old.length ? null : JSON.stringify(k)); };
  const left = () => Object.keys(k.put).length + (k.out?.put.length || 0);
  const tell = () => say({step: k.step, waiting: tries > 0, since, left: left(), url: k.url, qr: k.qr, ends: k.ends, watching, why: k.why, old: k.old.map((/** @type {any} */ o) => ({id: o.id, gone: o.gone, erasing: !!o.erase}))});
  const active = () => ["opening", "live", "ending", "erasing"].includes(k.step) || k.old.some((/** @type {any} */ o) => o.erase);
  /** The keys of earlier links, with this one's: the pilot can delete it as long as the server has it. */
  const retired = () => kind === "links" && k.id ? [...k.old, {id: k.id, key: k.key, gone: k.gone}] : k.old;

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
  /** Another tab sends now. */
  function look() { k = load(); tries = 0; since = 0; tell(); plan(LOOK_MS); }
  /** The pilot does something here. It is done again, should a tab that has not noticed yet write over it. @param {() => boolean} f */
  function act(f) { wish = f; tries = 0; soon = true; lease(); keep(); tell(); plan(active() ? 0 : 1000); }
  /** @param {number} ms */
  function plan(ms) { const t = ++timer; later(() => { if (t === timer) pump(); }, ms); }

  /** @param {string} path @param {object} body */
  async function post(path, body) {
    // Plain text makes it a simple request: no second one before it to ask whether it may be sent.
    const r = await ask(`${base}/api/${kind}${path}`, {method: "POST", body: JSON.stringify({v: 1, ...body}), headers: {"Content-Type": "text/plain"}, signal: AbortSignal.timeout(TIMEOUT_MS)});
    const data = await r.json().catch(() => null);   // a network's own login page, say: no answer from the server
    if (!data || r.status >= 500 || r.status === 429) throw Object.assign(new Error(`HTTP ${r.status}`), {why: data ? "busy" : "", wait: Number(r.headers.get("Retry-After")) || 0});
    return {status: r.status, data};
  }

  const tag = () => Math.random().toString(36).slice(2, 12);
  function nextBatch() {
    const put = Object.values(k.put).sort((a, b) => a.at - b.at).slice(0, BATCH), del = k.del.slice(0, BATCH), more = Object.keys(k.put).length > put.length || k.del.length > del.length || k.sets.length > 1;
    for (const l of put) delete k.put[l.id];
    k.del = k.del.slice(BATCH);
    // A history gets the pilots' names each time: one who was deleted there may have flown since.
    k.out = {n: k.n + 1, tag: tag(), set: k.sets.shift() ?? (kind === "links" || !k.told ? undefined : JSON.parse(k.told)), put, del, end: k.step === "ending" && !more};
    keep();
  }

  async function pump() {
    if (busy || !active() && !wish) return;
    if (!lease()) return look();
    if (!active()) { keep(); tell(); return; }
    busy = true; soon = false;
    const me = k, sends = k.step === "live" || k.step === "ending"; let wait = LOOK_MS;   // renews the lease, and sees when a beat is due
    const old = sends && tries % 2 ? undefined : k.old.find((/** @type {any} */ o) => o.erase);   // after a failure every second try goes to the laps
    try {
      if (old) {
        const {status, data} = await post(`/${old.id}/erase`, {key: old.key});
        if (!holds()) return;
        if (status === 200 || status === 404) k.old = k.old.filter((/** @type {any} */ o) => o.id !== old.id);
        else { wish = null; for (const o of k.old) if (o.id === old.id) delete o.erase; if (k.step === "erasing") stop(data.error); else console.error("Not deleted:", data.error); }
        if (k.step === "erasing" && !k.old.some((/** @type {any} */ o) => o.erase)) k = fresh(k.old);
        wait = 0;
      } else if (k.step === "opening") {
        const {status, data} = await post("", {});
        if (k !== me || !holds()) return;   // called off meanwhile: the empty link ends by itself
        if (status === 201) { Object.assign(k, {step: "live", id: data.id, key: data.key, url: data.url, qr: data.qr, ends: data.ends, gone: data.gone}); wait = 0; }
        else stop(data.error);
      } else if (sends) {
        if (!k.out && (k.sets.length || k.del.length || Object.keys(k.put).length || k.step === "ending" || beat && tick() - sentAt >= beat)) nextBatch();
        if (k.out) {
          const {n, tag: t, set, put, del, end} = k.out;   // `tick` may stand still while the computer sleeps: an age is what the clock that says most says
          const {status, data} = await post(`/${k.id}`, {key: k.key, n, tag: t, now: Math.round(heard && k.clock.base ? k.clock.base + heard.timer + tick() - heard.at : now()), ...(heard ? {age: Math.round(heard.age + Math.max(tick() - heard.at, now() - heard.on))} : {}), set, put, del, end});
          if (k !== me || !holds()) return;   // deleted meanwhile, or another tab goes on: this answer changes nothing
          if (status === 200) { k.n = n; k.out = null; k.ends = data.ends; watching = data.watching; sentAt = tick(); if (end && k.step === "ending") k.step = "ended"; wait = Object.keys(k.put).length >= BATCH ? GAP_MS : gap; }
          else if (status === 409) { k.n = data.n; k.out.n = data.n + 1; wait = 0; }   // another tab has sent meanwhile; a lap that goes up again only takes its own place
          else if (status === 410) k.step = "ended";
          else if (status === 413 && k.step === "ending" && (set || put.length || del.length)) {   // no room for the last laps; it still has to end
            console.error("No room for the last laps"); Object.assign(k, {put: {}, del: [], sets: [], out: {n, tag: tag(), set: null, put: [], del: [], end: true}}); wait = 0;
          } else stop(data.error);
        }
      }
      tries = 0; since = 0; if (k.step !== "stopped") k.why = "";
    } catch (e) {
      if (k === me && holds()) {
        if (!tries) console.warn("Live link:", e);
        since ||= now(); k.why = /** @type {any} */ (e).why || "";
        wait = Math.max(WAITS[Math.min(tries++, WAITS.length - 1)] * 1000, /** @type {any} */ (e).wait * 1000 || 0);
      }
    } finally {
      busy = false;
      if (!holds() && !wish) look(); else { keep(); tell(); if (active() || wish) plan(soon || k !== me ? 0 : wait); }
    }
  }
  /** @param {string} why */
  function stop(why) { console.error("Live link stopped:", why); k.step = "stopped"; k.why = why; wish = null; }

  if (active()) plan(0);
  return {
    /** A new link, unless one is live. The one before stays as it is on the server, and its key here for as long. */
    start() { act(() => { if (!["opening", "live", "ending"].includes(k.step)) k = {...fresh(retired()), step: "opening"}; return false; }); },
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
      if (!on() || !lease() || !on()) return;
      // The timer's clock starts at 0 with the timer. It is moved to the time of day once for each start, and never again.
      if (k.clock.boot !== v.boot) k.clock = {boot: v.boot, base: Math.round(now() - v.now)};
      heard = {timer: v.now, at: tick(), on: now(), age: v.age ?? 0};
      const t = (/** @type {number} */ ms) => Math.round(ms + k.clock.base), here = new Set(), s = kind === "links" ? v.s : `${v.s}.${Math.round(k.clock.base / 864e5)}`, who = new Set(v.pilots.map(p => p.k));   // a timer's starts are numbered from few numbers: over years it takes the day too
      const set = {s, kind: v.kind, ...(v.track ? {track: v.track} : {}), max: v.max, pilots: v.pilots, rounds: v.rounds.slice(-ROUNDS).map(r => ({...r, start: t(r.start), end: r.end == null ? null : t(r.end)}))};
      // Where the page lacks passes it cannot tell a lap that was taken out from one it does not see.
      const sure = (/** @type {[string, string, number, number]} */ l) => !(v.holes || []).some(([from, to]) => l[2] < to && l[3] > from);
      const by = (/** @type {[string, string, number, number]} */ l) => l[1].split(" ")[0];
      let news = false;
      if (JSON.stringify(set) !== k.told) { k.told = JSON.stringify(set); k.sets = [...k.sets.filter((/** @type {any} */ x) => x.s !== s), set]; news = true; }
      for (const l of v.laps) {
        const is = `${l.p} ${l.ms} ${l.r || ""}`, was = k.known[l.id]; here.add(l.id);
        if (was && was[0] === s && (was[1] === is || !sure([s, is, l.at - l.ms, l.at]))) continue;
        if (was && (kind === "links" ? was[0] !== s || by(was) !== l.p : was[0] === s && by(was) !== l.p)) k.del.push({id: l.id, s: was[0], p: by(was)});   // it was somebody else's, or another session's
        k.known[l.id] = [s, is, l.at - l.ms, l.at]; k.put[l.id] = {id: l.id, s, p: l.p, ms: l.ms, at: t(l.at), r: l.r || ""}; k.del = k.del.filter((/** @type {any} */ d) => d.id !== l.id || d.s !== s || d.p !== l.p); news = true;
      }
      for (const id in k.known) if (k.known[id][0] !== s) { if (kind !== "links" && !k.put[id]) delete k.known[id]; }   // years of laps are not kept here
        else if (!here.has(id) && who.has(by(k.known[id])) && sure(k.known[id])) { k.del.push({id, s, p: by(k.known[id])}); delete k.known[id]; delete k.put[id]; news = true; }
      if (!news) return;
      keep(); tell();
      if (!busy && !tries) plan(Math.max(0, sentAt + gap - tick()));   // after a failure the next try is already planned
    },
    /** Friends keep the result, nothing more goes up. Waits for coverage like a lap does. */
    end() { const {id} = k; if (k.step === "opening") return this.forget(); act(() => k.id === id && (k.step === "live" ? (k.step = "ending", true) : k.step === "ending")); },
    /** Deletes a link and everything in it from the server: this one, or an earlier one. @param {string} [id] */
    erase(id = k.id) {
      if (!id) return this.forget();
      act(() => { if (k.id === id) k = {...fresh([...k.old, {id, key: k.key, gone: k.gone}]), step: "erasing"}; const o = k.old.find((/** @type {any} */ o) => o.id === id); if (o) o.erase = true; return !!o; });
    },
    /** Back to nothing shared, in this browser only. The key of a link stays among the earlier ones; that of a history does not. */
    forget() { const {id} = k; act(() => { const is = k.id === id && k.step !== "off"; if (is) k = fresh(retired()); return is; }); },
    /** Coverage may be back: try now. */
    retry() { if (!active()) return; soon = true; if (!busy) { tries = Math.min(tries, 1); plan(0); } },
    tell,
  };
}
