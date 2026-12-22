// The time of day, for dates in exports and the clock in goggles, never for
// laps. Shared by the timer and the base station (basestation/common/
// base_link.h), each against its own millisecond clock.
//
// Three sources: the GPS while it is locked, a time server when the timer's
// cable has internet (ntp.h), and the clock of the computer or phone that
// shows the page. None is kept over a restart: with no source yet, the time
// is unknown. A time that is held gets worse as this clock drifts, and another
// source takes over once it is the better one. A page that is clearly another
// time than what is held (kClearMs) is noted, and refused when that is from
// the GPS or a time server, from a page less than kStandsMs ago, or was forced.
//
//   GET  /api/time   {"run","now":this clock, ms,"utc":ms since 1970 at now
//                    or null,"from":"gps"|"ntp"|"page"|null,"error_ms":how far off
//                    it may be or null,"tz":minutes east of UTC or null}
//   POST /api/time   run=&now=&utc=&rtt=&tz=: when this clock was now, it
//                    was utc. The page asks a few times, takes the answer
//                    with the shortest round trip (rtt, ms), and assumes it
//                    was made in the middle of it, so how long the POST takes
//                    does not matter. Answers as GET with "ok", or 400 and
//                    an error, or 409 with an error, "refused":true and
//                    "off_ms" for a clock that is clearly another time.
//                    force=1: the user says this clock is the right one. It
//                    is taken over another page's, not over the GPS or a
//                    time server.
//                    tz= alone sets only that.
//
// No ESP-IDF here: test/test_wall_time.cpp.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace walltime {

enum class From : uint8_t { None, Page, Ntp, Gps };
const char* fromJson(From f);   // "\"gps\"", "\"ntp\"", "\"page\"" or "null"

constexpr uint32_t kPageErrorMs = 200;       // a computer's own clock, set over the internet
constexpr uint32_t kDriftPpm = 40;           // of this clock, with some margin for the cold
constexpr uint32_t kClearMs = 2000;
constexpr uint32_t kStandsMs = 15 * 60000;   // a page's time, however often it comes back with it
constexpr uint32_t kMaxRttMs = 2000;
constexpr uint32_t kMaxAgeMs = 60000;        // from the page's question to its POST

class Clock {
public:
    void gps(int64_t nowMs, int64_t utcMs, uint32_t errorMs);
    // Of a time server, now or as held since its answer. Not over a better one
    // that is held, unless that is a page's and clearly another time.
    void ntp(int64_t nowMs, int64_t utcMs, uint32_t errorMs);
    bool utc(int64_t nowMs, int64_t* utcMs) const;
    From from() const { return from_; }
    // The time zone of the last page that agreed.
    bool zone(int* minutes) const;
    uint32_t errorMs(int64_t nowMs) const;
    // run: changes at each start. JSON in out, the HTTP status back.
    int api(const char* method, const char* form, uint32_t run, int64_t nowMs, char* out, size_t cap, size_t* len);
    // What is worth a line in the log, once; false when there is nothing.
    bool news(char* out, size_t cap);

private:
    void take(From from, int64_t nowMs, int64_t utcMs, uint32_t errorMs);
    int64_t held(int64_t nowMs) const { return utc_ + (nowMs - at_); }
    bool clearly(int64_t offMs, int64_t nowMs, uint32_t errorMs) const;

    From from_ = From::None;
    int64_t at_ = 0, utc_ = 0;     // utc_ at at_, as taken
    uint32_t error_ = 0;           // then
    int64_t setAt_ = 0;            // when a page last changed the time to another
    bool forced_ = false;
    bool haveZone_ = false;
    int16_t zone_ = 0;
    enum class News : uint8_t { None, GpsOverPage, GpsJumped, NtpOverPage, Taken, Refused } news_ = News::None;
    int64_t newsOff_ = 0;
    int64_t refusedOff_ = 0;       // of the last one noted, so a page that comes back is noted once
};

}  // namespace walltime
