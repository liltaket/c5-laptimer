import { DurableObject } from "cloudflare:workers";
import { ALARM_AGAIN } from "./limits";

/** Something that is kept for a while and then deleted. Its age is looked at whenever somebody asks for it, when its own
 * alarm rings, and once a day by Count, which knows of all there are: so no lost alarm keeps it alive. */
export abstract class Kept<Head> extends DurableObject<Env> {
  protected get kv() { return this.ctx.storage.kv; }
  protected get sql() { return this.ctx.storage.sql; }
  protected head() { return this.kv.get<Head>("head"); }
  protected keep(h: Head) { this.kv.put("head", h); }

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
