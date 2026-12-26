#include "laprf_usb.h"
#include "threshold_finder.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include <algorithm>
#include <array>
#include <initializer_list>
#include <string>
#include <vector>

namespace {

int checks = 0;
int failures = 0;
#define CHECK(condition) do { \
    ++checks; \
    if (!(condition)) { \
        ++failures; \
        printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
    } \
} while (0)

constexpr uint16_t kRfSetup = 0xDA02;
constexpr uint16_t kRssi = 0xDA01;
constexpr uint16_t kState = 0xDA04;
constexpr uint16_t kSettings = 0xDA07;
constexpr uint16_t kDescriptor = 0xDA08;
constexpr uint16_t kPassing = 0xDA09;
constexpr uint16_t kStatus = 0xDA0A;
constexpr uint16_t kTime = 0xDA0C;
constexpr uint16_t kPing = 0xDA0D;

struct Port : laprf::Port {
    std::vector<std::vector<uint8_t>> writes;
    std::array<uint16_t, laprf::kSeats> slots{};
    unsigned frequencyCalls = 0;
    std::array<uint16_t, laprf::kSeats> gainList{};
    unsigned gainCalls = 0;
    bool failNextWrite = false;
    std::vector<uint8_t> storedConfiguration;
    unsigned loadConfigurationCalls = 0;
    unsigned saveConfigurationCalls = 0;
    unsigned configurationWrites = 0;
    bool failConfigurationLoad = false;
    bool failConfigurationSave = false;

    bool write(const uint8_t* data, size_t size) override {
        if (failNextWrite) {
            failNextWrite = false;
            return false;
        }
        writes.emplace_back(data, data + size);
        return true;
    }
    void frequencies(const uint16_t* mhz) override {
        for (unsigned i = 0; i < laprf::kSeats; ++i) slots[i] = mhz[i];
        ++frequencyCalls;
    }
    void gains(const uint16_t* gain) override {
        for (unsigned i = 0; i < laprf::kSeats; ++i) gainList[i] = gain[i];
        ++gainCalls;
    }
    bool loadConfiguration(uint8_t* data, size_t size) override {
        ++loadConfigurationCalls;
        if (failConfigurationLoad || storedConfiguration.size() != size) return false;
        memcpy(data, storedConfiguration.data(), size);
        return true;
    }
    bool saveConfiguration(const uint8_t* data, size_t size) override {
        ++saveConfigurationCalls;
        if (failConfigurationSave) return false;
        if (storedConfiguration.size() == size &&
            memcmp(storedConfiguration.data(), data, size) == 0) return true;
        storedConfiguration.assign(data, data + size);
        ++configurationWrites;
        return true;
    }
};

struct LegacyPort : laprf::Port {
    bool write(const uint8_t*, size_t) override { return true; }
    void frequencies(const uint16_t*) override {}
};

void put16(std::vector<uint8_t>& out, uint16_t value) {
    out.push_back((uint8_t)value);
    out.push_back((uint8_t)(value >> 8));
}

void put32(std::vector<uint8_t>& out, uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) out.push_back((uint8_t)(value >> (8 * i)));
}

void put64(std::vector<uint8_t>& out, uint64_t value) {
    for (unsigned i = 0; i < 8; ++i) out.push_back((uint8_t)(value >> (8 * i)));
}

void tlv(std::vector<uint8_t>& out, uint8_t tag, const std::vector<uint8_t>& value) {
    out.push_back(tag);
    out.push_back((uint8_t)value.size());
    out.insert(out.end(), value.begin(), value.end());
}

void tlv8(std::vector<uint8_t>& out, uint8_t tag, uint8_t value) {
    tlv(out, tag, std::vector<uint8_t>{value});
}

void tlv16(std::vector<uint8_t>& out, uint8_t tag, uint16_t value) {
    std::vector<uint8_t> v; put16(v, value); tlv(out, tag, v);
}

void tlv32(std::vector<uint8_t>& out, uint8_t tag, uint32_t value) {
    std::vector<uint8_t> v; put32(v, value); tlv(out, tag, v);
}

void tlv64(std::vector<uint8_t>& out, uint8_t tag, uint64_t value) {
    std::vector<uint8_t> v; put64(v, value); tlv(out, tag, v);
}

void tlvFloat(std::vector<uint8_t>& out, uint8_t tag, float value) {
    uint32_t bits = 0;
    static_assert(sizeof bits == sizeof value, "tests need binary32 floats");
    memcpy(&bits, &value, sizeof bits);
    std::vector<uint8_t> v; put32(v, bits); tlv(out, tag, v);
}

std::vector<uint8_t> frame(uint16_t type, const std::vector<uint8_t>& payload,
                           bool liveTimeEscaping = false) {
    std::vector<uint8_t> raw;
    raw.push_back(0x5A);
    put16(raw, (uint16_t)(payload.size() + 8));
    raw.push_back(0); raw.push_back(0);  // CRC is zero while calculating.
    put16(raw, type);
    raw.insert(raw.end(), payload.begin(), payload.end());
    raw.push_back(0x5B);
    uint16_t crc = laprf::crc16Arc(raw.data(), raw.size());
    raw[3] = (uint8_t)crc;
    raw[4] = (uint8_t)(crc >> 8);
    std::vector<uint8_t> wire{raw[0]};
    for (size_t i = 1; i + 1 < raw.size(); ++i) {
        uint8_t b = raw[i];
        if (b == 0x5A || b == 0x5B || b == 0x5C ||
            (liveTimeEscaping && (b == 0x11 || b == 0x13))) {
            wire.push_back(0x5C);
            wire.push_back((uint8_t)(b + 0x40));
        } else {
            wire.push_back(b);
        }
    }
    wire.push_back(raw.back());
    return wire;
}

void feed(laprf::Core& core, const std::vector<uint8_t>& wire, uint64_t nowUs,
          uint64_t spacingUs = 1) {
    for (uint8_t byte : wire) {
        core.feed(byte, nowUs);
        nowUs += spacingUs;
    }
}

void send(laprf::Core& core, uint16_t type, const std::vector<uint8_t>& payload,
          uint64_t nowUs, bool liveTimeEscaping = false) {
    feed(core, frame(type, payload, liveTimeEscaping), nowUs, 0);
}

struct Decoded {
    bool ok = false;
    uint16_t type = 0;
    size_t rawSize = 0;
    std::vector<uint8_t> payload;
};

Decoded decode(const std::vector<uint8_t>& wire, bool liveTimeEscaping = false) {
    Decoded result;
    if (wire.size() < 8 || wire.front() != 0x5A || wire.back() != 0x5B) return result;
    std::vector<uint8_t> raw{wire[0]};
    for (size_t i = 1; i + 1 < wire.size(); ++i) {
        uint8_t b = wire[i];
        if (b == 0x5C) {
            if (++i + 1 >= wire.size()) return result;
            uint8_t escaped = wire[i];
            if (escaped != 0x9A && escaped != 0x9B && escaped != 0x9C &&
                !(liveTimeEscaping && (escaped == 0x51 || escaped == 0x53))) return result;
            raw.push_back((uint8_t)(escaped - 0x40));
        } else {
            raw.push_back(b);
        }
    }
    raw.push_back(wire.back());
    if (raw.size() < 8 || raw[0] != 0x5A || raw.back() != 0x5B) return result;
    uint16_t length = (uint16_t)(raw[1] | ((uint16_t)raw[2] << 8));
    if (length != raw.size()) return result;
    uint16_t supplied = (uint16_t)(raw[3] | ((uint16_t)raw[4] << 8));
    raw[3] = raw[4] = 0;
    if (supplied != laprf::crc16Arc(raw.data(), raw.size())) return result;
    result.type = (uint16_t)(raw[5] | ((uint16_t)raw[6] << 8));
    result.rawSize = raw.size();
    result.payload.assign(raw.begin() + 7, raw.end() - 1);
    result.ok = true;
    return result;
}

struct Record {
    uint8_t tag;
    std::vector<uint8_t> value;
};

bool records(const std::vector<uint8_t>& payload, std::vector<Record>* out) {
    out->clear();
    for (size_t offset = 0; offset < payload.size();) {
        if (payload.size() - offset < 2) return false;
        Record record;
        record.tag = payload[offset++];
        uint8_t length = payload[offset++];
        if (length > payload.size() - offset) return false;
        record.value.assign(payload.begin() + offset, payload.begin() + offset + length);
        offset += length;
        out->push_back(record);
    }
    return true;
}

uint16_t value16(const std::vector<uint8_t>& value) {
    if (value.size() != 2) return 0xFFFF;
    return (uint16_t)(value[0] | ((uint16_t)value[1] << 8));
}

void resealConfiguration(std::vector<uint8_t>* blob) {
    if (blob->size() != laprf::kStoredConfigurationSize) return;
    const size_t crcOffset = blob->size() - 2;
    const uint16_t crc = laprf::crc16Arc(blob->data(), crcOffset);
    (*blob)[crcOffset] = (uint8_t)crc;
    (*blob)[crcOffset + 1] = (uint8_t)(crc >> 8);
}

void overwriteBlob32(std::vector<uint8_t>* blob, size_t offset, uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) (*blob)[offset + i] = (uint8_t)(value >> (8 * i));
}

uint32_t value32(const std::vector<uint8_t>& value) {
    if (value.size() != 4) return 0xFFFFFFFF;
    return (uint32_t)value[0] | ((uint32_t)value[1] << 8) |
           ((uint32_t)value[2] << 16) | ((uint32_t)value[3] << 24);
}

uint64_t value64(const std::vector<uint8_t>& value) {
    if (value.size() != 8) return UINT64_MAX;
    uint64_t result = 0;
    for (unsigned i = 0; i < 8; ++i) result |= (uint64_t)value[i] << (8 * i);
    return result;
}

float valueFloat(const std::vector<uint8_t>& value) {
    uint32_t bits = value32(value);
    float result;
    memcpy(&result, &bits, sizeof result);
    return result;
}

const Record* findRecord(const std::vector<Record>& recs, uint8_t tag) {
    for (const Record& record : recs) if (record.tag == tag) return &record;
    return nullptr;
}

void checkRfReadback(const Decoded& response, uint8_t slot, bool enabled,
                     uint16_t channel, uint16_t band, float threshold,
                     uint16_t gain, uint16_t frequency) {
    std::vector<Record> recs;
    const bool valid = response.ok && response.type == kRfSetup && records(response.payload, &recs);
    CHECK(valid);
    if (!valid) return;
    CHECK(recs.size() == 7);
    if (recs.size() != 7) return;
    CHECK(recs[0].tag == 1 && recs[0].value.size() == 1 && recs[0].value[0] == slot);
    CHECK(recs[1].tag == 0x20 && value16(recs[1].value) == (enabled ? 1 : 0));
    CHECK(recs[2].tag == 0x21 && value16(recs[2].value) == channel);
    CHECK(recs[3].tag == 0x22 && value16(recs[3].value) == band);
    CHECK(recs[4].tag == 0x23 && valueFloat(recs[4].value) == threshold);
    CHECK(recs[5].tag == 0x24 && value16(recs[5].value) == gain);
    CHECK(recs[6].tag == 0x25 && value16(recs[6].value) == frequency);
}

Decoded lastFrame(const Port& port, size_t indexFromEnd = 0, bool liveTimeEscaping = false) {
    if (port.writes.size() <= indexFromEnd) return Decoded{};
    return decode(port.writes[port.writes.size() - 1 - indexFromEnd], liveTimeEscaping);
}

unsigned countFrames(const Port& port, uint16_t type) {
    unsigned count = 0;
    for (const auto& bytes : port.writes) {
        Decoded decoded = decode(bytes);
        if (decoded.ok && decoded.type == type) ++count;
    }
    return count;
}

bool containsBytes(const std::vector<uint8_t>& haystack, std::initializer_list<uint8_t> needle) {
    if (needle.size() > haystack.size()) return false;
    for (size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
        size_t j = 0;
        for (uint8_t byte : needle) {
            if (haystack[i + j] != byte) break;
            ++j;
        }
        if (j == needle.size()) return true;
    }
    return false;
}

std::vector<uint8_t> stripWindowsXonXoff(const std::vector<uint8_t>& wire) {
    std::vector<uint8_t> stripped;
    for (uint8_t byte : wire) {
        if (byte != 0x11 && byte != 0x13) stripped.push_back(byte);
    }
    return stripped;
}

std::vector<uint8_t> queryRf(laprf::Core& core, Port& port, uint64_t nowUs = 1000,
                             bool liveTimeEscaping = false) {
    size_t before = port.writes.size();
    send(core, kRfSetup, {}, nowUs);
    CHECK(port.writes.size() == before + laprf::kSeats);
    Decoded first = lastFrame(port, laprf::kSeats - 1, liveTimeEscaping);
    return first.payload;
}

void statusShapeAndDescriptorTests() {
    Port port;
    TestCore core(port);
    core.begin(1000, false);
    core.tick(1000999);
    CHECK(port.writes.empty());
    core.tick(1001000);
    CHECK(port.writes.size() == 1);  // boot status does not wait for a host packet
    Decoded status = lastFrame(port);
    std::vector<Record> recs;
    CHECK(status.ok && status.type == kStatus && records(status.payload, &recs));
    CHECK(recs.size() == 20);
    CHECK(recs[0].tag == 0x21 && value16(recs[0].value) == 0);  // unmeasured input voltage
    CHECK(recs[1].tag == 0x23 && recs[1].value.size() == 1 && recs[1].value[0] == 0);
    CHECK(recs[2].tag == 0x24 && value32(recs[2].value) == 0);
    for (unsigned slot = 0; slot < 8; ++slot) {
        CHECK(recs[3 + slot * 2].tag == 1 && recs[3 + slot * 2].value[0] == slot + 1);
        CHECK(recs[4 + slot * 2].tag == 0x22 && valueFloat(recs[4 + slot * 2].value) == 0.0f);
    }
    CHECK(recs[19].tag == 0x03 && value16(recs[19].value) == 0);

    port.writes.clear();
    send(core, kDescriptor, {}, 1002000);
    Decoded descriptor = lastFrame(port);
    CHECK(descriptor.ok && descriptor.type == kDescriptor);
    CHECK(records(descriptor.payload, &recs) && recs.size() == 2);
    CHECK(recs[0].tag == 0x20 && value32(recs[0].value) == 0x01020302);
    CHECK(recs[1].tag == 0x21 && recs[1].value.size() == 1 && recs[1].value[0] == 1);

    // Descriptor setters cannot change the firmware's advertised identity.
    std::vector<uint8_t> setDescriptor;
    tlv32(setDescriptor, 0x20, 0xDEADBEEF);
    tlv8(setDescriptor, 0x21, 9);
    size_t writesBefore = port.writes.size();
    send(core, kDescriptor, setDescriptor, 1003000);
    CHECK(port.writes.size() == writesBefore);

    Port readyPort;
    TestCore readyCore(readyPort);
    readyCore.begin(0);
    readyCore.tick(1000000);
    CHECK(records(lastFrame(readyPort).payload, &recs));
    CHECK(recs[1].tag == 0x23 && recs[1].value[0] == 1);
}

void startupFrequencyTests() {
    Port port;
    TestCore core(port);
    core.begin(0, true, 5800, 2300);
    CHECK(port.frequencyCalls == 1);
    CHECK(port.slots[0] == 5800);
    for (unsigned i = 1; i < laprf::kSeats; ++i) CHECK(port.slots[i] == 0);
    std::vector<Record> recs;
    CHECK(records(queryRf(core, port), &recs) && recs.size() == 7);
    CHECK(recs[1].tag == 0x20 && value16(recs[1].value) == 1);
    CHECK(recs[2].tag == 0x21 && value16(recs[2].value) == 4);
    CHECK(recs[3].tag == 0x22 && value16(recs[3].value) == 1);
    CHECK(recs[4].tag == 0x23 && valueFloat(recs[4].value) == 2300.0f);
    CHECK(recs[6].tag == 0x25 && value16(recs[6].value) == 5800);
    Decoded secondSeat = lastFrame(port, laprf::kSeats - 2);
    CHECK(records(secondSeat.payload, &recs) && recs[1].tag == 0x20 && value16(recs[1].value) == 0);

    // Replay a representative far/near/far envelope in the range measured
    // with the owner's quad. No race START or host threshold write is needed.
    core.sample(0, 120, 110000);  // background 480, arms detection
    core.sample(0, 525, 120000);  // far 2100, below exit 2140
    core.sample(0, 650, 130000);  // near 2600, above entry 2300
    core.sample(0, 510, 140000);  // far 2040, completes the crossing
    CHECK(countFrames(port, kPassing) == 1);
    CHECK(records(lastFrame(port).payload, &recs));
    CHECK(value16(recs[4].value) == 2600);

    Port invalidPort;
    TestCore invalidCore(invalidPort);
    invalidCore.begin(0, true, 6000);  // unsupported seed falls back to defaults
    CHECK(invalidPort.slots[0] == 5658 && invalidPort.slots[7] == 5917);

    invalidCore.begin(0, true, 5800, 4097);  // invalid seed keeps safe default
    CHECK(records(queryRf(invalidCore, invalidPort), &recs));
    CHECK(valueFloat(recs[4].value) == 3200.0f);
}

void configurePersistentSeat(laprf::Core& core, uint8_t slot, uint8_t band,
                             uint8_t channel, uint16_t gain, float threshold,
                             uint16_t frequency, uint64_t nowUs) {
    std::vector<uint8_t> config;
    tlv8(config, 1, slot);
    tlv16(config, 0x20, 1);
    tlv16(config, 0x21, channel);
    tlv16(config, 0x22, band);
    tlvFloat(config, 0x23, threshold);
    tlv16(config, 0x24, gain);
    tlv16(config, 0x25, frequency);
    send(core, kRfSetup, config, nowUs);
}

void makeStoredConfiguration(Port& port) {
    TestCore core(port);
    core.begin(0, true, 5800, 3200);
    configurePersistentSeat(core, 1, 1, 4, 60, 2100.5f, 5800, 1000);
    configurePersistentSeat(core, 2, 2, 2, 41, 1800.0f, 5695, 2000);
    configurePersistentSeat(core, 3, 1, 4, 72, 2400.0f, 5800, 3000);
    std::vector<uint8_t> settings;
    tlv8(settings, 0x25, 1);
    tlv16(settings, 0x22, 250);
    tlv32(settings, 0x26, 321);
    send(core, kSettings, settings, 4000);
}

void persistentConfigurationRoundTripTests() {
    Port port;
    TestCore original(port);
    original.setDecoderId(0xA1B2C3D4);
    original.begin(0, true, 5800, 3200);
    configurePersistentSeat(original, 1, 1, 4, 60, 2100.5f, 5800, 1000);
    configurePersistentSeat(original, 2, 2, 2, 41, 1800.0f, 5695, 2000);
    configurePersistentSeat(original, 3, 1, 4, 72, 2400.0f, 5800, 3000);

    const uint64_t epochUs = 1700000000000000ULL;
    std::vector<uint8_t> setTime;
    tlv64(setTime, 0x02, epochUs);
    send(original, kTime, setTime, 10000);
    original.sample(0, 100, 120000);
    original.sample(0, 600, 130000);
    original.sample(0, 700, 140000);
    original.sample(0, 100, 150000);
    CHECK(countFrames(port, kPassing) == 1);
    original.sample(0, 600, 160000);  // save while a second crossing is active

    std::vector<uint8_t> settings;
    tlv8(settings, 0x25, 1);  // save before the other fields in the same packet
    tlv16(settings, 0x22, 250);
    tlv32(settings, 0x26, 321);
    const size_t writesBeforeSave = port.writes.size();
    send(original, kSettings, settings, 170000);
    CHECK(port.writes.size() == writesBeforeSave);  // Save is silent.
    CHECK(port.saveConfigurationCalls == 1 && port.configurationWrites == 1);
    CHECK(port.storedConfiguration.size() == laprf::kStoredConfigurationSize);

    send(original, kSettings, settings, 180000);
    CHECK(port.saveConfigurationCalls == 2 && port.configurationWrites == 1);

    // These valid changes are intentionally not followed by Save.
    configurePersistentSeat(original, 2, 2, 2, 41, 1800.0f, 5700, 190000);
    std::vector<uint8_t> unsavedSettings;
    tlv16(unsavedSettings, 0x22, 500);
    tlv32(unsavedSettings, 0x26, 999);
    send(original, kSettings, unsavedSettings, 200000);

    const unsigned frequencyCallsBeforeRestart = port.frequencyCalls;
    TestCore restored(port);
    restored.setDecoderId(0xA1B2C3D4);
    restored.begin(8000000, true, 5800, 3200);
    CHECK(port.loadConfigurationCalls == 2);
    CHECK(port.frequencyCalls == frequencyCallsBeforeRestart + 1);
    CHECK(port.slots[0] == 5800 && port.slots[1] == 5695 && port.slots[2] == 5800);
    for (unsigned i = 3; i < laprf::kSeats; ++i) CHECK(port.slots[i] == 0);

    queryRf(restored, port, 8000500);
    std::vector<Record> recs;
    for (unsigned i = 0; i < laprf::kSeats; ++i) {
        Decoded response = lastFrame(port, laprf::kSeats - 1 - i);
        CHECK(response.ok && response.type == kRfSetup && records(response.payload, &recs));
        if (recs.size() != 7) continue;
        CHECK(recs[0].value[0] == i + 1);
        CHECK(value16(recs[1].value) == (i < 3 ? 1 : 0));
        if (i == 0) {
            CHECK(value16(recs[2].value) == 4 && value16(recs[3].value) == 1);
            CHECK(valueFloat(recs[4].value) == 2100.5f && value16(recs[5].value) == 60);
            CHECK(value16(recs[6].value) == 5800);
        } else if (i == 1) {
            CHECK(value16(recs[2].value) == 2 && value16(recs[3].value) == 2);
            CHECK(valueFloat(recs[4].value) == 1800.0f && value16(recs[5].value) == 41);
            CHECK(value16(recs[6].value) == 5695);
        } else if (i == 2) {
            CHECK(value16(recs[2].value) == 4 && value16(recs[3].value) == 1);
            CHECK(valueFloat(recs[4].value) == 2400.0f && value16(recs[5].value) == 72);
            CHECK(value16(recs[6].value) == 5800);  // duplicate frequency remains a separate seat
        }
    }

    send(restored, kSettings, {}, 8001000);
    CHECK(records(lastFrame(port).payload, &recs) && recs.size() == 2);
    CHECK(recs[0].tag == 0x22 && value16(recs[0].value) == 250);
    CHECK(recs[1].tag == 0x26 && value32(recs[1].value) == 321);

    std::vector<uint8_t> timeQuery;
    tlv(timeQuery, 0x02, {});
    send(restored, kTime, timeQuery, 8002000);
    CHECK(records(lastFrame(port).payload, &recs) && recs.size() == 2);
    CHECK(value64(recs[0].value) == 8002000 && value64(recs[1].value) == 8002000);

    const unsigned passingBeforeNewCore = countFrames(port, kPassing);
    restored.sample(0, 100, 8101000);  // the in-flight crossing was not restored
    CHECK(countFrames(port, kPassing) == passingBeforeNewCore);
    restored.sample(0, 100, 8110000);
    restored.sample(0, 600, 8120000);
    restored.sample(0, 700, 8130000);
    restored.sample(0, 100, 8140000);
    CHECK(countFrames(port, kPassing) == passingBeforeNewCore + 1);
    CHECK(records(lastFrame(port).payload, &recs) && recs.size() == 6);
    CHECK(value64(recs[1].value) == 8130000);
    CHECK(value32(recs[3].value) == 1);  // pass sequence/count restarted
}

// Every seat starts at the same threshold; stored ones stay as they are, also
// at what was the default once.
void startThresholdTests() {
    Port port;
    TestCore core(port);
    core.begin(0, true, 5800, 2300);
    for (unsigned i = 0; i < laprf::kSeats; ++i) {
        CHECK(core.seatInfo(i).threshold == 2300.0f);
        CHECK(core.seatInfo(i).enabled == (i == 0));
    }
    configurePersistentSeat(core, 2, 2, 2, 59, 3200.0f, 5695, 1000);
    std::vector<uint8_t> save;
    tlv8(save, 0x25, 1);
    send(core, kSettings, save, 2000);
    CHECK(port.configurationWrites == 1);
    TestCore restored(port);
    restored.begin(0, true, 5800, 2000);
    for (unsigned i = 0; i < laprf::kSeats; ++i) CHECK(restored.seatInfo(i).threshold == (i == 1 ? 3200.0f : 2300.0f));
}

void allSeatsDisabledPersistenceTests() {
    Port port;
    TestCore core(port);
    core.begin(0, true, 5800, 3200);
    for (uint8_t slot = 1; slot <= laprf::kSeats; ++slot) {
        std::vector<uint8_t> disable;
        tlv8(disable, 1, slot);
        tlv16(disable, 0x20, 0);
        send(core, kRfSetup, disable, 1000 + slot);
    }
    for (uint16_t frequency : port.slots) CHECK(frequency == 0);
    std::vector<uint8_t> save;
    tlv8(save, 0x25, 1);
    send(core, kSettings, save, 2000);
    CHECK(port.configurationWrites == 1);

    TestCore restored(port);
    restored.begin(0, true, 5800, 3200);
    for (uint16_t frequency : port.slots) CHECK(frequency == 0);
    queryRf(restored, port, 3000);
    std::vector<Record> recs;
    for (unsigned i = 0; i < laprf::kSeats; ++i) {
        Decoded response = lastFrame(port, laprf::kSeats - 1 - i);
        CHECK(records(response.payload, &recs) && recs.size() == 7);
        if (recs.size() == 7) CHECK(value16(recs[1].value) == 0);
    }
}

void invalidStoredConfigurationFallbackTests() {
    Port seedPort;
    makeStoredConfiguration(seedPort);
    CHECK(seedPort.storedConfiguration.size() == laprf::kStoredConfigurationSize);
    const std::vector<uint8_t> valid = seedPort.storedConfiguration;
    std::vector<std::vector<uint8_t>> invalid;

    std::vector<uint8_t> badCrc = valid;
    badCrc[20] ^= 0x40;
    invalid.push_back(badCrc);
    std::vector<uint8_t> truncated = valid;
    truncated.pop_back();
    invalid.push_back(truncated);

    std::vector<uint8_t> badVersion = valid;
    badVersion[4] = 2;
    resealConfiguration(&badVersion);
    invalid.push_back(badVersion);
    std::vector<uint8_t> badEnabled = valid;
    badEnabled[6] = 2;
    resealConfiguration(&badEnabled);
    invalid.push_back(badEnabled);
    std::vector<uint8_t> badBand = valid;
    badBand[7] = 7;
    resealConfiguration(&badBand);
    invalid.push_back(badBand);
    std::vector<uint8_t> badChannel = valid;
    badChannel[8] = 9;
    resealConfiguration(&badChannel);
    invalid.push_back(badChannel);
    std::vector<uint8_t> badGain = valid;
    badGain[9] = 90;
    badGain[10] = 0;
    resealConfiguration(&badGain);
    invalid.push_back(badGain);
    std::vector<uint8_t> badFrequency = valid;
    const size_t seat2FrequencyOffset = 6 + 11 + 5;
    badFrequency[seat2FrequencyOffset] = (uint8_t)5925;
    badFrequency[seat2FrequencyOffset + 1] = (uint8_t)(5925 >> 8);
    resealConfiguration(&badFrequency);
    invalid.push_back(badFrequency);
    std::vector<uint8_t> badThreshold = valid;
    const size_t seat1ThresholdOffset = 6 + 7;
    badThreshold[seat1ThresholdOffset] = 0;
    badThreshold[seat1ThresholdOffset + 1] = 0;
    badThreshold[seat1ThresholdOffset + 2] = 0xC0;
    badThreshold[seat1ThresholdOffset + 3] = 0x7F;
    resealConfiguration(&badThreshold);
    invalid.push_back(badThreshold);
    std::vector<uint8_t> highThreshold = valid;
    uint32_t highThresholdBits = 0;
    const float highThresholdValue = 4097.0f;
    memcpy(&highThresholdBits, &highThresholdValue, sizeof highThresholdBits);
    overwriteBlob32(&highThreshold, seat1ThresholdOffset, highThresholdBits);
    resealConfiguration(&highThreshold);
    invalid.push_back(highThreshold);
    std::vector<uint8_t> badStatusInterval = valid;
    badStatusInterval[94] = 19;
    badStatusInterval[95] = 0;
    resealConfiguration(&badStatusInterval);
    invalid.push_back(badStatusInterval);
    std::vector<uint8_t> highStatusInterval = valid;
    highStatusInterval[94] = (uint8_t)60001;
    highStatusInterval[95] = (uint8_t)(60001 >> 8);
    resealConfiguration(&highStatusInterval);
    invalid.push_back(highStatusInterval);
    std::vector<uint8_t> badMinimumLap = valid;
    memset(badMinimumLap.data() + 96, 0, 4);
    resealConfiguration(&badMinimumLap);
    invalid.push_back(badMinimumLap);
    std::vector<uint8_t> highMinimumLap = valid;
    overwriteBlob32(&highMinimumLap, 96, 24U * 60U * 60U * 1000U + 1U);
    resealConfiguration(&highMinimumLap);
    invalid.push_back(highMinimumLap);

    for (const std::vector<uint8_t>& blob : invalid) {
        Port port;
        port.storedConfiguration = blob;
        TestCore core(port);
        core.begin(0, true, 5800, 3200);
        CHECK(port.frequencyCalls == 1);  // no partially applied/tuned stored state
        CHECK(port.loadConfigurationCalls == 1);
        CHECK(port.slots[0] == 5800);
        for (unsigned i = 1; i < laprf::kSeats; ++i) CHECK(port.slots[i] == 0);
        send(core, kSettings, {}, 1000);
        std::vector<Record> recs;
        CHECK(records(lastFrame(port).payload, &recs) && recs.size() == 2);
        CHECK(value16(recs[0].value) == 1000 && value32(recs[1].value) == 1000);
    }
}

std::vector<uint8_t> badCrcFrame(uint16_t type, const std::vector<uint8_t>& payload) {
    std::vector<uint8_t> raw{0x5A};
    put16(raw, (uint16_t)(payload.size() + 8));
    raw.push_back(0); raw.push_back(0);
    put16(raw, type);
    raw.insert(raw.end(), payload.begin(), payload.end());
    raw.push_back(0x5B);
    const uint16_t badCrc = (uint16_t)(laprf::crc16Arc(raw.data(), raw.size()) ^ 1);
    raw[3] = (uint8_t)badCrc;
    raw[4] = (uint8_t)(badCrc >> 8);
    std::vector<uint8_t> wire{raw[0]};
    for (size_t i = 1; i + 1 < raw.size(); ++i) {
        const uint8_t value = raw[i];
        if (value == 0x5A || value == 0x5B || value == 0x5C) {
            wire.push_back(0x5C);
            wire.push_back((uint8_t)(value + 0x40));
        } else {
            wire.push_back(value);
        }
    }
    wire.push_back(raw.back());
    return wire;
}

void saveValidationAndFailureTests() {
    Port failedPort;
    failedPort.failConfigurationSave = true;
    TestCore failedCore(failedPort);
    failedCore.begin(0);
    std::vector<uint8_t> saveWithSettings;
    tlv8(saveWithSettings, 0x25, 1);
    tlv16(saveWithSettings, 0x22, 20);
    tlv32(saveWithSettings, 0x26, 50);
    const unsigned badBefore = failedCore.counters().badPackets;
    const unsigned validBefore = failedCore.counters().validPackets;
    const size_t writesBefore = failedPort.writes.size();
    send(failedCore, kSettings, saveWithSettings, 1000);
    CHECK(failedCore.counters().badPackets == badBefore + 1);
    CHECK(failedCore.counters().validPackets == validBefore);
    CHECK(failedPort.saveConfigurationCalls == 1 && failedPort.storedConfiguration.empty());
    CHECK(failedPort.writes.size() == writesBefore);
    send(failedCore, kSettings, {}, 2000);
    std::vector<Record> recs;
    CHECK(records(lastFrame(failedPort).payload, &recs) && recs.size() == 2);
    CHECK(value16(recs[0].value) == 1000 && value32(recs[1].value) == 1000);

    Port port;
    TestCore core(port);
    core.begin(0);
    std::vector<uint8_t> saveZero;
    tlv8(saveZero, 0x25, 0);
    send(core, kSettings, saveZero, 1000);
    CHECK(port.saveConfigurationCalls == 0 && port.storedConfiguration.empty());

    std::vector<uint8_t> saveInvalid;
    tlv8(saveInvalid, 0x25, 2);
    unsigned invalidBadBefore = core.counters().badPackets;
    send(core, kSettings, saveInvalid, 2000);
    CHECK(core.counters().badPackets == invalidBadBefore + 1);
    CHECK(port.saveConfigurationCalls == 0);

    std::vector<uint8_t> malformedAfterSave;
    tlv8(malformedAfterSave, 0x25, 1);
    tlv16(malformedAfterSave, 0x22, 20);
    tlv(malformedAfterSave, 0x22, {20});  // invalid width follows Save
    invalidBadBefore = core.counters().badPackets;
    send(core, kSettings, malformedAfterSave, 3000);
    CHECK(core.counters().badPackets == invalidBadBefore + 1);
    CHECK(port.saveConfigurationCalls == 0 && port.storedConfiguration.empty());

    std::vector<uint8_t> saveOnly;
    tlv8(saveOnly, 0x25, 1);
    const std::vector<uint8_t> badCrc = badCrcFrame(kSettings, saveOnly);
    feed(core, badCrc, 4000, 0);
    CHECK(core.counters().badPackets == invalidBadBefore + 2);
    CHECK(port.saveConfigurationCalls == 0 && port.storedConfiguration.empty());

    LegacyPort legacyPort;  // storage callbacks use their backward-compatible defaults
    TestCore legacyCore(legacyPort);
    legacyCore.begin(0);
    const unsigned legacyBadBefore = legacyCore.counters().badPackets;
    send(legacyCore, kSettings, saveOnly, 5000);
    CHECK(legacyCore.counters().badPackets == legacyBadBefore + 1);
    CHECK(legacyCore.counters().validPackets == 0);  // no false success without storage
}

void decoderIdFromMacTests() {
    const uint8_t firstTagLikeId[6] = {0x38, 0x44, 0x00, 0x05, 0x00, 0x01};
    const uint8_t secondTagLikeId[6] = {0x38, 0x44, 0x00, 0x00, 0x08, 0x02};
    const uint8_t thirdTagLikeId[6] = {0x38, 0x44, 0x00, 0x01, 0xAB, 0x00};
    const uint8_t boardMac[6] = {0x38, 0x44, 0xBE, 0x0E, 0x24, 0xD8};
    CHECK(laprf::decoderIdFromMac(firstTagLikeId) == 0x00850081U);
    CHECK(laprf::decoderIdFromMac(secondTagLikeId) == 0x00800882U);
    CHECK(laprf::decoderIdFromMac(thirdTagLikeId) == 0x0081AB80U);
    CHECK(laprf::decoderIdFromMac(boardMac) == 0xBE8E24D8U);
}

void receiveGainTests() {
    // One LapRF step is one receive gain index; neutral is the base index.
    CHECK(laprf::receiveGain(laprf::kNeutralGain, 30, 89) == 30);
    CHECK(laprf::receiveGain(laprf::kNeutralGain + 5, 30, 89) == 35);
    CHECK(laprf::receiveGain(laprf::kNeutralGain - 30, 30, 89) == 0);
    CHECK(laprf::receiveGain(0, 30, 89) == 0);           // clamped low
    CHECK(laprf::receiveGain(89, 30, 50) == 50);         // clamped to the radio's maximum
    CHECK(laprf::receiveGain(65535, 30, 89) == 89);
}

void rejectedRfSetupReadbackTests() {
    // Generic mode uses the same readback shape after a CRC-valid rejection.
    Port genericPort;
    TestCore genericCore(genericPort);
    genericCore.begin(0);
    std::vector<uint8_t> genericInvalid;
    tlv8(genericInvalid, 1, 3);
    tlv16(genericInvalid, 0x24, 90);
    const size_t genericWritesBefore = genericPort.writes.size();
    const unsigned genericBadBefore = genericCore.counters().badPackets;
    const unsigned genericValidBefore = genericCore.counters().validPackets;
    const unsigned genericFrequencyCalls = genericPort.frequencyCalls;
    const auto genericSlots = genericPort.slots;
    send(genericCore, kRfSetup, genericInvalid, 1000);
    CHECK(genericCore.counters().badPackets == genericBadBefore + 1);
    CHECK(genericCore.counters().validPackets == genericValidBefore);
    CHECK(genericPort.writes.size() == genericWritesBefore + 1);
    CHECK(genericPort.frequencyCalls == genericFrequencyCalls && genericPort.slots == genericSlots);
    checkRfReadback(lastFrame(genericPort), 3, true, 3, 2, 3200.0f, 59, 5732);

    Port port;
    TestCore core(port);
    core.begin(0, true, 5800, 2300, true);
    const unsigned frequencyCalls = port.frequencyCalls;
    const auto startupSlots = port.slots;

    // E7 is band 3/channel 7 (5925 MHz), above the supported RF range. The
    // staged setter is rejected, and LiveTime gets the unchanged F4 readback.
    std::vector<uint8_t> unsupportedE7;
    tlv8(unsupportedE7, 1, 1);
    tlv16(unsupportedE7, 0x22, 3);
    tlv16(unsupportedE7, 0x21, 7);
    size_t writesBefore = port.writes.size();
    unsigned badBefore = core.counters().badPackets;
    unsigned validBefore = core.counters().validPackets;
    send(core, kRfSetup, unsupportedE7, 2000, true);
    CHECK(core.counters().badPackets == badBefore + 1);
    CHECK(core.counters().validPackets == validBefore);
    CHECK(port.writes.size() == writesBefore + 1);
    CHECK(port.frequencyCalls == frequencyCalls && port.slots == startupSlots);
    checkRfReadback(lastFrame(port, 0, true), 1, true, 4, 1, 2300.0f, 59, 5800);

    // LiveTime also sends the explicit MHz value and the other pilot fields.
    std::vector<uint8_t> explicitE7;
    tlv8(explicitE7, 1, 1);
    tlv16(explicitE7, 0x20, 1);
    tlv16(explicitE7, 0x21, 7);
    tlv16(explicitE7, 0x22, 3);
    tlvFloat(explicitE7, 0x23, 2300.0f);
    tlv16(explicitE7, 0x24, 59);
    tlv16(explicitE7, 0x25, 5925);
    writesBefore = port.writes.size();
    badBefore = core.counters().badPackets;
    send(core, kRfSetup, explicitE7, 2001, true);
    CHECK(core.counters().badPackets == badBefore + 1);
    CHECK(port.writes.size() == writesBefore + 1);
    CHECK(port.frequencyCalls == frequencyCalls && port.slots == startupSlots);
    checkRfReadback(lastFrame(port, 0, true), 1, true, 4, 1, 2300.0f, 59, 5800);

    // A bad gain also rejects and returns the same current config.
    std::vector<uint8_t> invalidGain;
    tlv8(invalidGain, 1, 1);
    tlv16(invalidGain, 0x24, 90);
    writesBefore = port.writes.size();
    badBefore = core.counters().badPackets;
    send(core, kRfSetup, invalidGain, 3000, true);
    CHECK(core.counters().badPackets == badBefore + 1);
    CHECK(port.writes.size() == writesBefore + 1);
    CHECK(port.frequencyCalls == frequencyCalls && port.slots == startupSlots);
    checkRfReadback(lastFrame(port, 0, true), 1, true, 4, 1, 2300.0f, 59, 5800);

    // The first invalid field precedes the later seat selector. The rejected
    // multi-seat command stays atomic while both valid selectors are found.
    std::vector<uint8_t> invalidMulti;
    tlv8(invalidMulti, 1, 1);
    tlvFloat(invalidMulti, 0x23, 2100.0f);
    tlv16(invalidMulti, 0x24, 90);
    tlv8(invalidMulti, 1, 2);
    tlvFloat(invalidMulti, 0x23, 1800.0f);
    writesBefore = port.writes.size();
    badBefore = core.counters().badPackets;
    send(core, kRfSetup, invalidMulti, 4000, true);
    CHECK(core.counters().badPackets == badBefore + 1);
    CHECK(port.writes.size() == writesBefore + 2);
    CHECK(port.frequencyCalls == frequencyCalls && port.slots == startupSlots);
    checkRfReadback(lastFrame(port, 1, true), 1, true, 4, 1, 2300.0f, 59, 5800);
    checkRfReadback(lastFrame(port, 0, true), 2, false, 2, 2, 2300.0f, 59, 5695);

    // A valid selector cannot provoke a reply before CRC validation succeeds.
    std::vector<uint8_t> crcPayload;
    tlv8(crcPayload, 1, 1);
    tlv16(crcPayload, 0x24, 59);
    std::vector<uint8_t> crcBad = frame(kRfSetup, crcPayload, true);
    crcBad[crcBad.size() - 2] ^= 0x01;  // Corrupt the final payload byte, not framing.
    writesBefore = port.writes.size();
    badBefore = core.counters().badPackets;
    feed(core, crcBad, 5000, 0);
    CHECK(core.counters().badPackets == badBefore + 1);
    CHECK(port.writes.size() == writesBefore);

    // An invalid selector alone is not identifiable as a seat to read back.
    std::vector<uint8_t> invalidSelector;
    tlv8(invalidSelector, 1, 9);
    tlv16(invalidSelector, 0x24, 90);
    writesBefore = port.writes.size();
    badBefore = core.counters().badPackets;
    send(core, kRfSetup, invalidSelector, 6000, true);
    CHECK(core.counters().badPackets == badBefore + 1);
    CHECK(port.writes.size() == writesBefore);

    // Stop selector scanning when a TLV length overruns the payload. Bytes
    // inside that invalid value must not be mistaken for a second selector.
    const std::vector<uint8_t> overflowingTlv{1, 1, 1, 0x24, 0x06, 1, 1, 2};
    writesBefore = port.writes.size();
    badBefore = core.counters().badPackets;
    send(core, kRfSetup, overflowingTlv, 7000, true);
    CHECK(core.counters().badPackets == badBefore + 1);
    CHECK(port.writes.size() == writesBefore + 1);
    CHECK(port.frequencyCalls == frequencyCalls && port.slots == startupSlots);
    checkRfReadback(lastFrame(port, 0, true), 1, true, 4, 1, 2300.0f, 59, 5800);
}

void crcAndFramingTests() {
    const uint8_t check[] = {'1','2','3','4','5','6','7','8','9'};
    CHECK(laprf::crc16Arc(check, sizeof check) == 0xBB3D);

    Port port;
    TestCore core(port);
    core.begin(0);
    CHECK(port.frequencyCalls == 1);
    CHECK(port.slots[0] == 5658 && port.slots[7] == 5917);

    // Hard-coded protocol frame, CRC independently checked above. It carries
    // f32 bits 0x3f00005a, requiring the protocol's +0x40 escape (5c 9a).
    const uint8_t escapedPing[] = {
        0x5A,0x0E,0x00,0xB1,0x27,0x0D,0xDA,0x20,0x04,0x5C,0x9A,0x00,0x00,0x3F,0x5B
    };
    for (size_t i = 0; i < sizeof escapedPing; ++i) core.feed(escapedPing[i], 2000000 + i);
    CHECK(port.writes.size() == 1);
    Decoded echo = lastFrame(port);
    CHECK(echo.ok && echo.type == kPing);
    std::vector<Record> recs;
    CHECK(records(echo.payload, &recs) && recs.size() == 1);
    CHECK(recs[0].tag == 0x20 && recs[0].value == std::vector<uint8_t>({0x5A,0,0,0x3F}));
    CHECK(containsBytes(port.writes.back(), {0x5C,0x9A}));

    // An invalid CRC is rejected without a reply; a following fragmented frame
    // is accepted and proves the parser resynchronized.
    size_t writesBefore = port.writes.size();
    std::vector<uint8_t> bad(escapedPing, escapedPing + sizeof escapedPing);
    bad[5] ^= 1;
    feed(core, bad, 2100000);
    CHECK(port.writes.size() == writesBefore);
    std::vector<uint8_t> good = frame(kPing, std::vector<uint8_t>{0x20,4,0,0,0x80,0x3F});
    feed(core, good, 2200000, 20);
    CHECK(port.writes.size() == writesBefore + 1);
    CHECK(core.counters().badPackets == 1);

    // Bad escape, length overflow and inter-byte timeout each drop one frame.
    feed(core, {0x5A,8,0,0,0,0x0D,0xDA,0x5C,0x00}, 2300000);
    feed(core, {0x5A,1,2}, 2300100);  // declared full length 513
    std::vector<uint8_t> partial = frame(kPing, {0x20,4,0,0,0x80,0x3F});
    for (size_t i = 0; i < 4; ++i) core.feed(partial[i], 2400000 + i);
    core.tick(2504000);
    CHECK(core.counters().timeouts == 1);
    feed(core, good, 2505000);
    CHECK(lastFrame(port).type == kPing);
    CHECK(core.counters().badPackets == 4);
}

void queryAndAtomicConfigTests() {
    Port port;
    TestCore core(port);
    core.begin(0);
    std::vector<uint8_t> payload = queryRf(core, port);
    std::vector<Record> recs;
    CHECK(records(payload, &recs));
    CHECK(recs.size() == 7);  // one complete response frame per requested slot
    CHECK(recs[0].tag == 1 && recs[0].value[0] == 1);
    CHECK(recs[1].tag == 0x20 && value16(recs[1].value) == 1);
    CHECK(recs[2].tag == 0x21 && value16(recs[2].value) == 1);
    CHECK(recs[3].tag == 0x22 && value16(recs[3].value) == 2);
    CHECK(recs[4].tag == 0x23 && valueFloat(recs[4].value) == 3200.0f);
    CHECK(recs[5].tag == 0x24 && value16(recs[5].value) == 59);
    CHECK(recs[6].tag == 0x25 && value16(recs[6].value) == 5658);
    for (unsigned slot = 0; slot < 8; ++slot) {
        Decoded response = lastFrame(port, 7 - slot);
        CHECK(response.ok && response.type == kRfSetup);
        CHECK(records(response.payload, &recs) && recs.size() == 7);
        CHECK(recs[0].value[0] == slot + 1);
        CHECK(value16(recs[6].value) == 5658 + 37 * slot);
    }

    size_t before = port.writes.size();
    send(core, kSettings, {}, 3000);
    CHECK(port.writes.size() == before + 1);
    Decoded settings = lastFrame(port);
    CHECK(settings.ok && settings.type == kSettings);
    CHECK(records(settings.payload, &recs) && recs.size() == 2);
    CHECK(recs[0].tag == 0x22 && value16(recs[0].value) == 1000);
    CHECK(recs[1].tag == 0x26 && value32(recs[1].value) == 1000);

    unsigned initialFrequencyCalls = port.frequencyCalls;
    std::vector<uint8_t> setThreshold;
    tlv8(setThreshold, 1, 1);
    tlvFloat(setThreshold, 0x23, 700.5f);
    tlv16(setThreshold, 0x24, 60);
    send(core, kRfSetup, setThreshold, 4000);
    CHECK(port.frequencyCalls == initialFrequencyCalls);  // sensitivity is virtual
    payload = queryRf(core, port, 5000);
    CHECK(records(payload, &recs));
    CHECK(valueFloat(recs[4].value) == 700.5f && value16(recs[5].value) == 60);

    // Malformed width, nonfinite threshold and unsupported E7 all reject the
    // full staged update; no earlier field or slot change leaks through.
    unsigned badBefore = core.counters().badPackets;
    std::vector<uint8_t> badConfig;
    tlv8(badConfig, 1, 1);
    tlvFloat(badConfig, 0x23, 500.0f);
    tlv(badConfig, 0x24, {1});
    send(core, kRfSetup, badConfig, 6000);
    CHECK(core.counters().badPackets == badBefore + 1);
    std::vector<uint8_t> nanConfig;
    tlv8(nanConfig, 1, 1); tlv32(nanConfig, 0x23, 0x7FC00000);
    send(core, kRfSetup, nanConfig, 7000);
    CHECK(core.counters().badPackets == badBefore + 2);
    std::vector<uint8_t> unsupported;
    tlv8(unsupported, 1, 1); tlv16(unsupported, 0x22, 3); tlv16(unsupported, 0x21, 7);
    send(core, kRfSetup, unsupported, 8000);
    CHECK(core.counters().badPackets == badBefore + 3);
    payload = queryRf(core, port, 9000);
    CHECK(records(payload, &recs));
    CHECK(valueFloat(recs[4].value) == 700.5f && value16(recs[5].value) == 60);
    CHECK(value16(recs[3].value) == 2 && value16(recs[2].value) == 1);

    // Multi-slot staging is atomic even when a later slot fails validation.
    std::vector<uint8_t> multi;
    tlv8(multi, 1, 1); tlvFloat(multi, 0x23, 710.0f);
    tlv8(multi, 1, 2); tlv16(multi, 0x24, 90);
    send(core, kRfSetup, multi, 10000);
    CHECK(core.counters().badPackets == badBefore + 4);
    std::vector<uint8_t> slotOne;
    tlv8(slotOne, 1, 1); tlv(slotOne, 0x23, {});
    send(core, kRfSetup, slotOne, 11000);
    CHECK(lastFrame(port).type == kRfSetup);
    CHECK(records(lastFrame(port).payload, &recs));
    CHECK(recs.size() == 7 && valueFloat(recs[4].value) == 700.5f);

    std::vector<uint8_t> setFreq;
    tlv8(setFreq, 1, 1); tlv16(setFreq, 0x25, 5800);
    send(core, kRfSetup, setFreq, 12000);
    CHECK(port.frequencyCalls == initialFrequencyCalls + 1);
    CHECK(port.slots[0] == 5800);

    std::vector<uint8_t> disable;
    tlv8(disable, 1, 1); tlv16(disable, 0x20, 0);
    send(core, kRfSetup, disable, 13000);
    CHECK(port.frequencyCalls == initialFrequencyCalls + 2 && port.slots[0] == 0);

    std::vector<uint8_t> enableLowBand;
    tlv8(enableLowBand, 1, 1); tlv16(enableLowBand, 0x20, 1);
    tlv16(enableLowBand, 0x22, 6); tlv16(enableLowBand, 0x21, 1);
    send(core, kRfSetup, enableLowBand, 14000);
    CHECK(port.slots[0] == 5362);
}

void rfFrequencyAndWireScalingTests() {
    Port port;
    TestCore core(port);
    core.begin(0);

    // FREBAL F4 metadata and an explicit frequency are staged together. The
    // zero band/channel values stay valid because the explicit frequency wins.
    std::vector<uint8_t> config;
    tlv8(config, 1, 1);
    tlv16(config, 0x21, 0);
    tlv16(config, 0x22, 0);
    tlvFloat(config, 0x23, 2000.0f);
    tlv16(config, 0x24, 60);
    tlv16(config, 0x25, 5800);
    send(core, kRfSetup, config, 1000);
    CHECK(port.slots[0] == 5800);
    std::vector<Record> recs;
    CHECK(records(queryRf(core, port, 2000), &recs));
    CHECK(value16(recs[1].value) == 1 && value16(recs[2].value) == 0 &&
          value16(recs[3].value) == 0 && valueFloat(recs[4].value) == 2000.0f &&
          value16(recs[6].value) == 5800);

    // Thresholds use 12-bit wire units; 4096 is accepted even though the
    // scanner's largest representable signal is 4092.
    std::vector<uint8_t> maxThreshold;
    tlv8(maxThreshold, 1, 1); tlvFloat(maxThreshold, 0x23, 4096.0f);
    send(core, kRfSetup, maxThreshold, 3000);
    CHECK(records(queryRf(core, port, 4000), &recs));
    CHECK(valueFloat(recs[4].value) == 4096.0f);
    std::vector<uint8_t> thresholdAgain;
    tlv8(thresholdAgain, 1, 1); tlvFloat(thresholdAgain, 0x23, 2000.0f);
    send(core, kRfSetup, thresholdAgain, 5000);
    core.sample(0, 300, 110000);  // cached RSSI before disabling the seat

    std::vector<uint8_t> disable;
    tlv8(disable, 1, 1); tlv16(disable, 0x20, 0);
    send(core, kRfSetup, disable, 120000);
    send(core, kStatus, {}, 130000);
    CHECK(records(lastFrame(port).payload, &recs) && recs.size() == 20);
    CHECK(recs[3].tag == 1 && recs[3].value[0] == 1);
    CHECK(recs[4].tag == 0x22 && valueFloat(recs[4].value) == 0.0f);
    unsigned badBefore = core.counters().badPackets;
    std::vector<uint8_t> disabledE8;
    tlv8(disabledE8, 1, 1); tlv16(disabledE8, 0x22, 3); tlv16(disabledE8, 0x21, 8);
    send(core, kRfSetup, disabledE8, 140000);
    CHECK(core.counters().badPackets == badBefore);
    CHECK(port.slots[0] == 0);
    std::vector<uint8_t> reenableInvalid;
    tlv8(reenableInvalid, 1, 1); tlv16(reenableInvalid, 0x20, 1);
    send(core, kRfSetup, reenableInvalid, 150000);
    CHECK(core.counters().badPackets == badBefore + 1);
    CHECK(port.slots[0] == 0);
    CHECK(records(queryRf(core, port, 160000), &recs));
    CHECK(value16(recs[1].value) == 0 && value16(recs[2].value) == 8 &&
          value16(recs[3].value) == 3 && value16(recs[6].value) == 5945);

    // Explicit tuning overrides the disabled 5945 MHz band/channel metadata;
    // enabling is then safe and the callback still reports zero while off.
    std::vector<uint8_t> explicitOverride;
    tlv8(explicitOverride, 1, 1); tlv16(explicitOverride, 0x25, 5800);
    send(core, kRfSetup, explicitOverride, 170000);
    CHECK(port.slots[0] == 0);
    std::vector<uint8_t> enable;
    tlv8(enable, 1, 1); tlv16(enable, 0x20, 1);
    send(core, kRfSetup, enable, 180000);
    CHECK(port.slots[0] == 5800);

    // Gain 60 adds 16 raw units before conversion. 484 -> 500 raw -> 2000
    // wire is still below the strict entry threshold; 485 crosses it.
    core.sample(0, 430, 280000);
    core.sample(0, 484, 290000);
    core.sample(0, 485, 300000);
    core.sample(0, 1023, 310000);
    core.sample(0, 1024, 315000);  // malformed raw input is ignored
    core.sample(0, 430, 320000);   // exit threshold is 1840 wire units
    CHECK(port.writes.back().size() > 0);
    Decoded passing = lastFrame(port);
    CHECK(passing.ok && passing.type == kPassing);
    CHECK(records(passing.payload, &recs));
    CHECK(value16(recs[4].value) == 4092);
}

void settingsTimeAndStatusTests() {
    Port port;
    TestCore core(port);
    core.begin(0);

    std::vector<uint8_t> settings;
    tlv16(settings, 0x22, 20);
    tlv32(settings, 0x26, 50);
    tlv8(settings, 0x25, 1);  // persisted without a separate acknowledgement
    size_t before = port.writes.size();
    send(core, kSettings, settings, 1000);
    CHECK(port.writes.size() == before);
    send(core, kState, {}, 2000); // host state query does not emit a response
    CHECK(port.writes.size() == before);
    // Frequent valid commands must not keep pushing the periodic deadline away.
    send(core, kPing, {0x20,4,0,0,0x80,0x3F}, 10000);
    CHECK(port.writes.size() == before + 1); // ping echo
    core.tick(20999);
    CHECK(port.writes.size() == before + 1);
    core.tick(21000);
    CHECK(port.writes.size() == before + 2);
    Decoded status = lastFrame(port);
    std::vector<Record> recs;
    CHECK(status.ok && status.type == kStatus);
    CHECK(records(status.payload, &recs) && recs.size() == 20);
    CHECK(recs[0].tag == 0x21 && value16(recs[0].value) == 0);
    CHECK(recs[1].tag == 0x23 && recs[1].value[0] == 1);
    CHECK(recs[2].tag == 0x24 && value32(recs[2].value) == 0);
    for (unsigned slot = 0; slot < 8; ++slot) {
        CHECK(recs[3 + slot * 2].tag == 1 && recs[3 + slot * 2].value[0] == slot + 1);
        CHECK(recs[4 + slot * 2].tag == 0x22 && recs[4 + slot * 2].value.size() == 4);
    }
    CHECK(recs[19].tag == 0x03 && value16(recs[19].value) == 0);
    core.tick(21000);
    CHECK(port.writes.size() == before + 2);  // no duplicate same-tick send

    // Legacy LiveTime sends Unix milliseconds; the reply uses microseconds in
    // both TIME timestamp fields and follows the monotonic delta from SET.
    const uint64_t epochMs = 1700000000000ULL;
    std::vector<uint8_t> timeSet;
    tlv64(timeSet, 0x02, epochMs);
    send(core, kTime, timeSet, 3000000);
    std::vector<uint8_t> timeQuery;
    tlv64(timeQuery, 0x20, 123456);
    send(core, kTime, timeQuery, 4234567);
    Decoded timeReply = lastFrame(port);
    CHECK(timeReply.ok && timeReply.type == kTime);
    CHECK(records(timeReply.payload, &recs) && recs.size() == 2);
    CHECK(recs[0].tag == 0x20 && value64(recs[0].value) == epochMs * 1000 + 1234567);
    CHECK(recs[1].tag == 0x02 && value64(recs[1].value) == epochMs * 1000 + 1234567);

    // Standard TIME input is already microseconds and must not be multiplied.
    const uint64_t epochUs = 1700000000000000ULL;
    std::vector<uint8_t> standardsTime;
    tlv64(standardsTime, 0x02, epochUs);
    send(core, kTime, standardsTime, 5000000);
    std::vector<uint8_t> time02Query;
    tlv(time02Query, 0x02, {});
    send(core, kTime, time02Query, 5500000);
    CHECK(records(lastFrame(port).payload, &recs) && recs.size() == 2);
    CHECK(value64(recs[1].value) == epochUs + 500000);

    std::vector<uint8_t> overflowTime;
    tlv64(overflowTime, 0x02, UINT64_MAX);
    unsigned badBefore = core.counters().badPackets;
    send(core, kTime, overflowTime, 6000000);
    CHECK(core.counters().badPackets == badBefore + 1);
    send(core, kTime, time02Query, 6000001);
    CHECK(records(lastFrame(port).payload, &recs) && recs.size() == 2);
    CHECK(value64(recs[1].value) == epochUs + 1000001);

    // A failed transport write does not retroactively invalidate a valid
    // command or suppress periodic scheduling.
    uint32_t validBeforeFailure = core.counters().validPackets;
    port.failNextWrite = true;
    send(core, kRfSetup, {}, 6000000);
    CHECK(core.counters().writeDrops == 1);
    CHECK(core.counters().validPackets == validBeforeFailure + 1);
    CHECK(core.counters().badPackets == badBefore + 1);

    std::vector<uint8_t> update;
    tlv8(update, 1, 1); tlv16(update, 0x24, 61);
    validBeforeFailure = core.counters().validPackets;
    port.failNextWrite = true;
    send(core, kRfSetup, update, 7000000);
    CHECK(core.counters().writeDrops == 2);
    CHECK(core.counters().validPackets == validBeforeFailure + 1);
    CHECK(core.counters().badPackets == badBefore + 1);
    std::vector<uint8_t> finalQuery = queryRf(core, port, 8000000);
    CHECK(records(finalQuery, &recs) && recs.size() == 7);
    CHECK(recs[5].tag == 0x24 && value16(recs[5].value) == 61); // config committed
}

void rssiSubscriptionTests() {
    Port port;
    TestCore core(port);
    core.begin(0);
    core.tick(1000000);  // boot status only; RSSI streaming defaults off
    CHECK(countFrames(port, kRssi) == 0);
    port.writes.clear();

    std::vector<uint8_t> enable;
    tlv8(enable, 0x24, 1);
    tlv32(enable, 0x25, 1);  // positive sub-20 ms values clamp to 20 ms
    send(core, kRssi, enable, 1100000);
    CHECK(lastFrame(port).type == kRssi);
    std::vector<Record> recs;
    CHECK(records(lastFrame(port).payload, &recs) && recs.size() == 2);
    CHECK(recs[0].tag == 0x24 && recs[0].value[0] == 1);
    CHECK(recs[1].tag == 0x25 && value32(recs[1].value) == 20);

    core.sample(0, 100, 1105000);  // 400 wire units
    core.sample(0, 200, 1106000);  // 800 wire units
    core.sample(0, 300, 1107000);  // 1200 wire units
    std::vector<uint8_t> query;
    tlv(query, 0x24, {}); tlv(query, 0x25, {});
    send(core, kRssi, query, 1110000);  // query must not clear accumulated samples
    CHECK(records(lastFrame(port).payload, &recs) && recs.size() == 2);
    CHECK(recs[0].value[0] == 1 && value32(recs[1].value) == 20);

    core.tick(1120000);
    CHECK(countFrames(port, kRssi) == 10);  // two ACKs plus one record per enabled seat
    const Record* seat = nullptr;
    bool sawSeatOne = false;
    for (const auto& bytes : port.writes) {
        Decoded decoded = decode(bytes);
        if (!decoded.ok || decoded.type != kRssi || !records(decoded.payload, &recs)) continue;
        seat = findRecord(recs, 1);
        if (!seat || seat->value.size() != 1 || seat->value[0] != 1 || recs.size() != 6) continue;
        sawSeatOne = true;
        CHECK(valueFloat(findRecord(recs, 0x20)->value) == 400.0f);
        CHECK(valueFloat(findRecord(recs, 0x21)->value) == 1200.0f);
        CHECK(valueFloat(findRecord(recs, 0x22)->value) == 800.0f);
        CHECK(value32(findRecord(recs, 0x07)->value) == 3);
        CHECK(value32(findRecord(recs, 0x23)->value) == 3);
        break;
    }
    CHECK(sawSeatOne);

    size_t secondWindowStart = port.writes.size();
    core.sample(0, 200, 1125000);
    core.tick(1140000);
    bool foundSeatOne = false;
    for (size_t i = secondWindowStart; i < port.writes.size(); ++i) {
        const auto& bytes = port.writes[i];
        Decoded stats = decode(bytes);
        if (!stats.ok || stats.type != kRssi || !records(stats.payload, &recs) || recs.size() != 6) continue;
        const Record* slotRecord = findRecord(recs, 1);
        if (slotRecord && slotRecord->value.size() == 1 && slotRecord->value[0] == 1) {
            foundSeatOne = true;
            break;
        }
    }
    CHECK(foundSeatOne);
    CHECK(valueFloat(findRecord(recs, 0x20)->value) == 800.0f);
    CHECK(valueFloat(findRecord(recs, 0x21)->value) == 800.0f);
    CHECK(value32(findRecord(recs, 0x07)->value) == 1);

    // A stale latest sample invalidates that seat's complete reporting window;
    // seats with no samples report all-zero values and count.
    core.tick(1250000);
    CHECK(lastFrame(port).type == kRssi);
    CHECK(records(lastFrame(port).payload, &recs) && recs.size() == 6);
    CHECK(valueFloat(findRecord(recs, 0x20)->value) == 0.0f);
    CHECK(valueFloat(findRecord(recs, 0x21)->value) == 0.0f);
    CHECK(valueFloat(findRecord(recs, 0x22)->value) == 0.0f);
    CHECK(value32(findRecord(recs, 0x07)->value) == 0);

    // Disable acknowledgement is queryable. An invalid paired update cannot
    // partially enable streaming or replace the interval.
    std::vector<uint8_t> disable;
    tlv8(disable, 0x24, 0);
    send(core, kRssi, disable, 1251000);
    CHECK(records(lastFrame(port).payload, &recs) && recs.size() == 2);
    CHECK(recs[0].value[0] == 0 && value32(recs[1].value) == 20);
    unsigned badBefore = core.counters().badPackets;
    std::vector<uint8_t> malformed;
    tlv8(malformed, 0x24, 1); tlv32(malformed, 0x25, 0);
    send(core, kRssi, malformed, 1252000);
    CHECK(core.counters().badPackets == badBefore + 1);
    send(core, kRssi, query, 1253000);
    CHECK(records(lastFrame(port).payload, &recs) && recs.size() == 2);
    CHECK(recs[0].value[0] == 0 && value32(recs[1].value) == 20);

    unsigned streamedBefore = countFrames(port, kRssi);
    core.sample(0, 200, 1254000);
    core.tick(1300000);
    CHECK(countFrames(port, kRssi) == streamedBefore);  // disabled means no stream frames

    // The entire u32 interval is accepted without a 32-bit microsecond
    // multiplication overflow.
    std::vector<uint8_t> maxInterval;
    tlv8(maxInterval, 0x24, 1); tlv32(maxInterval, 0x25, UINT32_MAX);
    send(core, kRssi, maxInterval, 1301000);
    CHECK(records(lastFrame(port).payload, &recs) && recs.size() == 2);
    CHECK(recs[0].value[0] == 1 && value32(recs[1].value) == UINT32_MAX);
    streamedBefore = countFrames(port, kRssi);
    core.tick(1301000ULL + (uint64_t)UINT32_MAX * 1000 - 1);
    CHECK(countFrames(port, kRssi) == streamedBefore);
}

void passingTests() {
    Port port;
    TestCore core(port);
    core.setDecoderId(0xA1B2C3D4);
    core.begin(0);
    std::vector<Record> recs;
    std::vector<uint8_t> threshold800;
    tlv8(threshold800, 1, 1); tlvFloat(threshold800, 0x23, 800.0f);
    send(core, kRfSetup, threshold800, 500);
    std::vector<uint8_t> stateQuery;
    tlv(stateQuery, 0x20, {});
    send(core, kState, stateQuery, 1000);
    CHECK(records(lastFrame(port).payload, &recs) && recs[0].value[0] == 0);

    auto pass = [&core](uint64_t base) {
        core.sample(0, 100, base);       // 400 wire units, below exit
        core.sample(0, 225, base + 10);  // 900 wire units, enter
        core.sample(0, 240, base + 20);  // 960 wire units, peak
        core.sample(0, 100, base + 30);  // leave
    };
    pass(110000);  // practice passes are detected before any host START
    CHECK(countFrames(port, kPassing) == 1);
    Decoded passing = lastFrame(port);
    CHECK(passing.ok && passing.type == kPassing && records(passing.payload, &recs));
    CHECK(recs.size() == 6);
    CHECK(recs[0].tag == 1 && recs[0].value[0] == 1);
    CHECK(recs[1].tag == 2 && value64(recs[1].value) == 110020);
    CHECK(recs[2].tag == 0x20 && value32(recs[2].value) == 0xA1B2C3D4);
    CHECK(recs[3].tag == 0x21 && value32(recs[3].value) == 1);
    CHECK(recs[4].tag == 0x22 && value16(recs[4].value) == 960);
    CHECK(recs[5].tag == 0x23 && value16(recs[5].value) == 0);

    // States are metadata only. A lap below minimum is suppressed across
    // state changes, and the sequence/count history is not reset.
    std::vector<uint8_t> setState;
    tlv8(setState, 0x20, 2);
    send(core, kState, setState, 160000);
    pass(200000);
    CHECK(countFrames(port, kPassing) == 1);
    send(core, kState, stateQuery, 240000);
    CHECK(records(lastFrame(port).payload, &recs) && recs[0].value[0] == 2);
    send(core, kStatus, {}, 250000);
    CHECK(records(lastFrame(port).payload, &recs));
    CHECK(recs[2].tag == 0x24 && value32(recs[2].value) == 1);

    tlv8(setState, 0x20, 0);
    send(core, kState, setState, 300000);
    pass(1110000);  // exactly 1 s from first peak; accepted in state 0
    CHECK(countFrames(port, kPassing) == 2);
    CHECK(records(lastFrame(port).payload, &recs) && value32(recs[3].value) == 2);

    tlv8(setState, 0x20, 1);
    send(core, kState, setState, 1200000);
    pass(1200000);  // under minimum: state 1 does not reset last-pass history
    CHECK(countFrames(port, kPassing) == 2);
    tlv8(setState, 0x20, 2);
    send(core, kState, setState, 1300000);
    pass(2120000);  // accepted after the preserved minimum-lap interval
    CHECK(countFrames(port, kPassing) == 3);
    CHECK(records(lastFrame(port).payload, &recs) && value32(recs[3].value) == 3);

    // Reset/shutdown sentinels do not alter state or history. Other unsupported
    // race values are rejected atomically.
    tlv8(setState, 0x20, 0xFE); send(core, kState, setState, 2200000);
    tlv8(setState, 0x20, 0xFF); send(core, kState, setState, 2201000);
    unsigned badBefore = core.counters().badPackets;
    tlv8(setState, 0x20, 3); send(core, kState, setState, 2202000);
    CHECK(core.counters().badPackets == badBefore + 1);
    send(core, kState, stateQuery, 2203000);
    CHECK(records(lastFrame(port).payload, &recs) && recs[0].value[0] == 2);

    // Config changes clear a crossing and suppress detection for 100 ms.
    // A gain change goes to the port (the radio's gain); it no longer
    // offsets the reading.
    core.sample(0, 100, 2300000);
    core.sample(0, 225, 2310000);
    const unsigned gainCallsBefore = port.gainCalls;
    std::vector<uint8_t> changeGain;
    tlv8(changeGain, 1, 1); tlv16(changeGain, 0x24, 60);
    send(core, kRfSetup, changeGain, 2320000);
    CHECK(port.gainCalls == gainCallsBefore + 1 && port.gainList[0] == 60 && port.gainList[1] == 59);
    core.sample(0, 225, 2400000);
    core.sample(0, 100, 2410000);
    CHECK(countFrames(port, kPassing) == 3);
    core.sample(0, 100, 3200000);
    core.sample(0, 196, 3210000);  // 784, below threshold
    core.sample(0, 201, 3220000);  // 804, above threshold
    core.sample(0, 100, 3230000);
    CHECK(countFrames(port, kPassing) == 4);
    CHECK(lastFrame(port).type == kPassing);

    // Failed passing writes are counted and never retried; uptime stays 64-bit.
    Port longPort;
    TestCore longCore(longPort);
    longCore.begin(0x100000000ULL + 1000);
    longCore.sample(0, 500, 0x100000000ULL + 110000);
    longCore.sample(0, 900, 0x100000000ULL + 120000);
    longCore.sample(0, 960, 0x100000000ULL + 140000);
    longPort.failNextWrite = true;
    longCore.sample(0, 500, 0x100000000ULL + 150000);
    CHECK(longCore.counters().writeDrops == 1);
    CHECK(longPort.writes.empty());

    Port epochPort;
    TestCore epochCore(epochPort);
    epochCore.begin(0);
    epochCore.sample(0, 500, 110000);
    epochCore.sample(0, 900, 120000);
    std::vector<uint8_t> setTime;
    tlv64(setTime, 0x02, 1700000000000ULL);
    CHECK(!epochCore.timeSet());
    send(epochCore, kTime, setTime, 125000);
    CHECK(epochCore.timeSet());
    epochCore.sample(0, 960, 140000);
    epochCore.sample(0, 500, 150000);
    // The clock set in the middle of a pass keeps the pass, at its time on
    // the new clock; one whose peak was before the setting too.
    CHECK(epochPort.writes.size() == 1 && records(lastFrame(epochPort).payload, &recs));
    CHECK(value64(recs[1].value) == 1700000000000ULL * 1000 + 15000);
    epochCore.sample(0, 500, 1990000);
    epochCore.sample(0, 900, 2000000);
    epochCore.sample(0, 960, 2010000);
    epochCore.sample(0, 900, 2020000);
    send(epochCore, kTime, setTime, 2025000);
    epochCore.sample(0, 500, 2030000);
    CHECK(epochPort.writes.size() == 2 && records(lastFrame(epochPort).payload, &recs));
    CHECK(value64(recs[1].value) == 1700000000000ULL * 1000 - 15000);
}

void liveTimeCompatibilityTests() {
    Port genericPort;
    TestCore genericCore(genericPort);
    genericCore.begin(0);

    std::vector<uint8_t> intervalQuery;
    tlv(intervalQuery, 0x22, {});
    std::vector<uint8_t> malformedInterval{0x22, 0x01, 20, 0};
    unsigned genericBad = genericCore.counters().badPackets;
    send(genericCore, kSettings, malformedInterval, 1000);
    CHECK(genericCore.counters().badPackets == genericBad + 1);
    send(genericCore, kSettings, intervalQuery, 2000);
    std::vector<Record> recs;
    CHECK(records(lastFrame(genericPort).payload, &recs) && recs.size() == 1);
    CHECK(recs[0].tag == 0x22 && value16(recs[0].value) == 1000);

    const std::vector<uint8_t> flowControlPing{0x20, 4, 0x11, 0x13, 0x00, 0x3F};
    std::vector<uint8_t> escapedPing = frame(kPing, flowControlPing, true);
    CHECK(!decode(escapedPing).ok);  // Generic decoders do not accept XON/XOFF escapes.
    size_t genericWrites = genericPort.writes.size();
    genericBad = genericCore.counters().badPackets;
    feed(genericCore, escapedPing, 3000, 0);
    CHECK(genericPort.writes.size() == genericWrites);
    CHECK(genericCore.counters().badPackets == genericBad + 1);

    Port livePort;
    TestCore liveCore(livePort);
    liveCore.setDecoderId(0x00135311);  // Force XON and XOFF bytes into passing payload.
    liveCore.begin(0, true, 5800, 2300, true);
    CHECK(livePort.slots[0] == 5800);
    CHECK(livePort.slots[1] == 0 && livePort.slots[7] == 0);
    CHECK(records(queryRf(liveCore, livePort, 1000, true), &recs));
    CHECK(recs[0].tag == 1 && recs[0].value[0] == 1);
    CHECK(recs[4].tag == 0x23 && valueFloat(recs[4].value) == 2300.0f);

    std::vector<uint8_t> descriptorQuery;
    tlv(descriptorQuery, 0x20, {});
    tlv(descriptorQuery, 0x21, {});
    send(liveCore, kDescriptor, descriptorQuery, 2000);
    std::vector<uint8_t> descriptorWire = livePort.writes.back();
    Decoded descriptor = decode(stripWindowsXonXoff(descriptorWire), true);
    CHECK(descriptor.ok && descriptor.type == kDescriptor && descriptor.rawSize == 17);
    CHECK(records(descriptor.payload, &recs) && recs.size() == 2);
    CHECK(value32(recs[0].value) == 0x01020303);  // LiveTime compatibility revision.

    unsigned validBefore = liveCore.counters().validPackets;
    feed(liveCore, escapedPing, 3000, 0);
    CHECK(liveCore.counters().validPackets == validBefore + 1);
    Decoded pingReply = decode(stripWindowsXonXoff(livePort.writes.back()), true);
    CHECK(pingReply.ok && pingReply.type == kPing);
    CHECK(records(pingReply.payload, &recs) && recs.size() == 1);
    CHECK(recs[0].value == std::vector<uint8_t>({0x11, 0x13, 0x00, 0x3F}));

    validBefore = liveCore.counters().validPackets;
    feed(liveCore, frame(kSettings, malformedInterval, true), 4000, 0);
    CHECK(liveCore.counters().validPackets == validBefore + 1);
    send(liveCore, kSettings, intervalQuery, 5000);
    CHECK(records(lastFrame(livePort, 0, true).payload, &recs) && recs.size() == 1);
    CHECK(recs[0].tag == 0x22 && value16(recs[0].value) == 20);

    // Mode-specific normalization still respects interval bounds and does not
    // rescue any other malformed TLV shape.
    std::vector<uint8_t> tooShortInterval{0x22, 0x01, 19, 0};
    unsigned liveBad = liveCore.counters().badPackets;
    feed(liveCore, frame(kSettings, tooShortInterval, true), 6000, 0);
    CHECK(liveCore.counters().badPackets == liveBad + 1);
    std::vector<uint8_t> unrelatedMalformed{0x22, 0x01, 20, 0, 0x26, 0x04, 1, 2, 3, 4};
    feed(liveCore, frame(kSettings, unrelatedMalformed, true), 7000, 0);
    CHECK(liveCore.counters().badPackets == liveBad + 2);
    send(liveCore, kSettings, intervalQuery, 8000);
    CHECK(records(lastFrame(livePort, 0, true).payload, &recs) && recs.size() == 1);
    CHECK(value16(recs[0].value) == 20);

    const uint64_t epochMs = 1700000000000ULL;
    std::vector<uint8_t> setTime;
    tlv64(setTime, 0x02, epochMs);
    send(liveCore, kTime, setTime, 5000000);

    // The LiveTime projection is milliseconds in tag 0x02 while tag 0x20
    // remains microseconds. The microsecond result retains sub-ms precision.
    const uint64_t prePassNowUs = 6234567;
    std::vector<uint8_t> timeQuery;
    tlv(timeQuery, 0x02, {});
    send(liveCore, kTime, timeQuery, prePassNowUs);
    Decoded timeReply = lastFrame(livePort, 0, true);
    CHECK(timeReply.ok && timeReply.type == kTime && records(timeReply.payload, &recs));
    const Record* timeUs = findRecord(recs, 0x20);
    const Record* timeMs = findRecord(recs, 0x02);
    const uint64_t expectedPrePassUs = epochMs * 1000 + prePassNowUs - 5000000;
    CHECK(timeUs && value64(timeUs->value) == expectedPrePassUs);
    CHECK(timeMs && value64(timeMs->value) == expectedPrePassUs / 1000);
    CHECK(timeUs && timeMs && value64(timeUs->value) - value64(timeMs->value) * 1000 < 1000);

    const uint64_t passPeakUs = 7030000;
    liveCore.sample(0, 100, passPeakUs - 30000);
    liveCore.sample(0, 900, passPeakUs - 20000);
    liveCore.sample(0, 960, passPeakUs);
    liveCore.sample(0, 100, passPeakUs + 10000);
    CHECK(lastFrame(livePort, 0, true).ok && lastFrame(livePort, 0, true).type == kPassing);
    std::vector<uint8_t> passingWire = livePort.writes.back();
    CHECK(containsBytes(passingWire, {0x5C, 0x51}));
    CHECK(containsBytes(passingWire, {0x5C, 0x53}));
    CHECK(std::find(passingWire.begin(), passingWire.end(), 0x11) == passingWire.end());
    CHECK(std::find(passingWire.begin(), passingWire.end(), 0x13) == passingWire.end());
    Decoded passing = decode(stripWindowsXonXoff(passingWire), true);
    CHECK(passing.ok && passing.type == kPassing);
    CHECK(records(passing.payload, &recs));
    const Record* passTime = findRecord(recs, 2);
    const uint64_t expectedPassUs = epochMs * 1000 + passPeakUs - 5000000;
    const uint64_t observedPassUs = passTime ? value64(passTime->value) : UINT64_MAX;
    CHECK(observedPassUs == expectedPassUs);

    // Query at the detected peak: the millisecond projection must be less
    // than 1 ms from the unchanged microsecond passing timestamp.
    send(liveCore, kTime, timeQuery, passPeakUs);
    timeReply = lastFrame(livePort, 0, true);
    CHECK(records(timeReply.payload, &recs));
    timeUs = findRecord(recs, 0x20);
    timeMs = findRecord(recs, 0x02);
    CHECK(timeUs && value64(timeUs->value) == expectedPassUs);
    CHECK(timeMs && value64(timeMs->value) == expectedPassUs / 1000);
    CHECK(timeMs && observedPassUs >= value64(timeMs->value) * 1000 &&
          observedPassUs - value64(timeMs->value) * 1000 < 1000);

    // The simulated Windows XOnXOff driver removes raw control bytes. Every
    // encoded LiveTime frame remains valid after that removal, including the
    // length-17 descriptor response.
    for (const auto& wire : livePort.writes) {
        CHECK(std::find(wire.begin(), wire.end(), 0x11) == wire.end());
        CHECK(std::find(wire.begin(), wire.end(), 0x13) == wire.end());
        CHECK(decode(stripWindowsXonXoff(wire), true).ok);
    }
}

// A change to one seat leaves the passes under way on the others alone.
void otherSeatTests() {
    Port port;
    TestCore core(port);
    core.begin(0);
    core.sample(0, 500, 110000);
    core.sample(1, 500, 110000);
    core.sample(0, 900, 120000);
    core.sample(1, 900, 120000);
    std::vector<uint8_t> change;
    tlv8(change, 1, 2); tlvFloat(change, 0x23, 3300.0f); tlv16(change, 0x25, 5732);
    send(core, kRfSetup, change, 125000);
    core.sample(0, 960, 130000);
    core.sample(1, 960, 130000);
    core.sample(0, 500, 140000);
    core.sample(1, 500, 140000);
    CHECK(core.seatInfo(0).passCount == 1);
    CHECK(core.seatInfo(1).passCount == 0);   // its own pass is dropped
}

// A client that goes away in the middle of its race: the race counts as
// stopped after kRaceForgetMs, unless a client is back by then.
void clientGoneTests() {
    Port port;
    laprf::Core core(port);
    core.begin(0);
    static int state;
    state = -1;
    core.onRaceState = [](uint8_t s) { state = s; };
    std::vector<uint8_t> running;
    tlv8(running, 0x20, 1);
    const uint64_t forget = (uint64_t)laprf::kRaceForgetMs * 1000;
    core.setClient(true, 1000);
    send(core, kState, running, 1000);
    core.tick(10 * forget);   // connected and quiet: still its race
    CHECK(state == 1);
    uint64_t t = 10 * forget;
    core.setClient(false, t);
    core.setClient(false, t + forget / 2);   // told again while it is gone: still from the first
    core.setClient(true, t + forget - 1);    // back in time
    core.tick(t + 3 * forget);
    CHECK(state == 1);
    t += 4 * forget;
    core.setClient(false, t);
    core.tick(t + forget);
    CHECK(state == 1);
    core.tick(t + forget + 1);
    CHECK(state == 0);
    state = -1;
    core.tick(t + 3 * forget);
    CHECK(state == -1);   // told once
    port.writes.clear();
    std::vector<uint8_t> query;
    tlv(query, 0x20, {});
    send(core, kState, query, t + 3 * forget);
    std::vector<Record> recs;
    CHECK(records(lastFrame(port).payload, &recs) && recs[0].value[0] == 0);
    // The receiver's fault is in the status record.
    core.setRadioReady(false);
    send(core, kStatus, {}, t + 3 * forget);
    CHECK(records(lastFrame(port).payload, &recs) && recs[1].tag == 0x23 && recs[1].value[0] == 0);
}

void staleTickTests() {
    Port port;
    TestCore core(port);
    core.begin(0);
    std::vector<uint8_t> start;
    tlv8(start, 0x20, 1);
    send(core, kState, start, 1000);
    core.sample(0, 700, 110000);
    core.sample(0, 900, 120000); // crossing has started
    core.tick(220001);           // no subsequent sample: signal is stale
    send(core, kStatus, {}, 220010);
    Decoded status = lastFrame(port);
    std::vector<Record> recs;
    CHECK(status.ok && status.type == kStatus && records(status.payload, &recs));
    CHECK(recs.size() == 20);
    CHECK(recs[4].tag == 0x22 && valueFloat(recs[4].value) == 0.0f);
    CHECK(recs[1].tag == 0x23 && recs[1].value[0] == 1);
    CHECK(recs[2].tag == 0x24 && value32(recs[2].value) == 0);
    port.writes.clear();

    // A high sample after the outage cannot reuse the old crossing. It takes
    // a low sample to re-arm before a fresh transition can pass.
    core.sample(0, 900, 230000);
    CHECK(port.writes.empty());
    core.sample(0, 700, 231000);
    core.sample(0, 900, 232000);
    core.sample(0, 700, 233000);
    CHECK(port.writes.size() == 1 && lastFrame(port).type == kPassing);
}

}  // namespace

// C5 lap timer board: the web page's hooks into the core.
int localPasses = 0;
uint8_t localPassSlot = 0xFF;

void localDisplayTests() {
    Port port;
    TestCore core(port);
    core.begin(0, true, 5800, 2300);

    laprf::SeatInfo s0 = core.seatInfo(0);
    CHECK(s0.enabled && s0.frequency == 5800 && s0.band == 1 && s0.channel == 4 && s0.threshold == 2300.0f);
    CHECK(!core.seatInfo(1).enabled);
    CHECK(core.seatInfo(laprf::kSeats).frequency == 0);   // out of range: empty view
    CHECK(core.minimumLapMs() == 1000);

    core.onPass = [](uint8_t slot, uint64_t, uint16_t) {
        ++localPasses;
        localPassSlot = slot;
    };
    core.sample(0, 120, 110000);
    core.sample(0, 525, 120000);
    core.sample(0, 650, 130000);
    core.sample(0, 510, 140000);
    CHECK(localPasses == 1 && localPassSlot == 0);
    CHECK(core.seatInfo(0).passCount == 1);
    CHECK(countFrames(port, kPassing) == 1);   // the client still gets its record

    // A local setter arrives while the client is half way through a frame.
    std::vector<uint8_t> clientQuery = frame(kRfSetup, {});
    std::vector<uint8_t> setter;
    tlv8(setter, 1, 2);
    tlv16(setter, 0x20, 1);
    tlv16(setter, 0x21, 3);
    tlv16(setter, 0x22, 2);
    tlvFloat(setter, 0x23, 2500.0f);
    tlv16(setter, 0x24, 59);
    tlv16(setter, 0x25, 5732);
    std::vector<uint8_t> local = frame(kRfSetup, setter, true);
    const uint32_t validBefore = core.counters().validPackets;
    const uint32_t badBefore = core.counters().badPackets;
    const size_t half = clientQuery.size() / 2;
    feed(core, std::vector<uint8_t>(clientQuery.begin(), clientQuery.begin() + half), 200000, 0);
    const size_t writesBefore = port.writes.size();
    core.injectFrame(local.data(), local.size(), 200010);
    CHECK(port.writes.size() > writesBefore);   // the setter's readback went to the port
    feed(core, std::vector<uint8_t>(clientQuery.begin() + half, clientQuery.end()), 200020, 0);
    CHECK(core.counters().validPackets == validBefore + 2);
    CHECK(core.counters().badPackets == badBefore);
    laprf::SeatInfo s1 = core.seatInfo(1);
    CHECK(s1.enabled && s1.frequency == 5732 && s1.threshold == 2500.0f);
    CHECK(port.slots[1] == 5732);

    // A damaged local frame is rejected without touching the client's parser.
    std::vector<uint8_t> broken = local;
    broken[broken.size() / 2] ^= 0x01;
    feed(core, std::vector<uint8_t>(clientQuery.begin(), clientQuery.begin() + half), 300000, 0);
    core.injectFrame(broken.data(), broken.size(), 300010);
    feed(core, std::vector<uint8_t>(clientQuery.begin() + half, clientQuery.end()), 300020, 0);
    CHECK(core.counters().validPackets == validBefore + 3);
    CHECK(core.counters().badPackets == badBefore + 1);
}

// The core and its pass finder: readings go to the finder with the seat's
// threshold, a change of frequency, gain or on/off tells it the seat was
// retuned, and the start the finder uses is what a display sees.
static void finderHookTests() {
    Port port;
    TestCore core(port);
    core.begin(0, true, 5800, 2000);
    CHECK(core.seatInfo(0).enter == 2000.0f);
    CHECK(port.gainCalls == 1 && port.gainList[0] == laprf::kNeutralGain);

    std::vector<uint8_t> setter;
    tlv8(setter, 1, 1);
    tlv16(setter, 0x20, 1);
    tlv16(setter, 0x21, 4);
    tlv16(setter, 0x22, 1);
    tlvFloat(setter, 0x23, 2100.0f);   // only the threshold: not a retune
    tlv16(setter, 0x24, laprf::kNeutralGain);
    tlv16(setter, 0x25, 5800);
    send(core, kRfSetup, setter, 10000);
    CHECK(core.finder.retunes == 0 && core.seatInfo(0).enter == 2100.0f);
    setter.clear();
    tlv8(setter, 1, 1);
    tlv16(setter, 0x24, 40);           // the gain
    send(core, kRfSetup, setter, 20000);
    CHECK(core.finder.retunes == 1);
    setter.clear();
    tlv8(setter, 1, 1);
    tlv16(setter, 0x20, 0);            // off: not a retune
    send(core, kRfSetup, setter, 30000);
    CHECK(core.finder.retunes == 1 && !core.seatInfo(0).enabled);
    setter.clear();
    tlv8(setter, 1, 1);
    tlv16(setter, 0x20, 1);
    tlv16(setter, 0x25, 5843);         // on again, on another channel: one
    send(core, kRfSetup, setter, 40000);
    CHECK(core.finder.retunes == 2 && core.seatInfo(0).frequency == 5843);

    // A core without a finder keeps levels but finds no passes.
    Port bare;
    laprf::Core plain(bare);
    plain.begin(0, true, 5800, 2000);
    plain.sample(0, 100, 200000);
    plain.sample(0, 900, 210000);
    plain.sample(0, 100, 220000);
    CHECK(countFrames(bare, kPassing) == 0 && plain.seatInfo(0).rssi == 400 && plain.seatInfo(0).enter == 2000.0f);
}

// Passes found at the far end of a link, and the frames a page or a base
// station builds to change a seat.
void remotePassAndFrameTests() {
    Port port;
    TestCore core(port);
    core.setDecoderId(0xA1B2C3D4);
    core.begin(0);
    int local = 0;
    static int* seen;
    seen = &local;
    core.onPass = [](uint8_t, uint64_t, uint16_t) { ++*seen; };
    std::vector<Record> recs;

    CHECK(core.reportPass(2, 5000000, 1234));
    CHECK(countFrames(port, kPassing) == 1 && local == 1);
    Decoded passing = lastFrame(port);
    CHECK(passing.ok && records(passing.payload, &recs) && recs.size() == 6);
    CHECK(recs[0].value[0] == 3 && value64(recs[1].value) == 5000000);
    CHECK(value32(recs[3].value) == 1 && value16(recs[4].value) == 1234);
    CHECK(!core.reportPass(2, 5500000, 1300));   // inside the 1 s minimum lap
    CHECK(!core.reportPass(2, 4000000, 1300));   // older than the last
    CHECK(core.reportPass(2, 6000000, 1300));
    CHECK(core.reportPass(3, 6000000, 1300));    // seats are independent
    CHECK(!core.reportPass(8, 9000000, 1300));
    CHECK(countFrames(port, kPassing) == 3 && local == 3 && core.seatInfo(2).passCount == 2);
    // A doubtful one goes to LiveTime as any other.
    static uint16_t peak;
    core.onPass = [](uint8_t, uint64_t, uint16_t p) { peak = p; };
    CHECK(core.reportPass(4, 7000000, 1300 | laprf::kDoubt) && peak == (1300 | laprf::kDoubt));
    passing = lastFrame(port);
    CHECK(passing.ok && passing.type == kPassing && records(passing.payload, &recs) && value16(recs[4].value) == 1300);

    uint8_t buf[128];
    size_t n = laprf::rfSetupFrame(4, true, 5843, 2600.0f, -1, buf, sizeof buf);
    CHECK(n > 0);
    Decoded setup = decode(std::vector<uint8_t>(buf, buf + n));
    CHECK(setup.ok && setup.type == kRfSetup && records(setup.payload, &recs) && recs.size() == 6);
    core.injectFrame(buf, n, 7000000);
    laprf::SeatInfo seat = core.seatInfo(3);
    CHECK(seat.enabled && seat.frequency == 5843 && seat.threshold == 2600.0f && seat.gain == laprf::kNeutralGain);
    CHECK(port.slots[3] == 5843);
    n = laprf::rfSetupFrame(4, false, 1000, 3000.0f, 40, buf, sizeof buf);
    core.injectFrame(buf, n, 7100000);
    seat = core.seatInfo(3);
    CHECK(!seat.enabled && seat.gain == 40 && seat.threshold == 3000.0f && port.slots[3] == 0);
    CHECK(laprf::rfSetupFrame(4, true, 5843, 2600.0f, -1, buf, 10) == 0);   // does not fit

    n = laprf::saveFrame(buf, sizeof buf);
    Decoded save = decode(std::vector<uint8_t>(buf, buf + n));
    CHECK(save.ok && save.type == 0xDA07 && records(save.payload, &recs) && recs.size() == 1 && recs[0].tag == 0x25);

    // A payload byte that needs escaping comes out escaped and decodes back.
    const uint8_t payload[] = {0x5A, 0x11, 0x5C};
    n = laprf::encodeFrame(0xDA0D, payload, sizeof payload, buf, sizeof buf, true);
    Decoded esc = decode(std::vector<uint8_t>(buf, buf + n), true);
    CHECK(esc.ok && esc.payload == std::vector<uint8_t>(payload, payload + 3));
}

// A guest's seats work, and are gone with the guest: nothing of them is stored.
static void guestTests() {
    Port port;
    makeStoredConfiguration(port);
    const std::vector<uint8_t> stored = port.storedConfiguration;
    TestCore core(port);
    core.begin(10000, true, 5800, 3200);
    // The owner's own change that nobody asked to store comes back too.
    configurePersistentSeat(core, 4, 2, 4, 50, 1500.0f, 5769, 20000);
    laprf::SeatInfo before[laprf::kSeats];
    for (unsigned i = 0; i < laprf::kSeats; ++i) before[i] = core.seatInfo(i);
    const std::array<uint16_t, laprf::kSeats> slots = port.slots, gains = port.gainList;
    const auto asBefore = [&] {
        for (unsigned i = 0; i < laprf::kSeats; ++i) {
            const laprf::SeatInfo s = core.seatInfo(i);
            CHECK(s.enabled == before[i].enabled && s.frequency == before[i].frequency && s.gain == before[i].gain);
            CHECK(s.threshold == before[i].threshold && s.band == before[i].band && s.channel == before[i].channel);
        }
        CHECK(port.slots == slots && port.gainList == gains && core.minimumLapMs() == 321);
        CHECK(port.storedConfiguration == stored);
    };

    core.guest(true, 30000);
    asBefore();   // the owner's, until the guest changes them
    const unsigned writes = port.configurationWrites, bad = core.counters().badPackets;
    configurePersistentSeat(core, 1, 2, 8, 30, 1000.0f, 5917, 40000);
    configurePersistentSeat(core, 8, 2, 1, 70, 1100.0f, 5658, 40000);
    std::vector<uint8_t> save;
    tlv8(save, 0x25, 1);
    tlv32(save, 0x26, 5000);
    send(core, kSettings, save, 50000);
    core.guest(true, 60000);   // the same once more: the guest's do not become the owner's
    CHECK(core.seatInfo(0).frequency == 5917 && core.seatInfo(7).enabled && core.minimumLapMs() == 5000);
    CHECK(port.slots[0] == 5917 && port.slots[7] == 5658 && port.gainList[0] == 30);
    CHECK(port.storedConfiguration == stored && port.configurationWrites == writes && core.counters().badPackets == bad);

    const unsigned retunes = core.finder.retunes, calls = port.frequencyCalls;
    core.guest(false, 70000);
    asBefore();
    // Only the seats the guest had changed start over.
    CHECK(core.finder.retunes == retunes + 2 && port.frequencyCalls == calls + 1);
    core.guest(false, 80000);
    CHECK(port.frequencyCalls == calls + 1);

    // From now on a save is one again.
    configurePersistentSeat(core, 1, 2, 8, 30, 1000.0f, 5917, 90000);
    save.clear();
    tlv8(save, 0x25, 1);
    send(core, kSettings, save, 100000);
    CHECK(port.configurationWrites == writes + 1 && port.storedConfiguration != stored);
}

int main() {
    guestTests();
    finderHookTests();
    localDisplayTests();
    statusShapeAndDescriptorTests();
    startupFrequencyTests();
    persistentConfigurationRoundTripTests();
    startThresholdTests();
    allSeatsDisabledPersistenceTests();
    invalidStoredConfigurationFallbackTests();
    saveValidationAndFailureTests();
    decoderIdFromMacTests();
    receiveGainTests();
    rejectedRfSetupReadbackTests();
    crcAndFramingTests();
    queryAndAtomicConfigTests();
    rfFrequencyAndWireScalingTests();
    settingsTimeAndStatusTests();
    rssiSubscriptionTests();
    passingTests();
    liveTimeCompatibilityTests();
    staleTickTests();
    otherSeatTests();
    clientGoneTests();
    remotePassAndFrameTests();
    printf("test_laprf_usb: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
