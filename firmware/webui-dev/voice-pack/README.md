# Voice packs

What the page says without internet: numbers, lap calls and race
announcements, as one MP3 sprite and a JSON manifest per voice.

| Files | Voice | Model and licence |
|---|---|---|
| `voice_no.*` (174 KiB) | Norwegian, the default | Piper `no_NO-talesyntese-medium`, trained on a CC0 dataset |
| `voice_sv.*` (201 KiB) | Swedish | [Alma](https://huggingface.co/yeagersthlm/piper-voice-sv-alma) by Daniel Nylander, CC BY 4.0; synthesized and compressed |
| `voice_en.*` (163 KiB) | English (US) | Piper `en_US-joe-medium`, trained on a CC0 dataset |

`build_pack.py` makes them (`--voices`, and `--names` to bake in pilot names).
Numbers above 19 are composed from the tens and the ones. Mono MP3 at a
variable bit rate, which every browser decodes; the base station keeps up to
240 KiB.

## How the page gets one

The player is part of `web/index.html`. The page uses, in order: the voice
picked in this browser (or its uploaded file), the pack on the base station
(`GET /voice/pack.{json,mp3}`, kept in flash: `basestation/README.md`), or the
default voice. Voices are downloaded from GitHub when the device has internet,
kept in the browser and handed to the base station. The download is pinned to
the commit that added the files (`VOICE_PACKS` in `web/index.html`): move the
pin after rebuilding the packs.

The timer buzzer stays off.
