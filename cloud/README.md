# Live links and pack reports

A pilot shares a link, and friends see the laps as they are flown. The base station has no internet and needs none: the
pilot's browser, which has the timer's page open, sends the laps. Everything on the timer works without this server.

| Folder | What |
|---|---|
| `worker/` | The server: a Cloudflare Worker, and one Durable Object for each link |
| `site/` | The pages: `/l` a live link, `/r` a pack report, `/h` a history, `/` what is kept |
| `page/` | What the timer's page takes in: `share.js` sends, `view.js` says what to send |
| `prototype/` | The timer's page over its mock, with a history put into it, and invented pilots |

```
npm ci
npm run check               # types, and the tests in the Workers runtime
node test/browser.mjs       # the whole way in Chrome, about a minute
npm run prototype           # http://127.0.0.1:8085/
```

Not deployed anywhere. `wrangler.jsonc` has no address, and publishes none.

## Putting it on an address

Everything goes through one command, which can only reach the account it is told. Log in once with `npx wrangler login`, and
write by hand which account and address are meant, in `~/.config/c5-laptimer/cloud.json`:

```
{"account": "<account id>", "name": "<the account's name>", "address": "c5-laptimer-cloud.<subdomain>.workers.dev"}
```

```
npm run deploy -- <account id>              # check, deploy this commit, open, then try the address with laps that are deleted after
npm run deploy -- <account id> --close      # answers "closed", keeps everything; deploy again to open
npm run deploy -- <account id> --back       # the commit that ran before; a closed server stays closed
npm run deploy -- <account id> --remove     # the server and everything stored, for good; only in a terminal
```

- It shows the account's name and the address. It stops, with nothing done, if the id or the name is not the one in the file.
- What it deploys is a commit, as Git has it. `--close` takes the one that runs, whatever lies in the folder.
- It is done when `/api/state` answers with that very commit, open or closed, three times in a row.
- Whatever wrangler would ask about takes a terminal, with the output shown there and not piped on: `--back`, `--remove`, and any
  deploy to a domain of its own. Otherwise wrangler answers yes by itself. `--remove` asks twice, here and in wrangler.
- The first deploy makes up the secret `CODES` (see "What is stored"). Only Cloudflare has it. Without it the server stays closed.
- Stopped halfway, by Ctrl-C too, it takes its temporary folder away, with the secret of a first deploy in it.
- `--dry-run` with any of them changes nothing.
- The subdomain is chosen once, under Workers in Cloudflare's dashboard, before the first deploy.
- For a domain of its own, which must be a zone in the same account, write it as `address` and deploy.
- **The address at workers.dev is never turned off.** Links and recovery links to it are out there, and one server answers at
  every address with the same laps. So never change the account, its subdomain or the server's name after the first link.
- The timer's page takes "closed" as a busy server: laps wait in the browser.
- `--back` cannot go past a new entry in `migrations`, and never touches what is stored.
- `node tools/live-check.mjs https://…` tries an address at any time. It takes one of the day's links.
- On the paid plan, set a spending limit for Durable Objects first. `limits.cpu_ms` belongs to that plan; the free one stops at
  10 ms anyway.
- `npm run dev` needs a line `CODES=` with 32 characters or more in `.dev.vars`.

### Histories are closed

Only live links and pack reports are open. `HISTORY` in `wrangler.jsonc` is empty, so every request for a history gets 503 `closed`,
and none can be made. `"open"` opens them, and nothing else does. The line about histories on the start page (`site/index.html`)
comes with it, in the same commit: a test sees to that. The tests and the prototype run with histories open.

To do before they open: a lap that the timer doubts (`unsure`) is stored with its mark, but the history's page is not told, and still
counts it as a best lap.

## For the timer's page

`web/js/livelink.js` has `page/share.js` (without `export`) and `shareView()` from `page/view.js`, and a Share button that
uses them. `const CLOUD = "";` in the page is the server's address: empty, there is no button. `prototype/history-ui.js` shows one way to use the rest.

```js
const share = makeShare({base: "https://…", read: k => keepRead(k), write: (k, text) => keepWrite(k, text), say: draw});
const v = shareView(); if (v) share.sync(v);
```

- `read` and `write` keep text in the browser; `write(k, null)` removes it. The key to the link is in it: show it nowhere.
- `sync(view)` may be called as often as you like, at least every few seconds while something is shared. It compares, and
  sends what differs, at most once a second. It never waits and never throws because of the network.
- **Never call `sync` with a view that is not read yet.** A lap missing from it, outside its `holes`, is taken out of the
  link. `shareView()` returns null then.
- `start()` makes a link. `end()` stops it, friends can still read it. `erase()` deletes it from the server. `forget()`
  clears this browser only. `retry()` tries now, for the browser's `online` event.
- After `start()` the link before is among `old` in the state, until the server has deleted it. `erase(id)` deletes it now.
- With several tabs one sends. What the pilot does in any of them counts: that tab takes over, and the others show it.
- `end()` waits for coverage, but not for room: when the server takes no more laps the link ends without them.
- `qrPath(qr)` is the path of an SVG with `viewBox="0 0 n n"`, dark on light, with a margin of four dots around it.

`say(state)` is called at every change:

| Field | |
|---|---|
| `step` | `off`, `opening`, `live`, `ending`, `ended`, `erasing`, or `stopped`: the server refused, `why` says what |
| `waiting`, `since` | the last try failed, and when that began. Show it. |
| `why` | while waiting: `busy` when the server answered, empty without coverage. When stopped: `gone`, `key`, … When ended: empty if the pilot did it, `time` after twelve hours, `full` (a new link has room), `room` when the day's was used up |
| `left` | laps not yet on the server |
| `lost` | laps that never got there before the link ended. Show it: a new link gets what the page still has. |
| `url`, `qr` | the link, null or empty until the first answer |
| `ends`, `watching` | UTC in ms, and how many friends are looking |
| `old` | earlier links the server still has: `{id, gone, erasing}`; `gone` is when it has deleted them by itself |

The view, times in ms on the timer's own clock:

| Field | |
|---|---|
| `s` | the session. Another one, at another timer too, is shown instead of the last; its laps stay. |
| `boot` | which start of which timer. Each timer numbers its own starts, so two can have the same number: the page puts the timer's id before it (`startOf`), here and first in `s` and in the laps' ids. The number alone, when the dongle does not name the timer: then two with the same cannot be told apart |
| `now` | the timer's clock now |
| `age` | how long ago the timer said so. Friends see "No signal" when it is more than 2.5 minutes. |
| `kind`, `max` | `practice` or `race`; a lap longer than `max` is none, so the running clock stops there |
| `pilots` | `{k, name, ch, c}`: a key, the name, the channel, the colour 0–7 |
| `rounds` | `{k, n, final, by, laps, mins, heat, start, end, who}`, empty in practice; `end` is null while it runs. The latest 100 go up. |
| `laps` | `{id, p, ms, at, r, unsure}`: an id that never changes, the pilot's key, the lap, when it ended, the round's key. `unsure`: the timer doubts a pass that the lap begins or ends with (`doubt` in `/api/state`), and nobody has kept it. Friends see a "?", and it is nobody's best. A lap that is not here any more goes away for friends too |
| `holes` | `[[from, to], …]` where the page may lack passes: a lap that touches one is neither changed nor taken out |

### The history

The same uploader, a second one, with the pilot's history instead of a link. Laps go up once a minute at most.

```js
const past = makeShare({base, kind: "history", gap: 60000, beat: 0, read, write, say});
const v = historyView(names, leg); if (v?.laps.length) past.sync(v);
```

- `start()` makes a history. Its `keys()`, `{id, key}`, go to the dongle at once; `url` in the state is the recovery link:
  show it until the pilot has saved it, then `saved()`.
- `use(id, key)` takes the one the dongle has. **Only when the pilot says so on this computer**: the dongle may be borrowed.
  Never while laps for another history wait (`left`), and never `start()` then: they would be lost.
- `why: "gone"`: the history was deleted, and laps for it are dropped. `start()` makes a new one; its key then takes the old
  one's place on the dongle, but never that of another history.
- `names`: the pilots who are kept, in lower case. Nobody is kept before the pilot has chosen.
- **`names` and `leg` belong to one history.** Forget both as soon as `keys().id` is another: a friend's dongle is not for your laps.
- `leg`: `{n, from, track}`, the track `{k, name, place}` or null, from when on the timer's clock, and how many were before
  it since the timer started. Laps are only compared on one track with the timer in one place: when it is moved, `place`
  goes up. Never choose a track without the pilot.
- `why: "key"`: the dongle's key was changed. The recovery link opens the history again.

The session goes up as one for each date flown on, by the computer's calendar. The timer's start (`boot`) goes with it: the first
computer that tells of a start sets its clock, on the server's time, so a pass counts once whoever tells and whatever their clocks say.

The dongle has to keep 22 + 43 characters and give them only over USB, to its own page: no `Access-Control-Allow-Origin`,
and no answer to a request for another host name. `prototype/run.mjs` plays that part at `/dongle`.

A pack report needs no server and no upload: open `/r#` + `packHash({name, ch, c, at, laps, unsure})` from `site/laps.js`.
`unsure` is true for a lap that the timer doubts, as in the view: "?" in the report, and neither the best nor the worst.

## The server's answers

The page sends JSON as `text/plain`, so the browser does not ask first with a second request.

| Request | |
|---|---|
| `POST /api/links` `{v: 1}` | 201 `{id, key, url, qr, ends, gone}` |
| `POST /api/links/:id` `{v, key, n, tag, now, age, set, put, del, end}` | 200 `{n, ends, watching}` |
| `POST /api/links/:id/erase` `{v, key}` | 200 |
| `GET /api/links/:id/live` | WebSocket: all there is, then what is new. A friend can only listen. |
| `POST /api/history` `{v: 1}` | 201 `{id, key, url}`; `url` is the recovery link |
| `POST /api/history/:id` | as for a link, with `track` and `start: {k, at}` in `set`, which goes with every batch: laps without it have no names; 200 `{n}` |
| `POST /api/history/:id/look` `{key}` | tracks, and every session with its laps |
| `POST /api/history/:id/change` `{key, track, move, drop, forget}` | a track's name, a session's track, `{s, name, from, to}`: one pilot's laps in a session to delete, or a pilot |
| `POST /api/history/:id/renew` `{key, what}` | a new key: `dongle`, or with a recovery key also `recovery`, and `all`, which stops every other key |
| `POST /api/history/:id/erase` `{key}` | 200 |
| `GET /api/state` | `{state, commit, history}`: `open`, `closed` or `no secret`, what runs, and whether histories are `open` or `closed` |

400 not understood, 403 wrong key, 404 gone, 409 another number expected (`n` is the last one taken), 410 ended, 413 too
large or full, 429 too often, 503 closed (all of it, or histories), or no more room today.

`del` says where a lap is: `{id, s, p}`. It is taken out before `put` is put in.

Batches are numbered. One that is sent again is answered again and counts once; it does not change until it is answered.

## Who can do what

- The link's id is 128 random bits after the `#`, so the request for the page does not carry it. Whoever has the link can read.
- Writing takes the key, 256 other random bits that only the pilot's browser has. The server keeps its SHA-256.
- A history opens with the dongle's key or a recovery link. Both read, add, change and delete. Only a recovery link makes another
  recovery link or stops the other keys; a dongle's key can only be replaced by its own next one. So whoever has the dongle cannot
  shut its owner out. They can delete.
- A dongle's new key takes the old one's place when it is first used, so one that is lost on its way locks nobody out.
- Any page may call the server; the address it comes from proves nothing. Only the key does.
- Names are text: checked, shortened, and never put into a page as HTML.

## What is stored

- Pilots' names and channels, laps with their time, and rounds.
- When the link was opened, last heard and ended, and the SHA-256 of its key.
- How many links and histories were opened today, the internal number of each, and when it should be gone.
- Until midnight UTC, how much each address and its network has used today, under two codes of four characters. They are made with
  the date and a secret that is not stored with them. The address itself is never stored.
- **Whoever has that secret and what is stored** can try every IPv4 address in seconds and find which ones used the server that day.
  That is whoever runs the Cloudflare account and changes the server to give it out; Cloudflare itself sees every address anyway.
- A history: the chosen pilots' names, laps with their time, tracks' names, when the timer was started, and hashes of its keys. It stays until the
  pilot deletes it, or two years after it was last used; with fewer than 10 laps 90 days, without any 30.
- For 60 days, that a pilot was deleted from it or from a session, the pilot as a code: whoever guesses the name can check it.
  Another computer may still have the laps: those flown before the deletion are refused. One that comes with them later brings them back.

Nothing before the pilot shares or keeps. A link ends when the pilot ends it, or 12 hours after it was opened. A quiet one goes on:
the pilot may be without coverage, and friends see since when. Seven days later all of it is deleted; the pilot can delete it at once.
Gone from the site at once. Cloudflare's own backups last up to 30 days, also those of the codes above.

Age is looked at with every request for a link or a history, by its own alarm, and once a day (`crons`) for those nobody
visits whose alarm was lost. One that could not be deleted is tried again an hour later. No accounts, cookies or statistics.

If the browser's storage is cleared while a link is live, the pilot can no longer end or delete it: it does so itself.

## Limits

All in `worker/limits.ts`. A link: 2,000 laps, 5,000 requests, 50 friends at once. A request: 96 KiB and 100 laps. A history:
40,000 laps, 100 tracks, 4 dongles and 3 recovery links; 1,000 histories in all. 9,600 laps take about 0.4 MB. A full link
ends with `full`; sharing again makes a new one.

From 800 histories on the daily run (`crons`) says so and fails, which Cloudflare's dashboard shows: raise `HISTORIES_MAX`. Several
strangers together can still fill all of them, with ten invented laps in each. Then nobody gets a new history; those there are go on.

In a day (`A_DAY`):

| | Everybody | One address | Its network |
|---|---|---|---|
| New links | 500 | 20 | 60 |
| New histories | 100 | 5 | 15 |
| Rows written | 72,000 | 24,000 | 48,000 |

- An address is an IPv4 address or an IPv6 /64, its network the /24 or /48 around it.
- 50 rows read count as one written. An evening with 8 pilots and 768 laps took 2,900 in a test, history included: that is 25 such
  evenings for everybody, 16 behind one phone network, 8 behind one address.
- When it is used up the server answers 503, and laps wait in the browser until midnight UTC. Ending and deleting still work.
- Cloudflare's free plan gives an account 100,000 rows written a day, for everything in it: the rest is for deleting.
- On the paid plan, raise all of it with the variable `ROOM`.

From one address, a minute: 5 new links, 90 requests, 60 connections (`wrangler.jsonc`; Cloudflare counts these for each of its
locations, and not exactly).

**Not limited here:** the free plan also gives an account 100,000 requests a day to the server and as many to its objects, and one
that is refused counts too. A link or a history that has been told there is no more today remembers it, so whoever goes on asking
costs one of each and not two; at 90 requests a minute one address can still use them all up. Only a
rule in front of the server stops those, and a rule needs a zone: at workers.dev there can be none. On a domain of its own it
is one rate-limiting rule, on `/api/`, by address, at most 10 in 10 seconds. Two such addresses together still reach the
ceiling, and the address at workers.dev is not behind it. So keep the server in an account with nothing else in it.
