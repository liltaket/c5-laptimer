// 5.8 GHz timing receiver, using the radio, I/Q dump and band-power code of
// the C5MK lap timer firmware (src/rf5800/). Receive only.
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "logic.h"
#include "rf5800/dump.h"
#include "rf5800/meter.h"
#include "rf5800/radio.h"

namespace rf {
namespace {

// The settings the timer firmware runs with.
constexpr int kGain = 30, kOffsetMhz = 10, kLongDump = 2048, kScanDump = 256, kHopSkip = 3;
constexpr int kRaceband[8] = {5658, 5695, 5732, 5769, 5806, 5843, 5880, 5917};

mp::BandMeter longMeter, scanMeter;
bool started, ready;

// Settled tune and one long dump.
bool level(int mhz, float* db, int* clips = nullptr) {
    radio::hop(mhz - kOffsetMhz);
    radio::forceGain(kGain);
    esp_rom_delay_us(500);
    int64_t t;
    bool fellBack;
    if (!dump::capture(kLongDump, dump::Mode::Direct, &t, &fellBack)) return false;
    mp::MeterResult r;
    longMeter.measure(dump::words(), kGain, r);
    *db = r.db;
    if (clips) *clips = r.clips;
    return r.gainMismatch == 0;
}

// The liveness check of the timer firmware: a dead capture path reads flat.
bool live() {
    radio::forceGain(kGain);
    radio::hop(kRaceband[0] - kOffsetMhz);
    esp_rom_delay_us(2000);
    int64_t t;
    bool fellBack;
    if (!dump::capture(kLongDump, dump::Mode::Stock, &t, &fellBack)) return false;
    mp::MeterResult r;
    longMeter.measure(dump::words(), kGain, r);
    return r.db > -20 && r.gainMismatch == 0;
}

bool bringUp() {
    if (started) return ready;
    started = true;
    if (!longMeter.configure(kLongDump, kOffsetMhz * 1000000) ||
        !scanMeter.configure(kScanDump, kOffsetMhz * 1000000) || !radio::begin(1))
        return false;
    radio::txOff();
    bool ok = live();
    if (!ok) {
        radio::rxOn();
        ok = live();
    }
    ready = ok && dump::seed(kLongDump);
    return ready;
}

// The 8-channel scan as the timer runs it, timed.
bool scanRate(float* perSecond, int* failed) {
    constexpr int kCycles = 1000;
    int64_t busy = 0;
    int bad = 0;
    for (int c = 0; c < kCycles;) {
        int64_t t0 = esp_timer_get_time();
        for (int end = c + 50; c < end; ++c) {
            for (int mhz : kRaceband) {
                radio::hopNoWait(mhz - kOffsetMhz, nullptr, kHopSkip);
                radio::forceGain(kGain);
                int64_t t;
                bool fellBack;
                if (!dump::capture(kScanDump, dump::Mode::Direct, &t, &fellBack)) ++bad;
                else (void)scanMeter.power((const uint32_t*)dump::words());
            }
        }
        busy += esp_timer_get_time() - t0;
        app::sleepMs(1);
    }
    *perSecond = kCycles * 1e6f / (float)busy;
    *failed = bad;
    return busy > 0;
}

}  // namespace

void test() {
    app::report(app::kRf, app::Status::Running);
    if (!bringUp()) {
        app::report(app::kRf, app::Status::Fail, "the 5 GHz receiver or I/Q capture did not start");
        return;
    }
    char floor[100] = "";
    size_t used = 0;
    for (int mhz : kRaceband) {
        float db;
        if (!level(mhz, &db)) {
            app::report(app::kRf, app::Status::Fail, "no capture at %d MHz", mhz);
            return;
        }
        used += snprintf(floor + used, sizeof floor - used, " %.1f", db);
        if (used >= sizeof floor) break;
    }
    float rate;
    int failed;
    scanRate(&rate, &failed);
    bool good = rate > 800 && failed == 0;
    app::report(app::kRf, good ? app::Status::Pass : app::Status::Fail,
                "levels R1-R8 (dB):%s. 8-channel scan %.0f per second per pilot, %d failed captures", floor, rate,
                failed);
}

// A running VTX near the antenna must lift its channel well above the others.
void vtx(int mhz, int seconds) {
    app::report(app::kVtx, app::Status::Running);
    if (!bringUp()) {
        app::report(app::kVtx, app::Status::Fail, "receiver did not start");
        return;
    }
    int count = mhz ? 1 : 8;
    float quiet[8], best = 0;
    int bestMhz = 0;
    printf("Keep the VTX OFF for the noise measurement, then press Enter.\n");
    char line[8];
    app::readLine(line, sizeof line);
    for (int i = 0; i < count; ++i)
        if (!level(mhz ? mhz : kRaceband[i], &quiet[i])) quiet[i] = 0;
    printf("Now power the VTX near the 5.8 GHz antenna (any key stops).\n");
    int64_t end = esp_timer_get_time() + (int64_t)seconds * 1000000;
    while (esp_timer_get_time() < end && app::key() < 0 && best < 25) {
        for (int i = 0; i < count; ++i) {
            int f = mhz ? mhz : kRaceband[i];
            float db;
            if (!level(f, &db)) continue;
            printf("%5.1f ", db);
            if (db - quiet[i] > best) best = db - quiet[i], bestMhz = f;
        }
        printf("  best rise %.1f dB\n", best);
        app::sleepMs(250);
    }
    app::report(app::kVtx, best >= 15 ? app::Status::Pass : app::Status::Fail,
                "largest rise over noise %.1f dB at %d MHz (15 dB needed)", best, bestMhz);
}

// Pass detection on one channel at about 1 kHz, as the timer does it.
void lap(int mhz, int seconds, int threshold) {
    app::report(app::kLap, app::Status::Running);
    if (!bringUp()) {
        app::report(app::kLap, app::Status::Fail, "receiver did not start");
        return;
    }
    mp::PilotFilter filter;
    float quiet = 0;
    if (!threshold) {
        printf("Keep the quad well away (or its VTX off), then press Enter.\n");
        char line[8];
        app::readLine(line, sizeof line);
        if (!level(mhz, &quiet)) {
            app::report(app::kLap, app::Status::Fail, "no capture");
            return;
        }
        threshold = logic::rssiFromDb(quiet) + 320;   // 20 dB above noise
    }
    radio::hop(mhz - kOffsetMhz);
    radio::forceGain(kGain);
    esp_rom_delay_us(500);
    printf("%d MHz, threshold %d of 1023. Fly or carry the quad past the timer. Any key stops.\n", mhz, threshold);

    logic::PassDetector detector;
    detector.start(threshold, 1000);
    int64_t start = esp_timer_get_time(), next = start, nextPrint = start;
    uint32_t samples = 0, failed = 0;
    int rssi = 0, highest = 0;
    while (esp_timer_get_time() - start < (int64_t)seconds * 1000000 && app::key() < 0) {
        while (esp_timer_get_time() < next) {}
        next += 1000;
        int64_t t = esp_timer_get_time();
        bool fellBack;
        radio::forceGain(kGain);
        if (!dump::capture(kScanDump, dump::Mode::Direct, &t, &fellBack)) {
            ++failed;
        } else {
            ++samples;
            rssi = logic::rssiFromDb(filter.push(scanMeter.power((const uint32_t*)dump::words()), 0.3f));
            if (rssi > highest) highest = rssi;
            if (detector.sample(rssi, (uint64_t)t)) {
                printf("  PASS %u  peak %d", (unsigned)detector.passes(), detector.peak());
                if (detector.lapUs()) printf("  lap %.3f s", detector.lapUs() / 1e6);
                printf("\n");
                leds::fill(0, 255, 0);
                leds::show();
                buzzer::beep(2700, 60);
                leds::fill(0, 0, 0);
                leds::show();
                next = esp_timer_get_time();
            }
        }
        if (t >= nextPrint) {
            nextPrint = t + 1000000;
            printf("  rssi %d (highest %d)\n", rssi, highest);
            app::sleepMs(2);
            next = esp_timer_get_time();
        }
    }
    app::report(app::kLap, detector.passes() ? app::Status::Pass : app::Status::Warn,
                "%u passes on %d MHz, threshold %d, highest %d, %u samples, %u failed", (unsigned)detector.passes(),
                mhz, threshold, highest, (unsigned)samples, (unsigned)failed);
}

}  // namespace rf
