import { DurableObject } from "cloudflare:workers";
import { DONGLES_MAX, DORMANT, HISTORY_LAPS, HISTORY_ROWS_DAY, HISTORY_SESSIONS, RECOVERIES_MAX, SESSION_LAPS, TRACKS_MAX, UNUSED } from "./limits";
import type { Change, Note, Track } from "./wire";

/** Who opens a history. The dongle's key reads, adds and changes laps. A recovery link can also put every other key out of use. */
export type Kind = "dongle" | "recovery";
interface Key { h: string; kind: Kind; for?: string }   // SHA-256 as hex; `for`: the key it takes the place of when first used
interface Head { opened: number; used: number; n: number; tag: string; laps: number; sessions: number; day: string; rows: number; keys: Key[] }
/** A pilot's laps in a session, by lap id: when it ended (UTC, ms), how long it took. One row, so that a day costs few writes. */
type Laps = Record<string, [number, number]>;

/** What the history's page gets. `runs`: laps in ms, a list for each time in the air. */
export interface Past { you: Kind; tracks: Track[]; sessions: { s: string; track: string; place: number; pilots: { name: string; at: number; runs: number[][] }[] }[] }
export type Fail = { ok: false; status: number; why: string; n?: number };
const no = (status: number, why: string, n?: number): Fail => ({ ok: false, status, why, ...(n === undefined ? {} : { n }) });

class Full extends Error {}
const digest = async (key: string) => new Uint8Array(await crypto.subtle.digest("SHA-256", new TextEncoder().encode(key))).toHex();
const same = (a: string, b: string) => crypto.subtle.timingSafeEqual(new TextEncoder().encode(a), new TextEncoder().encode(b));
export const secret = () => crypto.getRandomValues(new Uint8Array(32)).toBase64({ alphabet: "base64url", omitPadding: true });

/** One pilot's history, or that of all who share a dongle. */
export class History extends DurableObject<Env> {
  private get sql() { return this.ctx.storage.sql; }
  private head() { return this.ctx.storage.kv.get<Head>("head"); }
  private keep(h: Head) { this.ctx.storage.kv.put("head", h); }

  async open(key: string, recovery: string) {
    const keys: Key[] = [{ h: await digest(key), kind: "dongle" }, { h: await digest(recovery), kind: "recovery" }], now = Date.now();
    if (this.head()) throw new Error("this history exists already");
    this.sql.exec(`CREATE TABLE track (k TEXT PRIMARY KEY, name TEXT NOT NULL) WITHOUT ROWID`);
    this.sql.exec(`CREATE TABLE session (s TEXT PRIMARY KEY, track TEXT NOT NULL, place INTEGER NOT NULL, who TEXT NOT NULL) WITHOUT ROWID`);
    this.sql.exec(`CREATE TABLE flown (s TEXT NOT NULL, p TEXT NOT NULL, laps TEXT NOT NULL, PRIMARY KEY (s, p)) WITHOUT ROWID`);
    this.keep({ opened: now, used: now, n: 0, tag: "", laps: 0, sessions: 0, day: "", rows: 0, keys });
    await this.ctx.storage.setAlarm(now + UNUSED);
  }

  /** The head and the key it was asked with. A key made to replace another does so now that it is known to have arrived. */
  private async enter(key: string): Promise<{ h: Head; me: Key } | Fail> {
    const hash = await digest(key), h = this.head();
    if (!h) return no(404, "gone");
    const me = h.keys.find(k => same(k.h, hash));
    if (!me) return no(403, "key");
    if (me.for !== undefined) { h.keys = h.keys.filter(k => k.h !== me.for); delete me.for; this.keep(h); }
    return { h, me };
  }
  /** Counts what is about to be written today. */
  private spend(h: Head, rows: number) {
    const day = new Date().toISOString().slice(0, 10);
    if (h.day !== day) { h.day = day; h.rows = 0; }
    if (h.rows + rows > HISTORY_ROWS_DAY) return false;
    h.rows += rows; h.used = Date.now(); return true;
  }

  /** Takes one batch, once, as a live link does. */
  async push(b: Note): Promise<{ ok: true; n: number } | Fail> {
    const in_ = await this.enter(b.key); if ("ok" in in_) return in_;
    const { h } = in_;
    if (b.n === h.n && b.tag === h.tag) return { ok: true, n: h.n };
    if (b.n !== h.n + 1) return no(409, "order", h.n);
    try { this.ctx.storage.transactionSync(() => {   // whole or not at all
      const rows = new Map<string, { s: string; p: string; laps: Laps }>(), at = (s: string, p: string) => `${s} ${p}`;
      const row = (s: string, p: string) => {
        const had = rows.get(at(s, p)); if (had) return had;
        const text = this.sql.exec<{ laps: string }>(`SELECT laps FROM flown WHERE s = ? AND p = ?`, s, p).toArray()[0]?.laps, r = { s, p, laps: text ? JSON.parse(text) as Laps : {} };
        rows.set(at(s, p), r); return r;
      };
      for (const id of b.del) for (const { s, p } of this.sql.exec<{ s: string; p: string }>(`SELECT s, p FROM flown WHERE instr(laps, ?)`, `"${id}":`).toArray()) { const r = row(s, p); if (id in r.laps) { delete r.laps[id]; h.laps--; } }
      for (const l of b.put) { const r = row(l.s, l.p); if (!(l.id in r.laps)) h.laps++; r.laps[l.id] = [l.at, l.ms]; }
      const sessions = new Set([...b.put.map(l => l.s), ...(b.set ? [b.set.s] : [])]);
      if (h.laps > HISTORY_LAPS || [...rows.values()].some(r => Object.keys(r.laps).length > SESSION_LAPS) || !this.spend(h, 2 + rows.size + sessions.size)) throw new Full();
      if (b.track) {
        const known = this.sql.exec<{ name: string }>(`SELECT name FROM track WHERE k = ?`, b.track.k).toArray()[0];
        if (!known) {   // a name changed on the history's page stays as it is there
          if (this.sql.exec(`SELECT k FROM track`).toArray().length >= TRACKS_MAX) throw new Full();
          this.sql.exec(`INSERT INTO track (k, name) VALUES (?, ?)`, b.track.k, b.track.name);
        }
      }
      for (const s of sessions) {
        const had = this.sql.exec<{ track: string; place: number; who: string }>(`SELECT track, place, who FROM session WHERE s = ?`, s).toArray()[0], set = b.set?.s === s ? b.set : null;
        if (!had && ++h.sessions > HISTORY_SESSIONS) throw new Full();
        if (had && !set) continue;
        const who = { ...(had ? JSON.parse(had.who) as Record<string, string> : {}), ...Object.fromEntries(set?.pilots.map(p => [p.k, p.name]) ?? []) };
        // A track given to a day afterwards is not lost because the timer's page still says none.
        const [track, place] = set && b.track ? [b.track.k, b.track.place] : [had?.track ?? "", had?.place ?? 1], text = JSON.stringify(who);
        if (!had || had.who !== text || had.track !== track || had.place !== place) this.sql.exec(`INSERT OR REPLACE INTO session (s, track, place, who) VALUES (?, ?, ?, ?)`, s, track, place, text);
      }
      for (const r of rows.values()) {
        if (Object.keys(r.laps).length) this.sql.exec(`INSERT OR REPLACE INTO flown (s, p, laps) VALUES (?, ?, ?)`, r.s, r.p, JSON.stringify(r.laps));
        else this.sql.exec(`DELETE FROM flown WHERE s = ? AND p = ?`, r.s, r.p);
      }
      h.n = b.n; h.tag = b.tag; this.keep(h);
    }); } catch (e) { if (e instanceof Full) return no(413, "full"); throw e; }
    return { ok: true, n: h.n };
  }

  async look(key: string): Promise<{ ok: true; past: Past } | Fail> {
    const in_ = await this.enter(key); if ("ok" in in_) return in_;
    if (Date.now() - in_.h.used > DAY) { in_.h.used = Date.now(); this.keep(in_.h); }
    const flown = new Map<string, { p: string; laps: string }[]>();
    for (const r of this.sql.exec<{ s: string; p: string; laps: string }>(`SELECT s, p, laps FROM flown`)) { const l = flown.get(r.s) ?? []; l.push(r); flown.set(r.s, l); }
    const seen = new Set<string>();   // a round's laps are also in the practice around it, when the page showed both: they count once
    const sessions = this.sql.exec<{ s: string; track: string; place: number; who: string }>(`SELECT s, track, place, who FROM session ORDER BY s DESC`).toArray().map(x => {   // "r…" before "p…"
      const who = JSON.parse(x.who) as Record<string, string>;
      return { s: x.s, track: x.track, place: x.place, pilots: (flown.get(x.s) ?? []).flatMap(({ p, laps }) => {
        const name = who[p] ?? "", mine = Object.values(JSON.parse(laps) as Laps).filter(([at]) => { const k = `${name.toLowerCase()} ${at}`; return !seen.has(k) && seen.add(k); }).sort((a, b) => a[0] - b[0]);
        const runs: number[][] = []; mine.forEach(([at, ms], i) => { if (!i || Math.abs(at - ms - mine[i - 1]![0]) >= 50) runs.push([]); runs.at(-1)!.push(ms); });
        return mine.length ? [{ name, at: mine[0]![0], runs }] : [];
      }) };
    }).filter(x => x.pilots.length).sort((a, b) => b.pilots[0]!.at - a.pilots[0]!.at);
    return { ok: true, past: { you: in_.me.kind, tracks: this.sql.exec<{ k: string; name: string }>(`SELECT k, name FROM track ORDER BY name`).toArray().map(t => ({ ...t, place: 1 })), sessions } };
  }

  /** What the pilot changes on the history's page. */
  async change(key: string, c: Change): Promise<{ ok: true } | Fail> {
    const in_ = await this.enter(key); if ("ok" in in_) return in_;
    const { h } = in_, all = this.sql.exec<{ s: string; who: string }>(`SELECT s, who FROM session`).toArray();
    const forget = c.forget === null ? [] : all.flatMap(x => { const who = JSON.parse(x.who) as Record<string, string>, mine = Object.keys(who).filter(k => who[k]!.toLowerCase() === c.forget!.toLowerCase()); return mine.length ? [{ s: x.s, who, mine }] : []; });
    const known = new Set(all.map(x => x.s)), move = c.move.filter(m => known.has(m.s)), drop = c.drop.filter(s => known.has(s));
    return this.ctx.storage.transactionSync(() => {
      const rows = 1 + (c.track ? 1 : 0) + move.length + drop.length * 9 + forget.reduce((n, f) => n + 1 + f.mine.length, 0);
      if (!this.spend(h, rows)) return no(413, "full");
      if (c.track) {
        if (!this.sql.exec(`SELECT 1 FROM track WHERE k = ?`, c.track.k).toArray().length && this.sql.exec(`SELECT k FROM track`).toArray().length >= TRACKS_MAX) return no(413, "full");
        this.sql.exec(`INSERT OR REPLACE INTO track (k, name) VALUES (?, ?)`, c.track.k, c.track.name);
      }
      for (const m of move) this.sql.exec(`UPDATE session SET track = ?, place = ? WHERE s = ?`, m.track, m.place, m.s);
      const out = (where: string, ...x: string[]) => { for (const r of this.sql.exec<{ laps: string }>(`SELECT laps FROM flown WHERE ${where}`, ...x).toArray()) h.laps -= Object.keys(JSON.parse(r.laps)).length; this.sql.exec(`DELETE FROM flown WHERE ${where}`, ...x); };
      for (const s of drop) { out(`s = ?`, s); this.sql.exec(`DELETE FROM session WHERE s = ?`, s); h.sessions--; }
      for (const f of forget) { for (const k of f.mine) { out(`s = ? AND p = ?`, f.s, k); delete f.who[k]; } this.sql.exec(`UPDATE session SET who = ? WHERE s = ?`, JSON.stringify(f.who), f.s); }
      this.keep(h);
      return { ok: true };
    });
  }

  /** A new key. "dongle": for a dongle, in place of the one asked with if that was a dongle's. "recovery": one more link.
   * "all": both, and every other key stops working. Only a recovery link can do that, so whoever has the dongle cannot shut its owner out. */
  async renew(key: string, what: Kind | "all"): Promise<{ ok: true; key?: string; recovery?: string } | Fail> {
    const a = secret(), b = secret(), ha = await digest(a), hb = await digest(b), in_ = await this.enter(key); if ("ok" in in_) return in_;
    const { h, me } = in_, count = (kind: Kind) => h.keys.filter(k => k.kind === kind && k.for === undefined).length;
    if (what === "all" && me.kind !== "recovery") return no(403, "recovery");
    if (what === "dongle" && me.kind === "recovery" && count("dongle") >= DONGLES_MAX || what === "recovery" && count("recovery") >= RECOVERIES_MAX) return no(413, "full");
    if (!this.spend(h, 1)) return no(413, "full");
    if (what === "all") h.keys = [{ h: ha, kind: "dongle" }, { h: hb, kind: "recovery" }];
    else if (what === "recovery") h.keys.push({ h: hb, kind: "recovery" });
    else if (me.kind === "recovery") h.keys.push({ h: ha, kind: "dongle" });
    else h.keys = [...h.keys.filter(k => k.for !== me.h), { h: ha, kind: "dongle", for: me.h }];   // the old one works until the new one has arrived
    this.keep(h);
    return { ok: true, ...(what === "recovery" ? {} : { key: a }), ...(what === "dongle" ? {} : { recovery: b }) };
  }

  async erase(key: string): Promise<{ ok: true } | Fail> {
    const in_ = await this.enter(key); if ("ok" in in_) return in_;
    await this.forget(); return { ok: true };
  }
  private async forget() {
    await this.ctx.storage.deleteAlarm(); await this.ctx.storage.deleteAll();
    await this.env.COUNT.getByName("histories").back();
  }
  override async alarm() {
    const h = this.head(); if (!h) return;
    const due = h.laps ? h.used + DORMANT : Math.max(h.opened, h.used) + UNUSED;
    if (Date.now() >= due) await this.forget(); else await this.ctx.storage.setAlarm(due);
  }
}
const DAY = 86_400_000;
