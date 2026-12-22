#include "wall_time.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "form.h"

namespace walltime {
namespace {

constexpr int64_t kEarliest = 1767225600000LL;   // 2026-01-01: before it a clock was never set
constexpr int64_t kLatest = 4102444800000LL;     // 2100-01-01
constexpr long kMaxZone = 14 * 60;

int64_t size(int64_t v) { return v < 0 ? -v : v; }

bool number(const char* form, const char* key, int64_t* out) {
    char t[24];
    if (!form::text(form, key, t, sizeof t) || !t[0]) return false;
    char* end;
    errno = 0;
    *out = strtoll(t, &end, 10);
    return !*end && errno != ERANGE;
}

int reply(int status, int n, size_t cap, size_t* len) {
    *len = n > 0 && (size_t)n < cap ? (size_t)n : 0;
    return *len ? status : 500;
}

}  // namespace

const char* fromJson(From f) { return f == From::Gps ? "\"gps\"" : f == From::Ntp ? "\"ntp\"" : f == From::Page ? "\"page\"" : "null"; }

bool Clock::utc(int64_t nowMs, int64_t* utcMs) const {
    if (from_ == From::None) return false;
    *utcMs = held(nowMs);
    return true;
}

bool Clock::zone(int* minutes) const {
    if (haveZone_) *minutes = zone_;
    return haveZone_;
}

uint32_t Clock::errorMs(int64_t nowMs) const {
    int64_t e = error_ + size(nowMs - at_) * kDriftPpm / 1000000;
    return e > UINT32_MAX ? UINT32_MAX : (uint32_t)e;
}

bool Clock::clearly(int64_t offMs, int64_t nowMs, uint32_t errorMs) const {
    return size(offMs) > (int64_t)kClearMs + this->errorMs(nowMs) + errorMs;
}

void Clock::take(From from, int64_t nowMs, int64_t utcMs, uint32_t errorMs) {
    from_ = from;
    at_ = nowMs;
    utc_ = utcMs;
    error_ = errorMs;
}

void Clock::gps(int64_t nowMs, int64_t utcMs, uint32_t errorMs) {
    if (utcMs < kEarliest || utcMs > kLatest) return;
    int64_t off = from_ == From::None ? 0 : utcMs - held(nowMs);
    if (from_ != From::None && clearly(off, nowMs, errorMs)) {
        news_ = from_ == From::Page ? News::GpsOverPage : News::GpsJumped;
        newsOff_ = off;
    }
    take(From::Gps, nowMs, utcMs, errorMs);
}

void Clock::ntp(int64_t nowMs, int64_t utcMs, uint32_t errorMs) {
    if (utcMs < kEarliest || utcMs > kLatest) return;
    int64_t off = from_ == From::None ? 0 : utcMs - held(nowMs);
    bool wrong = from_ == From::Page && clearly(off, nowMs, errorMs);
    if ((from_ == From::Gps || from_ == From::Page) && !wrong && errorMs >= this->errorMs(nowMs)) return;
    if (wrong) news_ = News::NtpOverPage, newsOff_ = off;
    take(From::Ntp, nowMs, utcMs, errorMs);
}

bool Clock::news(char* out, size_t cap) {
    const char* what = news_ == News::GpsOverPage ? "the GPS is %+lld ms from what a page said"
                       : news_ == News::GpsJumped ? "the GPS is %+lld ms from the time held"
                       : news_ == News::NtpOverPage ? "the time server is %+lld ms from what a page said"
                       : news_ == News::Taken     ? "a page's clock is %+lld ms from the one before, taken"
                       : news_ == News::Refused   ? "a page's clock is %+lld ms from the one held, refused"
                                                  : nullptr;
    news_ = News::None;
    if (what) snprintf(out, cap, what, (long long)newsOff_);
    return what;
}

int Clock::api(const char* method, const char* form, uint32_t run, int64_t nowMs, char* out, size_t cap, size_t* len) {
    auto error = [&](const char* why) {
        return reply(400, snprintf(out, cap, "{\"ok\":false,\"error\":\"%s\"}", why), cap, len);
    };
    bool post = !strcmp(method, "POST");
    if (post) {
        int64_t ofRun, at, utc, rtt, zone;
        long force = 0;
        form::integer(form, "force", &force);
        if (!number(form, "tz", &zone) || zone < -kMaxZone || zone > kMaxZone) return error("tz must be -840 to 840 minutes");
        if (strstr(form, "utc=")) {
            if (!number(form, "run", &ofRun) || !number(form, "now", &at) || !number(form, "utc", &utc) ||
                !number(form, "rtt", &rtt))
                return error("need run, now, utc, rtt and tz");
            if (ofRun != run) return error("it has restarted since it was asked");
            if (at < 0 || at > nowMs || nowMs - at > kMaxAgeMs) return error("now must be of the last minute");
            if (utc < kEarliest || utc > kLatest) return error("this device's clock is not set");
            if (rtt < 0 || rtt > kMaxRttMs) return error("rtt must be 0-2000 ms");
            uint32_t its = kPageErrorMs + (uint32_t)rtt / 2;
            int64_t off = from_ == From::None ? 0 : utc - held(at);
            bool other = from_ != From::None && clearly(off, nowMs, its);
            if (other && (from_ != From::Page || (!force && (forced_ || nowMs - setAt_ < kStandsMs)))) {
                if (size(off - refusedOff_) > kClearMs) news_ = News::Refused, newsOff_ = off;
                refusedOff_ = off;
                return reply(409,
                             snprintf(out, cap,
                                      "{\"ok\":false,\"refused\":true,\"off_ms\":%lld,\"error\":\"this device's clock is "
                                      "%lld s %s %s\"}",
                                      (long long)off, (long long)((size(off) + 500) / 1000), off < 0 ? "behind" : "ahead of",
                                      from_ == From::Gps ? "the GPS time" : from_ == From::Ntp ? "a time server's" : "another device's"),
                             cap, len);
            }
            if (other) news_ = News::Taken, newsOff_ = off;
            if (from_ == From::None || other) setAt_ = nowMs, refusedOff_ = 0;
            if (from_ == From::None || other || its <= errorMs(nowMs)) take(From::Page, nowMs, utc + (nowMs - at), its);
            if (force && from_ == From::Page) forced_ = true;
        }
        haveZone_ = true;
        zone_ = (int16_t)zone;
    } else if (strcmp(method, "GET")) {
        return error("GET or POST");
    }
    char utcText[24] = "null", errorText[12] = "null", zoneText[8] = "null";
    if (from_ != From::None) {
        snprintf(utcText, sizeof utcText, "%lld", (long long)held(nowMs));
        snprintf(errorText, sizeof errorText, "%lu", (unsigned long)errorMs(nowMs));
    }
    if (haveZone_) snprintf(zoneText, sizeof zoneText, "%d", zone_);
    return reply(200, snprintf(out, cap, "{%s\"run\":%lu,\"now\":%lld,\"utc\":%s,\"from\":%s,\"error_ms\":%s,\"tz\":%s}",
                               post ? "\"ok\":true," : "", (unsigned long)run, (long long)nowMs, utcText, fromJson(from_),
                               errorText, zoneText),
                 cap, len);
}

}  // namespace walltime
