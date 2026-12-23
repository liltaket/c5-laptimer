import { DurableObject } from "cloudflare:workers";
import { ALARM_AGAIN, READS, ROWS_CHUNK } from "./limits";

/** Who asks: their address, and the network it is in. Never stored. */
export type From = readonly [address: string, network: string];
export type Run = <T extends Record<string, SqlStorageValue>>(query: string, ...x: SqlStorageValue[]) => T[];

/** The day limits are counted for: it ends at midnight UTC. */
export const today = () => new Date().toISOString().slice(0, 10);

/** Something that is kept for a while and then deleted. Its age is looked at whenever somebody asks for it, when its own
 * alarm rings, and once a day by Count, which knows of all there are: so no lost alarm keeps it alive. */
export abstract class Kept<Head extends { left: number }> extends DurableObject<Env> {
  protected get kv() { return this.ctx.storage.kv; }
  protected head() { return this.kv.get<Head>("head"); }

  // What is written and read is counted, and paid for from what the whole server may use in a day, a piece at a time:
  // `left` in the head is what remains of the last piece. The last request may use a little more; the next one makes up for it.
  private used = 0;
  protected readonly run: Run = <T extends Record<string, SqlStorageValue>>(query: string, ...x: SqlStorageValue[]) => { const c = this.ctx.storage.sql.exec<T>(query, ...x), all = c.toArray(); this.used += c.rowsWritten + c.rowsRead / READS; return all; };
  protected keep(h: Head) { h.left -= Math.ceil(this.used) + 1; this.used = 0; this.kv.put("head", h); }
  /** For a request that changed nothing but has read a lot. */
  protected settle() { const h = this.head(); if (h) this.keep(h); }
  /** Who was told that there is no more, and on which day: "all" when nobody gets more. Only in memory, for as long as it is asked
   * again and again: whoever goes on asking then costs one object's work and not two. */
  private refused = new Map<string, string>();
  /** False: no more today. Read head() again after it. */
  protected async buy(from: From): Promise<boolean> {
    const h = this.head(), n = ROWS_CHUNK - Math.min(0, h?.left ?? 0), day = today();
    if (this.refused.get("all") === day || this.refused.get(from[0]) === day) return false;
    const got = await this.env.COUNT.getByName("all").rows(n, from);
    if (got !== "ok") { if (this.refused.size > 1000) this.refused.clear(); this.refused.set(got === "all" ? "all" : from[0], day); return false; }
    const now = this.head(); if (now) { now.left += n; this.keep(now); }
    return true;
  }

  /** When its age next asks for something, */
  protected abstract due(h: Head): number;
  /** and what: afterwards it is deleted, or due later. */
  protected abstract ripe(h: Head): Promise<void>;

  /** Does what is due. Read head() again after it. */
  protected async aged() { for (let h = this.head(); h && Date.now() >= this.due(h); h = this.head()) await this.ripe(h); }
  protected async wake() { const h = this.head(); if (h) await this.ctx.storage.setAlarm(this.due(h)); }

  /** For Count: when to look again, null when there is nothing here. */
  async check(): Promise<number | null> { await this.aged(); await this.wake(); const h = this.head(); return h ? this.due(h) : null; }

  override async alarm() {
    // An alarm that keeps failing is given up after a few tries, so a failure sets a new one.
    try { await this.aged(); await this.wake(); } catch (e) { console.error(e); await this.ctx.storage.setAlarm(Date.now() + ALARM_AGAIN); }
  }

  /** Everything goes, the alarm too. */
  protected async forget() {
    await this.ctx.storage.deleteAll();
    try { await this.env.COUNT.getByName("all").gone(this.ctx.id.toString()); } catch (e) { console.error(e); }   // Count finds out by itself
  }
}
