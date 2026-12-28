// ---------- Spotify ----------
// The pilot's own Spotify, asked from this browser: the sign-in stays in it, and nothing goes by way of the timer or the dongle.
// Works on plain http: no crypto.subtle and no navigator.locks there.
const SPOT_ACCOUNTS = "https://accounts.spotify.com", SPOT_API = "https://api.spotify.com/v1/me/player";
// Where Spotify sends the pilot back: to a page that is https (cloud/return/), which sends them on here. It stands, letter for
// letter, in our app at Spotify. On the pilot's own computer Spotify comes straight back.
const SPOT_RETURN = "https://liltaket.github.io/c5-laptimer/return/";
const SPOT_HERE = location.hostname === "127.0.0.1", SPOT_BACK = SPOT_HERE ? location.origin + "/" : SPOT_RETURN;
// That page goes only to these, so from any other address a sign-in would not come back.
const SPOT_HOST = /^(laptimer(-[2-9])?\.local|192\.168\.7[2-9]?\.1|timer\.local|192\.168\.4\.1)$/;
const spotCan = () => SPOT_HERE || !location.port && SPOT_HOST.test(location.hostname);
const spotWhere = () => direct() ? "http://timer.local" : "http://laptimer.local";   // the address to open instead
// The Client ID of our app at Spotify, which everybody connects with. Only the people added to it get further than the sign-in. Empty: Spotify is
// nowhere on the page. It is no secret; the client secret is, and is never needed here.
// Only noughts: MADE UP, until ours is here. Nothing with it can be published (firmware/tools/ota_package.py: MADE_UP_APP).
const SPOT_APP = "00000000000000000000000000000000";
const SPOT_SCOPES = "user-read-playback-state user-modify-playback-state";
const SPOT_MS = 10000, LATER = ms => new Promise(r => setTimeout(r, ms));
const spot = {get: k => keepRead("c5spot." + k), set: (k, v) => keepWrite("c5spot." + k, `${v}`), del: k => keepWrite("c5spot." + k, null)};
const spotIn = () => !!SPOT_APP && !!spot.get("refresh");
// Spotify's terms want both said beside every Connect.
const SPOT_AGREE = `By connecting you agree to the <a href="${SPOT_RETURN}#terms" target="_blank" rel="noopener">terms</a>. Your data is handled as the <a href="${SPOT_RETURN}#privacy" target="_blank" rel="noopener">privacy policy</a> says.`;

const b64url = b => btoa(String.fromCharCode(...b)).replace(/\+/g, "-").replace(/\//g, "_").replace(/=+$/, "");
const spotRandom = n => b64url(crypto.getRandomValues(new Uint8Array(n)));

// The sign-in (authorization code with PKCE): to Spotify's page and back to this one, in this tab.
let spotBarred = false;   // the account was not on the app's list: Spotify is to ask who it is, and not take the same one again
const SPOT_AGAIN = "Spotify wants you to connect again.", SPOT_GONE = "No contact with Spotify.";
function spotConnect(setup) {   // setup: asked in the setup, and it goes on there; "again": in one gone through again
  if (!spotCan()) throw Error(`Spotify can only be connected at ${spotWhere()}. Open that address first.`);
  const verifier = spotRandom(48), state = `${location.hostname}~${spotRandom(18)}`;
  keepWrite("c5spot.signin", JSON.stringify({verifier, state, setup}), true);
  location.assign(`${SPOT_ACCOUNTS}/authorize?` + new URLSearchParams({client_id: SPOT_APP, response_type: "code", redirect_uri: SPOT_BACK, scope: SPOT_SCOPES, state, ...(spotBarred && {show_dialog: true}), code_challenge_method: "S256", code_challenge: b64url(Uint8Array.from(sha256(new TextEncoder().encode(verifier)).match(/../g), x => parseInt(x, 16)))}));
}
// Sent back here by Spotify: the code goes out of the address at once, before the rest of the page reads it, and the page opens at the music's settings (gotoSec).
let spotCame = null, setupCame = false;
{ const q = new URLSearchParams(location.hash.startsWith("#spotify?") ? location.hash.slice(9) : SPOT_HERE ? location.search : "");
  if (q.has("state") && (q.has("code") || q.has("error"))) {
    spotCame = {code: q.get("code"), error: q.get("error"), state: q.get("state")}; setupCame = keepJson("c5spot.signin", null, true)?.setup;
    history.replaceState(null, "", "/#settings");
  } }
async function spotArrive() {
  const q = spotCame; spotCame = null; if (!q) return;
  const mine = JSON.parse(keepRead("c5spot.signin", true) || "{}"); keepWrite("c5spot.signin", null, true);
  if (!mine.state || q.state !== mine.state) throw Error("That sign-in did not start here. Connect again.");
  if (q.error) throw Error(q.error === "access_denied" ? "Spotify was not connected: the answer there was no." : "Spotify was not connected. Try again.");
  await spotToken({grant_type: "authorization_code", code: q.code, redirect_uri: SPOT_BACK, code_verifier: mine.verifier});
}
async function spotToken(body) {
  const r = await fetch(`${SPOT_ACCOUNTS}/api/token`, {method: "POST", body: new URLSearchParams({client_id: SPOT_APP, ...body}), signal: AbortSignal.timeout(SPOT_MS)}).catch(() => { throw Error(SPOT_GONE); });
  const j = await r.json().catch(() => ({}));
  if (!r.ok) throw Object.assign(Error(j.error === "invalid_client" ? "Spotify does not know our app." : j.error === "invalid_grant" ? SPOT_AGAIN : `Spotify refused the sign-in (${j.error || r.status}).`), {why: j.error});
  if (body.refresh_token && !spot.get("refresh")) throw Error(SPOT_AGAIN);   // disconnected meanwhile: it stays so
  if (j.refresh_token) spot.set("refresh", j.refresh_token);   // the one before stops working then
  spot.set("access", j.access_token); spot.set("until", Date.now() + j.expires_in * 1000 - 60000);
}
// Only invalid_grant ends a sign-in. Another tab can have renewed it just now, and what this one sent is then used up.
async function spotRenew() {
  const used = spot.get("refresh"); if (!used) throw Error(SPOT_AGAIN);
  try { await spotToken({grant_type: "refresh_token", refresh_token: used}); }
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
// Signed out, by the person or by Spotify: all that is kept goes, but for what the person chose in Settings (set).
const spotOut = () => ["access", "refresh", "until", "wait", "strikes", "quota", "asked", "duck"].forEach(spot.del);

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
    if (!spotIn()) throw Error(SPOT_AGAIN);   // disconnected meanwhile: nothing is kept any more
    if (e.reason === "QUOTA_EXCEEDED") { spot.set("quota", "1"); return spotApi(method, path); }
    const n = +spot.get("strikes"); spot.set("strikes", n + 1); spot.set("wait", Date.now() + Math.min(30 * 2 ** n, 900) * 1000); return spotApi(method, path);
  }
  const barred = r.status === 403 && /not (be )?registered/i.test(text);   // "the user may not be registered", as Spotify's pages have it, or "User not registered"
  if (barred && spot.get("access") === token) { spotBarred = true; spotOut(); }   // also when it was taken off the list later: every question more would be refused, and is paid from everybody's quota
  throw Object.assign(Error(e.reason === "PREMIUM_REQUIRED" ? "This needs Spotify Premium." : e.reason === "NO_ACTIVE_DEVICE" || r.status === 404 ? "Spotify is not open anywhere. Play something there first." :
    barred ? "This Spotify account is not added yet. Ask whoever gave you the timer to add it." : r.status === 403 ? "Spotify does not allow that right now." : r.status >= 500 ? "Spotify has a fault right now." : `Spotify said no: ${e.message || r.status}`), {status: r.status, barred});
}
