#include "laprf_usb.h"

#include <math.h>
#include <string.h>

#include "bytes.h"
#include "channels.h"

namespace laprf {
namespace {

using namespace bytes;

constexpr uint8_t kStart = 0x5A;
constexpr uint8_t kEnd = 0x5B;
constexpr uint8_t kEscape = 0x5C;
constexpr uint16_t kTypeRssi = 0xDA01;
constexpr uint16_t kTypeRfSetup = 0xDA02;
constexpr uint16_t kTypeState = 0xDA04;
constexpr uint16_t kTypeSettings = 0xDA07;
constexpr uint16_t kTypePassing = 0xDA09;
constexpr uint16_t kTypeStatus = 0xDA0A;
constexpr uint16_t kTypeDescriptor = 0xDA08;
constexpr uint16_t kTypeTime = 0xDA0C;
constexpr uint16_t kTypePing = 0xDA0D;
constexpr uint64_t kSettleUs = 100000;
constexpr uint64_t kFreshnessUs = 100000;
constexpr uint32_t kMaxMinimumLapMs = 24U * 60U * 60U * 1000U;
constexpr uint64_t kEpochMsMinimum = 946684800000ULL;       // 2000-01-01 UTC
constexpr uint64_t kEpochMsMaximum = 4102444800000ULL;      // 2100-01-01 UTC
constexpr uint64_t kEpochUsMaximum = 4102444800000000ULL;
constexpr size_t kStoredHeaderSize = 6;
constexpr size_t kStoredSeatSize = 11;
constexpr size_t kStoredSettingsOffset = kStoredHeaderSize + kSeats * kStoredSeatSize;
constexpr size_t kStoredCrcOffset = kStoredSettingsOffset + 2 + 4;
static_assert(kStoredCrcOffset + 2 == kStoredConfigurationSize,
              "stored LapRF configuration size mismatch");

float getFloat(const uint8_t* p) {
    uint32_t bits = get32(p);
    float value;
    static_assert(sizeof value == sizeof bits, "LapRF f32 needs a 32-bit float");
    memcpy(&value, &bits, sizeof value);
    return value;
}

void putFloat(uint8_t* p, float value) {
    uint32_t bits;
    static_assert(sizeof value == sizeof bits, "LapRF f32 needs a 32-bit float");
    memcpy(&bits, &value, sizeof bits);
    put32(p, bits);
}

uint16_t clampFrequency(uint16_t frequency) {
    return frequency >= channels::kMinMhz && frequency <= channels::kMaxMhz ? frequency : 0;
}

bool validThreshold(float threshold) { return threshold >= 0.0f && threshold <= 4096.0f; }   // no NaN either

bool resolveBandChannel(uint8_t band, uint8_t channel, uint16_t* frequency) {
    if (band < 1 || band > 6 || channel < 1 || channel > 8) return false;
    *frequency = channels::kMhz[band - 1][channel - 1];
    return true;
}

uint64_t deadlineAfter(uint64_t nowUs, uint64_t delayUs) {
    return UINT64_MAX - nowUs < delayUs ? UINT64_MAX : nowUs + delayUs;
}

struct Writer {
    uint8_t bytes[kMaxFrameSize - 8] = {};
    size_t size = 0;

    bool add(uint8_t tag, const uint8_t* value, uint8_t length) {
        if (size + 2 + length > sizeof bytes) return false;
        bytes[size++] = tag;
        bytes[size++] = length;
        if (length) {
            memcpy(bytes + size, value, length);
            size += length;
        }
        return true;
    }
    bool add8(uint8_t tag, uint8_t value) { return add(tag, &value, 1); }
    bool add16(uint8_t tag, uint16_t value) {
        uint8_t raw[2]; put16(raw, value); return add(tag, raw, sizeof raw);
    }
    bool add32(uint8_t tag, uint32_t value) {
        uint8_t raw[4]; put32(raw, value); return add(tag, raw, sizeof raw);
    }
    bool add64(uint8_t tag, uint64_t value) {
        uint8_t raw[8]; put64(raw, value); return add(tag, raw, sizeof raw);
    }
    bool addFloat(uint8_t tag, float value) {
        uint8_t raw[4]; putFloat(raw, value); return add(tag, raw, sizeof raw);
    }
};

// The fields of a payload one by one: tag, length, value. cut: one was longer
// than what is left.
struct Fields {
    const uint8_t* at;
    size_t left;
    bool cut = false;
    uint8_t tag = 0, length = 0;
    const uint8_t* value = nullptr;

    Fields(const uint8_t* payload, size_t size) : at(payload), left(size) {}
    bool next() {
        if (!left) return false;
        cut = left < 2 || at[1] > left - 2;
        if (cut) return false;
        tag = at[0];
        length = at[1];
        value = at + 2;
        at += 2 + length;
        left -= 2 + length;
        return true;
    }
};

}  // namespace

uint16_t crc16Arc(const uint8_t* data, size_t size) {
    uint16_t crc = 0;
    for (size_t i = 0; i < size; ++i) {
        crc ^= data[i];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc & 1) ? (uint16_t)((crc >> 1) ^ 0xA001) : (uint16_t)(crc >> 1);
    }
    return crc;
}

uint32_t decoderIdFromMac(const uint8_t mac[6]) {
    const uint32_t suffix = ((uint32_t)mac[2] << 24) |
                            ((uint32_t)mac[3] << 16) |
                            ((uint32_t)mac[4] << 8) |
                            (uint32_t)mac[5];
    return suffix | 0x00800080U;
}

int receiveGain(uint16_t laprfGain, int neutralIndex, int maxIndex) {
    const int index = neutralIndex + ((int)laprfGain - (int)kNeutralGain);
    return index < 0 ? 0 : index > maxIndex ? maxIndex : index;
}

void Core::begin(uint64_t nowUs, bool radioReady, uint16_t startupFrequency,
                 uint16_t startupThreshold, bool liveTimeMode) {
    for (unsigned i = 0; i < kSeats; ++i) {
        seats_[i] = Seat{};
        seats_[i].channel = (uint8_t)(i + 1);
        // Raceband's eighth channel is 5917; the increments are all 37 MHz.
        seats_[i].frequency = (uint16_t)(5658 + i * 37);
    }
    if (clampFrequency(startupFrequency)) {
        for (Seat& s : seats_) {
            s.enabled = false;
            if (startupThreshold <= 4096) s.threshold = startupThreshold;
        }
        seats_[0].enabled = true;
        seats_[0].frequency = startupFrequency;
        if (startupFrequency == 5800) {
            seats_[0].band = 1;  // FREBAL F4
            seats_[0].channel = 4;
        } else {
            seats_[0].band = 0;  // explicit custom frequency metadata
            seats_[0].channel = 0;
        }
    }
    parser_ = Parser{};
    raceState_ = 0;
    radioReady_ = radioReady;
    timeSet_ = false;
    rssiStreaming_ = false;
    liveTimeMode_ = liveTimeMode;
    sequence_ = 0;
    statusIntervalMs_ = 1000;
    rssiIntervalMs_ = 1000;
    minimumLapMs_ = 1000;
    for (auto& seat : seats_) seat.settleStartUs = nowUs;
    client_ = true;
    nextRssiUs_ = 0;
    rtcAnchorMonoUs_ = rtcAnchorEpochUs_ = 0;
    counters_ = Counters{};
    guest_ = false;
    restoreConfiguration();
    nextStatusUs_ = deadlineAfter(nowUs, (uint64_t)statusIntervalMs_ * 1000);
    uint16_t frequencies[kSeats];
    frequencyList(frequencies);
    port_.frequencies(frequencies);
    sendGains();
}

void Core::sendGains() {
    uint16_t gains[kSeats];
    for (unsigned i = 0; i < kSeats; ++i) gains[i] = seats_[i].gain;
    port_.gains(gains);
}

SeatInfo Core::seatInfo(unsigned slot0Based) const {
    SeatInfo info = {};
    if (slot0Based >= kSeats) return info;
    const Seat& s = seats_[slot0Based];
    info.enabled = s.enabled;
    info.band = s.band;
    info.channel = s.channel;
    info.frequency = s.frequency;
    info.gain = s.gain;
    info.threshold = s.threshold;
    info.enter = finder_ ? finder_->enter(slot0Based, s.threshold) : s.threshold;
    info.rssi = s.rssi;
    info.passCount = s.passCount;
    return info;
}

void Core::injectFrame(const uint8_t* frame, size_t size, uint64_t nowUs) {
    // Park the port's parser, parse the local frame from a clean state, then
    // restore it: a half-received client frame continues unharmed.
    const Parser parked = parser_;
    parser_ = Parser{};
    for (size_t i = 0; i < size; ++i) feed(frame[i], nowUs);
    parser_ = parked;
}

void Core::resetParser() {
    parser_.size = 0;
    parser_.expected = 0;
    parser_.escaped = false;
}

void Core::rejectPacket(bool timeout) {
    ++counters_.badPackets;
    if (timeout) ++counters_.timeouts;
    resetParser();
}

void Core::feed(uint8_t byte, uint64_t nowUs) {
    Parser& in = parser_;
    if (in.size && nowUs - in.lastByteUs >= kFrameTimeoutUs) rejectPacket(true);
    in.lastByteUs = nowUs;

    if (byte == kStart) {   // never inside a frame: there it is escaped
        if (in.size) rejectPacket();
        in.bytes[in.size++] = byte;
        return;
    }
    if (!in.size) return;
    const bool end = byte == kEnd && !in.escaped;
    if (in.escaped) {
        in.escaped = false;
        const bool known = byte == 0x9A || byte == 0x9B || byte == 0x9C ||
                           (liveTimeMode_ && (byte == 0x51 || byte == 0x53));
        if (!known) return rejectPacket();
        byte = (uint8_t)(byte - 0x40);
    } else if (byte == kEscape) {
        in.escaped = true;
        return;
    }
    if (in.size >= sizeof in.bytes) return rejectPacket();
    in.bytes[in.size++] = byte;
    if (end) {
        if (in.size != in.expected) return rejectPacket();
        acceptFrame(nowUs);
        return resetParser();
    }
    if (in.size == 3) {
        in.expected = get16(in.bytes + 1);
        if (in.expected < 8 || in.expected > kMaxFrameSize) return rejectPacket();
    }
    if (in.expected && in.size >= in.expected) rejectPacket();
}

void Core::tick(uint64_t nowUs) {
    if (parser_.size && nowUs - parser_.lastByteUs >= kFrameTimeoutUs) rejectPacket(true);
    for (auto& seat : seats_) {
        if (seat.sampled && nowUs >= seat.sampleUs && nowUs - seat.sampleUs > kFreshnessUs) {
            if (finder_) finder_->stop((unsigned)(&seat - seats_), false);
            seat.rssi = 0;
            seat.forgetReadings();
        }
    }
    if (raceState_ && !client_ && nowUs - clientGoneUs_ > (uint64_t)kRaceForgetMs * 1000) setRaceState(0);
    if (nowUs >= nextStatusUs_) {
        sendStatus();
        nextStatusUs_ = deadlineAfter(nowUs, (uint64_t)statusIntervalMs_ * 1000);
    }
    if (rssiStreaming_ && nowUs >= nextRssiUs_) {
        for (unsigned i = 0; i < kSeats; ++i) {
            Seat& seat = seats_[i];
            if (!seat.enabled) {
                seat.forgetReadings();
                continue;
            }
            if (!seat.sampled || nowUs < seat.sampleUs || nowUs - seat.sampleUs > kFreshnessUs) {
                seat.rssi = 0;
                seat.forgetReadings();
            }
            sendRssi((uint8_t)i);
            seat.forgetReadings();
        }
        nextRssiUs_ = deadlineAfter(nowUs, (uint64_t)rssiIntervalMs_ * 1000);
    }
}

void Core::acceptFrame(uint64_t nowUs) {
    ++counters_.rxFrames;
    uint8_t* frame = parser_.bytes;
    const size_t size = parser_.size;
    uint16_t suppliedCrc = get16(frame + 3);
    frame[3] = frame[4] = 0;
    uint16_t calculatedCrc = crc16Arc(frame, size);
    put16(frame + 3, suppliedCrc);
    if (suppliedCrc != calculatedCrc) {
        ++counters_.badPackets;
        return;
    }
    uint16_t type = get16(frame + 5);
    const uint8_t* payload = frame + 7;
    size_t payloadSize = size - 8;
    if (!handlePacket(type, payload, payloadSize, nowUs)) {
        if (type == kTypeRfSetup) sendRejectedRfSetupReadbacks(payload, payloadSize);
        ++counters_.badPackets;
        return;
    }
    ++counters_.validPackets;
}

void Core::frequencyList(uint16_t* out) const {
    for (unsigned i = 0; i < kSeats; ++i)
        out[i] = seats_[i].enabled ? seats_[i].frequency : 0;
}

bool Core::restoreConfiguration() {
    uint8_t blob[kStoredConfigurationSize] = {};
    if (!port_.loadConfiguration(blob, sizeof blob)) return false;
    if (blob[0] != 'L' || blob[1] != 'R' || blob[2] != 'F' || blob[3] != 'C' ||
        blob[4] != 1 || blob[5] != kSeats ||
        get16(blob + kStoredCrcOffset) != crc16Arc(blob, kStoredCrcOffset)) return false;

    Setup setups[kSeats];
    const uint8_t* p = blob + kStoredHeaderSize;
    for (auto& s : setups) {
        s.enabled = p[0] != 0;
        s.band = p[1];
        s.channel = p[2];
        s.gain = get16(p + 3);
        s.frequency = get16(p + 5);
        s.threshold = getFloat(p + 7);
        if (p[0] > 1 || s.band > 6 || s.channel > 8 || s.gain > 89 || !validThreshold(s.threshold) ||
            (s.enabled && !clampFrequency(s.frequency))) return false;
        p += kStoredSeatSize;
    }
    const uint16_t statusInterval = get16(blob + kStoredSettingsOffset);
    const uint32_t minimumLap = get32(blob + kStoredSettingsOffset + 2);
    if (statusInterval < 20 || statusInterval > 60000 || minimumLap == 0 ||
        minimumLap > kMaxMinimumLapMs) return false;

    // Apply only after every field, metadata value, and the checksum passed.
    for (unsigned i = 0; i < kSeats; ++i) seats_[i].setup() = setups[i];
    statusIntervalMs_ = statusInterval;
    minimumLapMs_ = minimumLap;
    return true;
}

bool Core::persistConfiguration(uint16_t statusIntervalMs, uint32_t minimumLapMs) const {
    if (guest_) return true;   // the owner's stay stored
    uint8_t blob[kStoredConfigurationSize] = {};
    blob[0] = 'L'; blob[1] = 'R'; blob[2] = 'F'; blob[3] = 'C';
    blob[4] = 1;
    blob[5] = (uint8_t)kSeats;
    uint8_t* p = blob + kStoredHeaderSize;
    for (const Setup& s : seats_) {
        p[0] = s.enabled ? 1 : 0;
        p[1] = s.band;
        p[2] = s.channel;
        put16(p + 3, s.gain);
        put16(p + 5, s.frequency);
        putFloat(p + 7, s.threshold);
        p += kStoredSeatSize;
    }
    put16(blob + kStoredSettingsOffset, statusIntervalMs);
    put32(blob + kStoredSettingsOffset + 2, minimumLapMs);
    put16(blob + kStoredCrcOffset, crc16Arc(blob, kStoredCrcOffset));
    return port_.saveConfiguration(blob, sizeof blob);
}

// Every seat's settings from now on, on the radio too.
void Core::take(const Setup (&next)[kSeats], uint64_t nowUs) {
    bool tuneChange = false;
    bool gainChange = false;
    for (unsigned i = 0; i < kSeats; ++i) {
        const Setup& old = seats_[i];
        const Setup& to = next[i];
        const bool tuned = old.enabled != to.enabled || old.frequency != to.frequency;
        // Only this seat: the others may be in the middle of a pass.
        if (tuned || old.gain != to.gain || (old.threshold != to.threshold && finder_ && finder_->usesThreshold())) {
            PassFinder::Pass pass;
            while (finder_ && finder_->last(i, &pass)) reportPass((uint8_t)i, pass.peakUs, pass.peak);
            seats_[i].settleStartUs = nowUs;
            if (finder_) finder_->stop(i, true);
        }
        tuneChange |= tuned;
        if (old.gain != to.gain) gainChange = true;
        // Turning a seat off and on (a heat without it) keeps what
        // its finder learned; another channel or gain does not.
        if (finder_ && (old.frequency != to.frequency || old.gain != to.gain)) finder_->retuned(i);
        seats_[i].setup() = to;
        if (!to.enabled) {
            seats_[i].rssi = 0;
            seats_[i].forgetReadings();
        }
    }
    if (tuneChange) {
        uint16_t frequencies[kSeats];
        frequencyList(frequencies);
        port_.frequencies(frequencies);
    }
    if (gainChange) sendGains();
}

void Core::guest(bool on, uint64_t nowUs) {
    if (on == guest_) return;
    guest_ = on;
    if (on) {
        for (unsigned i = 0; i < kSeats; ++i) owners_.seats[i] = seats_[i];
        owners_.statusIntervalMs = statusIntervalMs_;
        owners_.minimumLapMs = minimumLapMs_;
        return;
    }
    take(owners_.seats, nowUs);
    statusIntervalMs_ = owners_.statusIntervalMs;
    minimumLapMs_ = owners_.minimumLapMs;
}

void Core::setRaceState(uint8_t state) {
    raceState_ = state;
    if (onRaceState) onRaceState(state);
}

void Core::setClient(bool connected, uint64_t nowUs) {
    if (client_ && !connected) clientGoneUs_ = nowUs;
    client_ = connected;
}

uint64_t Core::protocolTimeUs(uint64_t monoUs) const {
    if (!timeSet_) return monoUs;
    if (monoUs >= rtcAnchorMonoUs_) {
        uint64_t delta = monoUs - rtcAnchorMonoUs_;
        return UINT64_MAX - rtcAnchorEpochUs_ < delta ? UINT64_MAX : rtcAnchorEpochUs_ + delta;
    }
    uint64_t delta = rtcAnchorMonoUs_ - monoUs;
    return delta > rtcAnchorEpochUs_ ? 0 : rtcAnchorEpochUs_ - delta;
}

size_t encodeFrame(uint16_t type, const uint8_t* payload, size_t size, uint8_t* out, size_t cap, bool liveTime) {
    if (size > kMaxFrameSize - 8) return 0;
    uint8_t raw[kMaxFrameSize] = {};
    size_t rawSize = size + 8;
    raw[0] = kStart;
    put16(raw + 1, (uint16_t)rawSize);
    raw[3] = raw[4] = 0;
    put16(raw + 5, type);
    if (size) memcpy(raw + 7, payload, size);
    raw[rawSize - 1] = kEnd;
    uint16_t crc = crc16Arc(raw, rawSize);
    put16(raw + 3, crc);

    size_t n = 0;
    if (cap < 2) return 0;
    out[n++] = raw[0];
    for (size_t i = 1; i + 1 < rawSize; ++i) {
        uint8_t value = raw[i];
        bool escape = value == kStart || value == kEnd || value == kEscape ||
                      (liveTime && (value == 0x11 || value == 0x13));
        if (n + (escape ? 2 : 1) + 1 > cap) return 0;
        if (escape) {
            out[n++] = kEscape;
            out[n++] = (uint8_t)(value + 0x40);
        } else {
            out[n++] = value;
        }
    }
    out[n++] = raw[rawSize - 1];
    return n;
}

size_t rfSetupFrame(uint8_t slot1Based, bool enabled, uint16_t mhz, float threshold, int gain, uint8_t* out,
                    size_t cap) {
    Writer w;
    // Band and channel 0: an explicit custom frequency (handlePacket).
    if (!w.add8(1, slot1Based) || !w.add16(0x20, enabled ? 1 : 0) || !w.add16(0x21, 0) || !w.add16(0x22, 0) ||
        !w.addFloat(0x23, threshold) || (gain >= 0 && !w.add16(0x24, (uint16_t)gain)) ||
        !w.add16(0x25, enabled || clampFrequency(mhz) ? mhz : 0))
        return 0;
    return encodeFrame(kTypeRfSetup, w.bytes, w.size, out, cap);
}

size_t saveFrame(uint8_t* out, size_t cap) {
    Writer w;
    if (!w.add8(0x25, 1)) return 0;
    return encodeFrame(kTypeSettings, w.bytes, w.size, out, cap);
}

bool Core::sendFrame(uint16_t type, const uint8_t* payload, size_t size) {
    uint8_t encoded[kMaxFrameSize * 2];
    size_t encodedSize = encodeFrame(type, payload, size, encoded, sizeof encoded, liveTimeMode_);
    if (!encodedSize) return false;
    if (!port_.write(encoded, encodedSize)) {
        ++counters_.writeDrops;
        return false;
    }
    ++counters_.txFrames;
    return true;
}

bool Core::sendRfSetupReadback(uint8_t slot0Based) {
    if (slot0Based >= kSeats) return false;
    const Seat& seat = seats_[slot0Based];
    Writer out;
    if (!out.add8(1, (uint8_t)(slot0Based + 1)) ||
        !out.add16(0x20, seat.enabled ? 1 : 0) ||
        !out.add16(0x21, seat.channel) ||
        !out.add16(0x22, seat.band) ||
        !out.addFloat(0x23, seat.threshold) ||
        !out.add16(0x24, seat.gain) ||
        !out.add16(0x25, seat.frequency)) return false;
    // A transport failure is a dropped write, not an invalid RF setup packet.
    sendFrame(kTypeRfSetup, out.bytes, out.size);
    return true;
}

void Core::sendRejectedRfSetupReadbacks(const uint8_t* payload, size_t size) {
    bool selected[kSeats] = {};
    Fields f(payload, size);
    while (f.next())
        if (f.tag == 1 && f.length == 1 && f.value[0] >= 1 && f.value[0] <= kSeats) selected[f.value[0] - 1] = true;
    for (unsigned slot = 0; slot < kSeats; ++slot)
        if (selected[slot]) sendRfSetupReadback((uint8_t)slot);
}

bool Core::sendStatus() {
    Writer out;
    uint32_t totalPasses = 0;
    for (unsigned i = 0; i < kSeats; ++i) {
        if (UINT32_MAX - totalPasses < seats_[i].passCount) totalPasses = UINT32_MAX;
        else totalPasses += seats_[i].passCount;
    }
    if (!out.add16(0x21, 0) || !out.add8(0x23, radioReady_ ? 1 : 0) ||
        !out.add32(0x24, totalPasses)) return false;
    for (unsigned i = 0; i < kSeats; ++i) {
        if (!out.add8(1, (uint8_t)(i + 1)) ||
            !out.addFloat(0x22, (float)(seats_[i].enabled ? seats_[i].rssi : 0))) return false;
    }
    if (!out.add16(0x03, 0)) return false;
    return sendFrame(kTypeStatus, out.bytes, out.size);
}

bool Core::sendRssi(uint8_t slot) {
    const Seat& seat = seats_[slot];
    const float minimum = seat.rssiSamples ? (float)seat.rssiMinimum : 0.0f;
    const float maximum = seat.rssiSamples ? (float)seat.rssiMaximum : 0.0f;
    const float mean = seat.rssiSamples ? (float)((double)seat.rssiSum / (double)seat.rssiSamples) : 0.0f;
    const uint32_t samples = seat.rssiSamples > UINT32_MAX ? UINT32_MAX : (uint32_t)seat.rssiSamples;
    Writer out;
    if (!out.add8(1, (uint8_t)(slot + 1)) || !out.addFloat(0x20, minimum) ||
        !out.addFloat(0x21, maximum) || !out.addFloat(0x22, mean) ||
        !out.add32(0x07, samples) || !out.add32(0x23, samples)) return false;
    return sendFrame(kTypeRssi, out.bytes, out.size);
}

bool Core::sendPassing(uint8_t slot, uint64_t peakMonoUs, uint16_t peak) {
    Writer out;
    if (!out.add8(1, (uint8_t)(slot + 1)) ||
        !out.add64(2, protocolTimeUs(peakMonoUs)) ||
        !out.add32(0x20, decoderId_) ||
        !out.add32(0x21, sequence_) ||
        !out.add16(0x22, levelOf(peak)) ||
        !out.add16(0x23, 0)) return false;
    return sendFrame(kTypePassing, out.bytes, out.size);
}

bool Core::handlePacket(uint16_t type, const uint8_t* payload, size_t size, uint64_t nowUs) {
    if (type == kTypeRssi) {
        bool query = size == 0;
        bool setter = false;
        bool stagedEnabled = rssiStreaming_;
        uint32_t stagedInterval = rssiIntervalMs_;
        Fields f(payload, size);
        while (f.next()) {
            if (f.tag == 0x24) {
                if (f.length == 0) { query = true; continue; }
                if (f.length != 1 || f.value[0] > 1) return false;
                stagedEnabled = f.value[0] != 0;
                setter = true;
            } else if (f.tag == 0x25) {
                if (f.length == 0) { query = true; continue; }
                if (f.length != 4) return false;
                uint32_t interval = get32(f.value);
                if (interval == 0) return false;
                stagedInterval = interval < 20 ? 20 : interval;
                setter = true;
            }
        }
        if (f.cut) return false;
        if (setter) {
            rssiStreaming_ = stagedEnabled;
            rssiIntervalMs_ = stagedInterval;
            nextRssiUs_ = deadlineAfter(nowUs, (uint64_t)rssiIntervalMs_ * 1000);
            for (auto& seat : seats_) seat.forgetReadings();
        }
        if (query || setter) {
            Writer out;
            if (!out.add8(0x24, rssiStreaming_ ? 1 : 0) ||
                !out.add32(0x25, rssiIntervalMs_)) return false;
            sendFrame(kTypeRssi, out.bytes, out.size);
        }
        return true;
    }

    if (type == kTypeRfSetup) {
        Setup staged[kSeats];
        for (unsigned i = 0; i < kSeats; ++i) staged[i] = seats_[i];
        bool requested[kSeats] = {};
        bool hasSelector = false;
        bool allRequested = false;
        bool setter = false;
        bool bandChanged[kSeats] = {};
        bool channelChanged[kSeats] = {};
        bool explicitFrequency[kSeats] = {};
        int selected = -1;

        Fields f(payload, size);
        while (f.next()) {
            if (f.tag == 1) {
                if (f.length == 0) { allRequested = true; selected = -1; continue; }
                if (f.length != 1 || f.value[0] < 1 || f.value[0] > kSeats) return false;
                selected = (int)f.value[0] - 1;
                requested[selected] = true;
                hasSelector = true;
                continue;
            }
            if (f.tag < 0x20 || f.tag > 0x25) continue;
            if (selected < 0) {
                if (f.length == 0) continue;  // a field-only query means all seats
                return false;
            }
            requested[selected] = true;
            if (f.length == 0) continue;
            setter = true;
            Setup& s = staged[selected];
            switch (f.tag) {
                case 0x20:
                    if (f.length != 2 || get16(f.value) > 1) return false;
                    s.enabled = get16(f.value) != 0;
                    break;
                case 0x21:
                    // Zero is unknown/custom metadata when an explicit
                    // frequency accompanies the combined slot configuration.
                    if (f.length != 2 || get16(f.value) > 8) return false;
                    s.channel = (uint8_t)get16(f.value);
                    channelChanged[selected] = true;
                    break;
                case 0x22:
                    if (f.length != 2 || get16(f.value) > 6) return false;
                    s.band = (uint8_t)get16(f.value);
                    bandChanged[selected] = true;
                    break;
                case 0x23: {
                    if (f.length != 4) return false;
                    float threshold = getFloat(f.value);
                    if (!validThreshold(threshold)) return false;
                    s.threshold = threshold;
                    break;
                }
                case 0x24:
                    if (f.length != 2 || get16(f.value) > 89) return false;
                    s.gain = get16(f.value);
                    break;
                case 0x25:
                    if (f.length != 2) return false;
                    s.frequency = get16(f.value);
                    explicitFrequency[selected] = true;
                    break;
                default: break;
            }
        }
        if (f.cut) return false;

        if (setter) {
            for (unsigned i = 0; i < kSeats; ++i) {
                if (!explicitFrequency[i] && (bandChanged[i] || channelChanged[i])) {
                    uint16_t resolved;
                    if (!resolveBandChannel(staged[i].band, staged[i].channel, &resolved)) return false;
                    staged[i].frequency = resolved;
                }
                // An explicit zero is a valid disabled-seat representation;
                // it must never enable the scanner at an invalid frequency.
                if (staged[i].enabled && !clampFrequency(staged[i].frequency)) return false;
            }
            take(staged, nowUs);
        }

        if (!size || (!hasSelector && !setter) || allRequested || hasSelector) {
            if (allRequested || (!hasSelector && !size) || (!hasSelector && !setter))
                for (unsigned i = 0; i < kSeats; ++i) requested[i] = true;
            for (unsigned i = 0; i < kSeats; ++i) {
                if (!requested[i]) continue;
                if (!sendRfSetupReadback((uint8_t)i)) return false;
            }
        }
        return true;
    }

    if (type == kTypeSettings) {
        uint8_t normalizedInterval[4];
        if (liveTimeMode_ && size == sizeof normalizedInterval && payload[0] == 0x22 &&
            payload[1] == 0x01) {
            memcpy(normalizedInterval, payload, sizeof normalizedInterval);
            normalizedInterval[1] = 0x02;
            payload = normalizedInterval;
        }
        uint16_t stagedInterval = statusIntervalMs_;
        uint32_t stagedMinimumLap = minimumLapMs_;
        bool queryInterval = size == 0;
        bool queryMinimumLap = size == 0;
        bool intervalSet = false;
        bool minimumLapSet = false;
        bool saveRequested = false;
        Fields f(payload, size);
        while (f.next()) {
            if (f.tag == 0x22) {
                if (f.length == 0) { queryInterval = true; continue; }
                if (f.length != 2) return false;
                uint16_t interval = get16(f.value);
                if (interval < 20 || interval > 60000) return false;
                stagedInterval = interval;
                intervalSet = true;
            } else if (f.tag == 0x25) {
                if (f.length != 1 || f.value[0] > 1) return false;
                if (f.value[0] == 1) saveRequested = true;
            } else if (f.tag == 0x26) {
                if (f.length == 0) { queryMinimumLap = true; continue; }
                if (f.length != 4) return false;
                uint32_t minimum = get32(f.value);
                if (minimum == 0) { queryMinimumLap = true; continue; }
                if (minimum > kMaxMinimumLapMs) return false;
                stagedMinimumLap = minimum;
                minimumLapSet = true;
            }
        }
        if (f.cut) return false;
        const uint16_t finalStatusInterval = intervalSet ? stagedInterval : statusIntervalMs_;
        const uint32_t finalMinimumLap = minimumLapSet ? stagedMinimumLap : minimumLapMs_;
        if (saveRequested && !persistConfiguration(finalStatusInterval, finalMinimumLap)) return false;
        if (intervalSet) statusIntervalMs_ = stagedInterval;
        if (minimumLapSet) minimumLapMs_ = stagedMinimumLap;
        if (intervalSet) nextStatusUs_ = deadlineAfter(nowUs, (uint64_t)statusIntervalMs_ * 1000);
        if (queryInterval || queryMinimumLap) {
            Writer out;
            if ((queryInterval && !out.add16(0x22, statusIntervalMs_)) ||
                (queryMinimumLap && !out.add32(0x26, minimumLapMs_))) return false;
            sendFrame(kTypeSettings, out.bytes, out.size);
        }
        return true;
    }

    if (type == kTypeState) {
        bool query = false;
        int requestedState = -1;
        Fields f(payload, size);
        while (f.next()) {
            if (f.tag != 0x20) continue;
            if (f.length == 0) { query = true; continue; }
            if (f.length != 1) return false;
            if (f.value[0] == 0xFE || f.value[0] == 0xFF) continue;
            if (f.value[0] > 2) return false;
            requestedState = f.value[0];
        }
        if (f.cut) return false;
        if (requestedState >= 0) setRaceState((uint8_t)requestedState);
        if (query) {
            Writer out;
            if (!out.add8(0x20, raceState_)) return false;
            sendFrame(kTypeState, out.bytes, out.size);
        }
        return true;
    }

    if (type == kTypeDescriptor) {
        bool query = size == 0;
        Fields f(payload, size);
        while (f.next()) {
            if ((f.tag == 0x20 || f.tag == 0x21) && f.length == 0) query = true;
            // Firmware/protocol setters are intentionally ignored. This
            // decoder has a fixed wire descriptor and must not adopt the
            // scoring host's ImmersionRC identity.
        }
        if (f.cut) return false;
        if (query) {
            Writer out;
            const uint32_t revision = liveTimeMode_ ? 0x01020303 : 0x01020302;
            if (!out.add32(0x20, revision) || !out.add8(0x21, 1)) return false;
            sendFrame(kTypeDescriptor, out.bytes, out.size);
        }
        return true;
    }

    if (type == kTypeTime) {
        bool query = size == 0;
        bool set = false;
        uint64_t epochUs = 0;
        Fields f(payload, size);
        while (f.next()) {
            if (f.tag == 0x20) {
                if (f.length != 0 && f.length != 8) return false;
                query = true;
                continue;
            }
            if (f.tag != 2) continue;
            if (f.length == 0) { query = true; continue; }
            if (f.length != 8) return false;
            uint64_t incoming = get64(f.value);
            if (incoming >= kEpochMsMinimum && incoming <= kEpochMsMaximum) {
                epochUs = incoming * 1000;
            } else {
                if (incoming > kEpochUsMaximum) return false;
                epochUs = incoming;
            }
            set = true;
        }
        if (f.cut) return false;
        if (set) {
            timeSet_ = true;
            rtcAnchorMonoUs_ = nowUs;
            // A pass under way goes on: its time is kept on the monotonic
            // clock and mapped when it is reported.
            rtcAnchorEpochUs_ = epochUs;
        }
        if (query) {
            Writer out;
            const uint64_t timestamp = protocolTimeUs(nowUs);
            const uint64_t rtcTime = liveTimeMode_ ? timestamp / 1000 : timestamp;
            if (!out.add64(0x20, timestamp) || !out.add64(2, rtcTime)) return false;
            sendFrame(kTypeTime, out.bytes, out.size);
        }
        return true;
    }

    if (type == kTypePing) {
        Writer out;
        bool echo = false;
        Fields f(payload, size);
        while (f.next()) {
            if (f.tag != 0x20) continue;
            if (f.length != 4) return false;
            float number = getFloat(f.value);
            if (!isfinite(number)) return false;
            if (!out.add(0x20, f.value, 4)) return false;
            echo = true;
        }
        if (f.cut) return false;
        if (echo) sendFrame(kTypePing, out.bytes, out.size);
        return true;
    }

    if (type == kTypeStatus) {
        Fields f(payload, size);
        while (f.next()) {
            if (f.tag != 1) continue;
            if (f.length != 1 || f.value[0] < 1 || f.value[0] > kSeats) return false;
        }
        if (f.cut) return false;
        sendStatus();
        return true;
    }

    if (type == kTypePassing) {
        // A passing is device-originated. Host-side records are structurally
        // accepted but never reflected or used to mutate local state.
        Fields f(payload, size);
        while (f.next()) {}
        return !f.cut;
    }

    // Future record types are ignored after their common frame and CRC checks.
    return true;
}

bool Core::reportPass(uint8_t slot0Based, uint64_t peakMonoUs, uint16_t peak) {
    if (slot0Based >= kSeats) return false;
    Seat& seat = seats_[slot0Based];
    uint64_t minLapUs = (uint64_t)minimumLapMs_ * 1000;
    if (seat.hasLastPass &&
        (peakMonoUs < seat.lastPassMonoUs || peakMonoUs - seat.lastPassMonoUs < minLapUs))
        return false;
    seat.lastPassMonoUs = peakMonoUs;
    seat.hasLastPass = true;
    ++seat.passCount;
    ++sequence_;
    sendPassing(slot0Based, peakMonoUs, peak);
    if (onPass) onPass(slot0Based, peakMonoUs, peak);
    return true;
}

void Core::sample(uint8_t slot0Based, uint16_t rssi0to1023, uint64_t sampleUs) {
    if (slot0Based >= kSeats || rssi0to1023 > 1023) return;
    Seat& seat = seats_[slot0Based];
    if (!seat.enabled) return;

    // The seat's gain already acted on the radio (Port::gains): the reading
    // is only scaled to 12-bit wire units.
    uint16_t adjusted = (uint16_t)(rssi0to1023 * 4);
    seat.rssi = adjusted;

    bool stale = seat.sampled && (sampleUs < seat.sampleUs || sampleUs - seat.sampleUs > kFreshnessUs);
    if (stale) {
        seat.forgetReadings();
    }
    seat.sampled = true;
    seat.sampleUs = sampleUs;
    if (rssiStreaming_) {
        if (!seat.rssiSamples) seat.rssiMinimum = seat.rssiMaximum = adjusted;
        else {
            if (adjusted < seat.rssiMinimum) seat.rssiMinimum = adjusted;
            if (adjusted > seat.rssiMaximum) seat.rssiMaximum = adjusted;
        }
        seat.rssiSum += adjusted;
        ++seat.rssiSamples;
    }
    if (!finder_) return;
    // After a gap, and just after a change of seats, no pass is under way,
    // and a new one needs the signal low first: a reading here can arm the
    // finder but never start a pass.
    if (stale || sampleUs - seat.settleStartUs < kSettleUs) finder_->stop(slot0Based, false);
    PassFinder::Pass pass;
    if (finder_->sample(slot0Based, adjusted, sampleUs, seat.threshold, &pass))
        reportPass(slot0Based, pass.peakUs, pass.peak);
}

}  // namespace laprf
