# Default Voice Pack (`no_NO-talesyntese-medium`)

Standalone offline callout pack chosen as the default voice (`no_NO-talesyntese-medium`, Piper ONNX, open license). Times use fast racing phrasing (`"12 4"`, no `"komma"`/`"point"`).

## Files
- `build_pack.py` — reproducible generator (builds `voice_no_48k.mp3`/`.json` by default, optional `--names ...` to bake club pilot names).
- `callout-player.js` — dependency-free Web Audio API player with FIFO queue, iOS unlock, chime, `"12 4"` phrasing, optional custom pilot clip slots, and offline GPS-to-region helper.
- `voice_no_48k.mp3` + `voice_no_48k.json` — default offline sprite (335.7 KiB, 94 clips, 48 kbps mono MP3).

## Flash placement (measured on `lora-gate-link`)
| Target | Free space | `voice_no_48k` |
|---|---:|---:|
| Timer C5 `ota_0` | 749.6 KiB | fits directly (~45%) |
| Base station S3 `app0` | 213.5 KiB | too tight |
| Base station S3 `spiffs` (`0x160000`) | 1,408.0 KiB | fits trivially (~24%) |

## Integration contract
- Coordinate web UI integration in `web/index.html` and firmware asset serving separately.
- **Suggested HTTP endpoints** (served with `Cache-Control: public, max-age=86400` + `ETag`):
  - `GET /voice/pack.mp3` — active sprite (default: `voice_no_48k.mp3`)
  - `GET /voice/pack.json` — matching timestamp manifest
  - Optional future: `GET/PUT/DELETE /api/voice/pilot/<seat>` — custom pilot name clip (~2–3 KiB each) uploaded from a Pilot Manager UI; player falls back cleanly to `Pilot 1–8` in the default voice if missing.
  - Optional future: expose `lat`/`lon` in `timer.gps` JSON (`firmware/src/gps_nmea.cpp` already parses `latDeg` and `lonDeg`) for automatic region pack suggestion when online.
- **Timer buzzer stays off.**
