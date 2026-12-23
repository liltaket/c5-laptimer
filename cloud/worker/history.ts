import { type From, Kept } from "./kept";
import { Full, Laps } from "./laps";
import { DEBT, DELETED, DONGLES_MAX, DORMANT, FEW, FEW_LAPS, HISTORY_LAPS, HISTORY_SESSIONS, RECOVERIES_MAX, ROWS_OPEN, SAME_START, TRACKS_MAX, UNUSED } from "./limits";
import type { Change, Kind, Lap, Note, Past } from "./wire";

interface Key { h: string; kind: Kind; for?: string }   // SHA-256 as hex; `for`: the key it takes the place of when first used
interface Head { opened: number; used: number; n: number; tag: string; laps: number; sessions: number; keys: Key[]; left: number;
  clean: number | null }   // when the oldest deletion need not be known any longer

export type Fail = { ok: false; status: number; why: string; n?: number };
const no = (status: number, why: string, n?: number): Fail => ({ ok: false, status, why, ...(n === undefined ? {} : { n }) });

const digest = async (key: string) => new Uint8Array(await crypto.subtle.digest("SHA-256", new TextEncoder().encode(key))).toHex();
const same = (a: string, b: string) => crypto.subtle.timingSafeEqual(new TextEncoder().encode(a), new TextEncoder().encode(b));
export const secret = () => crypto.getRandomValues(new Uint8Array(32)).toBase64({ alphabet: "base64url", omitPadding: true });

/** What stands for a deleted pilot, in all sessions or in one, without keeping the name (FNV-1a). */
const code = (name: string) => { let h = 0xcbf29ce484222325n; for (const c of new TextEncoder().encode(name.toLowerCase())) h = BigInt.asUintN(64, (h ^ BigInt(c)) * 0x100000001b3n); return h.toString(36); };
const pilot = (name: string) => `p ${code(name)}`, pilotIn = (s: string, name: string) => `s ${s} ${code(name)}`;
/** A pass over the gate, whichever session shows it. */
const pass = (name: string, l: Lap) => `${name.toLowerCase()} ${l.at}`;
/** The names in a session, by the pilot's key. */
const names = (who: string | undefined) => new Map(Object.entries(JSON.parse(who ?? "{}") as Record<string, string>));
type Session = { track: string; place: number; who: string };

/** One pilot's history, or that of all who share a dongle. */
export class History extends Kept<Head> {
  private readonly laps = new Laps(this.run);

  async open(key: string, recovery: string) {
    const keys: Key[] = [{ h: await digest(key), kind: "dongle" }, { h: await digest(recovery), kind: "recovery" }], now = Date.now();
    if (this.head()) throw new Error("this history exists already");
    this.laps.make();
    this.run(`CREATE TABLE track (k TEXT PRIMARY KEY, name TEXT NOT NULL) WITHOUT ROWID`);
    this.run(`CREATE TABLE session (s TEXT PRIMARY KEY, track TEXT NOT NULL, place INTEGER NOT NULL, who TEXT NOT NULL) WITHOUT ROWID`);
    this.run(`CREATE TABLE deleted (k TEXT PRIMARY KEY, at INTEGER NOT NULL) WITHOUT ROWID`);
    this.run(`CREATE TABLE start (k TEXT NOT NULL, at INTEGER NOT NULL, PRIMARY KEY (k, at)) WITHOUT ROWID`);
    this.keep({ opened: now, used: now, n: 0, tag: "", laps: 0, sessions: 0, keys, left: ROWS_OPEN, clean: null });
    await this.wake();
  }

  /** The head and the key it was asked with. A key made to replace another does so now that it is known to have arrived.
   * Without `from` it costs nothing. `debt`: how many rows more than paid for it may have used. */
  private async enter(key: string, from?: From, debt = 0): Promise<{ h: Head; me: Key } | Fail> {
    const hash = await digest(key); await this.aged(); const h = this.head();
    if (!h) return no(404, "gone");
    const me = h.keys.find(k => same(k.h, hash));
    if (!me) return no(403, "key");
    if (from && h.left <= -debt) return await this.buy(from) ? this.enter(key, from, debt) : no(503, "full today");
    if (me.for !== undefined) { h.keys = h.keys.filter(k => k.h !== me.for); delete me.for; this.keep(h); }
    return { h, me };
  }
  /** Does it whole or not at all, and keeps the head. */
  private whole(h: Head, f: () => void): Fail | null {
    try { this.ctx.storage.transactionSync(() => { f(); h.used = Date.now(); this.keep(h); }); return null; }
    catch (e) { if (!(e instanceof Full)) throw e; this.settle(); return no(413, "full"); }
  }
  /** Until when laps of this are refused: it was deleted then. */
  private deleted(from: string, to = from) { return this.run<{ at: number | null }>(`SELECT max(at) AS at FROM deleted WHERE k BETWEEN ? AND ?`, from, to)[0]?.at ?? -Infinity; }
  /** When this start of the timer was. Every computer that has the timer's page works it out by itself, and none like another: the first
   * one told counts, so that a pass is at the same moment whoever tells of it. */
  private started(k: string, at: number): number {
    const known = this.run<{ at: number }>(`SELECT at FROM start WHERE k = ? AND at BETWEEN ? AND ? ORDER BY abs(at - ?) LIMIT 1`, k, at - SAME_START, at + SAME_START, at)[0]; if (known) return known.at;
    this.run(`DELETE FROM start WHERE at < ?`, Date.now() - DELETED); this.run(`INSERT INTO start (k, at) VALUES (?, ?)`, k, at);
    if (this.run(`SELECT k FROM start`).length > HISTORY_SESSIONS) throw new Full();
    return at;
  }
  /** Keeps a session as long as it has laps, and of its pilots' names only those with laps in it. */
  private session(h: Head, s: string, was: Session | undefined, now: { track: string; place: number; who: Map<string, string> }) {
    const there = this.laps.who(s);
    if (!there.size) { if (was) { this.run(`DELETE FROM session WHERE s = ?`, s); h.sessions--; } return; }
    if (!was && ++h.sessions > HISTORY_SESSIONS) throw new Full();
    const who = JSON.stringify(Object.fromEntries([...now.who].filter(([k]) => there.has(k))));
    if (!was || was.who !== who || was.track !== now.track || was.place !== now.place) this.run(`INSERT OR REPLACE INTO session (s, track, place, who) VALUES (?, ?, ?, ?)`, s, now.track, now.place, who);
  }

  /** Takes one batch, once, as a live link does. */
  async push(b: Note, from: From): Promise<{ ok: true; n: number } | Fail> {
    const in_ = await this.enter(b.key, from); if ("ok" in in_) return in_;
    const { h } = in_;
    if (b.n === h.n && b.tag === h.tag) return { ok: true, n: h.n };
    if (b.n !== h.n + 1) return no(409, "order", h.n);
    const slow = Date.now() - b.now;   // how far behind the computer's clock is, which the laps are on
    const failed = this.whole(h, () => {
      const move = b.start && b.put.length ? this.started(b.start.k, b.start.at + slow) - b.start.at : 0, flown = (l: Lap) => b.start ? l.at : l.at + slow;
      const had = new Map<string, Session | undefined>();
      const get = (s: string) => { if (!had.has(s)) had.set(s, this.run<Session>(`SELECT track, place, who FROM session WHERE s = ?`, s)[0]); return had.get(s); };
      const who = (s: string) => new Map([...names(get(s)?.who), ...(b.set?.s === s ? b.set.pilots.map(p => [p.k, p.name] as const) : [])]);
      // Another computer may still have laps that were deleted here, and sends them as new. Those of a pilot without a name may be such too.
      const since = new Map<string, number>(), until = (s: string, p: string) => {
        const k = `${s} ${p}`; let at = since.get(k);
        if (at === undefined) { const name = who(s).get(p); since.set(k, at = name === undefined ? Math.max(this.deleted(`s ${s} `, `s ${s} ~`), this.deleted("p ", "p ~")) : Math.max(this.deleted(pilotIn(s, name)), this.deleted(pilot(name)))); }
        return at;
      };
      const there = new Map<string, Set<string>>(), kept = (l: Lap) => { let ids = there.get(l.s); if (!ids) there.set(l.s, ids = new Set(this.laps.each(l.s).flatMap(x => x.laps.map(y => `${y.p} ${y.id}`)))); return ids.has(`${l.p} ${l.id}`); };
      const put = b.put.map(l => ({ ...l, at: l.at + move, r: "" })).filter(l => flown(l) > until(l.s, l.p) || kept(l));
      h.laps += this.laps.change(b.del, put);
      if (h.laps > HISTORY_LAPS) throw new Full();
      for (const s of new Set([...put, ...b.del, ...(b.set ? [b.set] : [])].map(x => x.s))) {
        // A track given to a day afterwards is not lost because the timer's page still says none.
        const was = get(s), [track, place] = b.set?.s === s && b.track ? [b.track.k, b.track.place] : [was?.track ?? "", was?.place ?? 1];
        this.session(h, s, was, { track, place, who: who(s) });
      }
      if (b.track && !this.run(`SELECT 1 FROM track WHERE k = ?`, b.track.k).length) this.track(b.track.k, b.track.name);   // a name changed on the history's page stays as it is there
      h.n = b.n; h.tag = b.tag;
    }); if (failed) return failed;
    if (b.del.length && h.laps < FEW_LAPS) await this.wake();   // it ends sooner now
    return { ok: true, n: h.n };
  }
  private track(k: string, name: string) {
    this.run(`INSERT OR REPLACE INTO track (k, name) VALUES (?, ?)`, k, name);
    if (this.run(`SELECT k FROM track`).length > TRACKS_MAX) throw new Full();
  }

  async look(key: string, from: From): Promise<{ ok: true; past: Past } | Fail> {
    const in_ = await this.enter(key, from); if ("ok" in in_) return in_;
    const flown = new Map<string, { p: string; laps: Lap[] }[]>();
    for (const x of this.laps.each()) { const l = flown.get(x.s) ?? []; l.push(x); flown.set(x.s, l); }
    // A pass may be in several sessions: a round's laps are also in the practice around it, and two computers may have begun a new
    // one at different times. It counts once: where there is a track, and in the round ("r…") before the practice ("p…").
    const seen = new Set<string>();
    const sessions = this.run<{ s: string } & Session>(`SELECT s, track, place, who FROM session ORDER BY track = '', s DESC`).map(x => {
      const who = names(x.who);
      return { s: x.s, track: x.track, place: x.place, pilots: (flown.get(x.s) ?? []).flatMap(({ p, laps }) => {
        const name = who.get(p) ?? "", runs: { at: number; laps: number[] }[] = []; let end = 0;
        for (const l of laps) { const k = pass(name, l); if (seen.has(k)) continue; seen.add(k); if (!runs.length || Math.abs(l.at - l.ms - end) >= 50) runs.push({ at: l.at, laps: [] }); runs.at(-1)!.laps.push(l.ms); end = l.at; }
        return runs.length ? [{ name, runs }] : [];
      }) };
    }).filter(x => x.pilots.length).sort((a, b) => b.pilots[0]!.runs[0]!.at - a.pilots[0]!.runs[0]!.at);
    const tracks = this.run<{ k: string; name: string }>(`SELECT k, name FROM track ORDER BY name`).map(t => ({ ...t, place: 1 }));
    in_.h.used = Date.now(); this.keep(in_.h);
    return { ok: true, past: { you: in_.me.kind, tracks, sessions } };
  }

  /** What the pilot changes on the history's page. */
  async change(key: string, c: Change, from: From): Promise<{ ok: true } | Fail> {
    const in_ = await this.enter(key, from, c.drop.length || c.forget !== null ? DEBT : 0); if ("ok" in in_) return in_;
    const { h } = in_, failed = this.whole(h, () => {
      if (c.track) this.track(c.track.k, c.track.name);
      for (const m of c.move) this.run(`UPDATE session SET track = ?, place = ? WHERE s = ?`, m.track, m.place, m.s);
      if (!c.drop.length && c.forget === null) return;
      const all = new Map(this.run<{ s: string } & Session>(`SELECT s, track, place, who FROM session`).map(x => [x.s, { ...x, names: names(x.who) }]));
      const flown = this.laps.each().map(x => ({ ...x, name: (all.get(x.s)?.names.get(x.p) ?? "").toLowerCase() })), forget = c.forget?.toLowerCase();
      const gone = new Set(flown.flatMap(x => { const days = c.drop.filter(d => d.s === x.s && d.name.toLowerCase() === x.name); return x.laps.filter(l => days.some(d => l.at >= d.from && l.at < d.to)).map(l => pass(x.name, l)); }));
      // Laps that another session has too would come out from behind the deleted ones: they go there as well.
      const out = flown.flatMap(x => x.laps.filter(l => x.name === forget || gone.has(pass(x.name, l))).map(l => ({ ...l, name: x.name })));
      h.laps += this.laps.change(out, []);
      for (const s of new Set(out.map(l => l.s))) { const was = all.get(s); if (was) this.session(h, s, was, { ...was, who: was.names }); }
      const now = Date.now(); for (const k of new Set([...out.filter(l => l.name !== forget).map(l => pilotIn(l.s, l.name)), ...(forget === undefined ? [] : [pilot(forget)])])) this.run(`INSERT OR REPLACE INTO deleted (k, at) VALUES (?, ?)`, k, now);
      h.clean ??= now + DELETED;
    }); if (failed) return failed;
    await this.wake();   // it may have to be looked at sooner now
    return { ok: true };
  }

  /** A new key. "dongle": for a dongle, in place of the one asked with if that was a dongle's. "recovery": one more link. "all": both,
   * and every other key stops working. A dongle's key gets no more than its own successor: with a recovery link whoever has the dongle
   * could shut its owner out. */
  async renew(key: string, what: Kind | "all", from: From): Promise<{ ok: true; key?: string; recovery?: string } | Fail> {
    const a = secret(), b = secret(), ha = await digest(a), hb = await digest(b), in_ = await this.enter(key, from); if ("ok" in in_) return in_;
    const { h, me } = in_, count = (kind: Kind) => h.keys.filter(k => k.kind === kind && k.for === undefined).length;
    if (what !== "dongle" && me.kind !== "recovery") return no(403, "recovery");
    if (what === "dongle" && me.kind === "recovery" && count("dongle") >= DONGLES_MAX || what === "recovery" && count("recovery") >= RECOVERIES_MAX) return no(413, "full");
    if (what === "all") h.keys = [{ h: ha, kind: "dongle" }, { h: hb, kind: "recovery" }];
    else if (what === "recovery") h.keys.push({ h: hb, kind: "recovery" });
    else if (me.kind === "recovery") h.keys.push({ h: ha, kind: "dongle" });
    else h.keys = [...h.keys.filter(k => k.for !== me.h), { h: ha, kind: "dongle", for: me.h }];   // the old one works until the new one has arrived
    h.used = Date.now(); this.keep(h);
    return { ok: true, ...(what === "recovery" ? {} : { key: a }), ...(what === "dongle" ? {} : { recovery: b }) };
  }

  async erase(key: string): Promise<{ ok: true } | Fail> {
    const in_ = await this.enter(key); if ("ok" in in_) return in_;
    await this.forget(); return { ok: true };
  }
  private ends(h: Head) { return h.laps ? h.used + (h.laps < FEW_LAPS ? FEW : DORMANT) : Math.max(h.opened, h.used) + UNUSED; }
  protected due(h: Head) { return Math.min(this.ends(h), h.clean ?? Infinity); }
  protected async ripe(h: Head) {
    if (Date.now() >= this.ends(h)) return this.forget();
    this.run(`DELETE FROM deleted WHERE at <= ?`, Date.now() - DELETED);
    const next = this.run<{ at: number | null }>(`SELECT min(at) AS at FROM deleted`)[0]?.at ?? null; h.clean = next === null ? null : next + DELETED; this.keep(h);
  }
}
