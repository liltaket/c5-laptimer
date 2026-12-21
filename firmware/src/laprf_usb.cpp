#include "laprf_usb.h"

#include <math.h>
#include <string.h>

namespace laprf {
namespace {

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

uint16_t get16(const uint8_t* p) {
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

uint32_t get32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

uint64_t get64(const uint8_t* p) {
    uint64_t value = 0;
    for (unsigned i = 0; i < 8; ++i) value |= (uint64_t)p[i] << (8 * i);
    return value;
}

void put16(uint8_t* p, uint16_t value) {
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
}

void put32(uint8_t* p, uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) p[i] = (uint8_t)(value >> (8 * i));
}

void put64(uint8_t* p, uint64_t value) {
    for (unsigned i = 0; i < 8; ++i) p[i] = (uint8_t)(value >> (8 * i));
}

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
    return frequency >= 5180 && frequency <= 5917 ? frequency : 0;
}

bool resolveBandChannel(uint8_t band, uint8_t channel, uint16_t* frequency) {
    static const uint16_t bands[6][8] = {
        // FREBAL order: F, R, E, B, A, L.
        {5740, 5760, 5780, 5800, 5820, 5840, 5860, 5880},
        {5658, 5695, 5732, 5769, 5806, 5843, 5880, 5917},
        {5705, 5685, 5665, 5645, 5885, 5905, 5925, 5945},
        {5733, 5752, 5771, 5790, 5809, 5828, 5847, 5866},
        {5865, 5845, 5825, 5805, 5785, 5765, 5745, 5725},
        {5362, 5399, 5436, 5473, 5510, 5547, 5584, 5621},
    };
    if (band < 1 || band > 6 || channel < 1 || channel > 8) return false;
    *frequency = bands[band - 1][channel - 1];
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
        seats_[i].band = 2;
        seats_[i].channel = (uint8_t)(i + 1);
        seats_[i].frequency = (uint16_t)(5658 + i * 37);
        // Raceband's eighth channel is 5917; the increments are all 37 MHz.
        seats_[i].threshold = 3200.0f;
        seats_[i].gain = kNeutralGain;
    }
    if (clampFrequency(startupFrequency)) {
        for (unsigned i = 0; i < kSeats; ++i) seats_[i].enabled = false;
        seats_[0].enabled = true;
        seats_[0].frequency = startupFrequency;
        if (startupThreshold <= 4096) seats_[0].threshold = startupThreshold;
        if (startupFrequency == 5800) {
            seats_[0].band = 1;  // FREBAL F4
            seats_[0].channel = 4;
        } else {
            seats_[0].band = 0;  // explicit custom frequency metadata
            seats_[0].channel = 0;
        }
    }
    resetParser();
    raceState_ = 0;
    radioReady_ = radioReady;
    timeSet_ = false;
    rssiStreaming_ = false;
    liveTimeMode_ = liveTimeMode;
    sequence_ = 0;
    statusIntervalMs_ = 1000;
    rssiIntervalMs_ = 1000;
    minimumLapMs_ = 1000;
    lastByteUs_ = nowUs;
    for (auto& seat : seats_) seat.settleStartUs = nowUs;
    client_ = true;
    nextRssiUs_ = 0;
    rtcAnchorMonoUs_ = rtcAnchorEpochUs_ = 0;
    counters_ = Counters{};
    restoreConfiguration();
    exitDrop_ = kDefaultExitDrop;
    uint16_t drop;
    if (port_.loadExitDrop(&drop) && drop >= kMinExitDrop && drop <= kMaxExitDrop) exitDrop_ = drop;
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

bool Core::setExitDrop(uint16_t wire, bool persist) {
    if (wire < kMinExitDrop || wire > kMaxExitDrop) return false;
    exitDrop_ = wire;
    return !persist || port_.saveExitDrop(wire);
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
    info.rssi = s.rssi;
    info.passCount = s.passCount;
    return info;
}

void Core::injectFrame(const uint8_t* frame, size_t size, uint64_t nowUs) {
    // Park the port's parser state, parse the local frame from a clean
    // state, then restore: a half-received client frame continues unharmed.
    uint8_t savedInput[kMaxFrameSize];
    const size_t savedSize = inputSize_;
    memcpy(savedInput, input_, savedSize);
    const uint16_t savedExpected = expectedSize_;
    const bool savedEscape = escapePending_;
    const uint64_t savedLastByte = lastByteUs_;
    resetParser();
    for (size_t i = 0; i < size; ++i) feed(frame[i], nowUs);
    resetParser();
    memcpy(input_, savedInput, savedSize);
    inputSize_ = savedSize;
    expectedSize_ = savedExpected;
    escapePending_ = savedEscape;
    lastByteUs_ = savedLastByte;
}

void Core::resetParser() {
    inputSize_ = 0;
    expectedSize_ = 0;
    escapePending_ = false;
}

void Core::rejectPacket(bool timeout) {
    ++counters_.badPackets;
    if (timeout) ++counters_.timeouts;
    resetParser();
}

void Core::feed(uint8_t byte, uint64_t nowUs) {
    if (inputSize_ && nowUs - lastByteUs_ >= kFrameTimeoutUs) rejectPacket(true);
    lastByteUs_ = nowUs;

    if (!inputSize_) {
        if (byte == kStart) {
            input_[0] = kStart;
            inputSize_ = 1;
        }
        return;
    }

    if (escapePending_) {
        escapePending_ = false;
        if (byte == 0x9A || byte == 0x9B || byte == 0x9C ||
            (liveTimeMode_ && (byte == 0x51 || byte == 0x53))) {
            const uint8_t decoded = (uint8_t)(byte - 0x40);
            if (inputSize_ >= sizeof input_) {
                rejectPacket();
                return;
            }
            input_[inputSize_++] = decoded;
            if (inputSize_ == 3) {
                expectedSize_ = get16(input_ + 1);
                if (expectedSize_ < 8 || expectedSize_ > kMaxFrameSize) {
                    rejectPacket();
                    return;
                }
            }
            if (expectedSize_ && inputSize_ >= expectedSize_) rejectPacket();
            return;
        }
        rejectPacket();
        if (byte == kStart) {
            input_[0] = kStart;
            inputSize_ = 1;
        }
        return;
    }

    if (byte == kStart) {
        rejectPacket();
        input_[0] = kStart;
        inputSize_ = 1;
        lastByteUs_ = nowUs;
        return;
    }
    if (byte == kEscape) {
        escapePending_ = true;
        return;
    }
    if (byte == kEnd) {
        if (inputSize_ >= sizeof input_) {
            rejectPacket();
            return;
        }
        input_[inputSize_++] = byte;
        if (!expectedSize_ || inputSize_ != expectedSize_) {
            rejectPacket();
            return;
        }
        acceptFrame(nowUs);
        resetParser();
        return;
    }
    if (inputSize_ >= sizeof input_) {
        rejectPacket();
        return;
    }
    input_[inputSize_++] = byte;
    if (inputSize_ == 3) {
        expectedSize_ = get16(input_ + 1);
        if (expectedSize_ < 8 || expectedSize_ > kMaxFrameSize) {
            rejectPacket();
            return;
        }
    }
    if (expectedSize_ && inputSize_ >= expectedSize_) rejectPacket();
}

void Core::tick(uint64_t nowUs) {
    if (inputSize_ && nowUs - lastByteUs_ >= kFrameTimeoutUs) rejectPacket(true);
    for (auto& seat : seats_) {
        if (seat.sampled && nowUs >= seat.sampleUs && nowUs - seat.sampleUs > kFreshnessUs) {
            seat.crossing = false;
            seat.armed = false;
            seat.rssi = 0;
            seat.rssiSum = seat.rssiSamples = 0;
            seat.rssiMinimum = seat.rssiMaximum = 0;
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
                seat.rssiSum = seat.rssiSamples = 0;
                seat.rssiMinimum = seat.rssiMaximum = 0;
                continue;
            }
            if (!seat.sampled || nowUs < seat.sampleUs || nowUs - seat.sampleUs > kFreshnessUs) {
                seat.rssi = 0;
                seat.rssiSum = seat.rssiSamples = 0;
                seat.rssiMinimum = seat.rssiMaximum = 0;
            }
            sendRssi((uint8_t)i);
            seat.rssiSum = seat.rssiSamples = 0;
            seat.rssiMinimum = seat.rssiMaximum = 0;
        }
        nextRssiUs_ = deadlineAfter(nowUs, (uint64_t)rssiIntervalMs_ * 1000);
    }
}

void Core::acceptFrame(uint64_t nowUs) {
    ++counters_.rxFrames;
    uint16_t suppliedCrc = get16(input_ + 3);
    input_[3] = input_[4] = 0;
    uint16_t calculatedCrc = crc16Arc(input_, inputSize_);
    put16(input_ + 3, suppliedCrc);
    if (suppliedCrc != calculatedCrc) {
        ++counters_.badPackets;
        return;
    }
    uint16_t type = get16(input_ + 5);
    const uint8_t* payload = input_ + 7;
    size_t payloadSize = inputSize_ - 8;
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

    bool enabled[kSeats];
    uint8_t bands[kSeats];
    uint8_t channels[kSeats];
    uint16_t gains[kSeats];
    uint16_t frequencies[kSeats];
    float thresholds[kSeats];
    size_t offset = kStoredHeaderSize;
    for (unsigned i = 0; i < kSeats; ++i) {
        const uint8_t enabledValue = blob[offset++];
        const uint8_t band = blob[offset++];
        const uint8_t channel = blob[offset++];
        const uint16_t gain = get16(blob + offset); offset += 2;
        const uint16_t frequency = get16(blob + offset); offset += 2;
        const float threshold = getFloat(blob + offset); offset += 4;
        if (enabledValue > 1 || band > 6 || channel > 8 || gain > 89 ||
            !isfinite(threshold) || threshold < 0.0f || threshold > 4096.0f ||
            (enabledValue && !clampFrequency(frequency))) return false;
        enabled[i] = enabledValue != 0;
        bands[i] = band;
        channels[i] = channel;
        gains[i] = gain;
        frequencies[i] = frequency;
        thresholds[i] = threshold;
    }
    const uint16_t statusInterval = get16(blob + kStoredSettingsOffset);
    const uint32_t minimumLap = get32(blob + kStoredSettingsOffset + 2);
    if (statusInterval < 20 || statusInterval > 60000 || minimumLap == 0 ||
        minimumLap > kMaxMinimumLapMs) return false;

    // Apply only after every field, metadata value, and the checksum passed.
    for (unsigned i = 0; i < kSeats; ++i) {
        seats_[i].enabled = enabled[i];
        seats_[i].band = bands[i];
        seats_[i].channel = channels[i];
        seats_[i].gain = gains[i];
        seats_[i].frequency = frequencies[i];
        seats_[i].threshold = thresholds[i];
    }
    statusIntervalMs_ = statusInterval;
    minimumLapMs_ = minimumLap;
    return true;
}

bool Core::persistConfiguration(const Seat* seats, uint16_t statusIntervalMs,
                                uint32_t minimumLapMs) const {
    uint8_t blob[kStoredConfigurationSize] = {};
    blob[0] = 'L'; blob[1] = 'R'; blob[2] = 'F'; blob[3] = 'C';
    blob[4] = 1;
    blob[5] = (uint8_t)kSeats;
    size_t offset = kStoredHeaderSize;
    for (unsigned i = 0; i < kSeats; ++i) {
        blob[offset++] = seats[i].enabled ? 1 : 0;
        blob[offset++] = seats[i].band;
        blob[offset++] = seats[i].channel;
        put16(blob + offset, seats[i].gain); offset += 2;
        put16(blob + offset, seats[i].frequency); offset += 2;
        putFloat(blob + offset, seats[i].threshold); offset += 4;
    }
    put16(blob + kStoredSettingsOffset, statusIntervalMs);
    put32(blob + kStoredSettingsOffset + 2, minimumLapMs);
    put16(blob + kStoredCrcOffset, crc16Arc(blob, kStoredCrcOffset));
    return port_.saveConfiguration(blob, sizeof blob);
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
    for (size_t offset = 0; offset < size;) {
        if (size - offset < 2) break;
        const uint8_t tag = payload[offset++];
        const uint8_t length = payload[offset++];
        if (length > size - offset) break;
        const uint8_t* value = payload + offset;
        offset += length;
        if (tag == 1 && length == 1 && value[0] >= 1 && value[0] <= kSeats)
            selected[value[0] - 1] = true;
    }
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
        !out.add16(0x22, peak) ||
        !out.add16(0x23, 0)) return false;
    return sendFrame(kTypePassing, out.bytes, out.size);
}

bool Core::handlePacket(uint16_t type, const uint8_t* payload, size_t size, uint64_t nowUs) {
    if (type == kTypeRssi) {
        bool query = size == 0;
        bool setter = false;
        bool stagedEnabled = rssiStreaming_;
        uint32_t stagedInterval = rssiIntervalMs_;
        for (size_t offset = 0; offset < size;) {
            if (size - offset < 2) return false;
            uint8_t tag = payload[offset++];
            uint8_t length = payload[offset++];
            if (length > size - offset) return false;
            const uint8_t* value = payload + offset;
            offset += length;
            if (tag == 0x24) {
                if (length == 0) { query = true; continue; }
                if (length != 1 || value[0] > 1) return false;
                stagedEnabled = value[0] != 0;
                setter = true;
            } else if (tag == 0x25) {
                if (length == 0) { query = true; continue; }
                if (length != 4) return false;
                uint32_t interval = get32(value);
                if (interval == 0) return false;
                stagedInterval = interval < 20 ? 20 : interval;
                setter = true;
            }
        }
        if (setter) {
            rssiStreaming_ = stagedEnabled;
            rssiIntervalMs_ = stagedInterval;
            nextRssiUs_ = deadlineAfter(nowUs, (uint64_t)rssiIntervalMs_ * 1000);
            for (auto& seat : seats_) {
                seat.rssiSum = seat.rssiSamples = 0;
                seat.rssiMinimum = seat.rssiMaximum = 0;
            }
        }
        if (query || setter) {
            Writer out;
            if (!out.add8(0x24, rssiStreaming_ ? 1 : 0) ||
                !out.add32(0x25, rssiIntervalMs_)) return false;
            sendFrame(kTypeRssi, out.bytes, out.size);
            return true;
        }
        return true;
    }

    if (type == kTypeRfSetup) {
        Seat staged[kSeats];
        memcpy(staged, seats_, sizeof staged);
        bool requested[kSeats] = {};
        bool hasSelector = false;
        bool allRequested = false;
        bool setter = false;
        bool bandChanged[kSeats] = {};
        bool channelChanged[kSeats] = {};
        bool explicitFrequency[kSeats] = {};
        int selected = -1;

        for (size_t offset = 0; offset < size;) {
            if (size - offset < 2) return false;
            uint8_t tag = payload[offset++];
            uint8_t length = payload[offset++];
            if (length > size - offset) return false;
            const uint8_t* value = payload + offset;
            offset += length;
            if (tag == 1) {
                if (length == 0) { allRequested = true; selected = -1; continue; }
                if (length != 1 || value[0] < 1 || value[0] > kSeats) return false;
                selected = (int)value[0] - 1;
                requested[selected] = true;
                hasSelector = true;
                continue;
            }
            if (tag < 0x20 || tag > 0x25) continue;
            if (selected < 0) {
                if (length == 0) continue;  // a field-only query means all seats
                return false;
            }
            requested[selected] = true;
            if (length == 0) continue;
            setter = true;
            Seat& s = staged[selected];
            switch (tag) {
                case 0x20:
                    if (length != 2 || get16(value) > 1) return false;
                    s.enabled = get16(value) != 0;
                    break;
                case 0x21:
                    // Zero is unknown/custom metadata when an explicit
                    // frequency accompanies the combined slot configuration.
                    if (length != 2 || get16(value) > 8) return false;
                    s.channel = (uint8_t)get16(value);
                    channelChanged[selected] = true;
                    break;
                case 0x22:
                    if (length != 2 || get16(value) > 6) return false;
                    s.band = (uint8_t)get16(value);
                    bandChanged[selected] = true;
                    break;
                case 0x23: {
                    if (length != 4) return false;
                    float threshold = getFloat(value);
                    if (!isfinite(threshold) || threshold < 0.0f || threshold > 4096.0f) return false;
                    s.threshold = threshold;
                    break;
                }
                case 0x24:
                    if (length != 2 || get16(value) > 89) return false;
                    s.gain = get16(value);
                    break;
                case 0x25:
                    if (length != 2) return false;
                    s.frequency = get16(value);
                    explicitFrequency[selected] = true;
                    break;
                default: break;
            }
        }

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
            bool tuneChange = false;
            bool gainChange = false;
            for (unsigned i = 0; i < kSeats; ++i) {
                const Seat& old = seats_[i];
                const Seat& next = staged[i];
                if (old.enabled != next.enabled || old.band != next.band || old.channel != next.channel ||
                    old.gain != next.gain || old.frequency != next.frequency || old.threshold != next.threshold) {
                    // Only this seat: the others may be in the middle of a pass.
                    seats_[i].settleStartUs = nowUs;
                    seats_[i].crossing = false;
                    seats_[i].armed = true;
                }
                if (old.enabled != next.enabled || old.frequency != next.frequency) tuneChange = true;
                if (old.gain != next.gain) gainChange = true;
                seats_[i].enabled = next.enabled;
                seats_[i].band = next.band;
                seats_[i].channel = next.channel;
                seats_[i].gain = next.gain;
                seats_[i].frequency = next.frequency;
                seats_[i].threshold = next.threshold;
                if (!next.enabled) {
                    seats_[i].rssi = 0;
                    seats_[i].rssiSum = seats_[i].rssiSamples = 0;
                    seats_[i].rssiMinimum = seats_[i].rssiMaximum = 0;
                }
            }
            if (tuneChange) {
                uint16_t frequencies[kSeats];
                frequencyList(frequencies);
                port_.frequencies(frequencies);
            }
            if (gainChange) sendGains();
        }

        if (!size || (!hasSelector && !setter) || allRequested || hasSelector) {
            if (allRequested || (!hasSelector && !size) || (!hasSelector && !setter))
                for (unsigned i = 0; i < kSeats; ++i) requested[i] = true;
            for (unsigned i = 0; i < kSeats; ++i) {
                if (!requested[i]) continue;
                if (!sendRfSetupReadback((uint8_t)i)) return false;
            }
            return true;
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
        for (size_t offset = 0; offset < size;) {
            if (size - offset < 2) return false;
            uint8_t tag = payload[offset++];
            uint8_t length = payload[offset++];
            if (length > size - offset) return false;
            const uint8_t* value = payload + offset;
            offset += length;
            if (tag == 0x22) {
                if (length == 0) { queryInterval = true; continue; }
                if (length != 2) return false;
                uint16_t interval = get16(value);
                if (interval < 20 || interval > 60000) return false;
                stagedInterval = interval;
                intervalSet = true;
            } else if (tag == 0x25) {
                if (length != 1 || value[0] > 1) return false;
                if (value[0] == 1) saveRequested = true;
            } else if (tag == 0x26) {
                if (length == 0) { queryMinimumLap = true; continue; }
                if (length != 4) return false;
                uint32_t minimum = get32(value);
                if (minimum == 0) { queryMinimumLap = true; continue; }
                if (minimum > kMaxMinimumLapMs) return false;
                stagedMinimumLap = minimum;
                minimumLapSet = true;
            }
        }
        const uint16_t finalStatusInterval = intervalSet ? stagedInterval : statusIntervalMs_;
        const uint32_t finalMinimumLap = minimumLapSet ? stagedMinimumLap : minimumLapMs_;
        if (saveRequested &&
            !persistConfiguration(seats_, finalStatusInterval, finalMinimumLap)) return false;
        if (intervalSet) statusIntervalMs_ = stagedInterval;
        if (minimumLapSet) minimumLapMs_ = stagedMinimumLap;
        if (intervalSet) nextStatusUs_ = deadlineAfter(nowUs, (uint64_t)statusIntervalMs_ * 1000);
        if (queryInterval || queryMinimumLap) {
            Writer out;
            if ((queryInterval && !out.add16(0x22, statusIntervalMs_)) ||
                (queryMinimumLap && !out.add32(0x26, minimumLapMs_))) return false;
            sendFrame(kTypeSettings, out.bytes, out.size);
            return true;
        }
        return true;
    }

    if (type == kTypeState) {
        bool query = false;
        int requestedState = -1;
        for (size_t offset = 0; offset < size;) {
            if (size - offset < 2) return false;
            uint8_t tag = payload[offset++];
            uint8_t length = payload[offset++];
            if (length > size - offset) return false;
            const uint8_t* value = payload + offset;
            offset += length;
            if (tag != 0x20) continue;
            if (length == 0) { query = true; continue; }
            if (length != 1) return false;
            if (value[0] == 0xFE || value[0] == 0xFF) continue;
            if (value[0] > 2) return false;
            requestedState = value[0];
        }
        if (requestedState >= 0) setRaceState((uint8_t)requestedState);
        if (query) {
            Writer out;
            if (!out.add8(0x20, raceState_)) return false;
            sendFrame(kTypeState, out.bytes, out.size);
            return true;
        }
        return true;
    }

    if (type == kTypeDescriptor) {
        bool query = size == 0;
        for (size_t offset = 0; offset < size;) {
            if (size - offset < 2) return false;
            uint8_t tag = payload[offset++];
            uint8_t length = payload[offset++];
            if (length > size - offset) return false;
            offset += length;
            if ((tag == 0x20 || tag == 0x21) && length == 0) query = true;
            // Firmware/protocol setters are intentionally ignored. This
            // decoder has a fixed wire descriptor and must not adopt the
            // scoring host's ImmersionRC identity.
        }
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
        for (size_t offset = 0; offset < size;) {
            if (size - offset < 2) return false;
            uint8_t tag = payload[offset++];
            uint8_t length = payload[offset++];
            if (length > size - offset) return false;
            const uint8_t* value = payload + offset;
            offset += length;
            if (tag == 0x20) {
                if (length != 0 && length != 8) return false;
                query = true;
                continue;
            }
            if (tag != 2) continue;
            if (length == 0) { query = true; continue; }
            if (length != 8) return false;
            uint64_t incoming = get64(value);
            if (incoming >= kEpochMsMinimum && incoming <= kEpochMsMaximum) {
                epochUs = incoming * 1000;
            } else {
                if (incoming > kEpochUsMaximum) return false;
                epochUs = incoming;
            }
            set = true;
        }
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
            return true;
        }
        return true;
    }

    if (type == kTypePing) {
        Writer out;
        bool echo = false;
        for (size_t offset = 0; offset < size;) {
            if (size - offset < 2) return false;
            uint8_t tag = payload[offset++];
            uint8_t length = payload[offset++];
            if (length > size - offset) return false;
            const uint8_t* value = payload + offset;
            offset += length;
            if (tag != 0x20) continue;
            if (length != 4) return false;
            float number = getFloat(value);
            if (!isfinite(number)) return false;
            if (!out.add(0x20, value, 4)) return false;
            echo = true;
        }
        if (echo) sendFrame(kTypePing, out.bytes, out.size);
        return true;
    }

    if (type == kTypeStatus) {
        bool selectedAny = false;
        for (size_t offset = 0; offset < size;) {
            if (size - offset < 2) return false;
            uint8_t tag = payload[offset++];
            uint8_t length = payload[offset++];
            if (length > size - offset) return false;
            const uint8_t* value = payload + offset;
            offset += length;
            if (tag != 1) continue;
            if (length != 1 || value[0] < 1 || value[0] > kSeats) return false;
            selectedAny = true;
        }
        (void)selectedAny;
        sendStatus();
        return true;
    }

    if (type == kTypePassing) {
        // A passing is device-originated. Host-side records are structurally
        // accepted but never reflected or used to mutate local state.
        for (size_t offset = 0; offset < size;) {
            if (size - offset < 2) return false;
            uint8_t length = payload[offset + 1];
            offset += 2;
            if (length > size - offset) return false;
            offset += length;
        }
        return true;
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
        seat.rssiSum = seat.rssiSamples = 0;
        seat.rssiMinimum = seat.rssiMaximum = 0;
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
    float exitThreshold = seat.threshold - (float)exitDrop_;
    if (exitThreshold < 0.0f) exitThreshold = 0.0f;

    if (stale) {
        seat.crossing = false;
        seat.armed = adjusted <= exitThreshold;
    }
    if (sampleUs - seat.settleStartUs < kSettleUs) {
        seat.crossing = false;
        if (adjusted > exitThreshold) seat.armed = false;
        else seat.armed = true;
        return;
    }
    if (seat.crossing) {
        if (adjusted > seat.peak) {
            seat.peak = (uint16_t)adjusted;
            seat.crossingPeakFirstUs = seat.crossingPeakLastUs = sampleUs;
        } else if (adjusted == seat.peak) {
            seat.crossingPeakLastUs = sampleUs;
        }
        if (adjusted <= exitThreshold) {
            uint64_t peakMonoUs = seat.crossingPeakFirstUs +
                                  (seat.crossingPeakLastUs - seat.crossingPeakFirstUs) / 2;
            seat.crossing = false;
            seat.armed = true;
            reportPass(slot0Based, peakMonoUs, seat.peak);
            seat.peak = 0;
            return;
        }
        return;
    }

    if (adjusted <= exitThreshold) {
        seat.armed = true;
        return;
    }
    if (seat.armed && adjusted > seat.threshold) {
        seat.crossing = true;
        seat.armed = false;
        seat.peak = (uint16_t)adjusted;
        seat.crossingPeakFirstUs = seat.crossingPeakLastUs = sampleUs;
    } else if (adjusted > seat.threshold) {
        seat.armed = false;
    }
}

}  // namespace laprf
