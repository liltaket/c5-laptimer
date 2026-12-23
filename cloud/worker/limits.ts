// What one link, and the whole server, may use. They bound the cost: see README.md.
const MIN = 60_000, HOUR = 60 * MIN, DAY = 24 * HOUR;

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
