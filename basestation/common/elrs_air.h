// ExpressLRS 4 on the air at 2.4 GHz, for a receiver that only listens: the
// numbers that follow from a UID, the hop order, and what the packets say.
// Written from docs/elrs-air-facts.md alone, which explains all of it; the
// repository holds nothing of ExpressLRS itself. No radio and no Arduino
// here: test/test_elrs.cpp, against the vectors in test/elrs_vectors/.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace elrs {

constexpr size_t kUidBytes = 6;
constexpr size_t kPacket = 8;       // what the check, sync and stick functions take
constexpr size_t kCoded = 14;       // K1000's packet on the air
constexpr unsigned kChannels = 80;
constexpr uint8_t kSyncChannel = 40;
constexpr unsigned kHopBlock = 80, kHops = 3 * kHopBlock;
constexpr unsigned kSticks = 4, kControls = 12;   // channels 1-4, and all of them

struct Rate {
    const char* name;      // in our API
    uint8_t number;        // in sync packets
    uint16_t slotUs;
    uint8_t slotsPerHop;
    uint16_t airUs;        // from the start of a slot to the end of its packet
};
// inline: one of each in the program, as they are told apart by address.
inline constexpr Rate kLora500 = {"lora500", 29, 2000, 4, 1507};
inline constexpr Rate kK1000 = {"k1000", 36, 1000, 2, 690};     // no radio driver
inline constexpr Rate kF1000 = {"f1000", 33, 1000, 2, 389};     // no radio driver
inline constexpr const Rate* kRates[] = {&kLora500, &kK1000, &kF1000};
const Rate* rateNumbered(uint8_t number);       // null for one not above
const Rate* rateNamed(const char* name);

// What a UID gives for the air.
struct Keys {
    uint32_t syncWord = 0;    // starts the hop order; the radio's own sync word at F1000
    uint16_t checkStart = 0;
    bool invertIq = false;    // LoRa
};
Keys keysOf(const uint8_t uid[kUidBytes]);
void hopOrder(uint32_t syncWord, uint8_t out[kHops]);
constexpr uint32_t channelHz(uint8_t channel) { return 2400400000u + channel * 1000000u; }

enum Type : uint8_t { kStickPacket = 0, kDataPacket = 1, kSyncPacket = 2 };
inline uint8_t typeOf(const uint8_t* packet) { return packet[0] & 3; }
// The 14-bit check a packet must carry in this slot, and whether it does. For
// a sync packet the counter does not matter.
uint16_t checkOf(const uint8_t packet[kPacket], uint16_t checkStart, uint8_t counter);
bool checked(const uint8_t packet[kPacket], uint16_t checkStart, uint8_t counter);

struct Sync {
    uint8_t hop = 0, counter = 0;   // of the slot it is sent in
    uint8_t rate = 0;
    uint8_t switches = 0;           // 0 wide, 1 hybrid
    uint8_t silentEvery = 0;        // slots whose counter is a multiple of it are silent; 0: none
};
// False unless the packet is a sync packet that this UID's transmitter can
// have sent: the check, its two UID bytes, a place in the hop order and a
// switch mode we know.
bool readSync(const uint8_t packet[kPacket], const uint8_t uid[kUidBytes], uint16_t checkStart, Sync* out);

// A stick packet's bytes 1 to 6: sets channels 1-4, 5 and the one switch
// that it carries, in channel units (992 the middle, 191 to 1792 a switch).
void readSticks(const uint8_t content[6], uint8_t counter, uint8_t switches, uint16_t channels[kControls]);

// K1000's coding. decode() puts one wrong bit in each code word right and
// says how many it was; two wrong bits in a word give a wrong packet, which
// only the packet's check then finds.
void encodeK1000(const uint8_t packet[kPacket], uint8_t coded[kCoded]);
unsigned decodeK1000(const uint8_t coded[kCoded], uint8_t packet[kPacket]);

}  // namespace elrs
