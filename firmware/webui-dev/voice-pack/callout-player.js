// Standalone offline voice callout player for C5 Laptimer (no dependencies).
// Plays a single pre-generated MP3 sprite with Web Audio API, FIFO queue,
// racing-style "12 4" phrasing, optional per-pilot custom clip overrides,
// and offline GPS-to-region pack selection.
export function createCalloutPlayer({
  chime = true,
  rate = 1.0,
  decGapMs = 30,
  pauseMs = 120,
  maxQueueAgeMs = 4500,
} = {}) {
  let ac = null;
  let gain = null;
  let pack = null; // { meta, buffer }
  const customClips = new Map(); // seat (0..7) or normalized name -> AudioBuffer
  const queue = [];
  let busy = false;

  const sleep = ms => new Promise(r => setTimeout(r, ms));
  const normName = s => String(s || "").trim().toLowerCase().replace(/[^a-z0-9æøåäö]+/g, "_").replace(/^_|_$/g, "");

  function ensureAudio() {
    if (!ac) {
      const Ctx = window.AudioContext || window.webkitAudioContext;
      ac = new Ctx();
      gain = ac.createGain();
      gain.connect(ac.destination);
    }
    if (ac.state === "suspended") ac.resume().catch(() => {});
    return ac;
  }

  function unlock() {
    const ctx = ensureAudio();
    const b = ctx.createBuffer(1, 1, ctx.sampleRate);
    const s = ctx.createBufferSource();
    s.buffer = b;
    s.connect(ctx.destination);
    s.start(0);
  }

  async function loadPack(mp3Url, jsonUrl) {
    const [metaRes, audioRes] = await Promise.all([fetch(jsonUrl), fetch(mp3Url)]);
    if (!metaRes.ok || !audioRes.ok) throw new Error(`Voice pack HTTP ${metaRes.status}/${audioRes.status}`);
    const [meta, arr] = await Promise.all([metaRes.json(), audioRes.arrayBuffer()]);
    const buffer = await ensureAudio().decodeAudioData(arr);
    pack = { meta, buffer };
    return meta;
  }

  async function loadCustomClip(keyOrSeat, mp3Url) {
    const res = await fetch(mp3Url);
    if (!res.ok) return false;
    const arr = await res.arrayBuffer();
    const buffer = await ensureAudio().decodeAudioData(arr);
    customClips.set(String(keyOrSeat), buffer);
    return true;
  }

  function playBuffer(buffer, start = 0, duration = buffer.duration) {
    const ctx = ensureAudio();
    return new Promise(resolve => {
      const src = ctx.createBufferSource();
      src.buffer = buffer;
      src.playbackRate.value = rate;
      src.connect(gain);
      src.onended = resolve;
      src.start(0, start, Math.max(0.02, duration));
    });
  }

  function playClip(key) {
    const span = pack?.meta?.clips?.[key];
    if (!span || !pack?.buffer) return Promise.resolve();
    return playBuffer(pack.buffer, span[0], span[1] - span[0]);
  }

  function playChime() {
    if (!chime) return Promise.resolve();
    const ctx = ensureAudio();
    return new Promise(resolve => {
      const t0 = ctx.currentTime + 0.008;
      [[784, 0, 0.055], [1046.5, 0.065, 0.075]].forEach(([f, off, dur]) => {
        const o = ctx.createOscillator();
        const g = ctx.createGain();
        o.type = "sine";
        o.frequency.setValueAtTime(f, t0 + off);
        g.gain.setValueAtTime(0.0001, t0 + off);
        g.gain.linearRampToValueAtTime(0.14, t0 + off + 0.008);
        g.gain.exponentialRampToValueAtTime(0.0001, t0 + off + dur);
        o.connect(g).connect(gain);
        o.start(t0 + off);
        o.stop(t0 + off + dur + 0.01);
      });
      setTimeout(resolve, 155);
    });
  }

  function numKeys(n) {
    n = Math.round(n);
    if (n <= 59) return [`n_${n}`];
    const tens = Math.floor(n / 10) * 10;
    const rem = n % 10;
    return rem ? [`n_${tens}`, `n_${rem}`] : [`n_${tens}`];
  }

  function timeItems(ms) {
    const tenths = Math.round(ms / 100);
    const mins = Math.floor(tenths / 600);
    const remT = tenths % 600;
    const whole = Math.floor(remT / 10);
    const dec = remT % 10;
    const out = [];
    if (mins > 0) {
      numKeys(mins).forEach(k => out.push({ k, gap: 25 }));
      if (whole < 10) out.push({ k: "oh", gap: 15 }, { k: `n_${whole}`, gap: decGapMs });
      else numKeys(whole).forEach((k, i, a) => out.push({ k, gap: i === a.length - 1 ? decGapMs : 20 }));
    } else {
      numKeys(whole).forEach((k, i, a) => out.push({ k, gap: i === a.length - 1 ? decGapMs : 20 }));
    }
    out.push({ k: `n_${dec}`, gap: 0 });
    return out;
  }

  function pilotItem(seat, name) {
    const sKey = String(seat);
    if (customClips.has(sKey)) return { buf: customClips.get(sKey), gap: pauseMs };
    const nKey = normName(name);
    if (customClips.has(nKey)) return { buf: customClips.get(nKey), gap: pauseMs };
    if (pack?.meta?.clips?.[`name_${nKey}`]) return { k: `name_${nKey}`, gap: pauseMs };
    return { k: `pilot_${seat + 1}`, gap: pauseMs };
  }

  function enqueue(items) {
    queue.push({ at: performance.now(), items });
    if (!busy) drain();
  }

  async function drain() {
    busy = true;
    while (queue.length) {
      const job = queue.shift();
      if (performance.now() - job.at > maxQueueAgeMs) continue;
      if (!pack) continue;
      await playChime();
      for (let i = 0; i < job.items.length; i++) {
        const it = job.items[i];
        if (it.buf) await playBuffer(it.buf);
        else await playClip(it.k);
        if (i < job.items.length - 1 && it.gap > 0) await sleep(it.gap);
      }
    }
    busy = false;
  }

  return {
    unlock,
    loadPack,
    loadCustomClip,
    pass({ seat, name, lap, ms }) {
      const items = [pilotItem(seat, name)];
      if (lap != null) {
        if (lap >= 1 && lap <= 10) items.push({ k: `lap_${lap}`, gap: pauseMs });
        else items.push({ k: "lap", gap: 20 }, ...numKeys(lap).map(k => ({ k, gap: pauseMs })));
      }
      if (ms != null) items.push(...timeItems(ms));
      enqueue(items);
    },
    holeshot({ seat, name }) {
      enqueue([pilotItem(seat, name), { k: "holeshot", gap: 0 }]);
    },
    fastestLap({ seat, name, ms }) {
      const items = [{ k: "fastest_lap", gap: pauseMs }, pilotItem(seat, name)];
      if (ms != null) items.push(...timeItems(ms));
      enqueue(items);
    },
    finished({ seat, name }) {
      enqueue([pilotItem(seat, name), { k: "finished", gap: 0 }]);
    },
    raceStart() {
      enqueue([
        { k: "race_start", gap: 400 },
        { k: "n_3", gap: 500 },
        { k: "n_2", gap: 500 },
        { k: "n_1", gap: 500 },
        { k: "go", gap: 0 },
      ]);
    },
  };
}

// Offline GPS bounding-box helper for future downloadable language packs.
// Coordinates come from timer.gps once firmware exposes lat/lon in JSON.
export function resolveRegionPack(lat, lon) {
  if (lat == null || lon == null) return "no-default";
  if (lat >= 57.9 && lat <= 71.3 && lon >= 4.5 && lon <= 12.1 && !(lat < 59.1 && lon > 11.4)) return "no-NO";
  if (lat >= 55.2 && lat <= 69.1 && lon >= 10.9 && lon <= 24.3) {
    if (lat < 56.45 && lon <= 14.7) return "sv-SE-skane";
    if (lat >= 60.5) return "sv-SE-norr";
    return "sv-SE";
  }
  return "en-US";
}
