// ---------- pilot clips and voice packs (browser storage is per timer address) ----------
let voiceDB;
async function voiceData(key, value) {
  const db = await (voiceDB ??= new Promise((resolve, reject) => {
    const req = indexedDB.open("c5gate-voice", 1);
    req.onupgradeneeded = () => req.result.createObjectStore("audio");
    req.onsuccess = () => resolve(req.result);
    req.onerror = () => reject(req.error);
  }));
  return new Promise((resolve, reject) => {
    const tx = db.transaction("audio", value === undefined ? "readonly" : "readwrite");
    const store = tx.objectStore("audio");
    const req = value === undefined ? store.get(key) : value === null ? store.delete(key) : store.put(value, key);
    tx.oncomplete = () => resolve(req.result);
    tx.onabort = () => reject(tx.error || Error("Audio storage unavailable"));
  });
}
const audio = () => ac ??= new (window.AudioContext || window.webkitAudioContext)();
const decode = bytes => audio().decodeAudioData(bytes.slice(0)); // decoding detaches the input
// A browser that wants a tap first gets a button that stays, not a message over the page.
const voiceError = e => { console.warn(e); if (e.blocked) { soundBlocked = true; drawSound(); } else toast(e.message || "Could not load audio"); };
const profile = id => prefs.profiles.find(p => p.id === id);
const slug = name => name.trim().toLowerCase().replace(/[^\p{L}\p{N}]/gu, "_").replace(/^_+|_+$/g, "");
const MAX_CLIP_BYTES = 16384;
const clips = new Map(), boardClips = new Map(), writes = [];
const clipURL = seat => `/api/voice/pilot/${seat}`;
const localClip = ({id, name}) => clips.get(id || name && prefs.profiles.find(p => slug(p.name) === slug(name))?.id);
// A pilot's own recording: this browser's, else the dongle's. That has eight places, and its list says what lies in each,
// prefs.clipAt: "<whose> <mark of the bytes>", without a mark when it was removed. So a place whose bytes are not what the
// list says is nobody's, and a page that has no recording itself has no reason to take one away.
const clipOf = async who => localClip(who)?.buffer || (clipsOf(who.id).length ? await loadPlace(clipsOf(who.id)[0]) : null);
const clipsOf = id => id ? prefs.clipAt.flatMap((x, i) => x.split(" ")[0] === id ? [i] : []) : [];
function clipMark(bytes) {   // length and FNV-1a: crypto.subtle is only there over https
  let h = 2166136261; for (const b of new Uint8Array(bytes)) h = Math.imul(h ^ b, 16777619);
  return `${bytes.byteLength.toString(36)}.${(h >>> 0).toString(36)}`;
}
async function loadPilot(p) {
  const bytes = await voiceData(p.id);
  if (bytes) clips.set(p.id, {bytes, buffer: await decode(bytes)});
}
async function readPlace(i, mark) {
  try {
    const r = await fetch(clipURL(i), {cache: "no-store", signal: AbortSignal.timeout(READ_MS)});
    if (!r.ok) throw Error(`Pilot clip HTTP ${r.status}`);
    const bytes = await r.arrayBuffer(); if (clipMark(bytes) !== mark) throw Error(`Recording ${i} is not the one that the dongle's list tells of`);
    return await decode(bytes);
  } catch (e) { console.warn(e); return null; }
}
// Read once for each recording that lies there, and again a little later when that failed. A first pass can share an outstanding read.
const PLACE_AGAIN_MS = 5000, placeRead = (i, mark) => { const x = boardClips.get(i); return x?.mark === mark && !(performance.now() - x.failed > PLACE_AGAIN_MS); };
function loadPlace(i) {
  const mark = prefs.clipAt[i].split(" ")[1]; if (!mark) return null;
  if (!placeRead(i, mark)) { const x = {mark, buffer: readPlace(i, mark)}; boardClips.set(i, x); x.buffer.then(b => { if (!b) x.failed = performance.now(); }); }
  return boardClips.get(i).buffer;
}
function prefetchClip() {   // one per poll, of those who fly
  const i = prefs.clipAt.findIndex((x, i) => { const [id, mark] = x.split(" "); return mark && prefs.seated.includes(id) && !clips.has(id) && !placeRead(i, mark); });
  if (i >= 0) loadPlace(i);
}
// Puts this browser's recording of a pilot in a place on the dongle, or takes away what is there when it has none. The list
// is told after that. One at a time for each place.
function putClip(i, id) {
  const what = `${i} ${id}`; giving.add(what);
  writes[i] = Promise.resolve(writes[i]).then(async () => {
    const body = clips.get(id)?.bytes;
    if (!body && !clipsOf(id).includes(i)) return void giving.delete(what);   // another page has put somebody else's there
    if (body?.byteLength > MAX_CLIP_BYTES) throw Error("Saved clip exceeds 16 KB");
    const r = await fetch(clipURL(i), {method: body ? "PUT" : "DELETE", body});
    if (r.status === 501 || body && r.status === 404) return;   // no such place
    if (!r.ok && r.status !== 404) throw Error(`Pilot clip HTTP ${r.status}`);
    prefs.clipAt[i] = `${id} ${body ? clipMark(body) : ""}`; giving.delete(what); savePrefs();
    if (clips.get(id)?.bytes !== body) putClip(i, id);   // changed meanwhile
  }).catch(e => { console.warn(e); toast(`Could not keep the recording of ${nameOf(id) || "a pilot"} on the dongle`); });
}
const giving = new Set();   // "<place> <whose>": on its way, or refused, which is tried again after a reload
// Whoever flies, and has a recording here and none on the dongle, gets it there for the other pages: in the place of their
// channel, but not where a heat has someone else fly, for it would change hands with each heat.
function giveClips() {
  if (!direct()) prefs.seated.forEach((id, i) => {
    if (clips.has(id) && !clipsOf(id).length && !giving.has(`${i} ${id}`) && !prefs.heats.some(x => x[i] && x[i] !== id)) putClip(i, id);
  });
}
async function changeClip(id, file) {
  if (file?.size > MAX_CLIP_BYTES) throw Error("Choose a clip of 16 KB or less");
  const bytes = file ? await file.arrayBuffer() : null;
  const buffer = bytes && await decode(bytes);
  if (!profile(id)) return;
  await voiceData(id, bytes);
  if (bytes) clips.set(id, {bytes, buffer}); else clips.delete(id);
  giving.clear(); clipsOf(id).forEach(i => putClip(i, id));
  renderPilots();
}

const PACK_MP3 = "/voice/pack.mp3", PACK_JSON = "/voice/pack.json";
// The backup voice, for a browser that cannot speak (firmware/webui-dev/voice-pack/build_pack.py),
// pinned to the commit that added it. The page is served without it, so a browser with internet
// fetches it once, keeps it and hands it to the base station.
const VOICE_PACKS = "https://raw.githubusercontent.com/liltaket/c5-laptimer/4e16c6a9d270e2dccea7b7edea40b42c1c9ac280/firmware/webui-dev/voice-pack/voice_";
const BACKUP_VOICE = "en";
// What every pack must say: numbers are composed from these, and a pilot without a name is called by seat when there are no heats.
const CORE_CLIPS = ["lap", ...Array.from({length: 8}, (_, i) => `pilot_${i + 1}`),
  ...Array.from({length: 20}, (_, i) => `n_${i}`), ...Array.from({length: 8}, (_, i) => `n_${(i + 2) * 10}`)];
const PACK_RETRY_MS = 60000;
let pack = null, loadingPack = true, boardPending = null, packTriedAt = 0, packTried, noPack = false;   // noPack: tried, and there is none
const firstPack = new Promise(done => packTried = done);
async function fetchVoice(url) {
  const r = await fetch(url, {signal: AbortSignal.timeout(30000)});
  if (!r.ok) throw Error(`Voice pack HTTP ${r.status}`);
  return r;
}
async function fetchPack(json, mp3) {
  const meta = await (await fetchVoice(json)).json();
  const bytes = await (await fetchVoice(mp3)).arrayBuffer();
  return {meta, bytes};
}
async function readPack({meta, bytes}) {
  const clips = meta?.clips;
  if (!clips || typeof clips !== "object" || Array.isArray(clips) || !Object.keys(clips).length)
    throw Error("The manifest needs a clips object");
  const missing = CORE_CLIPS.find(k => !clips[k]);
  if (missing) throw Error(`The pack has no ${missing} clip`);
  const buffer = await decode(bytes);
  for (const span of Object.values(clips)) {
    if (!Array.isArray(span) || span.length !== 2 || !span.every(Number.isFinite) ||
        span[0] < 0 || span[1] <= span[0] || span[1] > buffer.duration + .05) throw Error("Clip times do not match the audio");
  }
  return {meta, buffer, size: (bytes.byteLength / 1024).toFixed(1)};
}
// The backup voice from GitHub, kept in this browser. An older revision serves while a newer one cannot be fetched.
async function githubVoice() {
  const key = `voice:${BACKUP_VOICE}`, from = VOICE_PACKS + BACKUP_VOICE;
  let data = await voiceData(key).catch(e => { console.warn(e); return null; });
  if (data?.from !== from) {
    try {
      const got = {...await fetchPack(from + ".json", from + ".mp3"), from};
      await readPack(got);   // keep only audio this browser can play
      data = got;
      await voiceData(key, data).catch(e => console.warn(e));
    } catch (e) { if (!data) throw e; console.warn(e); }
  }
  return data;
}
// The base station's pack if it is the backup voice, else that voice from GitHub, which the base station
// then gets (alpha.10 left a Norwegian one there). Another pack serves while GitHub cannot be reached.
// Loaded once the first laps are shown, as the base station answers one request at a time.
async function loadPack() {
  loadingPack = true; packTriedAt = Date.now(); renderPack();
  try {
    let onBoard = null;
    try { onBoard = await readPack(await fetchPack(PACK_JSON, PACK_MP3)); } catch (e) { console.warn(e); }
    const now = p => p?.meta.id === BACKUP_VOICE && !!p.meta.clips.personal_best;   // an older one lacks some of the words
    if (now(onBoard)) { pack = onBoard; return; }
    try {
      const data = await githubVoice();
      if (onBoard?.meta.id === BACKUP_VOICE && !now(data)) { pack = onBoard; return; }   // no newer one without internet
      pack = await readPack(data);
      boardPending = data;
    } catch (e) { if (!onBoard) throw e; console.warn(e); pack = onBoard; }
  } catch (e) {
    console.warn(e);
  } finally { loadingPack = false; noPack = !pack; packTried(); renderPack(); }
}
// Polled: load a missing pack, and give the base station the picked one when nothing else runs.
function tendPack() {
  if (!pack && st && !behind && (!packTriedAt || !loadingPack && Date.now() - packTriedAt > PACK_RETRY_MS)) loadPack();
  if (!boardPending || loadingPack || !st || direct() || raceState() || busyState(session().state) || ota?.active) return;
  const data = boardPending; boardPending = null;
  putBoardPack(data).then(() => toast("Saved the backup voice on the dongle")).catch(voiceError);
}
async function putBoardPack({meta, bytes}) {
  for (const [url, body] of [[PACK_MP3, bytes], [PACK_JSON, JSON.stringify(meta)]]) {
    const r = await fetch(url, {method: "PUT", body});
    if (!r.ok) throw Error(`Could not save ${url} on the board (HTTP ${r.status})`);
  }
}
