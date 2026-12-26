#include "ear_news.h"

#include <stdlib.h>
#include <string.h>

#include "../../firmware/src/channels.h"
#include "../../firmware/src/text_out.h"

namespace radioEar {
namespace {

// The radio's order of the bands is A, B, E, F, R, L; channels.h has LapRF's.
uint16_t mhzOf(uint8_t channel) {
    constexpr uint8_t kBand[kBands] = {4, 3, 2, 0, 1, 5};
    return channels::kMhz[kBand[channel / 8]][channel % 8];
}

}  // namespace

bool News::before(const Heard& h) {
    for (const Last& l : last_)
        if (l.used && l.order == h.order && !memcmp(l.from, h.from, sizeof l.from)) return true;
    Last& l = last_[at_];
    at_ = (at_ + 1) % (sizeof last_ / sizeof last_[0]);
    l.used = true;
    l.order = h.order;
    memcpy(l.from, h.from, sizeof l.from);
    return false;
}

void News::pilots(const uint8_t (*uids)[6], unsigned n) {
    if (n > kPilots) n = kPilots;
    bool same = n == radioCount_;
    for (unsigned i = 0; same && i < n; ++i) same = !memcmp(radios_[i].uid, uids[i], 6);
    if (same) return;
    Radio now[kPilots];
    for (unsigned i = 0; i < n; ++i) {
        memcpy(now[i].uid, uids[i], 6);
        for (unsigned k = 0; k < radioCount_; ++k)
            if (!memcmp(radios_[k].uid, uids[i], 6)) now[i] = radios_[k];
    }
    memcpy(radios_, now, sizeof radios_);
    radioCount_ = n;
}

void News::take(const uint8_t* frame, size_t n, int dbm, unsigned rate, uint32_t nowMs) {
    Heard h;
    const What what = read(frame, n, &h);
    if (what == What::NotEspNow || before(h)) return;
    if (what == What::Damaged) {
        ++damaged_;
        return;
    }
    Radio* radio = nullptr;
    for (unsigned i = 0; i < radioCount_; ++i)
        if (!memcmp(radios_[i].uid, h.from, 6)) radio = &radios_[i];
    if (what != What::Channel) {
        other_ += radio != nullptr;
        return;
    }
    if (!radio) {
        ++strangers_;
        return;
    }
    ++packets_;
    first_ += !h.again;
    Word* w = &words_[radio->word % kWords];
    if (!radio->told || radio->channel != h.channel || nowMs - radio->lastMs > kOneWordMs || w->number != radio->word) {
        w = &words_[++number_ % kWords];
        *w = {};
        w->number = radio->word = number_;
        w->channel = h.channel;
        w->was = radio->channel;
        w->hadOne = radio->told;
        w->ms = nowMs;
    }
    ++w->packets;
    w->dbm = (int8_t)(dbm < -128 ? -128 : dbm > 127 ? 127 : dbm);
    w->rate = (uint8_t)rate;
    radio->told = true;
    radio->channel = h.channel;
    radio->lastMs = nowMs;
}

void News::follow(const Timer* timer, uint32_t nowMs) {
    for (Word& w : words_) {
        if (!w.number || w.over) continue;
        // Another timer, or the same after a restart, has another clock.
        if (nowMs - w.ms > kFollowMs || (w.timed && (!timer || timer->start != w.start))) {
            w.over = true;
            continue;
        }
        if (!timer) continue;
        if (!w.timed) w.timed = true, w.start = timer->start, w.timerMs = w.ms - timer->offset;
        if (!timer->heard) continue;
        for (unsigned i = 0; i < timer->heard->count; ++i) {
            const who::View::Item& h = timer->heard->items[i];
            if (abs((int)h.mhz - (int)mhzOf(w.channel)) <= kSameMhz) {
                if (!w.came) w.came = true, w.cameMs = h.sinceMs;
            } else if (w.hadOne && h.ago < 255 && abs((int)h.mhz - (int)mhzOf(w.was)) <= kSameMhz) {
                const uint32_t at = timer->readMs - timer->offset - h.ago * 1000u;
                if (!w.left || (int32_t)(at - w.leftMs) > 0) w.left = true, w.leftMs = at;
            }
        }
    }
}

size_t News::json(char* out, size_t cap) const {
    TextOut j{out, cap};
    auto time = [&](const char* name, bool have, uint32_t ms) {
        if (have) j.add(",\"%s\":%lu", name, (unsigned long)ms);
        else j.add(",\"%s\":null", name);
    };
    j.add("\"packets\":%lu,\"first\":%lu,\"other\":%lu,\"strangers\":%lu,\"damaged\":%lu,\"words\":[", (unsigned long)packets_, (unsigned long)first_,
          (unsigned long)other_, (unsigned long)strangers_, (unsigned long)damaged_);
    for (unsigned i = 1, any = 0; i <= kWords; ++i) {
        const Word& w = words_[(number_ + i) % kWords];
        if (!w.number) continue;
        j.add("%s{\"mhz\":%u", any++ ? "," : "", mhzOf(w.channel));
        time("was", w.hadOne, mhzOf(w.was));
        j.add(",\"packets\":%u,\"ms\":%lu", w.packets, (unsigned long)w.ms);
        time("timer_ms", w.timed, w.timerMs);
        time("came", w.came, w.cameMs);
        time("left", w.left, w.leftMs);
        j.add(",\"dbm\":%d,\"rate\":%u}", w.dbm, w.rate);
    }
    j.add("]");
    return j.length();
}

}  // namespace radioEar
