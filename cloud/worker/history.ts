import { type From, Kept } from "./kept";
import { Full, Laps } from "./laps";
import { DEBT, DELETED, DONGLES_MAX, DORMANT, HISTORY_LAPS, HISTORY_SESSIONS, RECOVERIES_MAX, ROWS_OPEN, TRACKS_MAX, UNUSED } from "./limits";
import type { Change, Kind, Lap, Note, Past } from "./wire";

interface Key { h: string; kind: Kind; for?: string }   // SHA-256 as hex; `for`: the key it takes the place of when first used
interface Head { opened: number; used: number; n: number; tag: string; laps: number; sessions: number; keys: Key[]; left: number }

export type Fail = { ok: false; status: number; why: string; n?: number };
const no = (status: number, why: string, n?: number): Fail => ({ ok: false, status, why, ...(n === undefined ? {} : { n }) });

const digest = async (key: string) => new Uint8Array(await crypto.subtle.digest("SHA-256", new TextEncoder().encode(key))).toHex();
const same = (a: string, b: string) => crypto.subtle.timingSafeEqual(new TextEncoder().encode(a), new TextEncoder().encode(b));
export const secret = () => crypto.getRandomValues(new Uint8Array(32)).toBase64({ alphabet: "base64url", omitPadding: true });

/** What stands for a deleted session, or for a deleted pilot without keeping the name (FNV-1a). */
const session = (s: string) => `s ${s}`;
const pilot = (name: string) => { let h = 0xcbf29ce484222325n; for (const c of new TextEncoder().encode(name.toLowerCase())) h = BigInt.asUintN(64, (h ^ BigInt(c)) * 0x100000001b3n); return `p ${h.toString(36)}`; };
/** A pass over the gate, whichever session shows it. */
const pass = (name: string, l: Lap) => `${name.toLowerCase()} ${l.at}`;
/** The names in a session, by the pilot's key. */
const names = (who: string | undefined) => new Map(Object.entries(JSON.parse(who ?? "{}") as Record<string, string>));
const text = (who: Map<string, string>) => JSON.stringify(Object.fromEntries(who));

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
    this.keep({ opened: now, used: now, n: 0, tag: "", laps: 0, sessions: 0, keys, left: ROWS_OPEN });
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
  private deleted(k: string) { return this.run<{ at: number }>(`SELECT at FROM deleted WHERE k = ?`, k)[0]?.at ?? -Infinity; }

  /** Takes one batch, once, as a live link does. */
  async push(b: Note, from: From): Promise<{ ok: true; n: number } | Fail> {
    const in_ = await this.enter(b.key, from); if ("ok" in in_) return in_;
    const { h } = in_;
    if (b.n === h.n && b.tag === h.tag) return { ok: true, n: h.n };
    if (b.n !== h.n + 1) return no(409, "order", h.n);
    const slow = Date.now() - b.now;   // how far behind the clock of the laps is
    return this.whole(h, () => {
      const had = new Map<string, { track: string; place: number; who: string } | undefined>();
      const get = (s: string) => { if (!had.has(s)) had.set(s, this.run<{ track: string; place: number; who: string }>(`SELECT track, place, who FROM session WHERE s = ?`, s)[0]); return had.get(s); };
      const who = (s: string) => new Map([...names(get(s)?.who), ...(b.set?.s === s ? b.set.pilots.map(p => [p.k, p.name] as const) : [])]);
      // Another computer may still have laps that were deleted here, and sends them as new. Those of a pilot without a name may be such too.
      const since = new Map<string, number>(), until = (s: string, p: string) => {
        const k = `${s} ${p}`; let at = since.get(k);
        if (at === undefined) { const name = who(s).get(p); since.set(k, at = Math.max(this.deleted(session(s)), name === undefined ? this.run<{ at: number | null }>(`SELECT max(at) AS at FROM deleted WHERE k BETWEEN 'p ' AND 'p~'`)[0]?.at ?? -Infinity : this.deleted(pilot(name)))); }
        return at;
      };
      const there = new Map<string, Set<string>>(), kept = (l: Lap) => { let ids = there.get(l.s); if (!ids) there.set(l.s, ids = new Set(this.laps.each(l.s).flatMap(x => x.laps.map(y => `${y.p} ${y.id}`)))); return ids.has(`${l.p} ${l.id}`); };
      const put = b.put.filter(l => l.at + slow > until(l.s, l.p) || kept(l));
      h.laps += this.laps.change(b.del, put.map(l => ({ ...l, r: "" })));
      if (h.laps > HISTORY_LAPS) throw new Full();
      for (const s of new Set([...put.map(l => l.s), ...(b.set ? [b.set.s] : [])])) {
        const was = get(s), set = b.set?.s === s ? b.set : null;
        if (was && !set || !was && this.deleted(session(s)) > 0 && !this.laps.has(s)) continue;
        if (!was && ++h.sessions > HISTORY_SESSIONS) throw new Full();
        const now = who(s); for (const [k, name] of now) if (this.deleted(pilot(name)) > 0 && !this.laps.has(s, k)) now.delete(k);
        // A track given to a day afterwards is not lost because the timer's page still says none.
        const [track, place] = set && b.track ? [b.track.k, b.track.place] : [was?.track ?? "", was?.place ?? 1], is = text(now);
        if (!was || was.who !== is || was.track !== track || was.place !== place) this.run(`INSERT OR REPLACE INTO session (s, track, place, who) VALUES (?, ?, ?, ?)`, s, track, place, is);
      }
      if (b.track && !this.run(`SELECT 1 FROM track WHERE k = ?`, b.track.k).length) this.track(b.track.k, b.track.name);   // a name changed on the history's page stays as it is there
      h.n = b.n; h.tag = b.tag;
    }) ?? { ok: true, n: h.n };
  }
  private track(k: string, name: string) {
    this.run(`INSERT OR REPLACE INTO track (k, name) VALUES (?, ?)`, k, name);
    if (this.run(`SELECT k FROM track`).length > TRACKS_MAX) throw new Full();
  }

  async look(key: string, from: From): Promise<{ ok: true; past: Past } | Fail> {
    const in_ = await this.enter(key, from); if ("ok" in in_) return in_;
    const flown = new Map<string, { p: string; laps: Lap[] }[]>();
    for (const x of this.laps.each()) { const l = flown.get(x.s) ?? []; l.push(x); flown.set(x.s, l); }
    const seen = new Set<string>();   // a round's laps are also in the practice around it, when the page showed both: they count once
    const sessions = this.run<{ s: string; track: string; place: number; who: string }>(`SELECT s, track, place, who FROM session ORDER BY s DESC`).map(x => {   // "r…" before "p…"
      const who = names(x.who);
      return { s: x.s, track: x.track, place: x.place, pilots: (flown.get(x.s) ?? []).flatMap(({ p, laps }) => {
        const name = who.get(p) ?? "", mine = laps.filter(l => { const k = pass(name, l); return !seen.has(k) && seen.add(k); });
        const runs: number[][] = []; mine.forEach((l, i) => { if (!i || Math.abs(l.at - l.ms - mine[i - 1]!.at) >= 50) runs.push([]); runs.at(-1)!.push(l.ms); });
        return mine.length ? [{ name, at: mine[0]!.at, runs }] : [];
      }) };
    }).filter(x => x.pilots.length).sort((a, b) => b.pilots[0]!.at - a.pilots[0]!.at);
    const tracks = this.run<{ k: string; name: string }>(`SELECT k, name FROM track ORDER BY name`).map(t => ({ ...t, place: 1 }));
    in_.h.used = Date.now(); this.keep(in_.h);
    return { ok: true, past: { you: in_.me.kind, tracks, sessions } };
  }

  /** What the pilot changes on the history's page. */
  async change(key: string, c: Change, from: From): Promise<{ ok: true } | Fail> {
    const in_ = await this.enter(key, from, c.drop.length || c.forget !== null ? DEBT : 0); if ("ok" in in_) return in_;
    const { h } = in_;
    return this.whole(h, () => {
      if (c.track) this.track(c.track.k, c.track.name);
      for (const m of c.move) this.run(`UPDATE session SET track = ?, place = ? WHERE s = ?`, m.track, m.place, m.s);
      if (!c.drop.length && c.forget === null) return;
      const all = this.run<{ s: string; who: string }>(`SELECT s, who FROM session`).map(x => ({ s: x.s, who: names(x.who) })), who = new Map(all.map(x => [x.s, x.who]));
      const drop = new Set(c.drop.filter(s => who.has(s))), out: Lap[] = [], refuse = new Set<string>();
      if (drop.size) {
        // Laps that another session has too would come out from behind the deleted ones.
        const flown = this.laps.each(), gone = new Set(flown.filter(x => drop.has(x.s)).flatMap(x => x.laps.map(l => pass(who.get(x.s)!.get(x.p) ?? "", l))));
        for (const x of flown) for (const l of x.laps) if (drop.has(x.s) || gone.has(pass(who.get(x.s)?.get(x.p) ?? "", l))) { out.push(l); refuse.add(session(x.s)); }
        for (const s of drop) { this.run(`DELETE FROM session WHERE s = ?`, s); refuse.add(session(s)); h.sessions--; }
      }
      if (c.forget !== null) {
        const name = c.forget.toLowerCase(); refuse.add(pilot(name));
        for (const x of all) {
          const mine = [...x.who].filter(([, n]) => n.toLowerCase() === name).map(([k]) => k); if (!mine.length || drop.has(x.s)) continue;
          for (const y of this.laps.each(x.s)) if (mine.includes(y.p)) out.push(...y.laps);
          for (const k of mine) x.who.delete(k);
          this.run(`UPDATE session SET who = ? WHERE s = ?`, text(x.who), x.s);
        }
      }
      h.laps += this.laps.change([...new Map(out.map(l => [`${l.s} ${l.p} ${l.id}`, l])).values()], []);
      const now = Date.now(); this.run(`DELETE FROM deleted WHERE at < ?`, now - DELETED);
      for (const k of refuse) this.run(`INSERT OR REPLACE INTO deleted (k, at) VALUES (?, ?)`, k, now);
    }) ?? { ok: true };
  }

  /** A new key. "dongle": for a dongle, in place of the one asked with if that was a dongle's. "recovery": one more link.
   * "all": both, and every other key stops working. Only a recovery link can do that, so whoever has the dongle cannot shut its owner out. */
  async renew(key: string, what: Kind | "all", from: From): Promise<{ ok: true; key?: string; recovery?: string } | Fail> {
    const a = secret(), b = secret(), ha = await digest(a), hb = await digest(b), in_ = await this.enter(key, from); if ("ok" in in_) return in_;
    const { h, me } = in_, count = (kind: Kind) => h.keys.filter(k => k.kind === kind && k.for === undefined).length;
    if (what === "all" && me.kind !== "recovery") return no(403, "recovery");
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
  protected due(h: Head) { return h.laps ? h.used + DORMANT : Math.max(h.opened, h.used) + UNUSED; }
  protected ripe() { return this.forget(); }
}
