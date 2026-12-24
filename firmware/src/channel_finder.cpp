#include "channel_finder.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include <algorithm>

#include "form.h"

namespace find {
namespace {

constexpr float kSmooth = 0.4f;
constexpr uint8_t kReads = 3;   // readings of each channel before it counts

constexpr bool receivable(uint16_t mhz) { return mhz >= channels::kMinMhz && mhz <= channels::kMaxMhz; }

// Every frequency the receiver takes, once, the lowest first.
struct List {
    uint16_t mhz[channels::kCount] = {};
    unsigned count = 0;
};
constexpr List listed() {
    List l;
    for (const auto& band : channels::kMhz)
        for (uint16_t c : band) {
            unsigned at = 0;
            while (at < l.count && l.mhz[at] < c) ++at;
            if (!receivable(c) || (at < l.count && l.mhz[at] == c)) continue;
            for (unsigned i = l.count++; i > at; --i) l.mhz[i] = l.mhz[i - 1];
            l.mhz[at] = c;
        }
    return l;
}
constexpr List kList = listed();
static_assert(kList.count == kChannels, "channel_finder.h has another number");
constexpr const uint16_t* kMhz = kList.mhz;

}  // namespace

uint16_t channelAt(unsigned i) { return kMhz[i]; }

const char* stateName(State s) {
    switch (s) {
    case State::Off: return "off";
    case State::Searching: return "searching";
    case State::Found: return "found";
    case State::Close: return "close";
    case State::None: return "none";
    }
    return "off";
}

uint16_t channelFor(uint16_t mhz) {
    uint16_t best = 0;
    for (uint16_t c : channels::kMhz[channels::kRaceband])
        if (abs(c - mhz) <= kProposeMhz) best = c;
    if (best) return best;
    for (const auto& band : channels::kMhz)
        for (uint16_t c : band)
            if (receivable(c) && (!best || abs(c - mhz) < abs(best - mhz))) best = c;
    return best;
}

size_t alsoJson(uint16_t mhz, char* out, size_t cap) {
    size_t n = 0;
    auto add = [&](int w) { n = w < 0 || n >= cap || (size_t)w >= cap - n ? cap : n + (size_t)w; };
    add(snprintf(out, cap, "["));
    const char* comma = "";
    for (uint16_t c : kList.mhz) {
        if (!c || c == channelFor(mhz) || abs(c - mhz) >= kAlikeMhz) continue;
        if (n < cap) add(snprintf(out + n, cap - n, "%s%u", comma, c));
        comma = ",";
    }
    if (n < cap) add(snprintf(out + n, cap - n, "]"));
    return n < cap ? n : 0;
}

size_t json(const View& v, char* out, size_t cap) {
    size_t n = 0;
    auto add = [&](int w) { n = w < 0 || n >= cap || (size_t)w >= cap - n ? cap : n + (size_t)w; };
    add(snprintf(out, cap, "{\"n\":%u,\"state\":\"%s\",\"left\":%u,\"signals\":[", v.n, stateName(v.state), v.left));
    for (unsigned i = 0; i < v.count && i < 2; ++i) {
        const Signal& g = v.signals[i];
        if (n < cap)
            add(snprintf(out + n, cap - n, "%s{\"mhz\":%u,\"db\":%u,\"also\":", i ? "," : "", channelFor(g.mhz), g.db));
        const size_t also = n < cap ? alsoJson(g.mhz, out + n, cap - n) : 0;
        n = also ? n + also : cap;
        if (n < cap) add(snprintf(out + n, cap - n, "}"));
    }
    if (n < cap) add(snprintf(out + n, cap - n, "]}"));
    return n < cap ? n : 0;
}

const char* fromForm(const char* form, bool* on) {
    long v;
    if (!form::integer(form, "on", &v) || (v != 0 && v != 1)) return "need on (0 or 1)";
    *on = v == 1;
    return nullptr;
}

void Finder::start(uint64_t nowUs) {
    for (Level& l : levels_) l.reads = 0;
    at_ = 0;
    active_ = true;
    startUs_ = nowUs;
    heardMhz_ = 0;
    view_ = View();
    view_.state = State::Searching;
}

void Finder::stop() {
    active_ = false;
    view_ = View();
}

uint16_t Finder::next() { return kMhz[at_]; }

void Finder::push(uint16_t mhz, float db, uint64_t nowUs) {
    if (!active_ || mhz != kMhz[at_]) return;
    Level& l = levels_[at_];
    if (!l.reads) l.last[0] = l.last[1] = db;
    // The lowest of three: video is always there, a burst of Wi-Fi is not.
    const float x = std::min(db, std::min(l.last[0], l.last[1]));
    l.last[0] = l.last[1];
    l.last[1] = db;
    l.db = l.reads ? l.db + kSmooth * (x - l.db) : x;
    if (l.reads < kReads) ++l.reads;
    if (++at_ < kChannels) return;
    at_ = 0;
    if (l.reads == kReads) judge(nowUs);
}

unsigned Finder::strongest(int awayFrom) const {
    unsigned best = kChannels;
    for (unsigned i = 0; i < kChannels; ++i)
        if ((!awayFrom || abs(kMhz[i] - awayFrom) >= kApartMhz) && (best == kChannels || levels_[i].db > levels_[best].db))
            best = i;
    return best;
}

// Where the hump of this channel ends below it (step -1) or above it (1).
// 0 at the end of the range or next to a gap in it: no edge to go by.
float Finder::edgeOf(unsigned top, int step) const {
    const float edge = levels_[top].db - kEdgeDb;
    for (int i = (int)top;; i += step) {
        const int j = i + step;
        if (j < 0 || j >= (int)kChannels || abs(kMhz[j] - kMhz[i]) >= kApartMhz) return 0;
        if (levels_[j].db > edge) continue;
        const float part = (levels_[i].db - edge) / (levels_[i].db - levels_[j].db);
        return kMhz[i] + part * ((float)kMhz[j] - kMhz[i]);
    }
}

// The middle of the signal with this top; from the hump's outer edge when it
// shares the hump with another one. Without an edge its strongest channel.
uint16_t Finder::middleOf(unsigned top) const {
    const float low = edgeOf(top, -1), high = edgeOf(top, 1);
    if (!low || !high) return kMhz[top];
    if (high - low <= kWidestMhz) return (uint16_t)lroundf((low + high) / 2);
    const bool upper = high - kMhz[top] < kMhz[top] - low;
    return (uint16_t)lroundf(upper ? high - kHalfMhz : low + kHalfMhz);
}

void Finder::judge(uint64_t nowUs) {
    // Quiet: what a quarter of the channels do not reach.
    constexpr unsigned kQuiet = kChannels / 4 + 1;
    float lowest[kQuiet];   // so many of them, in order
    unsigned n = 0;
    for (const Level& l : levels_) {
        if (n == kQuiet && l.db >= lowest[n - 1]) continue;
        unsigned at = n < kQuiet ? n++ : n - 1;
        for (; at && lowest[at - 1] > l.db; --at) lowest[at] = lowest[at - 1];
        lowest[at] = l.db;
    }
    const float quiet = lowest[kQuiet - 1];
    auto over = [&](unsigned i) { return (uint8_t)std::max(0.0f, std::min(255.0f, roundf(levels_[i].db - quiet))); };

    view_.count = 0;
    const unsigned first = strongest(0);
    if (levels_[first].db < quiet + kHeardDb) {
        view_.state = State::Searching;
        heardMhz_ = 0;
        return;
    }
    const uint16_t mhz = middleOf(first);
    view_.signals[view_.count++] = {mhz, over(first)};
    const unsigned second = strongest(mhz);
    const bool close = second < kChannels && levels_[second].db > levels_[first].db - kClearDb &&
                       levels_[second].db >= quiet + kHeardDb;
    if (close) view_.signals[view_.count++] = {middleOf(second), over(second)};
    if (close || abs(mhz - heardMhz_) > kSameMhz) {
        heardMhz_ = close ? 0 : mhz;
        sinceUs_ = nowUs;
    }
    // One frequency for one signal: near the middle between two channels the
    // proposal would else change back and forth.
    if (!close) view_.signals[0].mhz = heardMhz_;
    view_.state = close ? State::Close : nowUs - sinceUs_ >= kSureUs ? State::Found : State::Searching;
}

const View& Finder::view(uint64_t nowUs) {
    if (!active_) return view_;
    const uint64_t gone = nowUs - startUs_;
    if (gone < kSearchUs) {
        view_.left = (uint8_t)((kSearchUs - gone + 999999) / 1000000);
    } else {
        active_ = false;
        view_.left = 0;
        if (view_.state != State::Found) view_.state = State::None;
    }
    return view_;
}

}  // namespace find
