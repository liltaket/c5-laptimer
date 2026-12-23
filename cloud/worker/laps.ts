import { PILOTS_MAX, SESSION_LAPS } from "./limits";
import type { Run } from "./kept";
import type { Lap, Place } from "./wire";

/** There is no room: what was begun in the same transaction is undone. */
export class Full extends Error {}
/** r: the lap's round, left out in practice. */
type Row = [id: string, at: number, ms: number, r?: string];

/** Laps, one row for each pilot in a session: a request costs few rows, however many laps are in it. */
export class Laps {
  constructor(private readonly run: Run) {}
  make() { this.run(`CREATE TABLE flown (s TEXT NOT NULL, p TEXT NOT NULL, laps TEXT NOT NULL, PRIMARY KEY (s, p)) WITHOUT ROWID`); }

  private read(s: string, p: string) { return new Map((JSON.parse(this.run<{ laps: string }>(`SELECT laps FROM flown WHERE s = ? AND p = ?`, s, p)[0]?.laps ?? "[]") as Row[]).map(l => [l[0], l])); }
  /** Is there anything of this session, or of this pilot in it? */
  has(s: string, p?: string) { return (p === undefined ? this.run(`SELECT 1 FROM flown WHERE s = ? LIMIT 1`, s) : this.run(`SELECT 1 FROM flown WHERE s = ? AND p = ?`, s, p)).length > 0; }

  /** Those of one session, or of all, in the order flown. */
  each(s?: string): { s: string; p: string; laps: Lap[] }[] {
    type Text = { s: string; p: string; laps: string };
    return (s === undefined ? this.run<Text>(`SELECT s, p, laps FROM flown`) : this.run<Text>(`SELECT s, p, laps FROM flown WHERE s = ?`, s))
      .map(x => ({ s: x.s, p: x.p, laps: (JSON.parse(x.laps) as Row[]).map(([id, at, ms, r]) => ({ id, s: x.s, p: x.p, ms, at, r: r ?? "" })).sort((a, b) => a.at - b.at) }));
  }

  /** Takes laps out, then puts laps in; one that is there already takes its own place. Answers how many more there are. Within a transaction. */
  change(del: Place[], put: Lap[]): number {
    const rows = new Map<string, { s: string; p: string; was: number; laps: Map<string, Row>; touched: boolean }>();
    const row = ({ s, p }: Place) => { let r = rows.get(`${s} ${p}`); if (!r) { const laps = this.read(s, p); rows.set(`${s} ${p}`, r = { s, p, was: laps.size, laps, touched: false }); } return r; };
    for (const d of del) { const r = row(d); if (r.laps.delete(d.id)) r.touched = true; }
    for (const l of put) { const r = row(l); r.laps.set(l.id, l.r ? [l.id, l.at, l.ms, l.r] : [l.id, l.at, l.ms]); r.touched = true; }
    let more = 0;
    for (const { s, p, was, laps, touched } of rows.values()) {
      if (!touched) continue;
      if (laps.size > SESSION_LAPS) throw new Full();
      if (laps.size) this.run(`INSERT INTO flown (s, p, laps) VALUES (?, ?, ?) ON CONFLICT DO UPDATE SET laps = excluded.laps`, s, p, JSON.stringify([...laps.values()]));
      else this.run(`DELETE FROM flown WHERE s = ? AND p = ?`, s, p);
      if (!was && this.run(`SELECT 1 FROM flown WHERE s = ?`, s).length > PILOTS_MAX) throw new Full();
      more += laps.size - was;
    }
    return more;
  }
}
