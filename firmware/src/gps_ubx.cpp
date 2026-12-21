#include "gps_ubx.h"

#include <string.h>

namespace ubx {
namespace {

// Configuration keys (4.9; types L and U1 are one byte, U4 four).
constexpr uint32_t kUart1Baudrate = 0x40520001;   // CFG-UART1-BAUDRATE
constexpr uint32_t kNmeaGga = 0x209100bb;         // CFG-MSGOUT-NMEA_ID_*_UART1: per epoch
constexpr uint32_t kNmeaRmc = 0x209100ac;
constexpr uint32_t kNmeaGsa = 0x209100c0;
constexpr uint32_t kNmeaGsv = 0x209100c5;
constexpr uint32_t kNmeaGll = 0x209100ca;
constexpr uint32_t kNmeaVtg = 0x209100b1;
constexpr uint32_t kGpsEna = 0x1031001f;          // CFG-SIGNAL-*
constexpr uint32_t kGpsL1ca = 0x10310001;
constexpr uint32_t kSbasEna = 0x10310020;
constexpr uint32_t kSbasL1ca = 0x10310005;
constexpr uint32_t kGalEna = 0x10310021;
constexpr uint32_t kGalE1 = 0x10310007;
constexpr uint32_t kBdsEna = 0x10310022;
constexpr uint32_t kBdsB1i = 0x1031000d;
constexpr uint32_t kBdsB1c = 0x1031000f;
constexpr uint32_t kQzssEna = 0x10310024;
constexpr uint32_t kQzssL1ca = 0x10310012;
constexpr uint32_t kGloEna = 0x10310025;
constexpr uint32_t kGloL1 = 0x10310018;

// What gps_nmea.cpp reads: RMC, GGA, GSA (satellites used past GGA's 12)
// and GSV (in view). GLL and VTG only repeat RMC.
const Item kOutput[] = {{kNmeaRmc, 1}, {kNmeaGga, 1}, {kNmeaGsa, 1}, {kNmeaGsv, 1}, {kNmeaGll, 0}, {kNmeaVtg, 0}};

// All four major systems at once, the most the M10 tracks: GPS, Galileo,
// GLONASS and BeiDou on B1C, with QZSS (recommended beside GPS against
// cross-correlation) and SBAS. BeiDou B1I cannot be used with GLONASS or B1C
// (integration manual 2.1.2; MAX-M10S UBX-20053088 2.1.3). The SAM-M10Q's
// own default; set anyway so the timer does not depend on how it was made.
// A signal change restarts the receiver's GNSS part (4.9.21), so it goes last.
const Item kSignals[] = {
    {kGpsEna, 1}, {kGpsL1ca, 1}, {kSbasEna, 1}, {kSbasL1ca, 1}, {kGalEna, 1}, {kGalE1, 1}, {kBdsEna, 1},
    {kBdsB1i, 0}, {kBdsB1c, 1}, {kQzssEna, 1}, {kQzssL1ca, 1}, {kGloEna, 1}, {kGloL1, 1},
};

constexpr int kMessages = 2;

size_t message(int i, uint8_t* out, size_t cap) {
    if (i == 0) return valset(kOutput, sizeof kOutput / sizeof kOutput[0], out, cap);
    return valset(kSignals, sizeof kSignals / sizeof kSignals[0], out, cap);
}

// Bytes of a key's value: bits 30..28 (4.3). 0 for sizes the timer does not send.
size_t valueSize(uint32_t key) {
    switch ((key >> 28) & 7) {
        case 1:
        case 2: return 1;
        case 3: return 2;
        case 4: return 4;
        default: return 0;
    }
}

// Header and checksum around the n payload bytes already at out + 6.
size_t wrap(uint8_t cls, uint8_t id, size_t n, uint8_t* out) {
    out[0] = kSync1;
    out[1] = kSync2;
    out[2] = cls;
    out[3] = id;
    out[4] = (uint8_t)n;
    out[5] = (uint8_t)(n >> 8);
    checksum(out + 2, n + 4, &out[6 + n], &out[7 + n]);
    return n + 8;
}

}  // namespace

void checksum(const uint8_t* data, size_t n, uint8_t* a, uint8_t* b) {
    uint8_t x = 0, y = 0;
    for (size_t i = 0; i < n; ++i) {
        x = (uint8_t)(x + data[i]);
        y = (uint8_t)(y + x);
    }
    *a = x;
    *b = y;
}

size_t frame(uint8_t cls, uint8_t id, const uint8_t* payload, size_t n, uint8_t* out, size_t cap) {
    if (n > 0xffff || cap < n + 8) return 0;
    if (n) memcpy(out + 6, payload, n);
    return wrap(cls, id, n, out);
}

size_t valset(const Item* items, size_t count, uint8_t* out, size_t cap) {
    if (cap < 8 + 4) return 0;
    uint8_t* p = out + 6;   // the payload, built in place
    size_t n = 0, room = cap - 8;
    p[n++] = 0;      // version
    // Layers: RAM only. The timer sends it at every start, and after a power
    // cycle a firmware without this setup (an update rolled back) still
    // finds the receiver at its factory rate.
    p[n++] = 0x01;
    p[n++] = 0;
    p[n++] = 0;
    for (size_t i = 0; i < count; ++i) {
        size_t size = valueSize(items[i].key);
        if (!size || n + 4 + size > room) return 0;
        for (int b = 0; b < 4; ++b) p[n++] = (uint8_t)(items[i].key >> (8 * b));
        for (size_t b = 0; b < size; ++b) p[n++] = (uint8_t)(items[i].value >> (8 * b));
    }
    return wrap(kClassCfg, kIdValset, n, out);
}

Reader::Got Reader::push(uint8_t c) {
    if (!synced_) {
        if (c != kSync2) return Got::Bad;
        synced_ = true;
        n_ = 0;
        return Got::More;
    }
    buf_[n_++] = c;
    if (n_ < 4) return Got::More;
    if (length() > kMaxPayload) return Got::Bad;
    if (n_ < 4 + length() + 2) return Got::More;
    uint8_t a, b;
    checksum(buf_, 4 + length(), &a, &b);
    return a == buf_[n_ - 2] && b == buf_[n_ - 1] ? Got::Frame : Got::Bad;
}

Setup::Step Setup::enter(State s, int64_t nowUs, uint32_t sentences, uint32_t baud) {
    state_ = s;
    sinceUs_ = nowUs;
    sentences_ = sentences;
    Step st;
    if (baud && baud != baud_) st.baud = baud_ = baud;
    return st;
}

Setup::Step Setup::send(int64_t nowUs, const Acks& acks, uint8_t* out, size_t cap) {
    state_ = State::Wait;
    sinceUs_ = nowUs;
    acksAt_ = acks.count;
    Step st;
    st.len = message(message_, out, cap);
    return st;
}

Setup::Step Setup::step(int64_t nowUs, uint32_t sentences, const Acks& acks, uint8_t* out, size_t cap) {
    bool heard = sentences != sentences_;
    int64_t since = nowUs - sinceUs_;
    const bool hearsUs = result_ == hw::GpsSetup::Ok || result_ == hw::GpsSetup::Rejected;
    if (sleepWanted_ && state_ == State::Done && hearsUs) {
        // UBX-RXM-PMREQ version 0: no time limit, backup (software standby)
        // forced, woken by UART RX (bit 3 of wakeupSources).
        const uint8_t payload[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0x06, 0, 0, 0, 0x08, 0, 0, 0};
        Step st = enter(State::Asleep, nowUs, sentences, 0);
        st.len = frame(kClassRxm, kIdPmreq, payload, sizeof payload, out, cap);
        result_ = hw::GpsSetup::Asleep;
        return st;
    }
    if (!sleepWanted_ && state_ == State::Asleep) {
        // Any edge on its RXD wakes it; these bytes themselves are lost.
        Step st = enter(State::Waking, nowUs, sentences, 0);
        if (cap >= kWakeBytes) {
            memset(out, 0xff, kWakeBytes);
            st.len = kWakeBytes;
        }
        result_ = hw::GpsSetup::Pending;
        baudTries_ = 0;
        return st;
    }
    switch (state_) {
        case State::Start:
            return enter(State::Fast, nowUs, sentences, kBaud);
        case State::Fast:
            if (heard) {
                wokeOnce_ = false;
                message_ = tries_ = 0;
                rejected_ = false;
                return send(nowUs, acks, out, cap);
            }
            if (since >= kListenUs) return enter(State::Slow, nowUs, sentences, kFactoryBaud);
            break;
        case State::Slow:
            if (heard) {
                wokeOnce_ = false;
                if (baudTries_ >= kBaudTries) {
                    // Still at the factory rate: it does not hear the timer.
                    // Its NMEA still comes, as before this setup existed.
                    result_ = hw::GpsSetup::NoAnswer;
                    return enter(State::Done, nowUs, sentences, 0);
                }
                ++baudTries_;
                const Item baud = {kUart1Baudrate, kBaud};
                Step st = enter(State::Switch, nowUs, sentences, 0);
                st.len = valset(&baud, 1, out, cap);   // its ACK may come at either rate: not waited for
                return st;
            }
            if (since >= kListenUs) {
                if (wokeOnce_) result_ = hw::GpsSetup::NoData;
                if (!sleepWanted_) {
                    // May have been left in software standby across an ESP32
                    // reset while the battery stayed on: send wake bytes on
                    // RXD before probing again.
                    wokeOnce_ = true;
                    Step st = enter(State::Waking, nowUs, sentences, 0);
                    if (cap >= kWakeBytes) {
                        memset(out, 0xff, kWakeBytes);
                        st.len = kWakeBytes;
                    }
                    return st;
                }
                result_ = hw::GpsSetup::NoData;
                return enter(State::Fast, nowUs, sentences, kBaud);
            }
            break;
        case State::Switch:
            if (since >= kSwitchUs) return enter(State::Fast, nowUs, sentences, kBaud);
            break;
        case State::Wait:
            if (acks.count != acksAt_ && acks.cls == kClassCfg && acks.id == kIdValset) {
                rejected_ |= !acks.ack;
                if (++message_ < kMessages) {
                    tries_ = 0;
                    return send(nowUs, acks, out, cap);
                }
                result_ = rejected_ ? hw::GpsSetup::Rejected : hw::GpsSetup::Ok;
                return enter(State::Done, nowUs, sentences, 0);
            }
            if (since >= kAckUs) {
                if (++tries_ < kTries) return send(nowUs, acks, out, cap);
                result_ = hw::GpsSetup::NoAnswer;
                return enter(State::Done, nowUs, sentences, 0);
            }
            break;
        case State::Asleep:
            break;
        case State::Waking:
            if (since >= kWakeUs) return enter(State::Fast, nowUs, sentences, kBaud);
            break;
        case State::Done:
            if (heard) {
                sentences_ = sentences;
                sinceUs_ = nowUs;
            } else if (since >= kLostUs) {
                result_ = hw::GpsSetup::Pending;
                baudTries_ = 0;
                wokeOnce_ = false;
                return enter(State::Fast, nowUs, sentences, kBaud);
            }
            break;
    }
    return Step();
}

}  // namespace ubx
