import { DurableObject } from "cloudflare:workers";
import { ALARM_AGAIN, DAY, HISTORIES_MAX, HISTORIES_PER_DAY, LINKS_PER_DAY, SWEEP } from "./limits";

export type Sort = "link" | "history";
interface Day { day: string; link: number; history: number }

/** One for the whole server: how many were opened today, and all there are, by the object's number, which opens nothing. */
export class Count extends DurableObject<Env> {
  constructor(ctx: DurableObjectState, env: Env) {
    super(ctx, env);
    ctx.storage.sql.exec(`CREATE TABLE IF NOT EXISTS there (o TEXT PRIMARY KEY, sort TEXT NOT NULL, at INTEGER NOT NULL) WITHOUT ROWID`);   // at: when to look at it
  }
  private get sql() { return this.ctx.storage.sql; }
  private today(): Day { const day = new Date().toISOString().slice(0, 10), was = this.ctx.storage.kv.get<Day>("day"); return was?.day === day ? was : { day, link: 0, history: 0 }; }

  /** One more is about to be opened, and should be gone `at` that time. */
  open(sort: Sort, o: string, at: number): boolean {
    const d = this.today();
    if (d[sort] >= (sort === "link" ? LINKS_PER_DAY : HISTORIES_PER_DAY)) return false;
    if (sort === "history" && this.sql.exec<{ n: number }>(`SELECT count(*) AS n FROM there WHERE sort = 'history'`).one().n >= HISTORIES_MAX) return false;
    d[sort]++; this.ctx.storage.kv.put("day", d);
    this.sql.exec(`INSERT INTO there (o, sort, at) VALUES (?, ?, ?)`, o, sort, at + ALARM_AGAIN);
    return true;
  }
  gone(o: string) { this.sql.exec(`DELETE FROM there WHERE o = ?`, o); }

  /** Looks at those that should be gone by now. Their own alarm has done it already, or was lost. */
  async sweep() {
    for (const { o, sort } of this.sql.exec<{ o: string; sort: Sort }>(`SELECT o, sort FROM there WHERE at < ? ORDER BY at LIMIT ?`, Date.now(), SWEEP).toArray()) {
      let next: number | null;
      try { next = sort === "link" ? await this.env.LINKS.get(this.env.LINKS.idFromString(o)).check() : await this.env.HISTORIES.get(this.env.HISTORIES.idFromString(o)).check(); }
      catch (e) { console.error(e); next = Date.now() + DAY; }   // tomorrow again, after the others
      if (next === null) this.gone(o); else this.sql.exec(`UPDATE there SET at = ? WHERE o = ?`, next + ALARM_AGAIN, o);
    }
  }
}
