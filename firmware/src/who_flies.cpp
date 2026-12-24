#include "who_flies.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include <algorithm>

namespace who {
namespace {

using find::kChannels;
constexpr int kSpacingMhz = 37;    // between two neighbours that fly together (Raceband)
constexpr int kSameMhz = 12;       // nearer than this it is the same transmitter
constexpr float kDipDb = 3;         // the signal falls so much between two
constexpr unsigned kQuiet = 5;     // so many channels are taken to be free

// Where several share a hump, each is where Raceband has a channel: with
// their levels apart the hump does not tell better.
uint16_t inHump(float mhz) {
    const uint16_t* r = channels::kMhz[channels::kRaceband];
    if (mhz < r[0] - kSpacingMhz / 2) return (uint16_t)lroundf(mhz);
    return *std::min_element(r, r + channels::kPerBand, [mhz](uint16_t a, uint16_t b) { return fabsf(a - mhz) < fabsf(b - mhz); });
}

}  // namespace

void Watch::start(uint64_t nowUs) {
    if (on_) return;
    on_ = true;
    ++changes_;
    count_ = at_ = sweeps_ = 0;
    sinceUs_ = readUs_ = nowUs;
    near_ = known_ = false;
    glanceAt_ = low_ = 0;
    stayUs_ = 0;
}

void Watch::stop() {
    if (!on_) return;
    on_ = false;
    count_ = 0;
    ++changes_;
}

uint16_t Watch::next() const { return find::channelAt(at_); }

void Watch::push(uint16_t mhz, float db, uint64_t nowUs) {
    if (!on_ || mhz != next()) return;
    const uint64_t gapUs = nowUs - readUs_;
    readUs_ = nowUs;
    if (gapUs > kPauseUs) {   // the look begins again
        pausedUs_ += gapUs;
        at_ = sweeps_ = 0;
        sinceUs_ = nowUs;
        return;
    }
    Level& l = levels_[at_];
    if (!sweeps_) l.sum = 0, l.low = l.low2 = 1e9f;
    l.sum += db;
    if (db < l.low) l.low2 = l.low, l.low = db;
    else if (db < l.low2) l.low2 = db;
    if (++at_ < kChannels) return;
    at_ = 0;
    if (++sweeps_ < kLeastReads || nowUs - sinceUs_ < kLookUs) return;
    look(nowUs);
    sweeps_ = 0;
    sinceUs_ = nowUs;
}

Watch::Glance Watch::glance(float db, uint64_t nowUs) {
    if (!on_) return Glance::No;
    const bool read = !isnan(db);
    if (stayUs_) {
        low_ += !read || db < letGoDb_;
        if (low_ < kStayLow && nowUs - stayUs_ < kStayUs) return Glance::Again;
        stayUs_ = 0;
        if (low_ < kStayLow) return Glance::Here;
    } else {
        if (read) mean_[glanceAt_] = db;
        const float quiet = known_ ? this->quiet() : INFINITY;
        if (read && db >= quiet + kWakeDb) {
            stayUs_ = nowUs;
            low_ = 0;
            letGoDb_ = quiet + kSteadyDb;
            return Glance::Again;
        }
    }
    if (++glanceAt_ == kChannels) glanceAt_ = 0, known_ = true;
    return Glance::No;
}

float Watch::quiet() const {
    float order[kChannels];
    std::copy(mean_, mean_ + kChannels, order);
    std::nth_element(order, order + kQuiet - 1, order + kChannels);
    return order[kQuiet - 1];
}

void Watch::look(uint64_t nowUs) {
    for (unsigned i = 0; i < kChannels; ++i) mean_[i] = levels_[i].sum / sweeps_;
    known_ = true;
    const float quiet = this->quiet();

    for (unsigned i = 0; i < count_; ++i) {
        // On its own channel or the nearest one.
        float best = -1e9f;
        for (unsigned c = 0; c < kChannels; ++c)
            if (abs(find::channelAt(c) - heard_[i].mhz) <= find::kAlikeMhz) best = std::max(best, mean_[c]);
        Heard& h = heard_[i];
        if (h.looks < kSureLooks) continue;
        const uint8_t db = (uint8_t)std::max(0.f, std::min(255.f, roundf(best - quiet)));
        if (best < quiet + kStillDb) continue;
        h.lastUs = nowUs;
        h.pausedUs = pausedUs_;
        h.db = db;
    }

    struct { uint16_t mhz; uint8_t db; } found[kMost];
    unsigned n = 0;
    bool used[kChannels] = {};
    for (;;) {
        unsigned top = kChannels;
        for (unsigned i = 0; i < kChannels; ++i)
            if (!used[i] && (top == kChannels || mean_[i] > mean_[top])) top = i;
        if (top == kChannels || mean_[top] < quiet + kNewDb) break;
        used[top] = true;
        // Its hump: to where the signal has fallen by kEdgeDb, or rises again
        // into a stronger one's.
        // Where nothing more can be read, it is taken to end a half on.
        float side[2];
        bool slope = false, whole = true;
        for (int s = 0; s < 2; ++s) {
            const int step = s ? 1 : -1;
            float dip = mean_[top];
            for (int i = (int)top;; i += step) {
                const int j = i + step;
                if (j < 0 || j >= (int)kChannels || abs(find::channelAt(j) - find::channelAt(i)) >= find::kApartMhz) {
                    side[s] = find::channelAt(i) + step * find::kHalfMhz;
                    whole = false;
                    break;
                }
                if (mean_[j] > mean_[top]) {
                    slope |= dip > mean_[top] - kDipDb;
                    side[s] = find::channelAt(i);
                    whole = false;
                    break;
                }
                dip = std::min(dip, mean_[j]);
                const float edge = mean_[top] - find::kEdgeDb;
                if (mean_[j] > edge) continue;
                const float part = (mean_[i] - edge) / (mean_[i] - mean_[j]);
                side[s] = find::channelAt(i) + part * ((float)find::channelAt(j) - find::channelAt(i));
                break;
            }
        }
        const float db = mean_[top] - quiet;
        // A weak one's noise may take a reading of it down.
        if (slope || (db < kStrongDb ? levels_[top].low2 : levels_[top].low) < quiet + kSteadyDb) continue;
        const int mhz = find::channelAt(top);
        bool hidden = false;
        for (unsigned k = 0; k < n; ++k)
            hidden |= abs(found[k].mhz - mhz) <= kNearMhz && db < found[k].db - kHiddenDb;
        if (hidden) continue;
        const float width = side[1] - side[0];
        for (unsigned i = 0; i < kChannels; ++i) used[i] |= find::channelAt(i) > side[0] && find::channelAt(i) < side[1];
        // How many fit in it, evenly over it.
        const int many = width <= find::kWidestMhz ? 1 : 1 + (int)lroundf((width - 2 * find::kHalfMhz) / kSpacingMhz);
        for (int k = 0; k < many && n < kMost; ++k) {
            const float at = many == 1 ? (whole ? (side[0] + side[1]) / 2 : mhz)
                : side[0] + find::kHalfMhz + k * (width - 2 * find::kHalfMhz) / (many - 1);
            found[n++] = {many == 1 ? (uint16_t)lroundf(at) : inHump(at), (uint8_t)std::min(255.f, roundf(db))};
        }
        if (n == kMost) break;
    }
    for (unsigned k = 0; k < n; ++k) heard(found[k].mhz, found[k].db, nowUs);

    // Gone, or not there long enough to be somebody.
    unsigned kept = 0;
    for (unsigned i = 0; i < count_; ++i) {
        const uint64_t silent = nowUs - heard_[i].lastUs - (pausedUs_ - heard_[i].pausedUs);
        if (heard_[i].looks < kSureLooks ? silent : silent >= kGoneUs) {
            changes_ += heard_[i].looks == kSureLooks;
            continue;
        }
        heard_[kept++] = heard_[i];
    }
    count_ = kept;
}

void Watch::heard(uint16_t mhz, uint8_t db, uint64_t nowUs) {
    for (unsigned i = 0; i < count_; ++i) {
        Heard& h = heard_[i];
        if (abs(h.mhz - mhz) > kSameMhz) continue;
        if (h.looks < kSureLooks) {
            if (h.lastUs == nowUs) return;   // seen in this look
            h.mhz = mhz;
            changes_ += ++h.looks == kSureLooks;
        }
        near_ |= h.looks == kSureLooks && db >= kNearDb;
        h.db = db;
        h.lastUs = nowUs;
        h.pausedUs = pausedUs_;
        return;
    }
    if (count_ == kMost) return;
    heard_[count_++] = {mhz, db, 1, nowUs, nowUs - kLookUs, pausedUs_};
}

View Watch::view(uint64_t nowUs) const {
    View v;
    v.works = true;
    v.on = on_;
    v.changes = changes_;
    for (unsigned i = 0; i < count_; ++i) {
        const Heard& h = heard_[i];
        if (h.looks < kSureLooks) continue;
        const uint64_t s = nowUs > h.lastUs ? (nowUs - h.lastUs) / 1000000 : 0;
        v.items[v.count++] = {h.mhz, h.db, (uint8_t)std::min<uint64_t>(s, 255), (uint32_t)(h.sinceUs / 1000)};
    }
    return v;
}

size_t json(const View::Item& h, char* out, size_t cap) {
    const int w = snprintf(out, cap, "{\"mhz\":%u,\"db\":%u,\"ago\":%u,\"since\":%lu,\"also\":", find::channelFor(h.mhz), h.db,
                           h.ago, (unsigned long)h.sinceMs);
    if (w < 0 || (size_t)w >= cap) return 0;
    const size_t also = find::alsoJson(h.mhz, out + w, cap - w), n = w + also;
    if (!also || n + 1 >= cap) return 0;
    out[n] = '}';
    out[n + 1] = 0;
    return n + 1;
}

}  // namespace who
