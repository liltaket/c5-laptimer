# Voice packs

The page speaks with the browser's own voice. These packs hold the same words
(numbers, lap calls, race announcements) as one MP3 sprite and a JSON manifest
per voice, for a browser that cannot speak.

| Files | Voice | Model and licence |
|---|---|---|
| `voice_en.*` (207 KiB) | English (US), the backup voice | Piper `en_US-joe-medium`, trained on a CC0 dataset |
| `voice_no.*` (174 KiB) | Norwegian, not used; kept for later | Piper `no_NO-talesyntese-medium`, trained on a CC0 dataset |

`build_pack.py` makes them (`--voices`, and `--names` to bake in pilot names).
Numbers above 19 are composed from the tens and the ones. Mono MP3 at a
variable bit rate, which every browser decodes. An MP3 may take 212,992 bytes
(208 KiB) of the base station's flash; `build_pack.py` refuses a larger one.

## When the page uses one

The player is part of `web/index.html`. It uses the pack when the browser has
no speech, no English or Swedish voice, or its speech has just failed. The pack
comes from the base station (`GET /voice/pack.{json,mp3}`, kept in flash:
`basestation/README.md`), or, on a station without the backup voice, from
GitHub: the browser keeps it and hands it to the station. The download is pinned to the
commit that added the files (`VOICE_PACKS` in `web/index.html`): move the pin
after rebuilding a pack. `BACKUP_VOICE` there picks which one.

A pilot without a recording is "pilot 3", by channel. With heats that number would be
another person each round, so the pack then gives the lap without a name.

The timer buzzer stays off.
