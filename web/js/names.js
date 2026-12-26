// ---------- names in the backup voice ----------
// The backup voice has no names. A browser without a good voice of its own can make them in that same voice, once the user
// has let it fetch what that takes (NAME_FILES): the word list and the reading model turn a name into sounds, the voice
// model says it, and the runtime runs the model. All of it happens in a worker of this page: no name goes anywhere.
// Nothing is fetched before that, nothing is kept or run that is not the very file written here, and all is kept at once or
// not at all. Names are made beforehand and kept, so that a lap only looks one up; one that is not made yet is said as without this.
// A name that is made takes a second or two, and the worker some 600 MB while it lasts, so it ends after the last one.
const NAME_FILES = (() => {   // [what, where, bytes, SHA-256], the largest last
  const hub = (repo, at, file) => `https://huggingface.co/${repo}/resolve/${at}/${file}`, ort = file => `https://cdn.jsdelivr.net/npm/onnxruntime-web@1.31.1/dist/${file}`;   // MIT
  const kitten = file => hub("KittenML/kitten-tts-2-nano", "0843ae614780b04e4260c91b601e374c4b81250d", `g2p/${file}`), kokoro = file => hub("onnx-community/Kokoro-82M-v1.0-ONNX", "1939ad2a8e416c0acfeecc08a694d14ef25f2231", file);   // both Apache-2.0
  return [["run", ort("ort.wasm.bundle.min.mjs"), 77024, "51bd7168175767324ab0acfcfc4ca94a096a3826e3ebac9ccc4f195eb865f8dd"],
    ["style", kokoro("voices/af_heart.bin"), 522240, "d583ccff3cdca2f7fae535cb998ac07e9fcb90f09737b9a41fa2734ec44a8f0b"],
    ["read", kitten("g2p_bart_en_us/model.safetensors"), 3011692, "dc4a02e62d4fcb4bb4097ecf00db89b8e1a12a549a52ab6adfbba220b80a55c5"],
    ["words", kitten("cmu_misaki_us.json"), 3418388, "ae564e1a76df3501058a5ec99d135d016759c9475042fb6c3811374daee1ef04"],
    ["wasm", ort("ort-wasm-simd-threaded.wasm"), 14848852, "4b884c203b0fa48d057be3332c65513ff85aa3c5bddd6946acc0fab7ecda001d"],
    ["model", kokoro("onnx/model_quantized.onnx"), 92361116, "fbae9257e1e05ffc727e951ef9b9c98418e6d79f1c9b6b13bd59f5c9028a1478"]];
})();

// These run in the worker, which gets them as text: they use nothing of the page but each other.
// One transaction on what is kept: the files by what they are, a name's sound by "say <name>", and "is", which files they were.
async function nameStore(mode, work) {
  const db = await new Promise((done, no) => {
    const q = indexedDB.open("c5gate-names", 1); q.onupgradeneeded = () => q.result.createObjectStore("kept"); q.onsuccess = () => done(q.result); q.onerror = () => no(q.error);
  });
  try {
    return await new Promise((done, no) => {
      const t = db.transaction("kept", mode), q = work(t.objectStore("kept")); t.oncomplete = () => done(q?.result); t.onabort = () => no(t.error || Error("Not kept"));
    });
  } finally { db.close(); }
}
function sha256(bytes) {   // crypto.subtle is only there over https
  const K = [], h = new Int32Array(8), w = new Int32Array(64), root = (n, p) => (n ** (1 / p) % 1) * 2 ** 32 | 0;
  for (let n = 2; K.length < 64; n++) { let i = 2; while (n % i) i++; if (i === n) { if (K.length < 8) h[K.length] = root(n, 2); K.push(root(n, 3)); } }
  const k = Int32Array.from(K), n = bytes.length, whole = n - n % 64, end = new Uint8Array(n % 64 < 56 ? 64 : 128), size = new DataView(end.buffer);
  end.set(bytes.subarray(whole)); end[n % 64] = 128; size.setUint32(end.length - 8, n / 2 ** 29); size.setUint32(end.length - 4, n * 8 >>> 0);
  const run = (b, to) => {
    for (let at = 0; at < to; at += 64) {
      for (let i = 0; i < 16; i++) { const j = at + 4 * i; w[i] = b[j] << 24 | b[j + 1] << 16 | b[j + 2] << 8 | b[j + 3]; }
      for (let i = 16; i < 64; i++) { const x = w[i - 15], y = w[i - 2]; w[i] = w[i - 16] + w[i - 7] + ((x >>> 7 | x << 25) ^ (x >>> 18 | x << 14) ^ x >>> 3) + ((y >>> 17 | y << 15) ^ (y >>> 19 | y << 13) ^ y >>> 10); }
      let [a, b1, c, d, e, f, g, x] = h;
      for (let i = 0; i < 64; i++) {
        const t = x + ((e >>> 6 | e << 26) ^ (e >>> 11 | e << 21) ^ (e >>> 25 | e << 7)) + (e & f ^ ~e & g) + k[i] + w[i] | 0, u = ((a >>> 2 | a << 30) ^ (a >>> 13 | a << 19) ^ (a >>> 22 | a << 10)) + (a & b1 ^ a & c ^ b1 & c) | 0;
        x = g; g = f; f = e; e = d + t | 0; d = c; c = b1; b1 = a; a = t + u | 0;
      }
      h[0] += a; h[1] += b1; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += x;
    }
  };
  run(bytes, whole); run(end, end.length); return [...h].map(x => (x >>> 0).toString(16).padStart(8, "0")).join("");
}
// The reading model for a word the list lacks, as most nicknames: a small BART, one layer each way.
function wordReader(file) {
  const head = Number(new DataView(file.buffer, file.byteOffset).getBigUint64(0, true)), at = JSON.parse(new TextDecoder().decode(file.subarray(8, 8 + head))), D = 128;
  const W = Object.fromEntries(Object.entries(at).filter(([k]) => k.startsWith("model.")).map(([k, {data_offsets: [a, b]}]) => [k.slice(6), new Float32Array(file.slice(8 + head + a, 8 + head + b).buffer)]));
  const LETTERS = "____AIOWYbdfhijklmnpstuvwz'-.BCDEFGHJKLMNPQRSTUVXZacegoqrxy", SOUNDS = "____AIOWYbdfhijklmnpstuvwzæðŋɑɔəɛɜɡɪɹɾʃʊʌʒʔʤʧˈˌθᵊᵻ";
  const dot = (a, ai, b) => { let s = 0; for (let i = 0; i < b.length; i++) s += a[ai + i] * b[i]; return s; };
  const lin = (x, k) => x.map(v => W[k + ".bias"].map((b, r) => b + dot(W[k + ".weight"], r * v.length, v)));
  const norm = (x, k) => x.map(v => { const m = v.reduce((a, b) => a + b) / D, s = Math.sqrt(v.reduce((a, b) => a + (b - m) ** 2, 0) / D + 1e-5); return v.map((a, i) => (a - m) / s * W[k + ".weight"][i] + W[k + ".bias"][i]); });
  const add = (x, y) => x.map((v, i) => v.map((a, j) => a + y[i][j]));
  const attend = (x, from, k, back) => {
    const q = lin(x, k + ".q_proj"), K = lin(from, k + ".k_proj"), V = lin(from, k + ".v_proj");
    return lin(q.map((a, i) => {
      const s = (back ? K.slice(0, i + 1) : K).map(b => dot(a, 0, b) / Math.sqrt(D)), top = Math.max(...s), e = s.map(z => Math.exp(z - top)), all = e.reduce((p, c) => p + c), o = new Float32Array(D);
      e.forEach((p, j) => V[j].forEach((v, d) => { o[d] += p / all * v; })); return o;
    }), k + ".out_proj");
  };
  const embed = (ids, side) => norm(ids.map((t, i) => Float32Array.from({length: D}, (_, d) => W["shared.weight"][t * D + d] + W[`${side}.embed_positions.weight`][(i + 2) * D + d])), `${side}.layernorm_embedding`);
  const erf = x => { const t = 1 / (1 + .3275911 * Math.abs(x)); return Math.sign(x) * (1 - ((((1.061405429 * t - 1.453152027) * t + 1.421413741) * t - .284496736) * t + .254829592) * t * Math.exp(-x * x)); };
  const feed = (x, k) => norm(add(x, lin(lin(x, k + ".fc1").map(v => v.map(a => a * .5 * (1 + erf(a / Math.SQRT2)))), k + ".fc2")), k + ".final_layer_norm");
  const self = (x, k, back) => norm(add(x, attend(x, x, k + ".self_attn", back)), k + ".self_attn_layer_norm");
  return word => {
    const E = "encoder.layers.0", G = "decoder.layers.0", heard = feed(self(embed([1, ...[...word].slice(0, 60).map(c => LETTERS.indexOf(c, 4)).map(i => i < 0 ? 3 : i), 2], "encoder"), E), E), out = [1];
    while (out.length < 60) {
      const y = self(embed(out, "decoder"), G, true), last = feed(norm(add(y, attend(y, heard, G + ".encoder_attn")), G + ".encoder_attn_layer_norm"), G).at(-1);
      let best = 0, top = -Infinity; for (let t = 0; t < 63; t++) { const s = dot(W["shared.weight"], t * D, last); if (s > top) { top = s; best = t; } }
      if (best === 2) break; out.push(best);
    }
    return out.slice(1).map(t => t > 3 ? SOUNDS[t] : "").join("").replaceAll("ɾ", "T").replaceAll("ʔ", "t");
  };
}
// A name in the voice model's sounds: "FPVKing_22" is F, P, V, King, 2, 2. "" when nothing of it can be read.
function nameSounds(name, words, read) {
  const DIGITS = "zero one two three four five six seven eight nine".split(" "), PLAIN = {ø: "o", Ø: "O", ß: "ss", æ: "ae", Æ: "Ae", œ: "oe", Œ: "Oe", ł: "l", Ł: "L", đ: "d", Đ: "D", "’": "'"};
  const SPELL = Object.fromEntries("A ˈA|B bˈi|C sˈi|D dˈi|E ˈi|F ˈɛf|G ʤˈi|H ˈAʧ|I ˈI|J ʤˈA|K kˈA|L ˈɛl|M ˈɛm|N ˈɛn|O ˈO|P pˈi|Q kjˈu|R ˈɑɹ|S ˈɛs|T tˈi|U jˈu|V vˈi|W dˈʌbᵊlju|X ˈɛks|Y wˈI|Z zˈi".split("|").map(x => x.split(" ")));
  const t = name.replace(/[øØßæÆœŒłŁđĐ’]/g, c => PLAIN[c]).normalize("NFKD").replace(/\p{M}/gu, "");
  return [...t.matchAll(/\d|[A-Z]+(?![a-z])|[A-Z]?[a-z']+/g)].map(([piece]) => {
    const w = DIGITS[piece] ?? piece, low = w.toLowerCase(); if (Object.hasOwn(words, low)) return words[low];
    return /^[A-Z]{1,4}$/.test(w) && w.length < t.length || /^[^aeiouy]+$/i.test(w) ? [...w.toUpperCase()].map(c => SPELL[c] ?? "").join("") : read(w);
  }).filter(Boolean).join(" ");
}
// The sound as the pack's words are made (voice-pack/build_pack.py): quicker, a little higher and livelier, by moving whole
// periods of the voice closer together, and as loud.
function likePack(x) {
  const RATE = 24000, PACE = 1.2, HZ = 224, OWN_HZ = 210, TUNE = 1.3, STEP = 240, HISS = 120, LONG = 218, SHORT = 53;   // the periods looked for: 110 to 450 Hz
  const trim = x => {
    const e = Array.from({length: Math.ceil(x.length / 120)}, (_, i) => x.subarray(i * 120, i * 120 + 120).reduce((s, v) => s + v * v, 0) / 120), loud = Math.max(...e) * .0004;
    return x.slice(Math.max(0, e.findIndex(v => v > loud) * 120 - 120), (e.findLastIndex(v => v > loud) + 1) * 120 + 480);
  };
  x = trim(x); const n = x.length, at = i => i >= 0 && i < n ? x[i] : 0;
  const alike = (a, b, len) => { let s = 0, p = 0, q = 0; for (let i = 0; i < len; i++) { const u = at(a + i), v = at(b + i); s += u * v; p += u * u; q += v * v; } return s / Math.sqrt(p * q + 1e-9); };
  // The period at each step, 0 where there is no voice.
  const found = Array.from({length: Math.ceil(n / STEP)}, (_, k) => {
    const from = k * STEP - 300, r = Array.from({length: LONG - SHORT + 1}, (_, i) => alike(from, from + SHORT + i, 480)), top = Math.max(...r);
    return top < .6 ? 0 : SHORT + r.findIndex((v, i) => v > top * .9 && v >= (r[i - 1] ?? 0) && v >= (r[i + 1] ?? 0));
  }), periods = found.map((p, i) => { const near = [found[i - 1] ?? p, p, found[i + 1] ?? p].sort((a, b) => a - b); return near[1]; });
  const period = i => periods[Math.min(periods.length - 1, Math.round(i / STEP))];
  const marks = []; let voiced = false;   // [where, how far to the next, voiced]
  for (let i = 0; i < n;) {
    const p = period(i); if (!p) { marks.push([i, HISS, false]); voiced = false; i += HISS; continue; }
    let best = i, top = -Infinity;
    if (!voiced) { for (let j = i; j < i + p; j++) if (at(j) > top) { top = at(j); best = j; } }
    else for (let j = Math.round(i - p * .15); j <= i + p * .15; j++) { const s = alike(marks.at(-1)[0] - (p >> 1), j - (p >> 1), p); if (s > top) { top = s; best = j; } }
    marks.push([best, p, true]); voiced = true; i = best + p;
  }
  const out = new Float32Array(Math.ceil(n / PACE) + 480), laid = []; let m = 0;
  for (let t = 0; t * PACE < n;) {
    while (m + 1 < marks.length && Math.abs(marks[m + 1][0] - t * PACE) <= Math.abs(marks[m][0] - t * PACE)) m++;
    const [from, p, voice] = marks[m], next = voice ? RATE / (HZ * (RATE / p / OWN_HZ) ** TUNE) : p; laid.push([t, from, p]); t += next;
  }
  laid.forEach(([t, from, p], i) => {
    const mid = Math.round(t), left = Math.min(p, mid - Math.round(laid[i - 1]?.[0] ?? t - p)), right = Math.min(p, Math.round(laid[i + 1]?.[0] ?? t + p) - mid);
    for (let j = -left; j < right; j++) if (mid + j >= 0 && mid + j < out.length) out[mid + j] += at(from + j) * (.5 + .5 * Math.cos(Math.PI * j / (j < 0 ? left : right)));
  });
  const y = trim(out), top = y.reduce((a, b) => Math.max(a, Math.abs(b)), 0), sounding = y.filter(v => Math.abs(v) > top * .03), rms = Math.sqrt(sounding.reduce((s, v) => s + v * v, 0) / sounding.length);
  const gain = Math.min(10 ** (-16.5 / 20) / rms, 10 ** (-1.5 / 20) / top); return y.map(v => v * gain);
}
// {fetch: NAME_FILES} fetches and keeps the files, {make: names} makes each name's sound and keeps it.
function nameWorker() {
  const SOUNDS = new Map([..."ˈˌːᵻᵊ ,.AIOQSTWYabcdefhijklmnopqrstuvwxyzɑæɔðʤəɛɜɡɪŋɹɾʃʧʊʌʒʔθ"].map((c, i) => [c, [156, 157, 158, 177, 42, 16, 3, 4, 24, 25, 31, 33, 35, 36, 39, 41, 43, 44, 45, 46, 47, 48, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63, 64, 65, 66, 67, 68, 69, 72, 76, 81, 82, 83, 86, 87, 92, 102, 112, 123, 125, 131, 133, 135, 138, 147, 148, 119][i]]));
  const file = async (key, [what, url, size, sum], tell) => {
    const stop = new AbortController(); let late; const heard = () => { clearTimeout(late); late = setTimeout(() => stop.abort(), 60000); }; heard();   // no word for a minute: it is cut
    const r = await fetch(url, {credentials: "omit", referrerPolicy: "no-referrer", signal: stop.signal}); if (!r.ok) throw Error(`${what}: HTTP ${r.status}`);
    const bytes = new Uint8Array(size), from = r.body.getReader(); let got = 0;
    for (let x; !(x = await from.read()).done; got += x.value.length, tell(x.value.length), heard()) { if (got + x.value.length > size) throw Object.assign(Error(`${what} is not the file we know`), {why: "changed"}); bytes.set(x.value, got); }
    clearTimeout(late); tell(0); if (got !== size || sha256(bytes) !== sum) throw Object.assign(Error(`${what} is not the file we know`), {why: "changed"});
    return bytes;
  };
  const say = async (names, tell) => {
    const all = {}, had = {}; await nameStore("readonly", s => { for (const n of names) s.get(`say ${n}`).onsuccess = e => { had[n] = e.target.result; }; });   // another tab may have made them
    for (const n of names) if (had[n]) tell({name: n, wave: had[n]});
    if (!(names = names.filter(n => !had[n])).length) return;
    await nameStore("readonly", s => { for (const k of ["run", "style", "read", "words", "wasm", "model"]) s.get(k).onsuccess = e => { all[k] = e.target.result; }; });
    const ort = await import(URL.createObjectURL(new Blob([all.run], {type: "text/javascript"}))); ort.env.wasm.numThreads = 1; ort.env.wasm.wasmBinary = all.wasm;
    const model = await ort.InferenceSession.create(all.model, {executionProviders: ["wasm"]}); all.model = all.wasm = null;
    const words = JSON.parse(new TextDecoder().decode(all.words)), read = wordReader(all.read), style = new Float32Array(all.style.buffer);
    for (const name of names) {
      const sounds = nameSounds(name, words, read), ids = [...sounds + ","].map(c => SOUNDS.get(c)).filter(Boolean).slice(0, 200); let wave = new Float32Array(0);
      if (sounds) {
        const out = await model.run({input_ids: new ort.Tensor("int64", BigInt64Array.from([0, ...ids, 0], BigInt), [1, ids.length + 2]), style: new ort.Tensor("float32", style.slice(ids.length * 256, ids.length * 256 + 256), [1, 256]), speed: new ort.Tensor("float32", [1.2], [1])});
        wave = likePack(Float32Array.from(out.waveform.data));
      }
      await nameStore("readwrite", s => { s.put(wave, `say ${name}`); }); tell({name, wave});
    }
  };
  onmessage = async ({data: {fetch: files, make}}) => {
    let got = 0, told = -Infinity;
    try {
      if (files) {
        const all = [];
        for (const f of files) all.push([f[0], await file(f[0], f, n => { got += n; if (!n || performance.now() - told > 200) { told = performance.now(); postMessage({got}); } })]);
        await nameStore("readwrite", s => { s.clear(); for (const [k, bytes] of all) s.put(bytes, k); s.put(files.map(f => f[3]).join(" "), "is"); });
      } else await say(make, postMessage);
      postMessage({end: true});
    } catch (e) { postMessage({failed: String(e?.message || e), why: e?.why || (/quota/i.test(e?.name) ? "full" : got ? "cut" : "")}); }
  };
}

// The page's side. What it is doing: "none", "fetching", "here" or "failed", and why it failed.
const NAMES_SIZE = NAME_FILES.reduce((n, f) => n + f[2], 0), NAMES_ARE = NAME_FILES.map(f => f[3]).join(" ");
const maker = {state: "none", got: 0, why: "", again: true, fresh: false, worker: null, tried: new Set()}, madeNames = new Map();   // name: its sound, null when it cannot be said
const NAMES_LATER_MS = 10000;   // after the page has opened: the browser has told of its voices by then
const onPhone = /Android|iPhone|iPad/.test(navigator.userAgent) || navigator.maxTouchPoints > 1 && /Macintosh/.test(navigator.userAgent);   // too little memory for it, and they have good voices
const wantsNames = () => !onPhone && !voices.length && performance.now() > NAMES_LATER_MS;
const nameAnswer = () => keepRead("c5names");   // kept once it was answered, whatever it was: asked once in each browser
const namesNow = (state, why = "") => { Object.assign(maker, {state, why, got: 0}); drawNameVoice(); };
// Which names lack a sound: those who fly first. A recording of the user's own goes before one.
const namesToMake = (ids = [...sitting(), ...placed(), ...people().map(p => p.id)]) => [...new Set(ids.filter(id => alive(id) && !clips.has(id) && !clipsOf(id).length).map(id => calledAs({id})))].filter(n => n && !madeNames.has(n) && !maker.tried.has(n));
// For the page: null where the browser speaks well itself, else {state, got, size: in bytes, why}.
const nameVoice = () => wantsNames() || maker.state !== "none" && !voices.length ? {state: maker.state, got: maker.got, size: NAMES_SIZE, why: maker.why, again: maker.again} : null;
const askNameVoice = () => wantsNames() && maker.state === "none" && !nameAnswer() && !!pack && prefs.callouts.on && prefs.callouts.name && navigator.onLine && !raceState() && !busyState(session().state) && namesToMake([...sitting(), ...placed()]).length > 0;   // not for one who is only on the list
function noNameVoice() { keepWrite("c5names", "no"); drawNameVoice(); }
function startNames(job, told) {
  const w = maker.worker = new Worker(URL.createObjectURL(new Blob([[nameStore, sha256, wordReader, nameSounds, likePack, nameWorker].join("\n") + "\nnameWorker();"], {type: "text/javascript"})));
  const ends = m => { if (maker.worker !== w) return; w.terminate(); maker.worker = null; told(m); };
  w.onmessage = ({data: m}) => m.end || m.failed ? ends(m) : maker.worker === w && told(m);
  w.onerror = e => { e.preventDefault?.(); ends({failed: e.message || "The worker did not start"}); };
  w.postMessage(job);
}
function stopNames() { maker.worker?.terminate(); maker.worker = null; }
function fetchNameVoice() {
  if (maker.state === "fetching") return;
  stopNames(); namesNow("fetching");
  startNames({fetch: NAME_FILES}, m => {
    if (m.got) { maker.got = m.got; return drawNameVoice(); }
    if (m.end) { madeNames.clear(); maker.tried.clear(); maker.fresh = true; namesNow("here"); return keepWrite("c5names", "yes"); }
    console.warn(m.failed); maker.again = m.why !== "changed"; namesNow("failed", {full: "There is no room for it in this browser", changed: "The dongle needs a newer version for it", cut: "The download was cut off"}[m.why] || "There is no internet");
  });
}
function cancelNameVoice() { if (maker.state === "fetching") dropNameVoice(); }
function dropNameVoice() {
  stopNames(); madeNames.clear(); maker.tried.clear(); keepWrite("c5names", "no"); namesNow("none");
  nameStore("readwrite", s => { s.clear(); }).then(() => keepWrite("c5names", `no ${Date.now()}`)).catch(voiceError);   // a new word, so that the other tabs are told once it is gone
}
// What this browser has kept: the files, if they are the ones this page asks for, and every name's sound.
async function loadNames() {
  try {
    if (onPhone || maker.state === "fetching") return;
    const kept = await nameStore("readonly", s => s.get("is")); if (kept !== NAMES_ARE) return void (maker.state === "here" && (stopNames(), madeNames.clear(), namesNow("none")));
    const range = IDBKeyRange.bound("say ", "say!"), [keys, waves] = await Promise.all([nameStore("readonly", s => s.getAllKeys(range)), nameStore("readonly", s => s.getAll(range))]);
    keys.forEach((k, i) => keepName(k.slice(4), waves[i])); if (maker.state === "none") namesNow("here");
  } catch (e) { console.warn(e); }
}
addEventListener("storage", e => { if (e.key === "c5names") loadNames(); });   // fetched or removed in another tab
function keepName(name, wave) {
  if (!wave.length) return void madeNames.set(name, null);
  const b = audio().createBuffer(1, wave.length, 24000); b.copyToChannel(wave, 0); madeNames.set(name, b);
}
const madeName = who => madeNames.get(calledAs(who));
// Polled: the tab that speaks makes the names that lack a sound, but not while a race is on.
function tendNames() {
  if (maker.state !== "here" || maker.worker || !wantsNames() || elsewhere() || raceState() || busyState(session().state)) return;
  const make = namesToMake(); if (!make.length) return;
  make.forEach(n => maker.tried.add(n));   // one that fails is tried again when the page is opened the next time
  startNames({make}, m => { if (m.name != null) keepName(m.name, m.wave); else if (m.failed) { console.warn(m.failed); toast("Could not make the pilots' names"); } });
}
