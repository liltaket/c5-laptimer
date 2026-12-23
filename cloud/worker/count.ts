import { DurableObject } from "cloudflare:workers";
import { LINKS_PER_DAY } from "./limits";

/** One for the whole server: how many links were opened today. It knows nothing else about them. */
export class Count extends DurableObject<Env> {
  take(): boolean {
    const day = new Date().toISOString().slice(0, 10), kv = this.ctx.storage.kv;
    const was = kv.get<{ day: string; n: number }>("links"), n = was?.day === day ? was.n : 0;
    if (n >= LINKS_PER_DAY) return false;
    kv.put("links", { day, n: n + 1 });
    return true;
  }
}
