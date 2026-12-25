// What one link, and the whole server, may use. They bound the cost: see README.md.
const MIN = 60_000, HOUR = 60 * MIN;
export const DAY = 24 * HOUR;

export const BODY_MAX = 96 * 1024;        // bytes in one request: 100 rounds and 100 laps take about 40 KiB
export const BATCH_LAPS = 100;            // laps put or taken out in one request
export const LAPS_MAX = 2000;             // laps a link holds
export const BATCHES_MAX = 3000;          // requests over a link's life: each of its laps alone, and one a minute for 12 hours
export const SESSIONS_MAX = 40;           // "new session" presses, timer restarts, practice to race and back
export const PILOTS_MAX = 64;
export const ROUNDS_MAX = 100;
export const VIEWERS_MAX = 10;            // at the same time
export const LINKS_LIVE = 3;              // links that have not ended, of everybody together; the variable ROOM multiplies it
export const SESSION_LAPS = 2000;         // of one pilot in one session: one row

export const LIVE_MAX = 12 * HOUR;        // a link ends this long after it was opened, however quiet the pilot's page is
export const KEEP = 7 * DAY;              // an ended link can still be read, then everything is deleted
export const VIEWER_SILENT = 2 * MIN;     // a viewer that has not pinged for so long has left

export const ALARM_AGAIN = HOUR;          // after a deletion that failed
export const SWEEP = 300;                 // looked at in one day, of those whose alarm was lost

// A history: kept until its pilot deletes it, so all of them together are bounded too.
export const HISTORIES_MAX = 1000;            // all there are; raised by hand,
export const HISTORIES_WARN = 800;            // and from here on the server says so every day
export const HISTORY_LAPS = 40_000;           // years of flying
export const HISTORY_SESSIONS = 5000;
export const TRACKS_MAX = 100;
export const DONGLES_MAX = 4;                 // keys that write,
export const RECOVERIES_MAX = 3;              // and links that open the history without one
export const UNUSED = 30 * DAY;               // so long a history without a lap is kept unused,
export const FEW_LAPS = 10, FEW = 90 * DAY;   // one with fewer laps than this,
export const DORMANT = 730 * DAY;             // and any other
export const SAME_START = HOUR;               // two computers that say when a timer was started mean the same start, when they differ by less
export const DELETED = 60 * DAY;              // so long laps flown before a deletion are refused, whoever still has them

/** What may be used in a day (UTC): by all together, from one address (an IPv6 user's /64), and from the network around it (IPv4 /24,
 * IPv6 /48). A prototype for one group, who may all sit behind one address: so that is given as much as everybody. Cloudflare's free
 * plan gives an account 100,000 rows written a day, for everything in it. The variable ROOM multiplies all of it. */
export const A_DAY = {
  link: [8, 8, 8],                        // new links
  history: [100, 5, 15],                  // new histories
  rows: [6000, 6000, 6000],               // rows written
} as const;
export const READS = 50;                      // rows read that cost as much as one written
export const ROWS_CHUNK = 100;                // a link or a history takes so many at a time;
export const DEBT = 2000;                     // deleting something from a history goes on so far beyond the day's room,
export const ROWS_OPEN = 20;                  // and one takes these to be opened, ended and deleted
