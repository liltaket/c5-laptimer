"""The search for a drone's channel (cmd=find, `find` in /api/state) for the mock, in the API of
the firmware (src/channel_finder.h). What transmits near the timer is set with /mock/find?mhz=.
"""

import time

BANDS = ((5740, 5760, 5780, 5800, 5820, 5840, 5860, 5880), (5658, 5695, 5732, 5769, 5806, 5843, 5880, 5917),
         (5705, 5685, 5665, 5645, 5885, 5905, 5925, 5945), (5733, 5752, 5771, 5790, 5809, 5828, 5847, 5866),
         (5865, 5845, 5825, 5805, 5785, 5765, 5745, 5725), (5362, 5399, 5436, 5473, 5510, 5547, 5584, 5621))
RACEBAND = BANDS[1]
CHANNELS = sorted({c for b in BANDS for c in b if 5180 <= c <= 5917})
SEARCH_S, HEARD_S, SURE_S = 60, 2.0, 1.0
RADIO_S = 0.6             # until a base station has read the search from the timer


def channel_for(mhz):
    return next((c for c in RACEBAND if abs(c - mhz) <= 6), None) or min(CHANNELS, key=lambda c: abs(c - mhz))


class Finder:
    def __init__(self, gate):
        self.gate, self.n, self.t0, self.over = gate, 0, None, False   # t0: None: no search, or it was stopped
        self.air = [5732]          # /mock/find?mhz=: the signals near the timer, two: neither is clearly the stronger
        self.search_s = SEARCH_S   # /mock/find?s=

    def set(self, on):
        self.t0 = time.monotonic() if on else None
        if on:
            self.n = self.n % 255 + 1

    def json(self):
        gone = time.monotonic() - self.t0 if self.t0 is not None else 0
        late = self.gate and self.t0 is not None and gone < RADIO_S
        left = max(0, self.search_s - gone)
        heard = self.air if gone > HEARD_S else []
        state = "off" if self.t0 is None else "close" if len(heard) > 1 else "found" if heard and gone > HEARD_S + SURE_S else "searching"
        if state in ("searching", "close") and not left:
            state = "none"
        return {"n": (self.n - 2) % 255 + 1 if late and self.n > 1 else 0 if late else self.n, "state": state, "left": -int(-left) if self.t0 is not None else 0,
                "signals": [{"mhz": channel_for(m), "db": 40 - 4 * i, "also": [c for c in CHANNELS if abs(c - m) < 10 and c != channel_for(m)]}
                            for i, m in enumerate(heard)]}
