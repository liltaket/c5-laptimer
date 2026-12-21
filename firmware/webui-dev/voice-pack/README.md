# Default Voice Pack (`no_NO-talesyntese-medium`)

Standalone offline callout pack chosen as the default voice (`no_NO-talesyntese-medium`, Piper ONNX, open license). Times use fast racing phrasing (`"12 4"`, no `"komma"`/`"point"`).

## Files
- `build_pack.py` — reproducible generator (builds `voice_no_48k.mp3`/`.json` by default, optional `--names ...` to bake club pilot names).
- `voice_no_48k.mp3` + `voice_no_48k.json` — default offline sprite (335.7 KiB, 94 clips, 48 kbps mono MP3).

## How the page gets it
The player is part of `web/index.html`. The page uses, in order: a pack saved
in the browser, the pack on the base station (`GET /voice/pack.{json,mp3}`,
kept in flash: `basestation/README.md`), or this default pack, downloaded from
GitHub when the device has internet and then handed to the base station. The
download is pinned to the commit that added the files (`DEFAULT_PACK` in
`web/index.html`): move the pin after rebuilding the pack.

Race announcements are spoken by the browser's own voice. The timer buzzer
stays off.
