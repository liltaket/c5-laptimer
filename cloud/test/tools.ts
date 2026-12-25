// What the tests share: the real Worker and the real uploader, with a network and a clock the test holds.
import { exports } from "cloudflare:workers";
import { expect, vi } from "vitest";
import { makeShare, type State, type View } from "../page/share.js";
import { type Got, take } from "../site/laps.js";
import type { News } from "../worker/wire";

/** What opens a link: the tests' own, in vitest.config.ts. */
export const CODE = "only-for-all-the-tests";

export const BASE = "https://laps.example";
let caller = 0;
/** Each user of the server from their own network, or the limits would stop the tests. */
export const newCaller = () => `10.${++caller >> 8}.${caller & 255}.1`;
/** What a new address gets that asks so many times. The local limits count by the clock's minute: when that has turned meanwhile, another address asks again. */
export const inOneMinute = async <T>(times: number, ask: (ip: string) => Promise<T>) => { for (;;) { const ip = newCaller(), minute = Math.floor(Date.now() / 60_000), got: T[] = []; for (let i = 0; i < times; i++) got.push(await ask(ip)); if (Math.floor(Date.now() / 60_000) === minute) return got; } };
export const call = (path: string, init: RequestInit = {}, ip = newCaller()) =>
  exports.default.fetch(new Request(BASE + path, { ...init, headers: { ...init.headers, "CF-Connecting-IP": ip } }));
export const post = (path: string, body: unknown, ip?: string) => call(path, { method: "POST", body: typeof body === "string" ? body : JSON.stringify(body) }, ip);

export interface Opened { id: string; key: string; url: string; qr: { n: number; rows: string[] }; ends: number; gone: number }
export async function open(): Promise<Opened> {
  const r = await post("/api/links", { v: 1, code: CODE });
  expect(r.status).toBe(201);
  return r.json();
}
export const T0 = 1_790_000_000_000;
export const lap = (n: number, more = {}) => ({ id: `7.0:${n}`, s: "p7.0", p: "ada", ms: 12_000 + n, at: T0 + n * 13_000, r: "", ...more });
/** Where it is, to take it out. */
export const at = (l: { id: string; s: string; p: string }) => ({ id: l.id, s: l.s, p: l.p });
export const set = (more = {}) => ({ s: "p7.0", kind: "practice", max: 60_000, rounds: [], pilots: [{ k: "ada", name: "Ada", ch: "R1", c: 0 }], ...more });
export const batch = (l: Opened, n: number, more = {}) => ({ v: 1, key: l.key, n, tag: `t${n}`, now: T0 + 1_000_000, age: 0, put: [], del: [], ...more });

/** A friend's phone: what it has been sent, and what it would show after it. */
export class Friend {
  news: News[] = []; closed: number | null = null; private got: Got = { set: null, laps: new Map(), off: 0, seen: 0, ended: null };
  get laps() { return new Map([...this.got.laps].map(([id, l]) => [id, l.ms])); }
  get who() { return new Map([...this.got.laps].map(([id, l]) => [id, l.p])); }
  get all() { return this.got.laps; }
  get ended() { return this.got.ended; }
  get name() { return this.got.set?.pilots[0]?.name ?? ""; }
  constructor(readonly ws: WebSocket) {
    ws.addEventListener("message", e => {
      if (e.data === "pong") return;
      const m = JSON.parse(e.data as string) as News; this.news.push(m); take(this.got, m);
    });
    ws.addEventListener("close", e => { this.closed = e.code; });
    ws.accept();
  }
  static async at(id: string, ip = newCaller()) {
    const r = await call(`/api/links/${id}/live`, { headers: { Upgrade: "websocket" } }, ip);
    expect(r.status).toBe(101);
    const f = new Friend(r.webSocket!);
    await vi.waitFor(() => expect(f.news.length > 0 || f.closed !== null).toBe(true));
    return f;
  }
}

/** The pilot's page: a browser's storage, a clock that moves only when told, and a network that can be cut. */
export class Page {
  store = new Map<string, string>(); time = T0; skew = 0;   // skew: how wrong somebody has set the clock
  timers: { at: number; fn: () => void }[] = []; states: State[] = [];
  net: "on" | "off" | "deaf" = "on";      // deaf: the request arrives, its answer does not
  sent: any[] = []; ip = newCaller(); failing = ""; base = BASE;
  answer: (() => Response) | null = null; asked = 0; hosts: string[] = [];   // what the server would say, instead of what it says; and how many requests there were
  held: Promise<void> | null = null;      // answers come only after this
  private under = 0;                      // requests not answered yet
  share: ReturnType<typeof makeShare> = this.load();
  kind: "links" | "history" = "links";
  load(): ReturnType<typeof makeShare> {   // as a reload of the page does: only the storage is left
    this.timers = [];
    return this.share = makeShare({
      base: this.base, ...(this.kind === "history" ? { kind: "history" as const, gap: 60_000, beat: 0 } : {}), read: k => this.store.get(k) ?? null, write: (k, t) => { if (t === null) this.store.delete(k); else this.store.set(k, t); },
      say: s => this.states.push(s), now: () => this.time + this.skew, tick: () => this.time, later: (fn, ms) => this.timers.push({ at: this.time + ms, fn }),
      ask: async (url, init) => { this.under++; this.asked++; this.hosts.push(new URL(url as string).host); try {
        if (this.answer) return this.answer();
        if (this.net === "off") throw new TypeError("Failed to fetch");
        if (new URL(url as string).pathname === this.failing) return new Response('{"error":"fault"}', { status: 500 });
        const body = JSON.parse(init!.body as string); this.sent.push(body);
        const r = await post(new URL(url as string).pathname, body, this.ip);
        await this.held;
        if (this.net === "deaf") throw new TypeError("network lost");
        return r;
      } finally { this.under--; } },
    });
  }
  get state() { return this.states.at(-1)!; }
  /** Lets time pass, a step at a time, with every request answered in between. */
  async pass(ms: number) {
    const to = this.time + ms;
    for (;;) {
      await scheduler.wait(0);
      while (this.under) await scheduler.wait(2);
      await scheduler.wait(0);   // what follows from the answer
      const next = this.timers.filter(t => t.at <= to).sort((a, b) => a.at - b.at)[0];
      if (!next) break;
      this.timers.splice(this.timers.indexOf(next), 1);
      this.time = Math.max(this.time, next.at); next.fn();
    }
    this.time = to;
  }
  async open() { this.share.start(CODE); await this.pass(100); expect(this.state.step).toBe("live"); return new URL(this.state.url).hash.slice(1); }
}
/** The page of a pilot who keeps a history. */
export function keeper(from?: Page) { const p = new Page(); p.kind = "history"; if (from) { p.store = from.store; p.time = from.time; } p.load(); return p; }
/** Ada's laps as the timer's page has them: numbers of 13 s laps, on a timer started at T0 - 1000 s. */
export const view = (page: Page, laps: number[], more: Partial<View> = {}): View => ({
  s: "p7.0", boot: 7, now: 1_000_000 + page.time - T0, kind: "practice", max: 60_000, rounds: [], pilots: [{ k: "ada", name: "Ada", ch: "R1", c: 0 }],
  laps: laps.map(n => ({ id: `7.0:${n}`, p: "ada", ms: 12_000 + n, at: 1_000_000 + n * 13_000 })), ...more,
});
