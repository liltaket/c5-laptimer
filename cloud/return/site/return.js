// Spotify sends the pilot here after Agree or Cancel, and this sends them on to the page they came from. Only to these, which are all
// the addresses a dongle or a timer gives itself (basestation/common/dongle_number.cpp, firmware/src/netname.cpp and eth.cpp).
const HOSTS = new Set(["laptimer.local", "192.168.7.1", "timer.local", "192.168.4.1"]);
for (let n = 2; n <= 9; n++) HOSTS.add(`laptimer-${n}.local`).add(`192.168.7${n}.1`);

// state is <host>~<random>. The page that asked made it, and takes the answer only if it is its own. Here only the host is read, and
// it is looked up whole: nothing of what came is ever made into an address.
const q = new URLSearchParams(location.search), asked = location.search !== "", state = q.get("state") ?? "", say = document.getElementById("say");
if (asked) history.replaceState(null, "", location.pathname);   // the code is in no address any more, also if this page stays. Without one, #terms and #privacy still lead there
const host = /^([a-z0-9.-]+)~[\w-]{16,64}$/.exec(state)?.[1], what = ["code", "error"].find(k => q.get(k));
if (window !== window.top) say.textContent = "This page does not work inside another page. Open the timer's page and connect again.";   // GitHub Pages cannot forbid it with a header
else if (asked && !HOSTS.has(host)) say.textContent = "This page does not know which timer you came from. Open the timer's page and connect again.";
else if (asked && !what) say.textContent = "Spotify's answer is missing. Open the timer's page and connect again.";
else if (asked) {
  // After # no server is sent it, and this page is not left in the history.
  const to = `http://${host}/#spotify?${new URLSearchParams({[what]: q.get(what), state})}`, go = document.getElementById("go");
  document.getElementById("about").hidden = true;
  say.textContent = "Back to your timer.";
  go.textContent = `Open ${host}`; go.href = to; go.hidden = false;   // for a browser that asks first, or stops
  location.replace(to);
}
