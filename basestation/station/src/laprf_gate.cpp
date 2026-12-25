#include "laprf_gate.h"

#include <Arduino.h>
#include <math.h>
#include <stdio.h>

#include "esp_attr.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "laprf_bridge.h"
#include "../../../firmware/src/laprf_outbox.h"
#include "../../../firmware/src/laprf_tcp.h"
#include "../../../firmware/src/laprf_usb.h"
#include "../../../firmware/src/text_out.h"

namespace laprfGate {
namespace {

static_assert(laprftcp::Outbox::kPassingKeepUs >= bridge::kMissedMs * 1000ull, "a client that comes back also gets those already in the queue");

constexpr int kTcpPriority = 2;              // above loop() (1): it only moves bytes

struct Port : laprf::Port {
    bool write(const uint8_t* data, size_t size) override { return laprftcp::write(data, size); }
    void frequencies(const uint16_t*) override {}   // no receiver here: the seats go to the timer (syncSeats)
} port;
laprf::Core core(port);
base::Link* link = nullptr;

bridge::SeatSync seats;
bridge::PassFeed passes;
uint32_t reported = 0;
uint32_t connection = 0;      // laprftcp::connectionCount() of the client
uint8_t clientRace = 0;       // its race state (core.onRaceState)
bridge::RaceTeller teller;

// The core's clock starts an hour before this start: a pass the client missed
// while the base station restarted is older than the start.
uint64_t nowUs() { return (uint64_t)esp_timer_get_time() + 3600ull * 1000000; }

// Where the client's passes were, kept over a restart (not a power cut).
struct Kept {
    uint32_t magic;
    bridge::Mark mark;
};
RTC_NOINIT_ATTR Kept kept;
constexpr uint32_t kMagic = 0x4C415054;   // another one when Mark changes: an update restarts too

void feed(uint8_t byte) { core.feed(byte, nowUs()); }

bridge::Seat coreSeat(unsigned i) {
    laprf::SeatInfo s = core.seatInfo(i);
    float t = s.threshold < 0 ? 0 : s.threshold > 65535 ? 65535 : s.threshold;
    return {s.enabled, s.frequency, (uint16_t)lroundf(t), s.gain};
}

// The timer's seat into the core, as an RF setup from a client would.
void setCore(unsigned i, const gate::Slot& g) {
    uint8_t frame[96];
    size_t n = laprf::rfSetupFrame((uint8_t)(i + 1), g.on, g.mhz, (float)g.threshold, -1, frame, sizeof frame);
    if (n) core.injectFrame(frame, n, nowUs());
}

void onRaceState(uint8_t state) { clientRace = state; }

// A new client, and its race to the page and the timer.
void followClient(uint32_t nowMs) {
    uint32_t c = laprftcp::connectionCount();
    if (c != connection) {
        connection = c;
        passes.connected(nowMs);
    }
    bool connected = laprftcp::clientConnected();
    if (!connected) passes.disconnected();
    core.setClient(connected, nowUs());   // its race goes on for a while, for it to come back to
    link->setLapRF(connected, clientRace);
    if (teller.due(clientRace, link->boot(), nowMs) && link->command(gate::kCmdLapRFRace, &clientRace, 1, nowMs))
        teller.told(clientRace, link->boot(), nowMs);
}

void reportPasses(uint32_t nowMs, uint64_t now) {
    passes.feed(*link, nowMs, core.timeSet(), [now](uint8_t seat, uint32_t ageMs, uint16_t peak) {
        if (laprftcp::passingsWaiting() >= bridge::kPassingsAhead) return false;
        if (core.reportPass(seat, now - (uint64_t)ageMs * 1000, peak)) ++reported, passes.queued();
        return true;
    });
    kept.mark = passes.mark(laprftcp::passingsWaiting());
}

}  // namespace

void begin(base::Link& l) {
    link = &l;
    uint8_t mac[6] = {};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    core.setDecoderId(laprf::decoderIdFromMac(mac));
    core.onRaceState = onRaceState;
    core.begin(nowUs(), true, 0, 3200, true);   // LiveTime's escapes, as the timer
    if (kept.magic == kMagic) passes.resume(kept.mark);
    kept.magic = kMagic;
    laprftcp::begin(kTcpPriority);
}

void loop(uint32_t nowMs, bool other) {
    if (!link) return;
    uint64_t now = nowUs();
    laprftcp::drain(feed);
    if (!other) seats.run(*link, nowMs, coreSeat, setCore);
    followClient(nowMs);
    if (!other) reportPasses(nowMs, now);
    core.tick(now);
}

size_t describe(char* out, size_t cap) {
    int n = snprintf(out, cap,
                     "{\"passes\":%lu,\"skipped\":%lu,\"lost\":%lu,\"seats_to_timer\":%lu,\"seats_from_timer\":%lu,"
                     "\"seats_undone\":%lu}",
                     (unsigned long)reported, (unsigned long)passes.skipped(),
                     (unsigned long)(passes.lost() + laprftcp::passingsExpired()), (unsigned long)seats.toTimer(),
                     (unsigned long)seats.fromTimer(), (unsigned long)seats.undone());
    return textLength(n, cap);
}

}  // namespace laprfGate
