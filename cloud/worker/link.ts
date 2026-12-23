import { DurableObject } from "cloudflare:workers";
import { BATCHES_MAX, IDLE_MAX, KEEP, LAPS_MAX, LAP_WRITES_MAX, LIVE_MAX, SESSIONS_MAX, VIEWERS_MAX, VIEWER_SILENT } from "./limits";
import { type Batch, CLOSE, type Lap, type News, type Session } from "./wire";

/** What a link knows about itself, in one row: written with every request from the pilot's page. */
interface Head {
  key: ArrayBuffer;       // SHA-256 of the key that may write
  opened: number; seen: number; ended: number | null;
  n: number; tag: string; // the last batch taken
  off: number | null;     // the server's clock minus the clock of the laps
  s: string;              // the session shown now
  laps: number; writes: number; sessions: number;
}

export type Answer = { ok: true; n: number; ends: number; watching: number } | { ok: false; status: number; why: string; n?: number };
const no = (status: number, why: string, n?: number): Answer => ({ ok: false, status, why, ...(n === undefined ? {} : { n }) });

const digest = (key: string) => crypto.subtle.digest("SHA-256", new TextEncoder().encode(key));

/** One live link: its laps, its viewers, and when it ends. Nothing is stored before open(). */
export class Link extends DurableObject<Env> {
  constructor(ctx: DurableObjectState, env: Env) {
    super(ctx, env);
    ctx.setWebSocketAutoResponse(new WebSocketRequestResponsePair("ping", "pong"));
  }

  private get kv() { return this.ctx.storage.kv; }
  private get sql() { return this.ctx.storage.sql; }
  private head() { return this.kv.get<Head>("head"); }

  async open(key: string): Promise<{ ends: number; gone: number }> {
    const hash = await digest(key), now = Date.now();
    if (this.head()) throw new Error("this link exists already");
    this.sql.exec(`CREATE TABLE lap (id TEXT PRIMARY KEY, s TEXT NOT NULL, p TEXT NOT NULL, ms INTEGER NOT NULL, at INTEGER NOT NULL, r TEXT NOT NULL) WITHOUT ROWID`);
    this.sql.exec(`CREATE TABLE session (s TEXT PRIMARY KEY, body TEXT NOT NULL) WITHOUT ROWID`);
    this.kv.put<Head>("head", { key: hash, opened: now, seen: now, ended: null, n: 0, tag: "", off: null, s: "", laps: 0, writes: 0, sessions: 0 });
    await this.ctx.storage.setAlarm(now + IDLE_MAX);
    return { ends: now + LIVE_MAX, gone: now + LIVE_MAX + KEEP };
  }

  private async mine(key: string, h: Head) { return crypto.subtle.timingSafeEqual(await digest(key), h.key); }

  /** Takes one batch, once. The same one again is answered as before; an older or another one with its number is not taken. */
  async push(b: Batch): Promise<Answer> {
    const was = this.head();
    if (!was) return no(404, "gone");
    if (!await this.mine(b.key, was)) return no(403, "key");
    const h = this.head();   // read again: another batch may have come in while the key was checked
    if (!h) return no(404, "gone");
    if (b.n === h.n && b.tag === h.tag) return this.taken(h);   // before "ended": the answer to the last batch may have been lost
    if (h.ended !== null) return no(410, "ended");
    if (b.n !== h.n + 1) return no(409, "order", h.n);
    const last = b.end && !b.set && !b.put.length && !b.del.length;   // it can always be ended
    if (b.n > BATCHES_MAX && !last) return no(413, "full");

    const now = Date.now();
    let count = h.laps;
    // The batch counts whole or not at all.
    const full = this.ctx.storage.transactionSync(() => {
      if (b.set) {
        const known = this.sql.exec(`SELECT 1 FROM session WHERE s = ?`, b.set.s).toArray().length > 0;
        if (!known && h.sessions >= SESSIONS_MAX) return true;
        if (!known) h.sessions++;
      }
      const had = (id: string) => this.sql.exec(`SELECT 1 FROM lap WHERE id = ?`, id).toArray().length;
      const after = new Set(b.put.map(l => l.id));
      count += [...after].reduce((n, id) => n + 1 - had(id), 0) - [...new Set(b.del)].reduce((n, id) => n + (after.has(id) ? 0 : had(id)), 0);
      if (last) return false;
      if (count > LAPS_MAX || h.writes + b.put.length + b.del.length > LAP_WRITES_MAX) return true;
      for (const id of b.del) this.sql.exec(`DELETE FROM lap WHERE id = ?`, id);
      for (const l of b.put) this.sql.exec(`INSERT OR REPLACE INTO lap (id, s, p, ms, at, r) VALUES (?, ?, ?, ?, ?, ?)`, l.id, l.s, l.p, l.ms, l.at, l.r);
      if (b.set) this.sql.exec(`INSERT OR REPLACE INTO session (s, body) VALUES (?, ?)`, b.set.s, JSON.stringify(b.set));
      return false;
    });
    if (full) return no(413, "full");

    // The way here takes time, never less than none: the smallest difference seen is the truest. A jump is another clock.
    const off = now - b.now;
    if (h.off === null || off < h.off || off > h.off + 5000) h.off = off;
    const moved = b.set !== null && b.set.s !== h.s;
    if (b.set) h.s = b.set.s;
    Object.assign(h, { seen: now, n: b.n, tag: b.tag, laps: count, writes: h.writes + b.put.length + b.del.length });
    if (b.end) h.ended = now;
    this.kv.put("head", h);

    const put = b.put.filter(l => l.s === h.s);
    this.tell(moved ? this.all(h) : { t: "news", now, off: h.off, seen: now, ...(b.set ? { set: b.set } : {}), ...(put.length ? { put } : {}), ...(b.del.length ? { del: b.del } : {}) });
    if (b.end) await this.close(h);
    return this.taken(h);
  }

  private taken(h: Head): Answer { return { ok: true, n: h.n, ends: h.opened + LIVE_MAX, watching: this.viewers().length }; }

  /** Everything goes, at once. */
  async erase(key: string): Promise<Answer> {
    const h = this.head();
    if (!h) return no(404, "gone");
    if (!await this.mine(key, h)) return no(403, "key");
    await this.forget();
    return { ok: true, n: 0, ends: 0, watching: 0 };
  }

  private async forget() {
    for (const ws of this.ctx.getWebSockets()) ws.close(CLOSE.gone, "gone");
    await this.ctx.storage.deleteAlarm();
    await this.ctx.storage.deleteAll();
  }

  private async close(h: Head) {
    this.tell({ t: "end", ended: h.ended! });
    for (const ws of this.ctx.getWebSockets()) ws.close(CLOSE.ended, "ended");
    await this.ctx.storage.setAlarm(h.ended! + KEEP);
  }

  /** Ends a link nobody has sent to for a while, or that is too old, and deletes one that ended a week ago. */
  override async alarm() {
    const h = this.head(), now = Date.now();
    if (!h) return;
    if (h.ended !== null) {
      if (now >= h.ended + KEEP) await this.forget(); else await this.ctx.storage.setAlarm(h.ended + KEEP);
      return;
    }
    const due = Math.min(h.seen + IDLE_MAX, h.opened + LIVE_MAX);
    if (now < due) return void await this.ctx.storage.setAlarm(due);
    h.ended = now;
    this.kv.put("head", h);
    await this.close(h);
  }

  // ---------- viewers ----------
  private viewers() { return this.ctx.getWebSockets().filter(ws => ws.readyState === WebSocket.OPEN); }

  private all(h: Head): News {
    const row = this.sql.exec<{ body: string }>(`SELECT body FROM session WHERE s = ?`, h.s).toArray()[0];
    const laps = this.sql.exec(`SELECT id, s, p, ms, at, r FROM lap WHERE s = ? ORDER BY at`, h.s).toArray() as unknown as Lap[];
    return { t: "all", now: Date.now(), off: h.off ?? 0, seen: h.seen, ended: h.ended, set: row ? JSON.parse(row.body) as Session : null, laps };
  }

  private tell(news: News) {
    const text = JSON.stringify(news);
    for (const ws of this.viewers()) try { ws.send(text); } catch { /* it has just gone: its close event follows */ }
  }

  /** Those whose phone was put away without a word still look connected: they stopped pinging. */
  private dropSilent() {
    const now = Date.now();
    for (const ws of this.viewers()) {
      const since = Math.max(this.ctx.getWebSocketAutoResponseTimestamp(ws)?.getTime() ?? 0, (ws.deserializeAttachment() as { at: number }).at);
      if (now - since > VIEWER_SILENT) ws.close(1001, "silent");
    }
  }

  /** A viewer connects and gets all there is; then what is new, as it comes. It can only listen. */
  override async fetch(): Promise<Response> {
    const { 0: client, 1: server } = new WebSocketPair();
    const h = this.head();
    if (h && h.ended === null) this.dropSilent();
    const full = this.viewers().length >= VIEWERS_MAX;
    if (h && h.ended === null && !full) {
      this.ctx.acceptWebSocket(server);
      server.serializeAttachment({ at: Date.now() });
      server.send(JSON.stringify(this.all(h)));
    } else {   // a browser learns why only from a close code, so the socket opens first
      server.accept();
      if (h && h.ended !== null) server.send(JSON.stringify(this.all(h)));
      const [code, why] = !h ? [CLOSE.gone, "gone"] : h.ended !== null ? [CLOSE.ended, "ended"] : [CLOSE.full, "full"];
      server.close(code, why);
    }
    return new Response(null, { status: 101, webSocket: client });
  }

  override webSocketMessage(ws: WebSocket) { ws.close(CLOSE.talk, "viewers only listen"); }
}
