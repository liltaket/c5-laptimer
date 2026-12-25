#!/usr/bin/env python3
"""Build the voice packs: US English, the page's backup voice for a browser
without a good one (Kokoro, voice Heart), and Norwegian, kept for later use (Piper).

Each is one MP3 sprite and a JSON manifest of clip times, holding everything
the page says: numbers, lap calls and race announcements. Numbers above 19 are
composed from the tens and the ones, and a lap from "lap" and its number. The
start call, "In less than five.", is one recording for each number up to 5, and
above that two. Variable bit rate: an MP3 over MAX_MP3 is refused, and the one
there was stays.

The English words are said one by one, quickly, and the page leaves the pauses
between them. A word that ends a callout falls in pitch and one inside it does
not, so the last digit of a time has clips of its own, t_0 to t_9.

The models go in ~/.cache:
  kokoro/  onnx/model_quantized.onnx, voices/af_heart.bin and tokenizer.json from
           huggingface.co/onnx-community/Kokoro-82M-v1.0-ONNX, revision 1939ad2a
  piper-voices/  <model>.onnx and .onnx.json from huggingface.co/rhasspy/piper-voices

Usage:
    uv run --no-project -p 3.12 --with onnxruntime --with praat-parselmouth --with numpy python3 build_pack.py --voices en
    uv run --no-project --with piper-tts --with numpy python3 build_pack.py --voices no --names Anna Erik
"""
import argparse
import json
import shutil
import subprocess
import tempfile
import wave
from pathlib import Path

import numpy as np

OUT_DIR = Path(__file__).resolve().parent
MODEL_DIR = Path.home() / ".cache" / "piper-voices"
KOKORO = Path.home() / ".cache" / "kokoro"
TENS = range(20, 100, 10)
MAX_MP3 = 52 * 4096   # the base station's room for it, in flash blocks (basestation/common/voice_flash.h)

VOICES = {
    "no": {
        "name": "Norwegian",
        "model": "no_NO-talesyntese-medium",
        "credit": "Talesyntese voice (Piper), CC0 dataset",
        "quality": 8,   # LAME's -V: lower is better and larger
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
    "en": {
        "name": "English (US)",
        "model": "kokoro-82m-af_heart",
        "credit": "Kokoro, voice Heart (Apache-2.0)",
        "quality": 8.5,
    },
}

# What Heart says, in Kokoro's phonemes: no text is read, so nothing has to guess at the words.
NUMBERS = ("zˈɪɹO wˈʌn tˈu θɹˈi fˈɔɹ fˈIv sˈɪks sˈɛvən ˈAt nˈIn tˈɛn əlˈɛvən twˈɛlv θˌɜɹtˈin fˌɔɹtˈin fˌɪftˈin "
           "sˌɪkstˈin sˌɛvəntˈin ˌAtˈin nˌIntˈin").split()
TENS_SAID = "twˈɛnti θˈɜɹTi fˈɔɹTi fˈɪfti sˈɪksti sˈɛvənti ˈATi nˈIndi".split()
INSIDE = {   # words inside a callout, which goes on after them
    **{f"n_{n}": w for n, w in enumerate(NUMBERS)},
    **{f"n_{n}": w for n, w in zip(TENS, TENS_SAID, strict=True)},
    **{f"pilot_{i}": f"pˈIlət {NUMBERS[i]}" for i in range(1, 9)},
    "lap": "lˈæp", "oh": "ˈO", "plus": "plˈʌs", "minus": "mˈInəs",
}
LAST = {   # words that end one
    **{f"t_{n}": NUMBERS[n] for n in range(10)},
    "personal_best": "pˈɜɹsᵊnəl bˈɛst", "holeshot": "hˈOlʃˌɑt", "fastest_lap": "fˈæstᵻst lˈæp",
    "finished": "fˈɪnəʃt", "last_lap": "lˈæst lˈæp", "wins": "wˈɪnz", "final": "fˈInᵊl",
}
SENTENCES = {
    **{f"in_less_{i}": f"ɪn lˈɛs ðən {NUMBERS[i]}" for i in range(1, 6)},
    "in_less": "ɪn lˈɛs ðən",
    "time_up": "tˈIm ɪz ˌʌp, fˈɪnəʃ jʊɹ lˈæp", "start_cancelled": "stˈɑɹt kˈænsəld", "race_stopped": "ɹˈAs stˈɑpt",
    "next_round": "nˈɛkst ɹˈWnd ɪn tˈɛn sˈɛkəndz", "practice_started": "pɹˈæktəs stˈɑɹTᵻd", "new_session": "nˈu sˈɛʃən",
    "race_finished": "ɹˈAs fˈɪnəʃt", "final_finished": "fˈInᵊl fˈɪnəʃt",
}
SPEED = 1.2                      # Kokoro's own; faster than that and it slurs
PACE, SENTENCE_PACE = 1.2, 1.07  # on top of it, without a change of pitch
PITCH_HZ, TUNE = 224, 1.3        # the middle of the voice, and how much livelier than Kokoro makes it
VOICE_HZ = 210                   # Heart's own middle
FALL = 4.5                       # semitones down over the last word
RATE = 24000


def trim(x: np.ndarray) -> np.ndarray:
    e = np.sqrt(np.convolve(x**2, np.ones(RATE // 100) / (RATE // 100), "same"))
    loud = np.flatnonzero(e > e.max() * 0.02)
    return x[max(0, loud[0] - RATE // 200):loud[-1] + RATE // 50].copy()


def reshape(x: np.ndarray, pace: float, fall: float) -> np.ndarray:
    """Praat's overlap-add: quicker, livelier, and falling towards the end."""
    import parselmouth
    from parselmouth.praat import call
    sound = parselmouth.Sound(np.pad(x, (480, 480)).astype(np.float64), RATE)
    manipulation = call(sound, "To Manipulation", 0.01, 75, 450)
    tier = call(manipulation, "Extract pitch tier")
    points = [(call(tier, "Get time from index", i + 1), call(tier, "Get value at index", i + 1))
              for i in range(int(call(tier, "Get number of points")))]
    call(tier, "Remove points between", 0, sound.duration)
    t0, t1 = points[0][0], points[-1][0]
    for t, hz in points:
        done = max(0.0, (t - t0) / max(t1 - t0, 0.01) - 0.35) / 0.65
        call(tier, "Add point", t, PITCH_HZ * (hz / VOICE_HZ) ** TUNE * 2 ** (-fall * done / 12))
    call([tier, manipulation], "Replace pitch tier")
    durations = call("Create DurationTier", "pace", 0, sound.duration)
    call(durations, "Add point", 0, 1 / pace)
    call([durations, manipulation], "Replace duration tier")
    return trim(call(manipulation, "Get resynthesis (overlap-add)").values[0].astype(np.float32))


def heart() -> tuple[dict[str, np.ndarray], int]:
    import onnxruntime
    options = onnxruntime.SessionOptions()
    options.intra_op_num_threads = 2   # these are short words; more threads mostly wait for each other
    session = onnxruntime.InferenceSession(str(KOKORO / "model_quantized.onnx"), options, providers=["CPUExecutionProvider"])
    ids = json.loads((KOKORO / "tokenizer.json").read_text())["model"]["vocab"]
    styles = np.fromfile(KOKORO / "af_heart.bin", dtype=np.float32).reshape(-1, 256)

    def say(phonemes: str, speed: float) -> np.ndarray:
        tokens = [ids[c] for c in phonemes]   # a phoneme that Kokoro does not know is a fault here
        out = session.run(None, {session.get_inputs()[0].name: np.array([[0, *tokens, 0]], dtype=np.int64),
                                 "style": styles[len(tokens)][None], "speed": np.array([speed], dtype=np.float32)})
        return trim(out[0].reshape(-1).astype(np.float32))

    clips = {}
    for words, mark, pace, fall in ((INSIDE, ",", PACE, 0), (LAST, ".", PACE, FALL), (SENTENCES, ".", SENTENCE_PACE, FALL)):
        for key, phonemes in words.items():
            goes_on = key == "in_less"
            if phonemes == NUMBERS[6]:   # said like the rest it ends in a vowel, "sixa"
                x = reshape(say(phonemes, 1), 1.35, fall)
            else:
                x = reshape(say(phonemes + ("," if goes_on else mark), SPEED), pace, 0 if goes_on else fall)
            if phonemes.endswith("Iv") and words is not SENTENCES:   # its last sound is so strong that it is heard as "fives"
                x *= np.interp(np.arange(len(x)) - len(x), [-0.14 * RATE, -0.09 * RATE], [1, 0.25]).astype(np.float32)
            x *= 10 ** (-16.5 / 20) / np.sqrt(np.mean(x[np.abs(x) > np.abs(x).max() * 0.03] ** 2))
            clips[key] = x * min(1.0, 10 ** (-1.5 / 20) / np.abs(x).max())
    return clips, RATE


def build_vocab(voice: dict, names: list[str]) -> dict[str, str]:
    numbers = voice["numbers"].split()
    clips = {f"n_{n}": f"{word}." for n, word in enumerate(numbers)}
    clips.update({f"n_{n}": f"{word}." for n, word in zip(TENS, voice["tens"].split(), strict=True)})
    for i in range(1, 9):
        clips[f"pilot_{i}"] = f"{voice['pilot']} {numbers[i]}."
    clips["lap"] = f"{voice['lap']}."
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


def piper(spec: dict, names: list[str]) -> tuple[dict[str, np.ndarray], int]:
    from piper import PiperVoice
    model_path = MODEL_DIR / f"{spec['model']}.onnx"
    if not model_path.exists():
        raise SystemExit(f"Missing {model_path} (see the top of this file)")
    voice, wavs, sr = PiperVoice.load(str(model_path)), {}, 22050
    for k, text in build_vocab(spec, names).items():
        chunks = list(voice.synthesize(text))
        sr = chunks[0].sample_rate
        wavs[k] = trim_and_normalize(np.concatenate([c.audio_float_array for c in chunks]), sr)
    return wavs, sr


def build(vid: str, names: list[str], quality: float | None) -> None:
    spec = VOICES[vid]
    wavs, sr = heart() if vid == "en" else piper(spec, names)

    out_mp3 = OUT_DIR / f"voice_{vid}.mp3"
    with tempfile.TemporaryDirectory() as td:
        made = Path(td) / out_mp3.name
        spans, dur, nbytes = encode_sprite(wavs, sr, spec["quality"] if quality is None else quality, made, Path(td))
        if nbytes > MAX_MP3:
            raise SystemExit(f"{out_mp3.name} not written: {nbytes:,} B is {nbytes - MAX_MP3:,} more than the base station "
                             f"keeps ({MAX_MP3:,}). Use fewer words or a higher --quality")
        shutil.copyfile(made, out_mp3)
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
    print(f"Wrote {out_mp3.name}: {nbytes:,} B ({nbytes/1024:.1f} KiB), {dur:.1f}s, {len(spans)} clips, "
          f"{MAX_MP3 - nbytes:,} B left")


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--voices", nargs="*", choices=VOICES, default=list(VOICES))
    ap.add_argument("--names", nargs="*", default=[], help="Pilot names to bake into the sprite (Piper voices only)")
    ap.add_argument("--quality", type=float, help="LAME VBR quality, -V (lower is better and larger), in place of the voice's own")
    args = ap.parse_args()
    for vid in args.voices:
        build(vid, args.names, args.quality)


if __name__ == "__main__":
    main()
