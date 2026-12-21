#!/usr/bin/env python3
"""Build the voice packs the page offers (Piper TTS): Norwegian (the default),
Swedish and US English.

Each is one MP3 sprite and a JSON manifest of clip times, holding everything
the page says: numbers, lap calls and race announcements. Numbers above 19 are
composed from the tens and the ones. Variable bit rate: the base station keeps
the MP3 in 240 KiB (basestation/common/voice_flash.h; checked by
basestation/test/test_voice_store.cpp).

The models (<model>.onnx and .onnx.json) go in ~/.cache/piper-voices, from
huggingface.co/rhasspy/piper-voices and, for Alma,
huggingface.co/yeagersthlm/piper-voice-sv-alma.

Usage:
    uv run --no-project --with piper-tts --with numpy python3 build_pack.py
    uv run --no-project --with piper-tts --with numpy python3 build_pack.py --voices no --names Anna Erik
"""
import argparse
import json
import subprocess
import tempfile
import wave
from pathlib import Path

import numpy as np
from piper import PiperVoice, SynthesisConfig

OUT_DIR = Path(__file__).resolve().parent
MODEL_DIR = Path.home() / ".cache" / "piper-voices"
TENS = range(20, 100, 10)

VOICES = {
    "no": {
        "name": "Norwegian",
        "model": "no_NO-talesyntese-medium",
        "credit": "Talesyntese voice (Piper), CC0 dataset",
        "numbers": "null en to tre fire fem seks sju åtte ni ti elleve tolv tretten fjorten femten seksten sytten "
                   "atten nitten",
        "tens": "tjue tretti førti femti seksti sytti åtti nitti",
        "pilot": "Pilot",
        "lap": "Runde",
        "phrases": {
            "holeshot": "Holeshot!",
            "fastest_lap": "Raskeste runde!",
            "finished": "Mål!",
            "last_lap": "Siste runde!",
            "pilots_ready": "Piloter, klar.",
            "final_pilots_ready": "Finale. Piloter, klar.",
            "round": "Omgang.",
            "time_up": "Tiden er ute. Fullfør runden.",
            "start_cancelled": "Start avbrutt.",
            "race_stopped": "Løpet er stoppet.",
            "next_round": "Neste omgang om ti sekunder.",
            "practice_started": "Trening startet.",
            "new_session": "Ny økt.",
            "race_finished": "Løpet er ferdig.",
            "final_finished": "Finalen er ferdig.",
            "wins": "vinner.",
        },
    },
    "sv": {
        "name": "Swedish",
        "model": "sv_SE-alma-medium",
        "credit": "Alma voice by Daniel Nylander (huggingface.co/yeagersthlm/piper-voice-sv-alma), CC BY 4.0, "
                  "synthesized and compressed",
        "synthesis": {"noise_scale": 0.8, "noise_w_scale": 0.6, "length_scale": 0.9},   # its model card's
        "numbers": "noll ett två tre fyra fem sex sju åtta nio tio elva tolv tretton fjorton femton sexton sjutton "
                   "arton nitton",
        "tens": "tjugo trettio fyrtio femtio sextio sjuttio åttio nittio",
        "pilot": "Pilot",
        "lap": "Varv",
        "phrases": {
            "holeshot": "Holeshot!",
            "fastest_lap": "Snabbaste varvet!",
            "finished": "I mål!",
            "last_lap": "Sista varvet!",
            "pilots_ready": "Piloter, gör er redo.",
            "final_pilots_ready": "Final. Piloter, gör er redo.",
            "round": "Heat.",
            "time_up": "Tiden är ute. Kör klart varvet.",
            "start_cancelled": "Starten avbruten.",
            "race_stopped": "Racet stoppat.",
            "next_round": "Nästa heat om tio sekunder.",
            "practice_started": "Träningen startad.",
            "new_session": "Nytt pass.",
            "race_finished": "Racet är slut.",
            "final_finished": "Finalen är slut.",
            "wins": "vinner.",
        },
    },
    "en": {
        "name": "English (US)",
        "model": "en_US-joe-medium",
        "credit": "Joe voice (Piper), CC0 dataset",
        "numbers": "zero one two three four five six seven eight nine ten eleven twelve thirteen fourteen fifteen "
                   "sixteen seventeen eighteen nineteen",
        "tens": "twenty thirty forty fifty sixty seventy eighty ninety",
        "pilot": "Pilot",
        "lap": "Lap",
        "phrases": {
            "oh": "Oh.",
            "holeshot": "Holeshot!",
            "fastest_lap": "Fastest lap!",
            "finished": "Finished!",
            "last_lap": "Last lap!",
            "pilots_ready": "Pilots ready.",
            "final_pilots_ready": "Final, pilots ready.",
            "round": "Round.",
            "time_up": "Time is up, finish your lap.",
            "start_cancelled": "Start cancelled.",
            "race_stopped": "Race stopped.",
            "next_round": "Next round in ten seconds.",
            "practice_started": "Practice started.",
            "new_session": "New session.",
            "race_finished": "Race finished.",
            "final_finished": "Final finished.",
            "wins": "wins.",
        },
    },
}


def build_vocab(voice: dict, names: list[str]) -> dict[str, str]:
    numbers = voice["numbers"].split()
    clips = {f"n_{n}": f"{word}." for n, word in enumerate(numbers)}
    clips.update({f"n_{n}": f"{word}." for n, word in zip(TENS, voice["tens"].split(), strict=True)})
    for i in range(1, 9):
        clips[f"pilot_{i}"] = f"{voice['pilot']} {numbers[i]}."
    clips["lap"] = f"{voice['lap']}."
    for i in range(1, 11):
        clips[f"lap_{i}"] = f"{voice['lap']} {numbers[i]}."
    clips.update(voice["phrases"])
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


def encode_sprite(wavs: dict[str, np.ndarray], sr: int, quality: float, out_mp3: Path, tmp: Path):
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
    # Some decoders (Firefox) cut a little off the end: not off the last word.
    chunks.append(np.zeros(int(sr * 0.070), dtype=np.float32))

    wav_in = tmp / f"{out_mp3.stem}.wav"
    write_wav_s16(wav_in, np.concatenate(chunks), sr)
    subprocess.run(
        [
            "lame", "--quiet",
            "-V", str(quality),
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


def build(vid: str, names: list[str], quality: float) -> None:
    spec = VOICES[vid]
    model_path = MODEL_DIR / f"{spec['model']}.onnx"
    if not model_path.exists():
        raise SystemExit(f"Missing {model_path} (see the top of this file)")
    voice = PiperVoice.load(str(model_path))
    config = SynthesisConfig(**spec["synthesis"]) if "synthesis" in spec else None
    wavs: dict[str, np.ndarray] = {}
    sr = 22050
    for k, text in build_vocab(spec, names).items():
        chunks = list(voice.synthesize(text, syn_config=config))
        sr = chunks[0].sample_rate
        wavs[k] = trim_and_normalize(np.concatenate([c.audio_float_array for c in chunks]), sr)

    out_mp3 = OUT_DIR / f"voice_{vid}.mp3"
    with tempfile.TemporaryDirectory() as td:
        spans, dur, nbytes = encode_sprite(wavs, sr, quality, out_mp3, Path(td))
    spans.setdefault("oh", spans["n_0"])   # where zero is also "oh", one recording
    manifest = {
        "id": vid,
        "name": spec["name"],
        "lang": vid,
        "voice": spec["model"],
        "credit": spec["credit"],
        "format": "mp3",
        "sampleRate": 24000,
        "file": out_mp3.name,
        "durationSec": dur,
        "bytes": nbytes,
        "clips": spans,
    }
    (OUT_DIR / f"voice_{vid}.json").write_text(json.dumps(manifest, separators=(",", ":"), ensure_ascii=False))
    print(f"Wrote {out_mp3.name}: {nbytes:,} B ({nbytes/1024:.1f} KiB), {dur:.1f}s, {len(spans)} clips")


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--voices", nargs="*", choices=VOICES, default=list(VOICES))
    ap.add_argument("--names", nargs="*", default=[], help="Optional pilot names to bake into the sprite")
    ap.add_argument("--quality", type=float, default=8, help="LAME VBR quality, -V (lower is better and larger)")
    args = ap.parse_args()
    for vid in args.voices:
        build(vid, args.names, args.quality)


if __name__ == "__main__":
    main()
