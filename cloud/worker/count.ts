import { DurableObject } from "cloudflare:workers";
import type { From } from "./kept";
import { A_DAY, ALARM_AGAIN, DAY, HISTORIES_MAX, ROWS_OPEN, SWEEP } from "./limits";

export type Sort = "link" | "history";
type What = keyof typeof A_DAY;
type Used = Partial<Record<What, number>>;
/** `by`: what each address and network has used, under a code made with the day's own random salt and so short that many
 * thousand addresses share it. It tells nobody's address, and is gone the day after. */
interface Day { day: string; salt: string; all: Used; by: Record<string, Used> }

/** One for the whole server: what has been used today, and all there is, by the object's number, which opens nothing. */
export class Count extends DurableObject<Env> {
  constructor(ctx: DurableObjectState, env: Env) {
    super(ctx, env);
    ctx.storage.sql.exec(`CREATE TABLE IF NOT EXISTS there (o TEXT PRIMARY KEY, sort TEXT NOT NULL, at INTEGER NOT NULL) WITHOUT ROWID`);   // at: when to look at it
  }
  private get sql() { return this.ctx.storage.sql; }
  private today(): Day {
    const day = new Date().toISOString().slice(0, 10), was = this.ctx.storage.kv.get<Day>("day"); if (was?.day === day) return was;
    const now = { day, salt: crypto.randomUUID(), all: {}, by: {} }; this.ctx.storage.kv.put("day", now); return now;
  }

  /** Uses all of it, or nothing when that is more than there is today. */
  private async use(want: Used, from: From): Promise<boolean> {
    const { salt } = this.today(), room = Number(this.env.ROOM) || 1, wants = Object.entries(want) as [What, number][];
    const codes = await Promise.all(from.map(async (x, i) => `${i} ${new Uint8Array(await crypto.subtle.digest("SHA-256", new TextEncoder().encode(`${salt} ${i} ${x}`))).toHex().slice(0, 4)}`));
    const d = this.today(), places = [d.all, ...codes.map(c => d.by[c] ?? {})];
    if (wants.some(([what, n]) => places.some((p, i) => (p[what] ?? 0) + n > A_DAY[what][i]! * room))) return false;
    for (const [what, n] of wants) for (const p of places) p[what] = (p[what] ?? 0) + n;
    codes.forEach((c, i) => { d.by[c] = places[i + 1]!; });
    this.ctx.storage.kv.put("day", d); return true;
  }

  /** One more is about to be opened, and should be gone `at` that time. */
  async open(sort: Sort, o: string, at: number, from: From): Promise<boolean> {
    if (sort === "history" && this.sql.exec<{ n: number }>(`SELECT count(*) AS n FROM there WHERE sort = 'history'`).one().n >= HISTORIES_MAX) return false;
    if (!await this.use({ [sort]: 1, rows: ROWS_OPEN }, from)) return false;
    this.sql.exec(`INSERT INTO there (o, sort, at) VALUES (?, ?, ?)`, o, sort, at + ALARM_AGAIN);
    return true;
  }
  gone(o: string) { this.sql.exec(`DELETE FROM there WHERE o = ?`, o); }
  /** Somebody is about to write so many rows, this one's own among them. */
  rows(n: number, from: From): Promise<boolean> { return this.use({ rows: n + 1 }, from); }

  /** Looks at those that should be gone by now. Their own alarm has done it already, or was lost. */
  async sweep() {
    this.today();   // yesterday's codes go
    for (const { o, sort } of this.sql.exec<{ o: string; sort: Sort }>(`SELECT o, sort FROM there WHERE at < ? ORDER BY at LIMIT ?`, Date.now(), SWEEP).toArray()) {
      let next: number | null;
      try { next = sort === "link" ? await this.env.LINKS.get(this.env.LINKS.idFromString(o)).check() : await this.env.HISTORIES.get(this.env.HISTORIES.idFromString(o)).check(); }
      catch (e) { console.error(e); next = Date.now() + DAY; }   // tomorrow again, after the others
      if (next === null) this.gone(o); else this.sql.exec(`UPDATE there SET at = ? WHERE o = ?`, next + ALARM_AGAIN, o);
    }
  }
}
