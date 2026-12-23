import { DurableObject } from "cloudflare:workers";

/** One for the links and one for the histories: how many were opened today, and how many there are. It knows nothing else about them. */
export class Count extends DurableObject<Env> {
  private read() { return this.ctx.storage.kv.get<{ day: string; n: number; all: number }>("opened") ?? { day: "", n: 0, all: 0 }; }
  take(perDay: number, max = Infinity): boolean {
    const day = new Date().toISOString().slice(0, 10), was = this.read(), n = was.day === day ? was.n : 0;
    if (n >= perDay || was.all >= max) return false;
    this.ctx.storage.kv.put("opened", { day, n: n + 1, all: was.all + 1 });
    return true;
  }
  /** One is deleted. */
  back() { const was = this.read(); this.ctx.storage.kv.put("opened", { ...was, all: Math.max(0, was.all - 1) }); }
}
