import { type From, Kept } from "./kept";
import { Full, Laps } from "./laps";
import { BATCHES_MAX, KEEP, LAPS_MAX, LIVE_MAX, ROWS_OPEN, SESSIONS_MAX, VIEWERS_MAX, VIEWER_SILENT } from "./limits";
import { type Batch, CLOSE, type News, type Session } from "./wire";

/** What a link knows about itself, in one row: written with every request from the pilot's page. */
interface Head {
  key: ArrayBuffer;       // SHA-256 of the key that may write
  opened: number; ended: number | null;
  seen: number;           // when the pilot's page last read the timer
  n: number; tag: string; // the last batch taken
  off: number | null;     // the server's clock minus the clock of the laps
  s: string;              // the session shown now
  laps: number; sessions: number;
  left: number;           // rows paid for: see Kept
}

export type Answer = { ok: true; n: number; ends: number; watching: number } | { ok: false; status: number; why: string; n?: number };
const no = (status: number, why: string, n?: number): Answer => ({ ok: false, status, why, ...(n === undefined ? {} : { n }) });

const digest = (key: string) => crypto.subtle.digest("SHA-256", new TextEncoder().encode(key));

/** One live link: its laps, its viewers, and when it ends. Nothing is stored before open(). */
export class Link extends Kept<Head> {
  private readonly laps = new Laps(this.run);
  constructor(ctx: DurableObjectState, env: Env) {
    super(ctx, env);
    ctx.setWebSocketAutoResponse(new WebSocketRequestResponsePair("ping", "pong"));
  }

  async open(key: string): Promise<{ ends: number; gone: number }> {
    const hash = await digest(key), now = Date.now();
    if (this.head()) throw new Error("this link exists already");
    this.laps.make();
    this.run(`CREATE TABLE session (s TEXT PRIMARY KEY, body TEXT NOT NULL) WITHOUT ROWID`);
    this.keep({ key: hash, opened: now, seen: now, ended: null, n: 0, tag: "", off: null, s: "", laps: 0, sessions: 0, left: ROWS_OPEN });
    await this.wake();
    return { ends: now + LIVE_MAX, gone: now + LIVE_MAX + KEEP };
  }

  private async mine(key: string, h: Head) { return crypto.subtle.timingSafeEqual(await digest(key), h.key); }

  /** Takes one batch, once. The same one again is answered as before; an older or another one with its number is not taken. */
  async push(b: Batch, from: From): Promise<Answer> {
    const was = this.head();
    if (!was) return no(404, "gone");
    if (!await this.mine(b.key, was)) return no(403, "key");
    await this.aged();
    const h = this.head();   // read again: another batch may have come in while the key was checked
    if (!h) return no(404, "gone");
    if (b.n === h.n && b.tag === h.tag) return this.taken(h);   // before "ended": the answer to the last batch may have been lost
    if (h.ended !== null) return no(410, "ended");
    if (b.n !== h.n + 1) return no(409, "order", h.n);
    const last = b.end && !b.set && !b.put.length && !b.del.length;   // it can always be ended
    if (b.n > BATCHES_MAX && !last) return no(413, "full");

    if (h.left <= 0 && !last) return await this.buy(from) ? this.push(b, from) : no(503, "full today");

    const now = Date.now();
    try { this.ctx.storage.transactionSync(() => {   // the batch counts whole or not at all
      if (b.set) {
        if (!this.run(`SELECT 1 FROM session WHERE s = ?`, b.set.s).length && ++h.sessions > SESSIONS_MAX) throw new Full();
        this.run(`INSERT INTO session (s, body) VALUES (?, ?) ON CONFLICT DO UPDATE SET body = excluded.body`, b.set.s, JSON.stringify(b.set));
      }
      h.laps += this.laps.change(b.del, b.put);
      if (h.laps > LAPS_MAX) throw new Full();
    }); } catch (e) { if (!(e instanceof Full)) throw e; this.settle(); return no(413, "full"); }

    this.dropSilent();
    // The way here takes time, never less than none: the smallest difference seen is the truest. A jump is another clock.
    const off = now - b.now;
    if (h.off === null || off < h.off || off > h.off + 5000) h.off = off;
    const moved = b.set !== null && b.set.s !== h.s;
    if (b.set) h.s = b.set.s;
    if (b.age !== null) h.seen = Math.max(h.seen, now - b.age);
    h.n = b.n; h.tag = b.tag;
    if (b.end) h.ended = now;
    this.keep(h);

    const put = b.put.filter(l => l.s === h.s), del = b.del.filter(d => d.s === h.s).map(({ id, p }) => ({ id, p }));
    this.tell(moved ? this.all(h) : { t: "news", now, off: h.off, seen: h.seen, ...(b.set ? { set: b.set } : {}), ...(put.length ? { put } : {}), ...(del.length ? { del } : {}) });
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

  protected override async forget() {
    for (const ws of this.ctx.getWebSockets()) ws.close(CLOSE.gone, "gone");
    await super.forget();
  }

  private async close(h: Head) {
    this.tell({ t: "end", ended: h.ended! });
    for (const ws of this.ctx.getWebSockets()) ws.close(CLOSE.ended, "ended");
    try { await this.env.COUNT.getByName("all").ended(this.ctx.id.toString()); } catch (e) { console.error(e); }   // Count lets it go when its twelve hours are over
    await this.wake();
  }

  /** A link that is too old ends; one that ended a week ago is deleted. One that is only quiet goes on: the pilot may be without
   * coverage, with laps that come later. Viewers see since when. */
  protected due(h: Head) { return h.ended === null ? h.opened + LIVE_MAX : h.ended + KEEP; }
  protected async ripe(h: Head) {
    if (h.ended !== null) return this.forget();
    h.ended = this.due(h); this.keep(h); await this.close(h);
  }

  // ---------- viewers ----------
  private viewers() { return this.ctx.getWebSockets().filter(ws => ws.readyState === WebSocket.OPEN); }

  private all(h: Head): News {
    const row = this.run<{ body: string }>(`SELECT body FROM session WHERE s = ?`, h.s)[0], laps = this.laps.each(h.s).flatMap(x => x.laps).sort((a, b) => a.at - b.at);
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
    await this.aged();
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
