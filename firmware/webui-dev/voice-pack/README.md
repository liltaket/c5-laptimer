# Voice packs

The page speaks with the browser's own voice. These packs hold the same words
(numbers, lap calls, race announcements) as one MP3 sprite and a JSON manifest
per voice, for a browser that cannot speak well.

| Files | Voice | Model and licence |
|---|---|---|
| `voice_en.*` (199 KiB) | English (US), the backup voice | [Kokoro-82M](https://huggingface.co/hexgrad/Kokoro-82M), voice Heart, Apache-2.0 |
| `voice_no.*` (174 KiB) | Norwegian, not used; kept for later | Piper `no_NO-talesyntese-medium`, trained on a CC0 dataset |

`build_pack.py` makes them (`--voices`). Numbers above 19 are composed from the
tens and the ones. In English the words are said quickly and one by one, and the
page leaves the pauses between them. The digits have a second clip each, `t_0` to
`t_9`, where the voice falls, for the end of a time. Mono MP3 at a
variable bit rate, which every browser decodes. An MP3 may take 212,992 bytes
(208 KiB) of the base station's flash; `build_pack.py` refuses a larger one.

## When the page uses one

The player is `web/js/voice.js`. It uses the pack when the browser has
no speech, no English or Swedish voice or only a robotic one, or its speech has just failed. The pack
comes from the base station (`GET /voice/pack.{json,mp3}`, kept in flash:
`basestation/README.md`), or, on a station without the backup voice, from
GitHub: the browser keeps it and hands it to the station. The download is pinned to the
commit that added the files (`VOICE_PACKS` in `web/js/`): move the pin
after rebuilding a pack. `BACKUP_VOICE` there picks which one.

The pack has no names. A browser on a computer without a good voice of its own
can make them in the same voice, once the user has let it fetch what that takes:
114 MB in the browser's storage, about 100 MB on the way (`web/js/names.js`).

| Fetched, with a fixed version and checksum | Licence |
|---|---|
| `kokoro` model and voice Heart, from `onnx-community/Kokoro-82M-v1.0-ONNX` on Hugging Face | Apache-2.0 |
| word list and reading model, from `KittenML/kitten-tts-2-nano` on Hugging Face | Apache-2.0 |
| `onnxruntime-web` 1.31.1, from jsDelivr | MIT |

The names stay in the browser. Until one is made, a pilot without a recording is
"pilot 3", by channel. With heats that number would be
another person each round, so the pack then gives the lap without a name.

The timer buzzer stays off.
