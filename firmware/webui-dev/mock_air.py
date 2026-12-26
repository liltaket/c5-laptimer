"""Who flies near the timer (`air` in /api/state, cmd=listen) for the mock, in the API of the firmware
(src/who_flies.h). Drones come and go here, each on its frequency, whether a seat has it or not.
"""

from mock_find import CHANNELS, channel_for

HEARD_MS, GONE_MS = 3500, 90_000   # until it is on the list, and off it again


class Air:
    def __init__(self, pilot):
        self.pilot = pilot   # makes one: (lap in s) -> its signal
        self.on, self.drones, self.guest, self.gone_ms = False, [], None, GONE_MS

    def fly(self, mhz, now, lap_s=9.0):
        p = self.pilot(lap_s)
        p.next_gate = now / 1000 + 7   # heard first, then through the gate
        self.forget(now)
        listed = next((d for d in self.drones if d["mhz"] == mhz), None)   # back while it is still on the list: the same one
        if listed:
            listed.update(until=None, pilot=p)
        else:
            self.drones.append({"mhz": mhz, "since": now, "until": None, "pilot": p})

    def forget(self, now):
        self.drones = [d for d in self.drones if d["until"] is None or now - d["until"] < self.gone_ms]

    def land(self, mhz, now):
        for d in self.drones:
            if d["mhz"] == mhz and d["until"] is None:
                d["until"] = now

    def step(self, now):
        """The made-up pilot: 70 s in the air, 40 s on the ground."""
        if self.guest:
            mhz, t0 = self.guest
            up, is_up = (now - t0) % 110_000 < 70_000, self.at(mhz) is not None
            if up and not is_up:
                self.fly(mhz, now, 11.0)
            elif is_up and not up:
                self.land(mhz, now)

    def at(self, mhz):
        """Who flies on this frequency now."""
        return next((d["pilot"] for d in self.drones if d["until"] is None and abs(d["mhz"] - mhz) < 10), None)

    def json(self, now):
        self.forget(now)
        heard = [d for d in self.drones if now - d["since"] >= HEARD_MS] if self.on else []
        return {"on": self.on, "heard": [
            {"mhz": channel_for(d["mhz"]), "db": 28, "ago": 0 if d["until"] is None else min(255, (now - d["until"]) // 1000),
             "since": d["since"], "also": [c for c in CHANNELS if abs(c - d["mhz"]) < 10 and c != channel_for(d["mhz"])]}
            for d in heard][:9]}
