// ---------- Spotify ----------
// The pilot's own Spotify, asked from this browser: the sign-in stays in it, and nothing goes by way of the timer or the dongle.
// Works on plain http: no crypto.subtle and no navigator.locks there.
const SPOT_ACCOUNTS = "https://accounts.spotify.com", SPOT_API = "https://api.spotify.com/v1/me/player";
// Where Spotify sends the pilot back: to a page that is https (cloud/return/), which sends them on here. Each person has pasted it, letter for
// letter, in their app at Spotify. On the pilot's own computer Spotify comes straight back.
const SPOT_RETURN = "https://liltaket.github.io/c5-laptimer/return/";
const SPOT_HERE = location.hostname === "127.0.0.1", SPOT_BACK = SPOT_HERE ? location.origin + "/" : SPOT_RETURN;
// That page goes only to these, so from any other address a sign-in would not come back.
const SPOT_HOST = /^(laptimer(-[2-9])?\.local|192\.168\.7[2-9]?\.1|timer\.local|192\.168\.4\.1)$/;
const spotCan = () => SPOT_HERE || !location.port && SPOT_HOST.test(location.hostname);
const spotWhere = () => direct() ? "http://timer.local" : "http://laptimer.local";   // the address to open instead
// The Client ID of the page's own app at Spotify: Connect goes straight to the sign-in. Only the people added to that app get further, so an
// app of one's own is the second choice. Empty: that is the only one. It is no secret; the client secret is, and is never needed here.
const SPOT_APP = "";
const SPOT_SCOPES = "user-read-playback-state user-modify-playback-state";
const SPOT_MS = 10000, LATER = ms => new Promise(r => setTimeout(r, ms));
const spot = {get: k => keepRead("c5spot." + k), set: (k, v) => keepWrite("c5spot." + k, `${v}`), del: k => keepWrite("c5spot." + k, null)};
const spotIn = () => !!spot.get("refresh");
// id is the app that the sign-in kept here was made with: every tab renews with it, so it changes only together with the tokens.
let spotLast = spot.get("id");   // the app of this tab's last try, which can have come to nothing
const spotOurs = (id = spotLast) => !!SPOT_APP && id === SPOT_APP;
const spotOwn = () => { const id = spot.get("own") ?? spot.get("id") ?? ""; return id === SPOT_APP ? "" : id; };   // the app of one's own. Before there was SPOT_APP it was only in id
// Said before anybody connects, with Spotify's rules in mind.
const SPOT_PRIVACY = `<a href="${SPOT_RETURN}" target="_blank" rel="noopener">Privacy</a>`, SPOT_TELLS = `The page asks Spotify what is playing and can control it. The sign-in stays in this browser. ${SPOT_PRIVACY}`;

const b64url = b => btoa(String.fromCharCode(...b)).replace(/\+/g, "-").replace(/\//g, "_").replace(/=+$/, "");
const spotRandom = n => b64url(crypto.getRandomValues(new Uint8Array(n)));

// The sign-in (authorization code with PKCE): to Spotify's page and back to this one, in this tab.
let spotBarred = false;   // the account was not on the app's list: Spotify is to ask who it is, and not take the same one again
const SPOT_AGAIN = "Spotify wants you to connect again.", SPOT_GONE = "No contact with Spotify.";
function spotConnect(id, setup) {   // setup: asked in the setup, and it goes on there; "again": in one gone through again
  if (!/^[0-9a-f]{32}$/i.test(id)) throw Error("That is not a Client ID. It is 32 letters and digits.");
  if (!spotCan()) throw Error(`Spotify can only be connected at ${spotWhere()}. Open that address first.`);
  const verifier = spotRandom(48), state = `${location.hostname}~${spotRandom(18)}`;
  spot.set("own", id === SPOT_APP ? spotOwn() : id); keepWrite("c5spot.signin", JSON.stringify({id, verifier, state, setup}), true);
  location.assign(`${SPOT_ACCOUNTS}/authorize?` + new URLSearchParams({client_id: id, response_type: "code", redirect_uri: SPOT_BACK, scope: SPOT_SCOPES, state, ...(spotBarred && {show_dialog: true}), code_challenge_method: "S256", code_challenge: b64url(Uint8Array.from(sha256(new TextEncoder().encode(verifier)).match(/../g), x => parseInt(x, 16)))}));
}
// Sent back here by Spotify: the code goes out of the address at once, before the rest of the page reads it, and the page opens at the music's settings (gotoSec).
let spotCame = null, setupCame = false;
{ const q = new URLSearchParams(location.hash.startsWith("#spotify?") ? location.hash.slice(9) : SPOT_HERE ? location.search : "");
  if (q.has("state") && (q.has("code") || q.has("error"))) {
    spotCame = {code: q.get("code"), error: q.get("error"), state: q.get("state")}; const mine = keepJson("c5spot.signin", null, true); setupCame = mine?.setup; spotLast = mine?.id ?? spotLast;
    history.replaceState(null, "", "/#settings");
  } }
async function spotArrive() {
  const q = spotCame; spotCame = null; if (!q) return;
  const mine = JSON.parse(keepRead("c5spot.signin", true) || "{}"); keepWrite("c5spot.signin", null, true);
  if (!mine.state || q.state !== mine.state) throw Error("That sign-in did not start here. Connect again.");
  if (q.error) throw Error(q.error === "access_denied" ? "Spotify was not connected: the answer there was no." : "Spotify was not connected. Try again.");
  await spotToken({grant_type: "authorization_code", code: q.code, redirect_uri: SPOT_BACK, code_verifier: mine.verifier}, mine.id, true);
}
async function spotToken(body, id, anew) {
  const r = await fetch(`${SPOT_ACCOUNTS}/api/token`, {method: "POST", body: new URLSearchParams({client_id: id, ...body}), signal: AbortSignal.timeout(SPOT_MS)}).catch(() => { throw Error(SPOT_GONE); });
  const j = await r.json().catch(() => ({}));
  if (!r.ok) throw Object.assign(Error(j.error === "invalid_client" ? "Spotify does not know that Client ID." : j.error === "invalid_grant" ? SPOT_AGAIN : `Spotify refused the sign-in (${j.error || r.status}).`), {why: j.error});
  if (anew) spot.set("id", id); else if (spot.get("id") !== id) return;   // meanwhile another tab has signed in with another app
  if (j.refresh_token) spot.set("refresh", j.refresh_token);   // the one before stops working then
  spot.set("access", j.access_token); spot.set("until", Date.now() + j.expires_in * 1000 - 60000);
}
// Only invalid_grant ends a sign-in. Another tab can have renewed it just now, and what this one sent is then used up.
async function spotRenew() {
  const used = spot.get("refresh"); if (!used) throw Error(SPOT_AGAIN);
  try { await spotToken({grant_type: "refresh_token", refresh_token: used}, spot.get("id")); }
  catch (e) {
    if (e.why !== "invalid_grant") throw e;
    for (let i = 0; i < 10 && spot.get("refresh") === used; i++) await LATER(200);
    if (spot.get("refresh") === used) spotOut();
    if (!spotIn()) throw e;
  }
}
let spotRenewing = null;
async function spotAccess() {
  if (!(+spot.get("until") > Date.now())) await (spotRenewing ??= spotRenew().finally(() => spotRenewing = null));
  return spot.get("access");
}
// After a sign-in: whether this person may ask at all. Somebody who may not can sign in all the same.
async function spotTried() { try { await spotApi("GET"); } catch (e) { if (e.status === 403) { spotOut(); throw e; } } }
const spotOut = () => ["access", "refresh", "until", "wait", "strikes", "quota"].forEach(spot.del);

// A page may not read Spotify's Retry-After, so the waits are our own: 30 s, doubled each time, 15 min at most. When the quota
// is used up nothing more is asked until somebody presses Try again. The questions of a day are counted: Spotify does not say how many it allows.
const spotAsked = () => { const c = JSON.parse(spot.get("asked") || "{}"); return c.day === new Date().toDateString() ? c.n : 0; };
async function spotCall(token, method, path) {
  const Authorization = "Bearer " + token; spot.set("asked", JSON.stringify({day: new Date().toDateString(), n: spotAsked() + 1}));
  return fetch(SPOT_API + path, {method, headers: {Authorization}, cache: "no-store", signal: AbortSignal.timeout(SPOT_MS)}).catch(() => { throw Error(SPOT_GONE); });
}
async function spotApi(method, path = "") {
  if (spot.get("quota")) throw Error("No more questions to Spotify for now.");
  const left = spot.get("wait") - Date.now(); if (left > 0) throw Error(`Spotify asked us to slow down. Next try in ${Math.ceil(left / 1000)} s.`);
  let token = await spotAccess(), r = await spotCall(token, method, path);
  if (r.status === 401) { spot.del("until"); r = await spotCall(token = await spotAccess(), method, path); if (r.status === 401) { spotOut(); throw Error(SPOT_AGAIN); } }
  if (r.ok) { spot.del("strikes"); spot.del("wait"); return r.status === 200 && method === "GET" ? r.json() : null; }
  const text = await r.text(); let e = {}; try { e = JSON.parse(text).error || {}; } catch { /* a line of plain text */ }
  if (r.status === 429) {
    if (e.reason === "QUOTA_EXCEEDED") { spot.set("quota", "1"); return spotApi(method, path); }
    const n = +spot.get("strikes"); spot.set("strikes", n + 1); spot.set("wait", Date.now() + Math.min(30 * 2 ** n, 900) * 1000); return spotApi(method, path);
  }
  const barred = r.status === 403 && /not (be )?registered/i.test(text);   // "the user may not be registered", as Spotify's pages have it, or "User not registered"
  const ours = spotOurs(spot.get("id"));
  if (barred && spot.get("access") === token) { spotBarred = true; spotLast = spot.get("id"); spotOut(); }   // also when it was taken off the list later: every question more would be refused, and is paid from everybody's quota
  throw Object.assign(Error(e.reason === "PREMIUM_REQUIRED" ? "This needs Spotify Premium." : e.reason === "NO_ACTIVE_DEVICE" || r.status === 404 ? "Spotify is not open anywhere. Play something there first." :
    barred ? ours ? "Spotify does not let this account in. Ask whoever gave you the timer to add it, with its exact e-mail address, or use an app of your own." : "This account is not added to the app in Spotify's dashboard." : r.status === 403 ? "Spotify does not allow that right now." : r.status >= 500 ? "Spotify has a fault right now." : `Spotify said no: ${e.message || r.status}`), {status: r.status, barred});
}
