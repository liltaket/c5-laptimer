// ---------- callouts (spoken by this browser) ----------
const canSpeak = !!window.speechSynthesis && !!window.SpeechSynthesisUtterance;
// Apple's joke and sound-effect voices, which also call themselves English.
const NOVELTY = /^(Albert|Bad News|Bahh|Bells|Boing|Bubbles|Cellos|Deranged|Fred|Good News|Hysterical|Jester|Junior|Kathy|Organ|Pipe Organ|Princess|Ralph|Superstar|Trinoids|Whisper|Wobble|Zarvox)\b/;
// Apple's older, robotic voices: offered, but never the default.
const ROBOTIC = /^(Eddy|Flo|Grandma|Grandpa|Reed|Rocko|Sandy|Shelley)\b/;
const voiceKey = v => v.voiceURI || v.name;
// eSpeak, the only synthesiser on many Linux computers: a robot. The backup voice goes before it. Firefox does not name the
// maker: its voices are "English (America)", "English (America)+Adam" and "Swedish", a thousand in all.
const isRobot = v => /espeak/i.test(`${voiceKey(v)} ${v.name}`) || /^urn:moz-tts:speechd:/.test(v.voiceURI) && /^(English|Swedish)\b/.test(v.name);
// How natural a voice sounds: 3 Apple's Premium and Microsoft's Natural voices, 2 Apple's Enhanced and
// Google's, 1 the basic ones a device comes with, 0 robotic. Browsers cannot use Siri's voices.
const voiceTier = v => { const id = `${voiceKey(v)} ${v.name}`;
  return ROBOTIC.test(v.name) ? 0 : /premium|natural|neural/i.test(id) ? 3 : /enhanced|^google/i.test(id) ? 2 : 1; };
// Higher is better: natural first, then one that works without internet (there is none at the field), English.
const voiceScore = v => voiceTier(v) * 100 + (v.localService ? 50 : 0) + (/^en/i.test(v.lang) ? 20 : 0) + (v.default ? 5 : 0);
// Chrome tells the first page after it was installed that it has no voices, and never of the ones it then gets: a new
// frame in the page is told of them, and they work here.
let voiceFrame = null;
const browserVoices = () => { const own = speechSynthesis.getVoices(); return own.length || !voiceFrame ? own : voiceFrame.contentWindow.speechSynthesis.getVoices(); };
function askInFrame() {
  if (speechSynthesis.getVoices().length) return;
  voiceFrame = document.createElement("iframe"); voiceFrame.hidden = true; document.body.append(voiceFrame);
  voiceFrame.contentWindow.speechSynthesis.addEventListener("voiceschanged", loadVoices); loadVoices();
}
// Every English and Swedish voice, best first: the robots, or the others.
function rankedVoices(robots = false) {
  const seen = new Set();
  return (canSpeak ? browserVoices() : [])
    .filter(v => /^(en|sv)/i.test(v.lang) && isRobot(v) === robots && !NOVELTY.test(v.name) && !seen.has(voiceKey(v)) && seen.add(voiceKey(v)))
    .sort((a, b) => voiceScore(b) - voiceScore(a) || a.name.localeCompare(b.name));
}
// The voices worth offering: the natural ones, or only the best basic ones when this device has nothing better.
function listVoices() {
  const all = rankedVoices(), good = all.filter(v => voiceTier(v) >= 2);
  return good.length ? good.slice(0, 6) : all.slice(0, 2);
}
// Where this device keeps its better voices.
const VOICE_HELP = /iPhone|iPad/.test(navigator.userAgent) || navigator.maxTouchPoints > 1 && /Macintosh/.test(navigator.userAgent)
  ? "Settings → Accessibility → Spoken Content → Voices → English: download Ava, Zoe or Evan (Premium), then reload this page."
  : /Macintosh/.test(navigator.userAgent) ? "System Settings → Accessibility → Spoken Content → System voice → Manage Voices: download Ava, Zoe or Evan (Premium), then reload this page."
  : /Android/.test(navigator.userAgent) ? "Settings → Text-to-speech → Google: install the English voice data, then reload this page."
  : /Windows/.test(navigator.userAgent) ? "Open this page in Microsoft Edge, whose Natural voices sound human (they need the internet)."
  : "Install a better English voice for this system, then reload this page.";
let voices = [], robot = null, speechUnlocked = false;
const speaking = new Set();
function readVoices() { voices = listVoices(); robot = voices.length ? null : rankedVoices(true)[0]; }
function loadVoices() { readVoices(); if (view === "settings" && $("voice")) renderPack(); }
// Voices that failed, and when; those that need the internet fail together.
const brokenVoices = new Map(), brokenKey = v => v.localService ? voiceKey(v) : "internet";
// The chosen voice (saved by voiceURI; older pages saved the name), or the best one, of those that work. A robot only
// for what the backup voice cannot say, or while there is none.
const voice = (robotToo = noPack) => {
  if (!voices.length && !robot && canSpeak) readVoices();
  const works = v => !brokenVoices.has(brokenKey(v));
  return voices.find(v => voiceKey(v) === prefs.callouts.voice && works(v)) || voices.find(v => v.name === prefs.callouts.voice && works(v))
    || voices.find(works) || (brokenVoices.size ? rankedVoices().find(works) : undefined) || (robotToo && robot && works(robot) ? robot : undefined);
};
{
  // iPhone, iPad and desktop browsers allow audio/speech only after a user gesture.
  const unlock = () => {
    removeEventListener("click", unlock, true); removeEventListener("keydown", unlock, true);
    unlockAudio();
    try {   // iOS also wants a sound started inside the gesture
      const src = audio().createBufferSource(); src.buffer = ac.createBuffer(1, 1, ac.sampleRate);
      src.connect(ac.destination); src.start();
    } catch (e) { console.warn(e); }
    queueMicrotask(() => {
      if (canSpeak && !speechUnlocked && !speechSynthesis.speaking && !speechSynthesis.pending && (voice() || !robot)) tryVoice(voice());
    });
  };
  addEventListener("click", unlock, true); addEventListener("keydown", unlock, true);
}
if (canSpeak) {
  loadVoices(); speechSynthesis.addEventListener("voiceschanged", loadVoices);
  setTimeout(askInFrame, 500);
}
// One utterance, resolved when it has been said, in full or in part, or was cancelled; with its length in ms when the
// browser told of its start and end. It rejects only when nothing
// was heard, so that another voice can say it. Chrome gives no event at all for a voice that needs the internet
// without it; "unsure" is a voice that never told of a start, in a browser that has never told of one.
const START_MS = 6000;   // the speech of another page is let finish first
const NET_START_MS = 1500;   // a voice from the internet, where something else can say it: Chrome's began within 0.4 to 1.2 s, or never
const startLimit = v => v && !v.localService && (pack || rankedVoices().some(x => x.localService && !brokenVoices.has(brokenKey(x)))) ? NET_START_MS : START_MS;
let startsTold = false;
function speak(text, v = voice(), {volume = 1, startMs = startLimit(v)} = {}) {
  return new Promise((resolve, reject) => {
    if (!canSpeak) return reject(Error("No browser speech available"));
    speechUnlocked = true;
    const u = new SpeechSynthesisUtterance(text);
    if (v) { u.voice = v; u.lang = v.lang; }
    u.rate = prefs.callouts.rate; u.volume = volume;
    speaking.add(u);
    let started = false, late, ends;
    const done = (err, ms) => {
      clearTimeout(late); clearInterval(ends); speaking.delete(u);
      if (err && started) console.warn(err);
      err && !started ? reject(err) : resolve(ms);
    };
    const giveUp = (ms, err) => { clearTimeout(late); late = setTimeout(() => { speechSynthesis.cancel(); done(err()); }, ms); };
    giveUp(startMs, () => Object.assign(Error("The voice is silent"), {unsure: !startsTold}));
    u.onstart = () => {
      if (started) return;   // Chrome tells of a second start when its internet voice stalls
      started = startsTold = true; const from = performance.now();
      u.onend = () => done(null, performance.now() - from);
      giveUp(4000 + 120 * text.length / u.rate, () => Error("Speech did not finish"));
      ends = setInterval(() => { if (!speechSynthesis.speaking && !speechSynthesis.pending) done(); }, 250);   // some browsers do not tell of the end
    };
    u.onend = () => done();
    u.onerror = e => {
      if (e.error === "canceled" || e.error === "interrupted") return done();
      if (started) brokenVoice(v);   // cut off: the next callout takes another voice
      done(Object.assign(Error(`Browser speech failed (${e.error})`), {blocked: e.error === "not-allowed"}));
    };
    if (speechSynthesis.paused) speechSynthesis.resume();   // Chrome can leave the queue paused
    speechSynthesis.speak(u);
  });
}

// The browser's own voice says everything; the pack is the backup for one that cannot: no speech at all, or no
// English or Swedish voice that works, or only a robot. A voice that failed is tried again in silence, never with a callout.
const VOICE_RETRY_MS = 300000, TRY_MS = 3000;
let trying = null;   // a silent try that callouts wait for
const browserSpeaks = () => canSpeak && !!voice();
function brokenVoice(v) {
  if (!v || brokenVoices.has(brokenKey(v))) return;
  brokenVoices.set(brokenKey(v), performance.now());
  setTimeout(tryVoice, VOICE_RETRY_MS, v);
  toast(voice() ? "The voice does not answer. Using another one." : "The browser's voice does not answer. Using the backup voice."); renderPack();
}
function tryVoice(v) {
  return trying ??= speak(" ", v, {volume: 0, startMs: TRY_MS}).then(() => {
    if (v && brokenVoices.delete(brokenKey(v))) renderPack();
  }, e => {
    if (e.blocked || !v) return;
    if (brokenVoices.has(brokenKey(v))) setTimeout(tryVoice, VOICE_RETRY_MS, v); else brokenVoice(v);
  }).finally(() => { trying = null; });
}
addEventListener("online", () => { const v = voices.find(v => !v.localService); if (v && brokenVoices.has("internet")) tryVoice(v); });

// Schedule the entire phrase on the audio clock so short gaps survive a busy UI.
let outdoor;
function output() {
  if (!prefs.callouts.dsp) return ac.destination;
  if (!outdoor) {
    outdoor = ac.createBiquadFilter(); outdoor.type = "highpass"; outdoor.frequency.value = 110;
    const eq = ac.createBiquadFilter(), comp = ac.createDynamicsCompressor();
    eq.type = "peaking"; eq.frequency.value = 2200; eq.Q.value = .8; eq.gain.value = 1.5;
    comp.ratio.value = 2.5; comp.threshold.value = -16;
    outdoor.connect(eq).connect(comp).connect(ac.destination);
  }
  return outdoor;
}
function chime(t) {
  for (const [hz, off, dur] of [[784, 0, .055], [1046.5, .065, .075]]) {
    const o = ac.createOscillator(), g = ac.createGain(), start = t + off;
    o.type = "sine"; o.frequency.value = hz;
    g.gain.setValueAtTime(.0001, start);
    g.gain.linearRampToValueAtTime(.14, start + .008);
    g.gain.exponentialRampToValueAtTime(.0001, start + dur);
    o.connect(g).connect(ac.destination); o.start(start); o.stop(start + dur + .01);
  }
  return t + .155;
}
function timeWords(ms) {
  const tenths = Math.round(ms / 100), minutes = Math.floor(tenths / 600), seconds = Math.floor(tenths / 10) % 60;
  const words = minutes ? [minutes] : [];
  if (minutes && seconds < 10) words.push("oh");
  return [...words, seconds, tenths % 10];
}
// The clips for a number: whole if the pack has it, else tens and ones (21 → 20, 1), else digit by digit.
// A digit that ends what is said has a clip of its own, where the voice falls.
function numberClips(n, spans, ends) {
  const ones = d => ends && spans[`t_${d}`] ? `t_${d}` : `n_${d}`;
  if (n < 10) return [ones(n)];
  if (spans[`n_${n}`]) return [`n_${n}`];
  if (n < 100) return [`n_${n - n % 10}`, ones(n % 10)];
  return [...String(n)].map(d => `n_${d}`);
}
const NAME_GAP_MS = 120;
// A lap callout as [clip or recording, gap after it in ms].
function phrase({lap, ms, diff, best, holeshot, finished, lastLap}, sprite, pilot) {
  const spans = sprite.meta.clips, pauseMs = 200, decGapMs = 120;   // the words are quick and the pauses real: after the name and before praise, and before the tenths
  const items = pilot ? [[pilot, pauseMs]] : [];
  const number = (n, gap, ends) => numberClips(n, spans, ends).forEach((k, i, a) => items.push([k, i === a.length - 1 ? gap : 15]));
  if (holeshot) items.push(["holeshot", 0]);
  if (lap != null) { items.push(["lap", 20]); number(lap, pauseMs); }
  const time = (ms, after) => timeWords(ms).forEach((n, i, a) => {
    const gap = i === a.length - 1 ? after : i === a.length - 2 ? decGapMs : n === "oh" ? 15 : 25;
    if (n === "oh") items.push([n, gap]); else number(n, gap, i === a.length - 1);
  });
  const more = diff && spans[diff[0]], praise = best && spans[best];
  if (ms != null) time(ms, more || praise ? pauseMs : 25);
  if (more) { items.push([diff[0], 25]); time(diff[1], praise ? pauseMs : 25); }
  if (praise) items.push([best, pauseMs]);
  if (finished && spans.finished) items.push(["finished", 0]);
  if (lastLap && spans.last_lap) items.push(["last_lap", 0]);
  return items;
}
function audioItems(items, sprite) {
  return items.map(([key, gap]) => {
    if (typeof key !== "string") return [key, 0, key.duration, gap];
    if (!sprite.meta.clips[key]) throw Error(`Missing voice clip ${key}`);
    const [start, end] = sprite.meta.clips[key];
    return [sprite.buffer, start, end - start, gap];
  });
}
const sources = new Set();
let hushed = 0;   // counts interrupts, so that what was cut off does not carry on
function hush() {
  ++hushed;
  for (const src of sources) src.stop();
  if (speaking.size) speechSynthesis.cancel();   // it would also cut off another page's speech
}
function playAudio(items, ring = false, rate = 1, delayMs = 0) {
  return new Promise(resolve => {
    let t = ac.currentTime + .008 + delayMs / 1000, src;
    if (ring) t = chime(t);
    for (const [buffer, offset, duration, gap] of items) {
      const source = src = ac.createBufferSource(); source.buffer = buffer; source.playbackRate.value = rate;
      source.connect(output()); source.start(t, offset, duration);
      sources.add(source); source.addEventListener("ended", () => sources.delete(source));
      t += duration / rate + gap / 1000;
    }
    if (src) src.addEventListener("ended", () => resolve());
    else setTimeout(resolve, (t - ac.currentTime) * 1000);   // only the chime, or nothing
  });
}
// What the voice calls a pilot: as the list has it said, else their name. A channel without a pilot is called nothing.
const calledAs = ({id, name}) => { const p = profile(id); return p ? p.say || p.name : id ? name : ""; };
// The pilot's recording, the name as this browser made it, one baked into the pack, or "pilot 3" for the pilot who has the third channel. Anyone else
// who flies there in a race is not pilot 3, nor is a channel without a pilot, so the pack says no name: null.
async function pilotClip(who, sprite) {
  const custom = await clipOf(who), name = `name_${slug(profile(who.id)?.name || who.name)}`;
  return custom || madeName(who) || (!who.id ? null : sprite.meta.clips[name] ? name : who.id === prefs.seated[who.seat] ? `pilot_${who.seat + 1}` : null);
}
// Plays [clip, gap] items.
const playItems = (items, sprite, ring = false) => playAudio(audioItems(items, sprite), ring, prefs.callouts.rate);
async function playPack(job, sprite) {
  await playItems(phrase(job, sprite, job.named ? null : await pilotClip(job, sprite)), sprite, prefs.callouts.chime && !job.rung);
}
// The clips of a part that is not a pilot, as [clip, gap after it in ms]. [words, number] is one sentence: a clip of all
// of it if the pack has one, or else the words, which end where the voice pauses for the number, and the number.
function partClips(part, spans) {
  if (!Array.isArray(part)) return [[part, 60]];
  const [words, n] = part, whole = `${words}_${n}`, keys = spans[whole] ? [whole] : [words, ...numberClips(n, spans, true)];
  return keys.map((k, i) => [k, i === keys.length - 1 ? 60 : i && 15]);
}
// An announcement: clip names, [words, number] and {seat, id, name} pilots. It ends before a pilot the pack cannot
// name: "Race finished", without "wins".
async function playAnnouncement(parts, sprite) {
  const items = [];
  for (const part of parts) {
    if (typeof part === "string" || Array.isArray(part)) items.push(...partClips(part, sprite.meta.clips));
    else {
      const clip = await pilotClip(part, sprite);
      if (!clip) break;
      items.push([clip, 60]);
    }
  }
  await playItems(items, sprite);
}
// Lap callouts and race announcements share one queue, so no two voices talk at once.
// A lap callout that has waited too long is dropped; an announcement never is.
const queue = [], MAX_AGE_MS = 4500;
let calling = false;
async function audioReady() {
  // Before the first tap some browsers never settle resume(): do not wait on it.
  if (audio().state !== "running") await Promise.race([ac.resume(), new Promise(r => setTimeout(r, 500))]);
  if (ac.state !== "running") throw Object.assign(Error("Audio is blocked until the page is tapped"), {blocked: true});
}
// The callout in the browser's voice, after the chime and the pilot's own recording if there is one. What has been
// heard is noted on the job (rung, named), so that another voice only says the rest.
async function browserCallout(job, v) {
  if (job.text) {
    const ms = await speak(job.text, v);
    if (job.start && ms) paces.set(paceKey(v), ms / (guessMs(job.text) / prefs.callouts.rate));
    return;
  }
  const c = prefs.callouts, gen = hushed;
  const clip = job.named ? null : await clipOf(job), ring = c.chime && !job.rung;
  if (ring || clip) {
    try {
      await audioReady();
      job.rung = true;
      if (clip) { job.named = true; await playAudio([[clip, 0, clip.duration, NAME_GAP_MS]], ring); }
      else await new Promise(r => setTimeout(r, (chime(ac.currentTime) - ac.currentTime) * 1000));
    } catch (e) { console.warn(e); }   // no audio: the voice says it all
  }
  const words = passWords(job);
  if (words.length && gen === hushed) await speak(words.join(", "), v);
}
const passWords = ({named, name, speed, holeshot, lap, ms, diff, best, finished, lastLap}) => [!named && name, speed && `speed ${speed}`, holeshot && "holeshot", lap != null && `lap ${lap}`,
  ms != null && spoken(ms), diff && `${diff[0]} ${spoken(diff[1])}`, best && best.replace("_", " "), finished && "finished", lastLap && "last lap"].filter(Boolean);
// Says the job with the first voice that works, unless it is over. Another voice follows only when nothing was heard.
async function callOut(job, over) {
  if (trying && !job.backup) await trying;
  if (robot && !pack) await initialAudio;   // is there a backup voice? The robot waits to be told
  for (let v; !job.backup && !over() && canSpeak && (v = voice(noPack || !!job.speed));) {   // the pack has no word for a speed
    const now = job.pick ? job.pick(v) : job; if (!now) return;
    try { return await browserCallout(now, v); }
    catch (e) {
      if (e.blocked) throw e;
      console.warn(e); brokenVoice(v);
      if (e.unsure) return;   // it may have been heard
    }
  }
  if (over() || job.speed) return;
  await initialAudio;
  if (over()) return;
  if (!pack) throw Error("No voice: this browser cannot speak, and the backup voice is not downloaded yet");
  await audioReady();
  const now = job.pick ? job.pick(null) : job;
  if (now?.parts) await playAnnouncement(now.parts, pack);
  else if (now) await playPack(now, pack);
}
async function callout(job, age = 0) {
  queue.push({job, at: job.text || job.pick ? Infinity : performance.now() - age});
  if (calling) return;
  calling = true;
  while (queue.length) {
    const {job, at} = queue.shift(), gen = hushed, over = () => performance.now() - at > MAX_AGE_MS || gen !== hushed;   // too old, or interrupted
    try {
      if (over() || (!job.text && !job.test && !prefs.callouts.on) || job.speed && queue.length) continue;   // a speed keeps no lap waiting
      if (job.test || await myTurn(job.key)) await callOut(job, over);
    } catch (e) { voiceError(e); }
  }
  calling = false;
}
// text is what the browser's voice says; parts are the same for a voice pack (playAnnouncement).
function say(text, parts, {interrupt = false} = {}) {
  if (!canSpeak && !pack && !loadingPack) return;
  if (interrupt) { queue.length = 0; hush(); }
  callout({text, parts, key: `${roundKeyOf(session(), session().rounds.at(-1))}:${text}`});
}
