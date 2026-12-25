// The server side of the lap timer: live links. The pilot's page (served by the base station, without
// internet of its own) opens a link and sends laps to it; friends follow them at /l#<id>. README.md has the contract.
import { encode } from "uqr";
import { type Fail, secret } from "./history";
import type { From } from "./kept";
import { BODY_MAX, DAY, KEEP, LIVE_MAX, UNUSED } from "./limits";
import { Refused, isLinkId, readBatch, readChange, readKey, readNote } from "./wire";
export { Count } from "./count";
export { History } from "./history";
export { Link } from "./link";

const token = (bytes: number) => crypto.getRandomValues(new Uint8Array(bytes)).toBase64({ alphabet: "base64url", omitPadding: true });

// Any page may ask: every base station has the same address, so an Origin proves nothing. What gives a right is the key in the body.
const HEADERS = { "Access-Control-Allow-Origin": "*", "Cache-Control": "no-store", "X-Content-Type-Options": "nosniff", "X-Robots-Tag": "noindex" };
const answer = (status: number, body: unknown, more: Record<string, string> = {}) => Response.json(body, { status, headers: { ...HEADERS, ...more } });

/** The body as JSON, never reading more than allowed, whatever its length was said to be. */
async function readBody(req: Request): Promise<unknown> {
  if (Number(req.headers.get("Content-Length") ?? 0) > BODY_MAX) throw new Refused(413, "large");
  const parts: Uint8Array[] = []; let size = 0;
  if (req.body) for await (const part of req.body) {
    size += part.byteLength;
    if (size > BODY_MAX) throw new Refused(413, "large");
    parts.push(part);
  }
  try { return JSON.parse(await new Blob(parts).text()); } catch { throw new Refused(400, "bad", { what: "json" }); }
}

/** Who is asking, for the limits only: the address (an IPv6 user has a whole /64) and the network around it. */
export function caller(ip: string): From {
  if (!ip.includes(":")) return [ip, ip.split(".").slice(0, 3).join(".")];
  const [head = "", tail] = ip.split("::"), a = head.split(":").filter(Boolean), b = tail?.split(":").filter(Boolean) ?? [];
  const all = [...a, ...Array(tail === undefined ? 0 : Math.max(0, 8 - a.length - b.length)).fill("0"), ...b];
  return [all.slice(0, 4).join(":"), all.slice(0, 3).join(":")];
}

/** The QR code as rows of hex, the first dot in the highest bit: the page draws it itself. */
export function qrRows(text: string): { n: number; rows: string[] } {
  const { data, size } = encode(text, { ecc: "M", border: 0 });
  return { n: size, rows: data.map(row => { let x = 0n; for (const dot of row) x = x << 1n | (dot ? 1n : 0n); return x.toString(16); }) };
}

async function limited(rate: RateLimit, [key]: From) { if (!(await rate.limit({ key })).success) throw new Refused(429, "busy"); }

async function history(req: Request, env: Env, url: URL, from: From, id: string | undefined, act: string | undefined): Promise<Response> {
  if (req.method !== "POST") throw new Refused(405, "method");
  const link = (id: string, key: string) => `${url.origin}/h#${id}.${key}`;
  if (id === undefined) {
    await limited(env.OPEN_RATE, from);
    if ((await readBody(req) as { v?: unknown } | null)?.v !== 1) throw new Refused(400, "bad", { what: "v" });
    const id = token(16), key = secret(), recovery = secret(), past = env.HISTORIES.getByName(id);
    const may = await env.COUNT.getByName("all").open("history", past.id.toString(), 0, Date.now() + UNUSED, from); if (may !== "ok") throw new Refused(503, may);
    await past.open(key, recovery);
    return answer(201, { id, key, url: link(id, recovery) });
  }
  if (!isLinkId(id)) throw new Refused(404, "gone");
  await limited(act === undefined ? env.SEND_RATE : env.WATCH_RATE, from);
  const body = await readBody(req) as { key?: unknown; what?: unknown } | null, past = env.HISTORIES.getByName(id);
  const ok = <T extends { ok: boolean }>(r: T): Exclude<T, Fail> => { if (!r.ok) { const f = r as unknown as Fail; throw new Refused(f.status, f.why, f.n === undefined ? {} : { n: f.n }); } return r as Exclude<T, Fail>; };
  if (act === undefined) return answer(200, { n: ok(await past.push(readNote(body), from)).n });
  const key = readKey(body?.key);
  if (act === "look") return answer(200, ok(await past.look(key, from)).past);
  if (act === "change") { ok(await past.change(key, readChange(body), from)); return answer(200, {}); }
  if (act === "erase") { ok(await past.erase(key)); return answer(200, {}); }
  if (act === "renew") {
    const what = body?.what; if (what !== "dongle" && what !== "recovery" && what !== "all") throw new Refused(400, "bad", { what: "what" });
    const r = ok(await past.renew(key, what, from)); return answer(200, { ...(r.key ? { key: r.key } : {}), ...(r.recovery ? { url: link(id, r.recovery) } : {}) });
  }
  throw new Refused(404, "no such address");
}

/** The code that opens a link, however it is typed. */
const plain = (code: unknown) => typeof code === "string" && code.length < 100 ? code.toLowerCase().replace(/[^a-z0-9]/g, "") : "";
async function opens(code: unknown, env: Env) {
  const digest = (x: unknown) => crypto.subtle.digest("SHA-256", new TextEncoder().encode(plain(x)));
  return crypto.subtle.timingSafeEqual(await digest(code), await digest(env.OPENING));
}

/** Without its secrets the server stays closed: the codes of addresses would lead back to them, and anybody could open a link. */
const state = (env: Env) => (env.CODES as string | undefined ?? "").length < 32 || plain(env.OPENING).length < 16 ? "no secret" : env.CLOSED as string ? "closed" : "open";

/** Histories have a switch of their own, and are closed unless it says otherwise. */
const histories = (env: Env) => env.HISTORY as string | undefined === "open";

async function api(req: Request, env: Env): Promise<Response> {
  const url = new URL(req.url), [, , what, id, act, ...rest] = url.pathname.split("/"), is = state(env);
  if (what === "state" && id === undefined) return answer(200, { state: is, commit: env.COMMIT, history: is === "open" && histories(env) ? "open" : "closed" });   // what tools/deploy.mjs waits for
  if (is !== "open") { if (is !== "closed") console.error("The secret CODES or OPENING is missing or short"); throw new Refused(503, "closed"); }
  if (what === "history" && !histories(env)) throw new Refused(503, "closed");
  const from = caller(req.headers.get("CF-Connecting-IP") ?? "local");
  if (what === "history" && !rest.length) return history(req, env, url, from, id, act);
  if (what !== "links" || rest.length) throw new Refused(404, "no such address");

  if (id === undefined) {
    if (req.method !== "POST") throw new Refused(405, "method");
    await limited(env.OPEN_RATE, from);
    const body = await readBody(req) as { v?: unknown; code?: unknown } | null;
    if (body?.v !== 1) throw new Refused(400, "bad", { what: "v" });
    if (!await opens(body.code, env)) throw new Refused(403, "code");   // before any object is asked
    const link = token(16), key = token(32), stub = env.LINKS.getByName(link), now = Date.now();
    const may = await env.COUNT.getByName("all").open("link", stub.id.toString(), now + LIVE_MAX, now + LIVE_MAX + KEEP, from); if (may !== "ok") throw new Refused(503, may);
    const { ends, gone } = await stub.open(key);
    const page = `${url.origin}/l#${link}`;
    return answer(201, { id: link, key, url: page, qr: qrRows(page), ends, gone });
  }

  if (!isLinkId(id)) throw new Refused(404, "gone");
  const link = env.LINKS.getByName(id);
  if (act === "live") {
    if (req.headers.get("Upgrade") !== "websocket") throw new Refused(426, "websocket");
    await limited(env.WATCH_RATE, from);
    return link.fetch(req);
  }
  if (req.method !== "POST") throw new Refused(405, "method");
  if (act !== undefined && act !== "erase") throw new Refused(404, "no such address");
  await limited(env.SEND_RATE, from);
  const body = await readBody(req);
  const res = act === "erase" ? await link.erase(readKey((body as { key?: unknown } | null)?.key)) : await link.push(readBatch(body), from);
  if (!res.ok) throw new Refused(res.status, res.why, res.n === undefined ? {} : { n: res.n });
  return answer(200, { n: res.n, ends: res.ends, watching: res.watching });
}

/** For how long there is no use in asking again (s): what is used up comes back at midnight UTC. */
const wait = (why: string) => why === "full today" ? Math.ceil((DAY - Date.now() % DAY) / 1000) + 60 : why === "closed" ? 900 : why === "too many links" ? 600 : 60;

export default {
  async fetch(req, env): Promise<Response> {
    if (!new URL(req.url).pathname.startsWith("/api/")) return env.ASSETS.fetch(req);
    if (req.method === "OPTIONS") return new Response(null, { status: 204, headers: { ...HEADERS, "Access-Control-Allow-Methods": "POST", "Access-Control-Allow-Headers": "Content-Type", "Access-Control-Max-Age": "86400" } });
    try { return await api(req, env); } catch (e) {
      if (e instanceof Refused) return answer(e.status, { error: e.why, ...e.more }, e.status === 429 || e.status === 503 ? { "Retry-After": `${wait(e.why)}` } : {});
      console.error(e);
      return answer(500, { error: "fault" });
    }
  },
  /** Once a day, also while closed: what should be gone is gone. What somebody has to know makes it fail, after it is done: request
   * logs are off, and a failed run is what Cloudflare's dashboard shows all the same. */
  async scheduled(_, env) { const say = await env.COUNT.getByName("all").sweep(); if (say) { console.error(say); throw new Error(say); } },
} satisfies ExportedHandler<Env>;
