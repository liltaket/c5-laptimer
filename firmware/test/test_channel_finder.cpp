// PC tests for the search for a drone's channel (src/channel_finder.h), with
// simulated transmitters. Their shape over the frequencies is an assumption
// about analogue video seen through the meter, not measured.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <vector>

#include "channel_finder.h"

static int checks = 0, fails = 0;
#define CHECK(c)                                                    \
    do {                                                            \
        ++checks;                                                   \
        if (!(c)) {                                                 \
            ++fails;                                                \
            printf("  FAIL %s (%s:%d)\n", #c, __FILE__, __LINE__); \
        }                                                           \
    } while (0)

namespace {

struct Transmitter {
    double mhz, db;     // over the noise
    double fromS = 0;   // turned on then
};

// The air: noise at -3 dB, transmitters, and Wi-Fi bursts over one channel.
struct Air {
    std::vector<Transmitter> on;
    double burst = 0;   // the part of the readings with one
    uint64_t seed = 88172645463325252ull;
    double uniform() {
        seed ^= seed << 13;
        seed ^= seed >> 7;
        seed ^= seed << 17;
        return (double)(seed >> 11) / 9007199254740992.0;
    }
    float read(double mhz, double s) {
        double power = 1;
        for (const Transmitter& t : on) {
            if (s < t.fromS) continue;
            const double off = (mhz - t.mhz) / 9;
            power += pow(10, (t.db - fmin(3 * off * off, 38)) / 10);
        }
        if (uniform() < burst) power += pow(10, 4.5);
        return (float)(10 * log10(power) - 3 + 2.5 * (uniform() - 0.5));
    }
};

// Runs the finder as the timer does, four readings every 12 ms.
find::View search(find::Finder& f, Air& air, double fromS, double toS) {
    for (double s = fromS; s < toS && f.view((uint64_t)(s * 1e6)).left; s += 0.012)
        for (int k = 0; k < 4; ++k) {
            const uint16_t mhz = f.next();
            f.push(mhz, air.read(mhz, s), (uint64_t)(s * 1e6));
        }
    return f.view((uint64_t)(toS * 1e6));
}

bool names(const find::View& v, uint16_t mhz) {   // proposed or among the others
    char out[find::kJsonCap], text[8];
    if (!find::json(v, out, sizeof out)) return false;
    snprintf(text, sizeof text, "%u", mhz);
    return strstr(out, text) != nullptr;
}

void everyChannel() {
    unsigned tried = 0;
    for (unsigned band = 0; band < channels::kBandCount; ++band)
        for (uint16_t mhz : channels::kMhz[band])
            for (double off : {-1.5, 0.0, 1.5}) {
                if (mhz > channels::kMaxMhz) continue;
                find::Finder f;
                f.start(0);
                Air air;
                air.seed += mhz;
                air.on = {{mhz + off, 30}};
                const find::View v = search(f, air, 0, 4);
                ++tried;
                CHECK(v.state == find::State::Found && v.count == 1 && names(v, mhz));
                if (band == channels::kRaceband) CHECK(find::channelFor(v.signals[0].mhz) == mhz);
                CHECK(abs(v.signals[0].db - 30) <= 4);
            }
    CHECK(tried == 46 * 3);   // all but E7 and E8
}

void quietThenOn() {
    find::Finder f;
    CHECK(!f.active() && f.view(0).state == find::State::Off);
    f.start(1000000);
    Air air;
    air.burst = 0.05;
    air.on = {{5769, 35, 20}};
    find::View v = search(f, air, 1, 20);
    CHECK(v.state == find::State::Searching && v.count == 0 && v.left == 41);
    // On, and named within three seconds.
    v = search(f, air, 20, 23);
    CHECK(v.state == find::State::Found && find::channelFor(v.signals[0].mhz) == 5769);
    f.stop();
    CHECK(!f.active() && f.view(24000000).state == find::State::Off && f.view(24000000).count == 0);
}

void givesUp() {
    find::Finder f;
    Air air;
    f.start(0);
    find::View v = search(f, air, 0, 61);
    CHECK(v.state == find::State::None && !v.left && !f.active());
    // What was found stays, for the page to show.
    f.start(100000000);
    air.on = {{5843, 28}};
    v = search(f, air, 100, 170);
    CHECK(v.state == find::State::Found && !v.left && !f.active() && find::channelFor(v.signals[0].mhz) == 5843);
    // With a dead receiver nothing is read, and it still ends.
    f.start(200000000);
    CHECK(f.view(201000000).state == find::State::Searching && f.view(261000000).state == find::State::None);
}

void twoSignals() {
    find::Finder f;
    f.start(0);
    Air air;
    air.on = {{5732, 30}, {5880, 26}};
    find::View v = search(f, air, 0, 4);
    CHECK(v.state == find::State::Close && v.count == 2 && find::channelFor(v.signals[0].mhz) == 5732 &&
          find::channelFor(v.signals[1].mhz) == 5880);
    // The second pilot holds theirs nearer: that one wins.
    air.on[1].db = 45;
    v = search(f, air, 4, 8);
    CHECK(v.state == find::State::Found && v.count == 1 && find::channelFor(v.signals[0].mhz) == 5880);
    // Seven other drones farther away do not hide it, on neighbouring channels either.
    find::Finder heat;
    heat.start(0);
    Air field;
    for (uint16_t c : channels::kMhz[channels::kRaceband]) field.on.push_back({(double)c, c == 5695 ? 42.0 : 25.0});
    v = search(heat, field, 0, 4);
    CHECK(v.state == find::State::Found && find::channelFor(v.signals[0].mhz) == 5695);
}

void text() {
    char out[find::kJsonCap];
    find::View v;
    CHECK(find::json(v, out, sizeof out) && !strcmp(out, "{\"state\":\"off\",\"left\":0,\"signals\":[]}"));
    v.state = find::State::Close;
    v.left = 60;
    v.count = 2;
    v.signals[0] = {5806, 41};
    v.signals[1] = {5362, 33};
    CHECK(find::json(v, out, sizeof out) &&
          !strcmp(out, "{\"state\":\"close\",\"left\":60,\"signals\":[{\"mhz\":5806,\"db\":41,\"also\":[5800,5805,5809]},"
                       "{\"mhz\":5362,\"db\":33,\"also\":[]}]}"));
    CHECK(find::json(v, out, 60) == 0);   // never cut short
    // The longest there is fits.
    size_t longest = 0;
    v.state = find::State::Searching;
    for (uint16_t a = channels::kMinMhz; a <= channels::kMaxMhz; ++a) {
        v.signals[0] = v.signals[1] = {a, 255};
        const size_t n = find::json(v, out, sizeof out);
        CHECK(n);
        longest = n > longest ? n : longest;
    }
    CHECK(longest < sizeof out);
    bool on = false;
    CHECK(!find::fromForm("cmd=find&on=1", &on) && on && !find::fromForm("cmd=find&on=0", &on) && !on);
    CHECK(!strcmp(find::fromForm("cmd=find", &on), "need on (0 or 1)") && find::fromForm("cmd=find&on=2", &on));
}

}  // namespace

int main() {
    everyChannel();
    quietThenOn();
    givesUp();
    twoSignals();
    text();
    printf("test_channel_finder: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
