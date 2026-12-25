import { DurableObject } from "cloudflare:workers";
import { type From, today } from "./kept";
import { A_DAY, ALARM_AGAIN, DAY, HISTORIES_MAX, HISTORIES_WARN, LINKS_LIVE, ROWS_OPEN, SWEEP } from "./limits";

export type Sort = "link" | "history";
type What = keyof typeof A_DAY;
type Used = Partial<Record<What, number>>;
/** `by`: what each address and network has used, under codes made with a secret that is not stored here (CODES). Without it a
 * code says nothing; with it, one can try every address and find those that were here. Gone the day after. */
interface Day { day: string; all: Used; by: Record<string, Used> }

/** One for the whole server: what has been used today, and all there is, by the object's number, which opens nothing. */
export class Count extends DurableObject<Env> {
  constructor(ctx: DurableObjectState, env: Env) {
    super(ctx, env);
    ctx.storage.sql.exec(`CREATE TABLE IF NOT EXISTS there (o TEXT PRIMARY KEY, sort TEXT NOT NULL, at INTEGER NOT NULL, live INTEGER NOT NULL) WITHOUT ROWID`);   // at: when to look at it, live: until when it is a live link at most
  }
  private get sql() { return this.ctx.storage.sql; }
  private get room() { return Number(this.env.ROOM) || 1; }
  private today(): Day {
    const day = today(), was = this.ctx.storage.kv.get<Day>("day"); if (was?.day === day) return was;
    const now = { day, all: {}, by: {} }; this.ctx.storage.kv.put("day", now); return now;
  }

  private async codes(from: From): Promise<string[]> {
    const bytes = (x: string) => new TextEncoder().encode(x), day = today(), key = await crypto.subtle.importKey("raw", bytes(this.env.CODES), { name: "HMAC", hash: "SHA-256" }, false, ["sign"]);   // throws when it is empty
    return Promise.all(from.map(async (x, i) => `${i} ${new Uint8Array(await crypto.subtle.sign("HMAC", key, bytes(`${day} ${i} ${x}`))).toHex().slice(0, 4)}`));
  }

  /** Uses all of it, or nothing when that is more than there is today: for everybody, or for this address or network. */
  private async use(want: Used, from: From): Promise<"ok" | "all" | "some"> {
    const wants = Object.entries(want) as [What, number][], codes = await this.codes(from);
    const d = this.today(), places = [d.all, ...codes.map(c => d.by[c] ?? {})], full = places.findIndex((p, i) => wants.some(([what, n]) => (p[what] ?? 0) + n > A_DAY[what][i]! * this.room));
    if (full >= 0) return full ? "some" : "all";
    for (const [what, n] of wants) for (const p of places) p[what] = (p[what] ?? 0) + n;
    codes.forEach((c, i) => { d.by[c] = places[i + 1]!; });
    this.ctx.storage.kv.put("day", d); return "ok";
  }

  private histories() { return this.sql.exec<{ n: number }>(`SELECT count(*) AS n FROM there WHERE sort = 'history'`).one().n; }
  private live() { return this.sql.exec<{ n: number }>(`SELECT count(*) AS n FROM there WHERE live > ?`, Date.now()).one().n; }
  /** One more is about to be opened, live until then at the latest (a history: 0), and should be gone `at` that time. Answers why not. */
  async open(sort: Sort, o: string, live: number, at: number, from: From): Promise<"ok" | "full today" | "too many links"> {
    if (sort === "history" && this.histories() >= HISTORIES_MAX) return "full today";
    const many = () => sort === "link" && this.live() >= LINKS_LIVE * this.room; if (many()) return "too many links";
    if (await this.use({ [sort]: 1, rows: ROWS_OPEN }, from) !== "ok") return "full today";
    if (many()) return "too many links";   // another one was opened while the codes were made
    this.sql.exec(`INSERT INTO there (o, sort, at, live) VALUES (?, ?, ?, ?)`, o, sort, at + ALARM_AGAIN, live);
    return "ok";
  }
  /** A link has ended: another one may be live. */
  ended(o: string) { this.sql.exec(`UPDATE there SET live = 0 WHERE o = ?`, o); }
  gone(o: string) { this.sql.exec(`DELETE FROM there WHERE o = ?`, o); }
  /** Somebody is about to write so many rows, this one's own among them. */
  rows(n: number, from: From) { return this.use({ rows: n + 1 }, from); }

  /** Looks at those that should be gone by now. Their own alarm has done it already, or was lost. Answers what somebody has to know. */
  async sweep(): Promise<string | null> {
    this.today();   // yesterday's codes go
    for (const { o, sort } of this.sql.exec<{ o: string; sort: Sort }>(`SELECT o, sort FROM there WHERE at < ? ORDER BY at LIMIT ?`, Date.now(), SWEEP).toArray()) {
      let next: number | null;
      try { next = sort === "link" ? await this.env.LINKS.get(this.env.LINKS.idFromString(o)).check() : await this.env.HISTORIES.get(this.env.HISTORIES.idFromString(o)).check(); }
      catch (e) { console.error(e); next = Date.now() + DAY; }   // tomorrow again, after the others
      if (next === null) this.gone(o); else this.sql.exec(`UPDATE there SET at = ? WHERE o = ?`, next + ALARM_AGAIN, o);
    }
    const n = this.histories(); return n >= HISTORIES_WARN ? `${n} of ${HISTORIES_MAX} histories: at ${HISTORIES_MAX} nobody can open a new one (HISTORIES_MAX in worker/limits.ts)` : null;
  }
}
