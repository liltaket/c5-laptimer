# Live links and pack reports

A pilot shares a link, and friends see the laps as they are flown. The base station has no internet and needs none: the
pilot's browser, which has the timer's page open, sends the laps. Everything on the timer works without this server.

| Folder | What |
|---|---|
| `worker/` | The server: a Cloudflare Worker, and one Durable Object for each link |
| `site/` | The pages: `/l` a live link, `/r` a pack report, `/h` a history, `/` only the name |
| `page/` | What the timer's page takes in: `share.js` sends, `view.js` says what to send |
| `return/`, `pack/` | The way back from Spotify, and the pack report: pages on GitHub Pages, not part of the server |
| `prototype/` | The timer's page over its mock, with a history put into it, and invented pilots |

```
npm ci
npm run check               # types, and the tests in the Workers runtime
node test/browser.mjs       # the whole way in Chrome, about a minute
node test/return.mjs        # the way back from Spotify, in Chrome
node test/pack.mjs          # the pack report on GitHub Pages, in Chrome
npm run prototype           # http://127.0.0.1:8085/
```

`wrangler.jsonc` has no address, and publishes none. It is a prototype for one group: only who has the code opens a link, and the limits are
small. See "Closed to others" and "Limits".

## Putting it on an address

Everything goes through one command, which can only reach the account it is told. Log in once with `npx wrangler login`, and
write by hand which account and address are meant, in `~/.config/c5-laptimer/cloud.json`:

```
{"account": "<account id>", "name": "<the account's name>", "address": "c5-laptimer-cloud-<ending>.<subdomain>.workers.dev"}
```

Make up the ending, 6 to 20 small letters and digits. The name and the subdomain can be found out; with the ending nobody can guess the address.

```
npm run deploy -- <account id>              # check, deploy this commit, open, then try the address with laps that are deleted after
npm run deploy -- <account id> --off        # nobody is at the address any more, keeps everything; deploy again to open
npm run deploy -- <account id> --close      # answers "closed", keeps everything; deploy again to open
npm run deploy -- <account id> --back       # the commit that ran before; a closed server stays closed
npm run deploy -- <account id> --remove     # the server and everything stored, for good; only in a terminal
```

- It shows the account's name and the address. It stops, with nothing done, if the id or the name is not the one in the file.
- What it deploys is a commit, as Git has it. `--close` takes the one that runs, whatever lies in the folder.
- **When somebody hammers the address, `--off`.** A server that is closed is still asked, and every request counts. One without an
  address is not. `--close`, `--back` and a deploy give it its address again. Only at workers.dev.
- It is done when `/api/state` answers with that very commit, open or closed, and the front page is there, three times in a row.
- Whatever wrangler would ask about takes a terminal, with the output shown there and not piped on: `--back`, `--remove`, and any
  deploy to a domain of its own. Otherwise wrangler answers yes by itself. `--remove` asks twice, here and in wrangler.
- The first deploy makes up two secrets, `CODES` (see "What is stored") and `OPENING`. Without both the server stays closed. Only
  Cloudflare has the first. The second is the code that opens a link: it is written to `~/.config/c5-laptimer/opening-code`, readable only
  by you, as one line, `https://<address>/#<code>`, and shown nowhere.
- For a new code delete that file and deploy. The old one opens nothing more; links that are live go on.
- Stopped halfway, by Ctrl-C too, it takes its temporary folder away, with the secret of a first deploy in it.
- `--dry-run` with any of them changes nothing.
- The subdomain is chosen once, under Workers in Cloudflare's dashboard, before the first deploy.
- For a domain of its own, which must be a zone in the same account, write it as `address` and deploy.
- Links to the address are out there, and one server answers at every address with the same laps. So never change the account, its
  subdomain or the server's name after the first link, and turn the address off only in need.
- The timer's page takes "closed" as a busy server: laps wait in the browser.
- `--back` cannot go past a new entry in `migrations`, and never touches what is stored.
- `node tools/live-check.mjs https://… --code-file ~/.config/c5-laptimer/opening-code` tries an address at any time. It takes one of the
  day's links, needs a place for a live one, and asks about 270 times.
- On the paid plan, set a spending limit for Durable Objects first. `limits.cpu_ms` belongs to that plan; the free one stops at
  10 ms anyway.
- `npm run dev` needs the lines `CODES=`, with 32 characters or more, and `OPENING=`, with 16 letters and digits or more, in `.dev.vars`.

### Closed to others

- A link is opened only with the code. It is checked before any object is asked. Friends need only the link.
- The front page says the name and nothing more, no address lists links, and every answer tells search engines to stay away.
- When the server opens for everybody, the front page must say what is kept (see "What is stored"), and the limits must grow.

### Histories are closed

Only live links and pack reports are open. `HISTORY` in `wrangler.jsonc` is empty, so every request for a history gets 503 `closed`,
and none can be made. `"open"` opens them, and nothing else does. A line about histories on the start page (`site/index.html`)
comes with it, in the same commit: a test sees to that. The tests and the prototype run with histories open.

To do before they open: making one takes no code yet, only a link does. A lap that the timer doubts (`unsure`) is stored with its mark, but the history's page is not told, and still
counts it as a best lap.

## The way back from Spotify

Somebody who connects the timer's page to Spotify is sent back by Spotify, and only to an https address. The timer's page is http. So
`return/` is a page on GitHub Pages that sends them on: `https://liltaket.github.io/c5-laptimer/return/`. It is files only, and stores nothing.

- It takes `?code=…&state=<host>~<random>`, or `?error=…` with the same `state`, and goes to `http://<host>/#spotify?code=…&state=…`. What
  comes after `#` is sent to no server.
- It goes only to a host in the list in `return/site/return.js`: the addresses a dongle and a timer give themselves. Everything else
  gets a line of text.
- The timer's page makes `state`, and must check that what comes back is its own. The code is worth nothing without the PKCE verifier,
  which stays in that page.
- The page also holds the privacy policy (`#privacy`) and the terms (`#terms`) that the timer's page links to before somebody connects.
  Spotify's Developer Terms ask for both: section V, points 11 and 12. They must be true, so change them together with what the timer's page
  keeps in the browser, asks Spotify for, or loads from elsewhere.
- The policy and the terms name the person who runs the page and the app at Spotify, and an address to write to. Until both are filled in,
  the page says `[NAME]` and `[ADDRESS]`, and `--publish` stops. Once published they stay in the history of `gh-pages`, also after `--remove`.
- GitHub Pages takes no headers from us. The content policy, no-referrer and noindex are `<meta>` in the page. What a `<meta>` cannot say:
  - `frame-ancestors`: the script stops when the page is inside another one. It shows nothing worth stealing and has nothing to press.
  - `no-store`: a browser may keep the page for ten minutes, under the address with the code. The history keeps that address anyway.
- The address goes into each person's app at Spotify as Redirect URI, letter for letter. So it must not change.

```
npm run pages -- return --publish     # try it here, put this commit's files on the branch gh-pages, and compare what the address serves with them
npm run pages -- return --remove      # the page goes
```

`--dry-run` changes nothing on GitHub. It needs `gh auth login`. The branch `gh-pages` has a history of its own and holds `.nojekyll` and the
folders in `tools/pages-files.mjs`, nothing else of this repository. Whatever more lies there, such as another page of ours, is left alone.
The first time Pages is turned on for that branch, and with the last page gone it is turned off.

## The pack report

One pilot's pack, as a page of its own: `https://liltaket.github.io/c5-laptimer/pack/#` + `packHash({name, ch, c, at, laps, unsure})` from
`site/pack.js`. `unsure` is true for a lap that the timer doubts, as in the view below: "?" in the report, and neither the best nor the worst.

- Everything is in the part after `#`, which a browser sends to nobody. The page asks its own folder for its files and nobody for anything
  else, and `test/pack.mjs` fails if it does. Whoever has the link can read it, and there is nothing to delete.
- `tools/pages-files.mjs` says which files it is: `pack/index.html`, and the same scripts, style and font that the server has for `/r`. That one stays,
  for the links that are already shared.
- The one here has no mark, in the page or in the picture.
- What the server says in headers and GitHub Pages cannot: the content policy, no-referrer and noindex are `<meta>` in the page. Without
  `frame-ancestors` another page can show a report inside it. It learns nothing by that, and there is nothing to press but the picture. Without
  `nosniff` a browser may guess what a file is. Fonts are kept for ten minutes, not a year.

```
npm run pages -- pack --publish
npm run pages -- pack --remove
```

## For the timer's page

`web/js/livelink.js` has `page/share.js` (without `export`) and `shareView()` from `page/view.js`, and a Share button that
uses them. The server's address is pasted in Settings and kept as `link` in the dongle's list, `https` only: with none, there is no button. `prototype/history-ui.js` shows one way to use the rest.

```js
const share = makeShare({base: "https://…", read: k => keepRead(k), write: (k, text) => keepWrite(k, text), say: draw});
share.start(code);   // the first time in this browser; after that share.start()
const v = shareView(); if (v) share.sync(v);
```

- `read` and `write` keep text in the browser; `write(k, null)` removes it. The key to the link is in it: show it nowhere.
- `sync(view)` may be called as often as you like, at least every few seconds while something is shared. It compares, and
  sends what differs, at most once a second. It never waits and never throws because of the network.
- **Never call `sync` with a view that is not read yet.** A lap missing from it, outside its `holes`, is taken out of the
  link. `shareView()` returns null then.
- `start(code)`: the browser keeps the code, for this `base` only: another server is never sent it. A wrong one is forgotten,
  and `start()` without one asks nothing. How it is typed does not matter, large or small, with or without dashes.
- **The code belongs in this browser and nowhere else**, not on the dongle: whoever is on its network can read what it keeps.
- `base` is where new links are opened. A link that is open, and earlier ones, stay with the server they were opened on, so make the
  uploader also when there is no address any more but a link is still kept.
- It never asks more than 1,800 times a day, whatever goes wrong. A refusal is waited for as long as the server says, also over a reload.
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
| `code` | this browser has a code. Without one ask for it before `start(code)` |
| `why` | while waiting: `busy` when the server answered, `today` when it takes no more laps before midnight UTC, empty without coverage. When stopped: `code` (none, or a wrong one: ask for it), `today` (no more today), `links` (as many are live as there may be), `closed`, `gone`, `key`, … When ended: empty if the pilot did it, `time` after twelve hours, `full` (a new link has room), `room` when the day's was used up |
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

A pack report needs no server and no upload: see [The pack report](#the-pack-report).

## The server's answers

The page sends JSON as `text/plain`, so the browser does not ask first with a second request.

| Request | |
|---|---|
| `POST /api/links` `{v: 1, code}` | 201 `{id, key, url, qr, ends, gone}` |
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

400 not understood, 403 wrong key (`key`) or code (`code`), 404 gone, 409 another number expected (`n` is the last one taken), 410 ended, 413 too
large or full, 429 too often, 503 closed (all of it, or histories), `full today`, or `too many links`. `Retry-After` says for how long there
is no use in asking: until midnight UTC when the day is full.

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

All in `worker/limits.ts`. Three links live at once. A link: 2,000 laps, 3,000 requests, 10 friends at once. A request: 96 KiB and 100
laps. A history: 40,000 laps, 100 tracks, 4 dongles and 3 recovery links; 1,000 histories in all. 9,600 laps take about 0.4 MB. A full
link ends with `full`; sharing again makes a new one.

From 800 histories on the daily run (`crons`) says so and fails, which Cloudflare's dashboard shows: raise `HISTORIES_MAX`. Several
strangers together can still fill all of them, with ten invented laps in each. Then nobody gets a new history; those there are go on.

In a day (`A_DAY`):

| | Everybody | One address | Its network |
|---|---|---|---|
| New links | 8 | 8 | 8 |
| New histories (closed) | 100 | 5 | 15 |
| Rows written | 6,000 | 6,000 | 6,000 |

- An address is an IPv4 address or an IPv6 /64, its network the /24 or /48 around it. One group may sit behind one address, so that gets
  as much as everybody.
- 50 rows read count as one written.
- When it is used up the server answers 503, and laps wait in the browser until midnight UTC. Ending and deleting still work.
- For more, raise all of it, and the links that are live, with the variable `ROOM`.

From one address, a minute: 5 new links, 90 requests, 20 connections (`wrangler.jsonc`; Cloudflare counts these for each of its
locations, and not exactly).

What the pages do by themselves, as a part of what Cloudflare's free plan gives an account in a day:

| | Free in a day | An evening | One page gone mad | All of them |
|---|---|---|---|---|
| Requests to the server | 100,000 | 0.9 % | 1.8 % | 17 % |
| Requests to its objects | 100,000 | 1.2 % | 1.8 % | 19 % |
| Rows written | 100,000 | 2.6 % | 6 % | 6.5 % |
| Rows read | 5,000,000 | 0.1 % | 0.4 % | under 8 % |
| Time of the objects | 13,000 GB-s | under 1 % | under 2 % | under 19 % |

- An evening: 8 pilots, 768 laps in three hours, 10 friends. In a test it took 923 requests and 2,552 rows.
- Gone mad: the page asks for a whole day, as often as it can. A pilot's stops at 1,800 requests, a friend's at 100 connections.
- All of them: each of the day's 8 links from another browser that goes mad, and 30 friends who do too.
- Time is reckoned as a whole second for each request. Cloudflare measured about 0.04 s, in ten minutes with 360 laps and 10 friends.
- Files and pages wake no server, and Cloudflare does not count them.

**Not limited here:** whoever has the address can ask 100,000 times in a day, and one that is refused counts too. Then every
server in the account stands still until midnight UTC, not only this one. They cannot open a link, write, or use up the rows. Only a rule in
front of the server stops those requests, and a rule needs a zone: at workers.dev there can be none. So nobody but friends gets the
address, and `--off` takes it away. On a domain of its own it is one rate-limiting rule, on `/api/`, by address, at most 10 in 10 seconds.
Two such addresses together still reach the ceiling, and the address at workers.dev is not behind it. An account with nothing else in it
keeps the harm here.
