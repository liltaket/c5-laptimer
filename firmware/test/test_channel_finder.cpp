// PC tests for the search for a drone's channel (src/channel_finder.h), with
// simulated transmitters. The shape of analogue video over the frequencies is
// an assumption; digital video comes from wide_video.h.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <vector>

#include "channel_finder.h"
#include "wide_video.h"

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
    const WideVideo* wide = nullptr;   // digital; else analogue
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
            if (t.wide) {
                power += pow(10, t.db / 10) * t.wide->read(mhz - t.mhz, uniform());
                continue;
            }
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

// HDZero's channels: Raceband, E1, F1, F2, F4, and L1-L8 with the low band
// unlocked (its goggle and VTX manuals).
void digital() {
    std::vector<uint16_t> all = {5705, 5740, 5760, 5800};
    for (unsigned band : {channels::kRaceband, 5u}) all.insert(all.end(), channels::kMhz[band], channels::kMhz[band] + 8);
    static const struct {
        const char* name;
        WideVideo video;
    } kinds[] = {{"27 MHz", WideVideo(27)},
                 {"17 MHz", WideVideo(17)},
                 {"40 MHz", WideVideo(40)},
                 {"27 MHz with shoulders", WideVideo(27, 25)},
                 {"27 MHz, clipping", WideVideo(27, 25, 700)}};
    for (const auto& kind : kinds) {
        int found = 0, tried = 0, one = 0, off = 0;
        for (uint16_t mhz : all)
            for (double db : {22.0, 45.0}) {
                find::Finder f;
                f.start(0);
                Air air;
                air.seed += mhz;
                air.on = {{(double)mhz, db, 0, &kind.video}};
                const find::View v = search(f, air, 0, 4);
                ++tried;
                one += v.state == find::State::Found && v.count == 1;
                found += v.state == find::State::Found && names(v, mhz);
                off = std::max(off, abs(v.signals[0].mhz - mhz));
                // Its own Raceband channel is the one proposed.
                for (uint16_t r : channels::kMhz[channels::kRaceband])
                    if (r == mhz) CHECK(find::channelFor(v.signals[0].mhz) == mhz);
            }
        printf("  %-22s one signal %d, right channel %d of %d, at most %d MHz off\n", kind.name, one, found, tried, off);
        CHECK(one == tried && found == tried);
    }
    // Two on neighbouring channels are two, not one between them: about where
    // they are, and never a sure answer that is wrong.
    int pairs = 0, right = 0;
    for (const auto& kind : kinds) {
        if (&kind == &kinds[2]) continue;   // wider than HDZero sends
        for (double less : {0.0, 3.0, 5.0, 6.0, 7.0, 8.0, 14.0})
            for (unsigned i = 0; i < 7; ++i)
                for (bool up : {false, true}) {
                    const uint16_t* r = channels::kMhz[channels::kRaceband];
                    const uint16_t near = r[up ? i + 1 : i], far = r[up ? i : i + 1];
                    find::Finder f;
                    f.start(0);
                    Air air;
                    air.seed += i;
                    air.on = {{(double)near, 35, 0, &kind.video}, {(double)far, 35 - less, 0, &kind.video}};
                    const find::View v = search(f, air, 0, 4);
                    if (less > 12) {
                        CHECK(v.state == find::State::Found && find::channelFor(v.signals[0].mhz) == near);
                        continue;
                    }
                    ++pairs;
                    right += names(v, near) && names(v, far);
                    const int a = std::min(v.signals[0].mhz, v.signals[1].mhz);
                    const int b = std::max(v.signals[0].mhz, v.signals[1].mhz);
                    CHECK(v.state == find::State::Close && abs(a - r[i]) <= 12 && abs(b - r[i + 1]) <= 12);
                }
    }
    printf("  two on neighbouring channels: both named in %d of %d\n", right, pairs);
    CHECK(right > pairs * 95 / 100);
}

void text() {
    char out[find::kJsonCap];
    find::View v;
    CHECK(find::json(v, out, sizeof out) && !strcmp(out, "{\"n\":0,\"state\":\"off\",\"left\":0,\"signals\":[]}"));
    v.state = find::State::Close;
    v.n = 255;
    v.left = 60;
    v.count = 2;
    v.signals[0] = {5806, 41};
    v.signals[1] = {5362, 33};
    CHECK(find::json(v, out, sizeof out) &&
          !strcmp(out, "{\"n\":255,\"state\":\"close\",\"left\":60,\"signals\":[{\"mhz\":5806,\"db\":41,\"also\":[5800,5805,5809]},"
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
    digital();
    text();
    printf("test_channel_finder: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
