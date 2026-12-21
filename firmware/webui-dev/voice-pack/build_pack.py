#!/usr/bin/env python3
"""Build the default Norwegian voice pack (no_NO-talesyntese-medium, Piper ONNX).

Generates a single MP3 sprite + JSON manifest with tight 30 ms guard silence,
racing-style number callouts ("12 4", no "komma"), and optional custom pilot names.

Usage:
    uv run --no-project --with piper-tts --with numpy python3 build_pack.py
    uv run --no-project --with piper-tts --with numpy python3 build_pack.py --names Bruno Marcus Emma Kalle
"""
import argparse
import json
import subprocess
import tempfile
import wave
from pathlib import Path

import numpy as np
from piper import PiperVoice

OUT_DIR = Path(__file__).resolve().parent
MODEL_DIR = Path.home() / ".cache" / "piper-voices"
MODEL_NAME = "no_NO-talesyntese-medium.onnx"

NO_NUMS = [
    "null", "en", "to", "tre", "fire", "fem", "seks", "sju", "åtte", "ni",
    "ti", "elleve", "tolv", "tretten", "fjorten", "femten", "seksten", "sytten", "atten", "nitten",
    "tjue", "tjueen", "tjueto", "tjuetre", "tjuefire", "tjuefem", "tjueseks", "tjuesju", "tjueåtte", "tjueni",
    "tretti", "trettien", "trettito", "trettitre", "trettifire", "trettifem", "trettiseks", "trettisju", "trettiåtte", "trettini",
    "førti", "førtien", "førtito", "førtitre", "førtifire", "førtifem", "førtiseks", "førtisju", "førtiåtte", "førtini",
    "femti", "femtien", "femtito", "femtitre", "femtifire", "femtifem", "femtiseks", "femtisju", "femtiåtte", "femtini",
]


def build_vocab(names: list[str]) -> dict[str, str]:
    clips: dict[str, str] = {}
    for i in range(1, 9):
        clips[f"pilot_{i}"] = f"Pilot {NO_NUMS[i]}."
    clips["lap"] = "Runde."
    for i in range(1, 11):
        clips[f"lap_{i}"] = f"Runde {NO_NUMS[i]}."
    for n, word in enumerate(NO_NUMS):
        clips[f"n_{n}"] = f"{word}."
    clips.update({
        "n_60": "seksti.", "n_70": "sytti.", "n_80": "åtti.", "n_90": "nitti.",
        "oh": "null.",
        "minute": "minutt.", "minutes": "minutter.",
        "holeshot": "Holeshot!",
        "fastest_lap": "Raskeste runde!",
        "best_lap": "Beste runde.",
        "new_record": "Ny rekord!",
        "race_start": "Start!",
        "go": "Kjør!",
        "finished": "Mål!",
        "leader": "Leder.",
    })
    for nm in names:
        clean = nm.strip()
        if clean:
            key = "name_" + "".join(c if c.isalnum() else "_" for c in clean.lower()).strip("_")
            clips[key] = f"{clean}."
    return clips


def write_wav_s16(path: Path, samples: np.ndarray, sr: int) -> None:
    pcm = np.clip(samples * 32767.0, -32768, 32767).astype(np.int16)
    with wave.open(str(path), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(sr)
        w.writeframes(pcm.tobytes())


def decode_mp3(mp3_path: Path, wav_path: Path) -> tuple[np.ndarray, int]:
    subprocess.run(["lame", "--decode", "--quiet", str(mp3_path), str(wav_path)], check=True)
    with wave.open(str(wav_path), "rb") as w:
        sr = w.getframerate()
        raw = w.readframes(w.getnframes())
    return np.frombuffer(raw, dtype=np.int16).astype(np.float32) / 32768.0, sr


def trim_and_normalize(x: np.ndarray, sr: int, thresh_db: float = -44.0) -> np.ndarray:
    x = np.asarray(x, dtype=np.float32).copy()
    win = max(1, int(sr * 0.008))
    n_blk = len(x) // win
    if n_blk == 0:
        return x
    rms = np.sqrt(np.mean(x[: n_blk * win].reshape(n_blk, win) ** 2, axis=1) + 1e-12)
    active = np.flatnonzero(rms > (10 ** (thresh_db / 20.0)))
    if len(active) == 0:
        return x
    start = max(0, active[0] * win - int(sr * 0.010))
    end = min(len(x), (active[-1] + 1) * win + int(sr * 0.022))
    y = x[start:end].copy()

    cur_rms = float(np.sqrt(np.mean(y**2) + 1e-12))
    y *= (10 ** (-18.0 / 20.0)) / cur_rms
    peak = float(np.max(np.abs(y)))
    cap = 10 ** (-2.5 / 20.0)
    if peak > cap:
        y *= cap / peak

    fi = min(len(y) // 2, int(sr * 0.005))
    fo = min(len(y) // 2, int(sr * 0.009))
    if fi > 1:
        y[:fi] *= np.linspace(0.0, 1.0, fi, dtype=np.float32)
    if fo > 1:
        y[-fo:] *= np.linspace(1.0, 0.0, fo, dtype=np.float32)
    return y


def first_hit(x: np.ndarray) -> int:
    hits = np.flatnonzero(np.abs(x) > (10 ** (-48.0 / 20.0)))
    return int(hits[0]) if len(hits) else 0


def encode_sprite(wavs: dict[str, np.ndarray], sr: int, bitrate: int, out_mp3: Path, tmp: Path):
    lead = np.zeros(int(sr * 0.045), dtype=np.float32)
    guard = np.zeros(int(sr * 0.030), dtype=np.float32)
    chunks = [lead]
    raw_spans = {}
    cur = len(lead)
    fa = None
    for k, y in wavs.items():
        raw_spans[k] = (cur, cur + len(y))
        if fa is None:
            fa = cur + first_hit(y)
        chunks.extend([y, guard])
        cur += len(y) + len(guard)

    wav_in = tmp / f"{out_mp3.stem}.wav"
    write_wav_s16(wav_in, np.concatenate(chunks), sr)
    subprocess.run(
        [
            "lame", "--quiet", "--cbr",
            "-b", str(bitrate),
            "-m", "m",
            "--resample", "24",
            "--noreplaygain",
            "-q", "0",
            str(wav_in),
            str(out_mp3),
        ],
        check=True,
    )
    dec, dec_sr = decode_mp3(out_mp3, tmp / f"{out_mp3.stem}_dec.wav")
    scale = dec_sr / sr
    delay = first_hit(dec) - int((fa or 0) * scale)
    dur = len(dec) / dec_sr
    spans = {
        k: [round(max(0.0, (a * scale + delay) / dec_sr - 0.004), 3),
            round(min(dur, (b * scale + delay) / dec_sr + 0.004), 3)]
        for k, (a, b) in raw_spans.items()
    }
    return spans, round(dur, 3), out_mp3.stat().st_size


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--names", nargs="*", default=[], help="Optional pilot names to bake into the sprite")
    ap.add_argument("--bitrates", nargs="*", type=int, default=[48], help="CBR MP3 bitrates (kbps)")
    args = ap.parse_args()

    model_path = MODEL_DIR / MODEL_NAME
    if not model_path.exists():
        raise SystemExit(f"Missing {model_path} — download no_NO-talesyntese-medium.onnx from rhasspy/piper-voices")

    voice = PiperVoice.load(str(model_path))
    vocab = build_vocab(args.names)
    wavs: dict[str, np.ndarray] = {}
    sr = 22050
    for k, text in vocab.items():
        chunks = list(voice.synthesize(text))
        sr = chunks[0].sample_rate
        wavs[k] = trim_and_normalize(np.concatenate([c.audio_float_array for c in chunks]), sr)

    with tempfile.TemporaryDirectory() as td:
        tmp = Path(td)
        for br in args.bitrates:
            out_mp3 = OUT_DIR / f"voice_no_{br}k.mp3"
            out_json = OUT_DIR / f"voice_no_{br}k.json"
            spans, dur, nbytes = encode_sprite(wavs, sr, br, out_mp3, tmp)
            manifest = {
                "id": f"no_talesyntese_{br}k",
                "lang": "no",
                "voice": "no_NO-talesyntese-medium",
                "format": "mp3",
                "bitrateKbps": br,
                "sampleRate": 24000,
                "style": "12_4",
                "file": out_mp3.name,
                "durationSec": dur,
                "bytes": nbytes,
                "clips": spans,
            }
            out_json.write_text(json.dumps(manifest, separators=(",", ":")))
            print(f"Wrote {out_mp3.name}: {nbytes:,} B ({nbytes/1024:.1f} KiB), {dur:.1f}s, {len(spans)} clips")


if __name__ == "__main__":
    main()
