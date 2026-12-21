#include "laprf_gate.h"

#include <Arduino.h>
#include <math.h>
#include <stdio.h>

#include "esp_mac.h"
#include "esp_timer.h"
#include "laprf_bridge.h"
#include "../../../firmware/src/laprf_tcp.h"
#include "../../../firmware/src/laprf_usb.h"

namespace laprfGate {
namespace {

constexpr int kTcpPriority = 2;              // above loop() (1): it only moves bytes
constexpr uint32_t kSeatAnswerMs = 6000;     // a seat change the timer has not shown by then is undone

struct Port : laprf::Port {
    bool write(const uint8_t* data, size_t size) override { return laprftcp::write(data, size); }
    void frequencies(const uint16_t*) override {}   // no receiver here: the seats go to the timer (syncSeats)
} port;
laprf::Core core(port);
base::Link* link = nullptr;

// A seat as both sides can say it; frequency and trigger level only count
// while it is on. Gain only goes to the timer: it does not report it back.
struct Seat {
    bool on;
    uint16_t mhz, t;
    bool operator!=(const Seat& o) const { return on != o.on || (on && (mhz != o.mhz || t != o.t)); }
};

uint16_t lastBoot = 0;
bool haveSeats = false;
Seat agreed[laprf::kSeats];   // what both sides last had
Seat asked[laprf::kSeats];    // sent to the timer, not yet shown back
bool asking[laprf::kSeats] = {};
uint32_t askedMs[laprf::kSeats] = {};
uint32_t nextPass = 1;        // the link's number of the next pass to look at
uint32_t reported = 0, skipped = 0, seatsToTimer = 0, seatsFromTimer = 0, seatsUndone = 0;
uint32_t connection = 0;      // laprftcp::connectionCount() of the client
uint32_t connectedAtMs = 0;   // passes made before it are not its
uint8_t clientRace = 0;       // its race state (core.onRaceState)
bridge::RaceTeller teller;

uint64_t nowUs() { return (uint64_t)esp_timer_get_time(); }

void feed(uint8_t byte) { core.feed(byte, nowUs()); }

Seat coreSeat(unsigned i) {
    laprf::SeatInfo s = core.seatInfo(i);
    float t = s.threshold < 0 ? 0 : s.threshold > 65535 ? 65535 : s.threshold;
    return {s.enabled, s.frequency, (uint16_t)lroundf(t)};
}

// The timer's seat into the core, as an RF setup from a client would.
void setCore(unsigned i, const gate::Slot& g) {
    uint8_t frame[96];
    size_t n = laprf::rfSetupFrame((uint8_t)(i + 1), g.on, g.mhz, (float)g.threshold, -1, frame, sizeof frame);
    if (n) core.injectFrame(frame, n, nowUs());
}

// The core's seat to the timer, through the same command the page sends.
bool askTimer(unsigned i, const Seat& s, uint32_t nowMs) {
    char form[96], out[256];
    snprintf(form, sizeof form, "cmd=slot&seat=%u&on=%u&mhz=%u&t=%u&g=%u", i, s.on ? 1 : 0, s.mhz, s.t,
             core.seatInfo(i).gain);
    size_t len;
    return link->api("POST", "/api/cmd", form, nowMs, out, sizeof out, &len) == 200;
}

void syncSeats(uint32_t nowMs) {
    if (link->boot() != lastBoot) {   // a timer start: its seats are read again
        lastBoot = link->boot();
        haveSeats = false;
    }
    const gate::Slot* g = link->slots();
    if (!g) return;
    for (unsigned i = 0; i < laprf::kSeats; ++i) {
        Seat timer = {g[i].on, g[i].mhz, g[i].threshold};
        if (!haveSeats) {
            setCore(i, g[i]);
            agreed[i] = timer;
            asking[i] = false;
            continue;
        }
        if (asking[i]) {
            if (!(timer != asked[i])) {
                asking[i] = false;
                agreed[i] = timer;
            } else if (nowMs - askedMs[i] > kSeatAnswerMs) {
                // The timer refused it or never got it: show what it has.
                asking[i] = false;
                ++seatsUndone;
                setCore(i, g[i]);
                agreed[i] = timer;
            }
            continue;
        }
        if (timer != agreed[i]) {   // changed on the timer or its page
            ++seatsFromTimer;
            setCore(i, g[i]);
            agreed[i] = timer;
            continue;
        }
        Seat mine = coreSeat(i);
        if (mine != agreed[i] && askTimer(i, mine, nowMs)) {   // changed by the LapRF client
            ++seatsToTimer;
            asked[i] = mine;
            asking[i] = true;
            askedMs[i] = nowMs;
        }
    }
    haveSeats = true;
}

void onRaceState(uint8_t state) { clientRace = state; }

// A new client, and its race to the page and the timer.
void followClient(uint32_t nowMs) {
    uint32_t c = laprftcp::connectionCount();
    if (c != connection) {
        connection = c;
        connectedAtMs = nowMs;
        clientRace = 0;   // the last client's
    }
    bool connected = laprftcp::clientConnected();
    uint8_t race = connected ? clientRace : 0;
    link->setLapRF(connected, race);
    if (teller.due(race, link->boot(), nowMs) && link->command(gate::kCmdLapRFRace, &race, 1, nowMs))
        teller.told(race, link->boot(), nowMs);
}

// Every pass made since the client connected, however late it comes (the
// timer keeps them while the link is down), at its time on this clock.
void reportPasses(uint32_t nowMs, uint64_t now) {
    for (; nextPass <= link->passCount(); ++nextPass) {
        const base::StoredPass* p = link->pass(nextPass);
        if (!p) continue;   // fell out of the link's ring
        uint32_t localMs;
        if (p->boot != link->boot()) {
            ++skipped;
            continue;
        }
        if (!link->toLocalMs(p->pass.ms, &localMs)) return;   // no clock yet: try again
        if (!bridge::clientsPass(localMs, connectedAtMs)) {
            ++skipped;
            continue;
        }
        uint32_t age = nowMs - localMs;
        if ((int32_t)age < 0) age = 0;   // a few ms ahead from jitter
        if (core.reportPass(p->pass.seat, now - (uint64_t)age * 1000, p->pass.peak)) ++reported;
    }
}

}  // namespace

void begin(base::Link& l) {
    link = &l;
    uint8_t mac[6] = {};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    core.setDecoderId(laprf::decoderIdFromMac(mac));
    core.onRaceState = onRaceState;
    core.begin(nowUs(), true, 0, 3200, true);   // LiveTime's escapes, as the timer
    laprftcp::begin(kTcpPriority);
}

void loop(uint32_t nowMs) {
    if (!link) return;
    uint64_t now = nowUs();
    laprftcp::drain(feed);
    syncSeats(nowMs);
    followClient(nowMs);
    reportPasses(nowMs, now);
    core.tick(now);
}

size_t describe(char* out, size_t cap) {
    int n = snprintf(out, cap,
                     "{\"passes\":%lu,\"skipped\":%lu,\"seats_to_timer\":%lu,\"seats_from_timer\":%lu,"
                     "\"seats_undone\":%lu}",
                     (unsigned long)reported, (unsigned long)skipped, (unsigned long)seatsToTimer,
                     (unsigned long)seatsFromTimer, (unsigned long)seatsUndone);
    return n < 0 ? 0 : ((size_t)n < cap ? (size_t)n : cap - 1);
}

}  // namespace laprfGate
