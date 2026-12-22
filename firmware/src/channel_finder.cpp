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

bool receivable(uint16_t mhz) { return mhz >= channels::kMinMhz && mhz <= channels::kMaxMhz; }

}  // namespace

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

size_t json(const View& v, char* out, size_t cap) {
    size_t n = 0;
    auto add = [&](int w) { n = w < 0 || n >= cap || (size_t)w >= cap - n ? cap : n + (size_t)w; };
    add(snprintf(out, cap, "{\"n\":%u,\"state\":\"%s\",\"left\":%u,\"signals\":[", v.n, stateName(v.state), v.left));
    for (unsigned i = 0; i < v.count && i < 2; ++i) {
        const uint16_t channel = channelFor(v.signals[i].mhz);
        if (n < cap)
            add(snprintf(out + n, cap - n, "%s{\"mhz\":%u,\"db\":%u,\"also\":[", i ? "," : "", channel, v.signals[i].db));
        uint16_t last = 0;
        for (;;) {   // in rising order, each frequency once
            uint16_t next = 0xFFFF;
            for (const auto& band : channels::kMhz)
                for (uint16_t c : band)
                    if (receivable(c) && c != channel && c > last && c < next &&
                        abs(c - v.signals[i].mhz) < kAlikeMhz)
                        next = c;
            if (next == 0xFFFF) break;
            if (n < cap) add(snprintf(out + n, cap - n, "%s%u", last ? "," : "", next));
            last = next;
        }
        if (n < cap) add(snprintf(out + n, cap - n, "]}"));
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

Finder::Finder() {
    for (const auto& band : channels::kMhz)
        for (uint16_t c : band)
            if (receivable(c)) levels_[count_++].mhz = c;
    std::sort(levels_, levels_ + count_, [](const Level& a, const Level& b) { return a.mhz < b.mhz; });
    count_ = (unsigned)(std::unique(levels_, levels_ + count_,
                                    [](const Level& a, const Level& b) { return a.mhz == b.mhz; }) - levels_);
}

void Finder::start(uint64_t nowUs) {
    for (unsigned i = 0; i < count_; ++i) levels_[i].reads = 0;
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

uint16_t Finder::next() { return levels_[at_].mhz; }

void Finder::push(uint16_t mhz, float db, uint64_t nowUs) {
    if (!active_ || mhz != levels_[at_].mhz) return;
    Level& l = levels_[at_];
    if (!l.reads) l.last[0] = l.last[1] = db;
    // The lowest of three: video is always there, a burst of Wi-Fi is not.
    const float x = std::min(db, std::min(l.last[0], l.last[1]));
    l.last[0] = l.last[1];
    l.last[1] = db;
    l.db = l.reads ? l.db + kSmooth * (x - l.db) : x;
    if (l.reads < kReads) ++l.reads;
    if (++at_ < count_) return;
    at_ = 0;
    if (l.reads == kReads) judge(nowUs);
}

unsigned Finder::strongest(int awayFrom) const {
    unsigned best = count_;
    for (unsigned i = 0; i < count_; ++i)
        if ((!awayFrom || abs(levels_[i].mhz - awayFrom) >= kApartMhz) && (best == count_ || levels_[i].db > levels_[best].db))
            best = i;
    return best;
}

// Where the hump of this channel ends below it (step -1) or above it (1).
// 0 at the end of the range or next to a gap in it: no edge to go by.
float Finder::edgeOf(unsigned top, int step) const {
    const float edge = levels_[top].db - kEdgeDb;
    for (int i = (int)top;; i += step) {
        const int j = i + step;
        if (j < 0 || j >= (int)count_ || abs(levels_[j].mhz - levels_[i].mhz) >= kApartMhz) return 0;
        if (levels_[j].db > edge) continue;
        const float part = (levels_[i].db - edge) / (levels_[i].db - levels_[j].db);
        return levels_[i].mhz + part * ((float)levels_[j].mhz - levels_[i].mhz);
    }
}

// The middle of the signal with this top; from the hump's outer edge when it
// shares the hump with another one. Without an edge its strongest channel.
uint16_t Finder::middleOf(unsigned top) const {
    const float low = edgeOf(top, -1), high = edgeOf(top, 1);
    if (!low || !high) return levels_[top].mhz;
    if (high - low <= kWidestMhz) return (uint16_t)lroundf((low + high) / 2);
    const bool upper = high - levels_[top].mhz < levels_[top].mhz - low;
    return (uint16_t)lroundf(upper ? high - kHalfMhz : low + kHalfMhz);
}

void Finder::judge(uint64_t nowUs) {
    // Quiet: what a quarter of the channels do not reach.
    float sorted[channels::kCount];
    for (unsigned i = 0; i < count_; ++i) sorted[i] = levels_[i].db;
    std::nth_element(sorted, sorted + count_ / 4, sorted + count_);
    const float quiet = sorted[count_ / 4];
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
    const bool close = second < count_ && levels_[second].db > levels_[first].db - kClearDb &&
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
