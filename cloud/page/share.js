// The live link, as the timer's page uses it: keeps what the page shows on the server, and says how that goes.
// Laps wait in this browser while there is no coverage, and go up later, once each, in the order they were flown.
// No request here is waited for by anything else on the page. README.md has the contract.

/** @typedef {{id: string, p: string, ms: number, at: number, r?: string}} Lap  `at`: the end of the lap on the timer's clock */
/** @typedef {{s: string, boot: string|number, now: number, kind: "practice"|"race", max: number, pilots: {k: string, name: string, ch: string, c: number}[],
 *   rounds: {k: string, n: number, final: boolean, by: "laps"|"mins", laps: number, mins: number, heat: string, start: number, end: number|null, who: string[]}[], laps: Lap[],
 *   holes?: [number, number][], track?: {k: string, name: string, place: number}|null}} View  `holes`: from when to when the page may lack passes, on the timer's clock */
/** @typedef {{step: "off"|"opening"|"live"|"ending"|"ended"|"erasing"|"stopped", waiting: boolean, since: number, left: number, url: string,
 *   qr: {n: number, rows: string[]}|null, ends: number, watching: number, why: string}} State */

const BATCH = 100, GAP_MS = 1000, LEASE_MS = 15000, TIMEOUT_MS = 10000;
const WAITS = [2, 4, 8, 15, 30];   // s between tries

/** Draws the code from the server: the path of an SVG whose viewBox is `0 0 n n`.
 * @param {{n: number, rows: string[]}} qr */
export const qrPath = ({n, rows}) => rows.map((row, y) => [...BigInt("0x" + row).toString(2).padStart(n, "0")].map((dot, x) => dot === "1" ? `M${x} ${y}h1v1h-1z` : "").join("")).join("");

/** `kind`: a live link, or the pilot's history. `gap`: a batch at most this often (ms). `beat`: how often the server hears from a page with nothing new, 0 for never.
 * @param {{base: string, kind?: "links"|"history", gap?: number, beat?: number, read: (key: string) => string|null, write: (key: string, text: string|null) => void, say: (s: State) => void,
 *   ask?: typeof fetch, now?: () => number, later?: (fn: () => void, ms: number) => unknown}} o */
export function makeShare({base, kind = "links", gap = GAP_MS, beat = 60000, read, write, say, ask = (...a) => fetch(...a), now = Date.now, later = setTimeout}) {
  const KEY = kind === "links" ? "c5share" : "c5history", TAB = Math.random().toString(36).slice(2), LEASE = `${KEY}-tab`;
  // Kept in the browser: the link and its key, what the server has been told or is about to be (known: lap id -> [session, what it says, its start and end on the timer's clock]),
  // what still has to go up (put, del, sets), and the batch on its way (out), which stays the same until it is answered.
  const fresh = () => ({step: /** @type {State["step"]} */ ("off"), id: "", key: "", url: "", qr: /** @type {State["qr"]} */ (null), ends: 0, n: 0, why: "",
    clock: {boot: /** @type {string|number} */ (""), base: 0}, known: /** @type {Record<string, [string, string, number, number]>} */ ({}), put: /** @type {Record<string, any>} */ ({}),
    del: /** @type {string[]} */ ([]), sets: /** @type {any[]} */ ([]), told: "", out: /** @type {any} */ (null)});
  let k = load(), busy = false, tries = 0, since = 0, sentAt = -Infinity, watching = 0, timer = 0, heard = /** @type {{timer: number, at: number}|null} */ (null), mine = false;

  function load() { try { return {...fresh(), ...JSON.parse(read(KEY) || "{}")}; } catch { return fresh(); } }
  const keep = () => write(KEY, k.step === "off" ? null : JSON.stringify(k));
  const left = () => Object.keys(k.put).length + (k.out?.put.length || 0);
  const tell = () => say({step: k.step, waiting: tries > 0, since, left: left(), url: k.url, qr: k.qr, ends: k.ends, watching, why: k.why});
  const active = () => ["opening", "live", "ending", "erasing"].includes(k.step);

  // One tab of a browser sends. The others only look, and take over when it is gone or put to sleep.
  function lease() {
    let l; try { l = JSON.parse(read(LEASE) || "null"); } catch { l = null; }
    if (l && l.tab !== TAB && Math.abs(now() - l.at) < LEASE_MS) { mine = false; return false; }
    if (!mine) k = load();
    mine = true; write(LEASE, JSON.stringify({tab: TAB, at: now()})); return true;
  }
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

  function nextBatch() {
    const put = Object.values(k.put).sort((a, b) => a.at - b.at).slice(0, BATCH), del = k.del.slice(0, BATCH), more = Object.keys(k.put).length > put.length || k.del.length > del.length || k.sets.length > 1;
    for (const l of put) delete k.put[l.id];
    k.del = k.del.slice(BATCH);
    k.out = {n: k.n + 1, tag: Math.random().toString(36).slice(2, 12), set: k.sets.shift(), put, del, end: k.step === "ending" && !more};
    keep();
  }

  async function pump() {
    if (busy || !active()) return;
    if (!lease()) { k = load(); tell(); return plan(LEASE_MS); }
    busy = true;
    const me = k; let wait = 5000;   // renews the lease, and sees when a beat is due
    try {
      if (k.step === "erasing") {
        const {status, data} = await post(`/${k.id}/erase`, {key: k.key});
        if (k !== me) return;
        if (status === 200 || status === 404) k = fresh(); else stop(data.error);
      } else if (k.step === "opening") {
        const {status, data} = await post("", {});
        if (k !== me) return;   // called off meanwhile: the empty link ends by itself
        if (status === 201) { Object.assign(k, {step: "live", id: data.id, key: data.key, url: data.url, qr: data.qr, ends: data.ends}); wait = 0; }
        else stop(data.error);
      } else {
        if (!k.out && (k.sets.length || k.del.length || Object.keys(k.put).length || k.step === "ending" || beat && now() - sentAt >= beat)) nextBatch();
        if (k.out) {
          const {n, tag, set, put, del, end} = k.out;
          const {status, data} = await post(`/${k.id}`, {key: k.key, n, tag, now: Math.round(heard && k.clock.base ? k.clock.base + heard.timer + now() - heard.at : now()), set, put, del, end});
          if (k !== me) return;
          if (status === 200) { k.n = n; k.out = null; k.ends = data.ends; watching = data.watching; sentAt = now(); if (end && k.step === "ending") k.step = "ended"; wait = Object.keys(k.put).length >= BATCH ? GAP_MS : gap; }
          else if (status === 409) { k.n = data.n; k.out.n = data.n + 1; wait = 0; }   // another tab has sent meanwhile; a lap that goes up again only takes its own place
          else if (status === 410) k.step = "ended";
          else stop(data.error);
        }
      }
      tries = 0; since = 0; if (k.step !== "stopped") k.why = "";
    } catch (e) {
      if (k !== me) return;
      if (!tries) console.warn("Live link:", e);
      since ||= now(); k.why = /** @type {any} */ (e).why || "";
      wait = Math.max(WAITS[Math.min(tries++, WAITS.length - 1)] * 1000, /** @type {any} */ (e).wait * 1000 || 0);
    } finally { busy = false; if (k !== me && active()) plan(0); }
    keep(); tell();
    if (active()) plan(wait);
  }
  /** @param {string} why */
  function stop(why) { console.error("Live link stopped:", why); k.step = "stopped"; k.why = why; }

  if (active()) plan(0);
  return {
    /** A new link. What was shared before stays as it is on the server. */
    start() { if (active()) return; k = {...fresh(), step: "opening"}; tries = 0; keep(); tell(); plan(0); },
    /** A history that exists: the dongle has its id and key. @param {string} id @param {string} key */
    use(id, key) { if (k.id === id && k.key === key && k.step === "live") return; k = k.id === id ? {...k, key, step: "live", why: ""} : {...fresh(), step: "live", id, key}; tries = 0; keep(); tell(); plan(0); },
    /** What opens it. To show nobody, only to keep on the dongle. */
    keys: () => ({id: k.id, key: k.key}),
    /** The recovery link is saved elsewhere: not kept here any longer. */
    saved() { k.url = ""; keep(); tell(); },
    /** What the page shows now. Call it after every change, as often as you like: only what differs goes up.
     * Never with a view that is not read yet: a lap missing from it, outside its holes, is taken out of the link.
     * @param {View} v */
    sync(v) {
      if (k.step !== "live" && k.step !== "opening" || !lease()) return;
      // The timer's clock starts at 0 with the timer. It is moved to the time of day once for each start, and never again.
      if (k.clock.boot !== v.boot) k.clock = {boot: v.boot, base: Math.round(now() - v.now)};
      heard = {timer: v.now, at: now()};
      const t = (/** @type {number} */ ms) => Math.round(ms + k.clock.base), here = new Set(), s = kind === "links" ? v.s : `${v.s}.${Math.round(k.clock.base / 864e5)}`, who = new Set(v.pilots.map(p => p.k));   // a timer's starts are numbered from few numbers: over years it takes the day too
      const set = {s, kind: v.kind, ...(v.track ? {track: v.track} : {}), max: v.max, pilots: v.pilots, rounds: v.rounds.map(r => ({...r, start: t(r.start), end: r.end == null ? null : t(r.end)}))};
      // Where the page lacks passes it cannot tell a lap that was taken out from one it does not see.
      const sure = (/** @type {[string, string, number, number]} */ l) => !(v.holes || []).some(([from, to]) => l[2] < to && l[3] > from);
      let news = false;
      if (JSON.stringify(set) !== k.told) { k.told = JSON.stringify(set); k.sets = [...k.sets.filter((/** @type {any} */ x) => x.s !== s), set]; news = true; }
      for (const l of v.laps) {
        const is = `${l.p} ${l.ms} ${l.r || ""}`, was = k.known[l.id]; here.add(l.id);
        if (was && was[0] === s && (was[1] === is || !sure([s, is, l.at - l.ms, l.at]))) continue;
        k.known[l.id] = [s, is, l.at - l.ms, l.at]; k.put[l.id] = {id: l.id, s, p: l.p, ms: l.ms, at: t(l.at), r: l.r || ""}; k.del = k.del.filter((/** @type {string} */ id) => id !== l.id); news = true;
      }
      for (const id in k.known) if (k.known[id][0] !== s) { if (kind !== "links" && !k.put[id]) delete k.known[id]; }   // years of laps are not kept here
        else if (!here.has(id) && who.has(k.known[id][1].split(" ")[0]) && sure(k.known[id])) { delete k.known[id]; delete k.put[id]; k.del.push(id); news = true; }
      if (!news) return;
      keep(); tell();
      if (!busy && !tries) plan(Math.max(0, sentAt + gap - now()));   // after a failure the next try is already planned
    },
    /** Friends keep the result, nothing more goes up. Waits for coverage like a lap does. */
    end() { if (k.step === "live") { k.step = "ending"; keep(); tell(); if (!busy) plan(0); } else if (k.step === "opening") this.forget(); },
    /** Deletes the link and everything in it from the server. */
    erase() { if (!k.id) return this.forget(); k.step = "erasing"; keep(); tell(); if (!busy) plan(0); },
    /** Back to nothing shared, on this page only. */
    forget() { k = fresh(); tries = 0; timer++; keep(); tell(); },
    /** Coverage may be back: try now. */
    retry() { if (active() && !busy) { tries = Math.min(tries, 1); plan(0); } },
    tell,
  };
}
