#!/usr/bin/env python3
"""Draws the frames of test/led_film.cpp as a film: the ring as the LEDs sit
on the board, several versions of the same moment side by side.

  led_film.py out.mp4 script.json   (needs numpy, Pillow and ffmpeg)

script.json: {"ffmpeg": "ffmpeg", "clips": [{"title": "", "text": "",
  "panes": [{"label": "", "frames": "<file>"}], "full": 255}]}
full: the level drawn as full light, so night scenes can be seen.
"""
import json
import os
import subprocess
import sys

os.environ.setdefault("OPENBLAS_NUM_THREADS", "1")   # small products: more threads only cost

import numpy as np
from PIL import Image, ImageDraw, ImageFont

W, H, FPS = 1280, 720, 60
# LEDs 4-16 on the board (mm).
LEDS = [(22.1, 62.6), (22.1, 36.4), (29.2, 28.3), (33.5, 28.3), (89.2, 28.3), (93.5, 28.3), (100.7, 36.0),
        (100.7, 62.6), (100.7, 89.3), (93.5, 96.9), (89.2, 96.9), (60.9, 96.9), (56.6, 96.9)]


GAMMA = ((np.arange(4096) / 4095) ** (1 / 2.2) * 255).astype(np.uint8)


def font(size, bold=False):
    name = "DejaVuSans-Bold.ttf" if bold else "DejaVuSans.ttf"
    return ImageFont.truetype(f"/usr/share/fonts/truetype/dejavu/{name}", size)


def kernels(side):
    """How much each LED lights each pixel of a side x side pane."""
    y, x = np.mgrid[0:side, 0:side].astype(np.float32)
    scale, out = side / 112, []
    for mx, my in LEDS:
        cx, cy = side / 2 + (mx - 61.4) * scale, side / 2 + (my - 62.6) * scale
        d2 = ((x - cx) ** 2 + (y - cy) ** 2) / scale ** 2
        glow = 1.5 * np.exp(-d2 / 4) + 0.24 * np.exp(-d2 / 45) + 0.06 * np.exp(-d2 / 300)
        edge = np.minimum.reduce([x, y, side - 1 - x, side - 1 - y]) / (0.12 * side)
        out.append(glow * np.minimum(edge, 1))
    return np.stack(out, -1).reshape(-1, len(LEDS))


def read(path):
    ms, rgb = [], []
    for line in open(path):
        t, h = line.split()
        ms.append(int(t))
        rgb.append(np.frombuffer(bytes.fromhex(h), np.uint8).reshape(-1, 3))
    return np.array(ms) - ms[0], np.stack(rgb).astype(np.float32)


def main():
    script = json.load(open(sys.argv[2]))
    ff = subprocess.Popen(
        [script.get("ffmpeg", "ffmpeg"), "-y", "-loglevel", "error", "-threads", "2", "-f", "rawvideo", "-pix_fmt",
         "rgb24", "-s", f"{W}x{H}", "-r", str(FPS), "-i", "-", "-c:v", "libx264", "-crf", "19", "-preset", "fast",
         "-pix_fmt", "yuv420p", "-movflags", "+faststart", sys.argv[1]], stdin=subprocess.PIPE)
    cache = {}
    for clip in script["clips"]:
        panes = clip["panes"]
        side = min(500, (W - 40) // len(panes) - 20) // 2 * 2
        k = cache.setdefault(side, None)
        if k is None:
            k = cache[side] = kernels(side // 2)
        base = Image.new("RGB", (W, H), (13, 13, 15))
        d = ImageDraw.Draw(base)
        d.text((W / 2, 40), clip["title"], font=font(34, True), fill=(238, 238, 240), anchor="mm")
        d.text((W / 2, 84), clip["text"], font=font(20), fill=(160, 160, 168), anchor="mm")
        step, spots = W / len(panes), []
        for i, p in enumerate(panes):
            cx, cy = step * (i + 0.5), 380
            r = side * 0.29
            d.rounded_rectangle((cx - r, cy - r, cx + r, cy + r), 26, fill=(22, 22, 25), outline=(38, 38, 42), width=2)
            d.text((cx, 672), p["label"], font=font(24, True), fill=(210, 210, 216), anchor="mm")
            spots.append((int(cx - side / 2), int(cy - side / 2)))
        out = np.asarray(base).copy()
        still = (np.asarray(base, np.float32) / 255) ** 2.2
        # The light, drawn at half size and doubled, for what changed only.
        last = [None] * len(panes)
        data = [read(p["frames"]) for p in panes]
        for n in range(int(data[0][0][-1] * FPS / 1000)):
            for i, ((ms, rgb), (x, y)) in enumerate(zip(data, spots)):
                now = rgb[max(0, np.searchsorted(ms, n * 1000 / FPS, "right") - 1)]
                if last[i] is not None and np.array_equal(now, last[i]):
                    continue
                last[i] = now
                light = (k @ (now / clip.get("full", 255))).reshape(side // 2, side // 2, 3)
                pane = still[y:y + side, x:x + side] + light.repeat(2, 0).repeat(2, 1)
                out[y:y + side, x:x + side] = GAMMA[np.minimum(pane * 4095, 4095).astype(np.int32)]
            ff.stdin.write(out.tobytes())
    ff.stdin.close()
    sys.exit(ff.wait())


if __name__ == "__main__":
    main()
