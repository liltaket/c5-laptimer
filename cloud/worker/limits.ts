// What one link, and the whole server, may use. They bound the cost: see README.md.
const MIN = 60_000, HOUR = 60 * MIN;
export const DAY = 24 * HOUR;

export const BODY_MAX = 48 * 1024;        // bytes in one request
export const BATCH_LAPS = 100;            // laps put or taken out in one request
export const LAPS_MAX = 2000;             // laps a link holds
export const LAP_WRITES_MAX = 6000;       // laps written or taken out over a link's life
export const BATCHES_MAX = 5000;          // requests over a link's life: about 7 a minute for 12 hours
export const SESSIONS_MAX = 40;           // "new session" presses, timer restarts, practice to race and back
export const PILOTS_MAX = 64;
export const ROUNDS_MAX = 100;
export const VIEWERS_MAX = 50;            // at the same time
export const LINKS_PER_DAY = 500;         // new links, all pilots together

export const LIVE_MAX = 12 * HOUR;        // a link ends this long after it was opened,
export const IDLE_MAX = 3 * HOUR;         // or this long after the pilot's page was last heard
export const KEEP = 7 * DAY;              // an ended link can still be read, then everything is deleted
export const VIEWER_SILENT = 2 * MIN;     // a viewer that has not pinged for so long has left

export const ALARM_AGAIN = HOUR;          // after a deletion that failed
export const SWEEP = 300;                 // looked at in one day, of those whose alarm was lost

// A history: kept until its pilot deletes it, so all of them together are bounded too.
export const HISTORIES_PER_DAY = 100;
export const HISTORIES_MAX = 2000;            // all there are; raised by hand
export const HISTORY_LAPS = 40_000;           // years of flying
export const HISTORY_SESSIONS = 5000;
export const SESSION_LAPS = 2000;             // of one pilot in one session: one row
export const HISTORY_ROWS_DAY = 5000;         // rows written in a day; a day of flying takes a few hundred
export const TRACKS_MAX = 100;
export const DONGLES_MAX = 4;                 // keys that write,
export const RECOVERIES_MAX = 3;              // and links that open the history without one
export const UNUSED = 30 * DAY;               // a history that never got a lap,
export const DORMANT = 730 * DAY;             // or that nobody has opened or added to
