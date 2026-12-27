// ---------- the list of people ----------
const newId = () => Array.from(crypto.getRandomValues(new Uint8Array(8)), b => "abcdefghijkmnpqrstuvwxyz23456789"[b % 32]).join("");
// A name that is there already is that person, also one who was deleted.
function addPerson(name) {
  name = name.trim(); let p = people().find(p => sameName(p.name, name)) || prefs.profiles.find(p => sameName(p.name, name));
  if (p) delete p.gone; else prefs.profiles.push(p = {id: newId(), name});
  savePrefs(); return p;
}
function renamePerson(id, name) {   // false: somebody has it
  name = name.trim(); if (!name || people().some(p => p.id !== id && sameName(p.name, name))) return false;
  profile(id).name = name; savePrefs(); arrange(); return true;
}
async function dropPerson(id) {   // the laps keep the name
  profile(id).gone = true; prefs.seated.forEach((x, i) => { if (x === id) sit("", i); });
  for (const x of prefs.heats) for (const s in x) if (x[s] === id) delete x[s];
  pilotOpen = null; savePrefs(); arrange(); renderPilots();
  const had = clips.delete(id); clipsOf(id).forEach(i => putClip(i, id)); if (had) await voiceData(id, null);
}
// Who is asked for first on a channel: whoever flew on it last, then the others, the latest first.
const peopleFor = seat => { const mhz = plain(slotsNow()[seat]?.mhz); return people().sort((a, b) => (plain(b.mhz) === mhz) - (plain(a.mhz) === mhz) || (b.at || 0) - (a.at || 0)); };

