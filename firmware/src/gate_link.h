// The wireless gate link between the timer and a base station, over the
// LoRa packet header (lora_packet.h). The base station asks, the timer
// answers, and only then, so the two never talk at once. The base polls
// again as soon as an answer is in: a pass waits at most one poll and one
// answer, about a third of a second, and a command goes in the next poll.
// The frequency is one the pilots' own radio links do not use (sx1281.h).
//
// Poll (base -> timer), type kTypePoll:
//   0 net (2)  1-65535; both sides must use the same
//   2 boot (2) the timer boot the base last heard (0: none yet)
//   4 ack (2)  the newest pass id the base holds from that boot; without a
//              boot kNewestFirst: it asks for the older passes itself
//   6 cmdSeq   1-255; a new value is a new command, the same one a resend
//   7 cmd      Cmd, then its arguments
// Every reply (timer -> base) starts with:
//   0 net (2), 2 boot (2), 4 cmdAck (the last cmdSeq carried out), 5 race
// and goes on with:
//   kTypeStatus: nowMs (4), raceStartMs (4), seats on (bit per seat),
//                poll RSSI (int8 dBm), passes waiting (at most 255),
//                then each seat's 5.8 GHz signal level / 16 (8 x 1),
//                then seatsSum of the seats (0 while unknown), then the
//                poll's SNR (int8, quarter dB) and the polls heard (low
//                byte), then the power and the GPS (below), then the
//                power saving settings, then raceSum (the race session's
//                change count, 1-255) and UTC at nowMs: seconds (4) and
//                milliseconds (2), both 0 while unknown, then the battery
//                percent the timer shows (255 unknown), then the last command
//                refused: its cmdSeq (0 none) and the Refusal, then health:
//                bit 0 set when bit 1 is known, bit 1 the 5.8 GHz receiver
//                has stopped, bit 2 the timer rests (rest.h: the levels
//                stand still), bit 3 the timer keeps passes from before the
//                race that the base station, started during it, was not
//                given, bit 4 the UTC is from a time server, to kNtpErrorMs,
//                and not from the GPS, bits 5-7 how many other sets (nets) on
//                the channel the timer hears; then detectSum (changes when
//                pass detection does, 1-255, 0 unknown), then what the timer
//                can: bit 0 answer kCmdGetOlder, bit 1 kCmdGetSaved, bit 2
//                kCmdGetModes, bit 3 was kCmdNear (up to alpha.25, whose radio
//                may go deaf by it), bit 4 kCmdListen; with it bit 5,
//                it listens, and bits 6-7 who::View::changes; then
//                the low byte of the place of its newest saved record: a
//                change means there is more to ask for; then a byte with bit 0 set
//                by one that takes kCmdNear, and how many packets with a bad CRC
//                and with a bad header its radio has heard since it started
//                (the low byte of each; noise can look like either). Without the
//                counts the byte before them comes only with bit 0 set. Older timers stop
//                before any of these, and newer timers may append more bytes
//                after it (ignored by older base stations that accept longer
//                status packets).
//                Base stations from before the race session refuse longer
//                statuses: update such a one before the timer.
//   kTypePasses: count, then count x {id (2), seat, ms (4), peak (2)}
//   kTypeGateSaved: the reply to kCmdGetSaved. The area's id with bit 14
//       clearing and 15 missing (2), the place of the first record (4), how
//       far below the place asked for it is (2, up to 65535; 0: the newest
//       were asked for), their start (2), then the records, up to the end:
//       kind << 4 | low (1), more (1), number (2), ms (4), value (2), all as
//       in lap_store.h. Without any, the place asked for comes instead of
//       the first one's.
//   kTypeGateModes: the reply to kCmdGetModes, laid out as kTypeGateSaved: the
//       timer's power modes (mode_record.h). Never clearing.
//   kTypeGateOlder: the reply to kCmdGetOlder, like kTypePasses: those kept
//                just before that id. Fewer than kPassesPerReply: no more kept
//   kTypeSlots:  first seat, then 4 x {MHz with bit 15 = on, 14 = Slot::owners (2), threshold (2)}
//   kTypeGateDetect: the reply to kCmdGetDetect: first seat, detectSum, the
//                common part (flags bit 0 linked, 1-2 detect::Mode, 3
//                adapt, 4-7 the seats that start a pass at their threshold;
//                the shared sens and drop / 16), then 4 x seat {flags bit 0
//                own, 1 adapt, 2-3 detect::Cal; bits 0-1
//                detect::SeatState, 2-4 passes held back; its own sens / 16;
//                enter, exit, floor, peak / 16 with 0 unknown. For a seat
//                without a threshold there is no exit: there it is heldTop}
//   kTypeGateFind: the reply to kCmdGetFind: find::State, which search
//                (View::n), seconds left, signals (0-2), then 2 x {MHz (2),
//                dB}, the strongest first
//   kTypeGateHeard: the reply to kCmdGetHeard, who::View: bit 0 on, bits 6-7
//                changes, count, then count x {MHz - 5000 and dB (to 63) << 10
//                (2), seconds ago, when it came: the timer's clock / 2 s (2)}
//   kTypeIdle:   nothing more
//   kTypeGateLent: the reply to its owner while the timer has a guest:
//                their name, up to kLentName bytes with 0 and the seats of
//                its owner's that are not on now (1) after it. cmdAck is 0:
//                the commands are theirs. The same to a guest whose time is
//                over, with its owner's name, or with none and kLentOther
//   kTypeGateOta: the update state (ota_proto.h), the reply to any kCmdOta*
//   kTypeGateRace: the reply to kCmdGetRace: first, then for first 0xFF
//                the session's number, state (racelogic::State), format
//                (below), next auto-start ms (4, 0 none) and round count; else
//                count, then count x round (below) from round index first
//
// A race format (9): bit 0 timed, 1 holeshot, 2-3 rank, then laps, mins,
// auto-start s (2), delay min and max s, minimum lap / 100 ms (2).
// A round (15): n (2), bit 0 final, 1 timed, 2 holeshot, then laps, mins,
// minimum lap / 100 ms (2), startMs (4), endMs (4, 0 while it runs).
//
// The power in a status: battery mV / 20 (0: none known), then bits 0-1
// source and 2-4 charge state (hw::Source, hw::Charge), 5 low, 6 turning
// off, 7 charging allowed, then the charge current / 50 mA and the charger's
// faults (both 0 while the charge state is unknown), then the settings:
// max charge current / 64 mA, (full voltage - 3840) / 16 mV, then the
// timer's temperature (int8 C, -128 unknown), then bit 0 cold, bits 1-2
// battery fitted (0 unknown, 1 no, 2 yes), 3 hot, 4 throttled.
// The GPS after it: bits 0-4 satellites used (to 31), 5 fix, 6-7 receiver
// (hw::GpsReceiver; satellites unknown with it), then satellites in view (to
// 254, 255 unknown).
//
// With nothing else to send the timer answers kTypeIdle, two thirds of a
// status's time on the air, and the status only every kStatusEvery replies,
// or the next two after the race, its start or the seats changed, with new
// passes first (kPassesBeforeNews). Short replies make the poll cycle
// short, so a pass waits less for the next poll.
//
// Times are the timer's milliseconds since boot. Passes are numbered from 1
// in each boot (boot is a random nonzero number per start); the timer sends
// the oldest ones newer than the poll's ack until the base has them all.
//
// Of itself without authentication: anyone who speaks this on the network id
// can start a race. A pair's packets are sealed below this (seal.h).
// No ESP-IDF here: test/test_gate_link.cpp; the base station
// (basestation/) builds this file too.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "channel_finder.h"
#include "detect.h"
#include "hw_json.h"
#include "lap_store.h"
#include "lora_packet.h"
#include "ota_proto.h"
#include "race_logic.h"
#include "who_flies.h"

namespace gate {

constexpr uint16_t kDefaultNet = 0xC5A7;
// Bumped whenever a change to the gate link or update protocol needs a
// matching base station or timer before the other end can use it (1-31).
constexpr uint8_t kProtocol = 1;
constexpr unsigned kSeats = 8;
constexpr unsigned kPassesPerReply = 5;
constexpr unsigned kSlotsPerReply = 4;
constexpr unsigned kStatusEvery = 4;
// So many replies with passes go before a status with news, and before any
// other: the two with news may both be lost.
constexpr unsigned kPassesBeforeNews = 3;
constexpr unsigned kPassesBeforeStatus = 12;
constexpr unsigned kRoundsPerReply = 3;
constexpr uint32_t kLapRFRaceForgetMs = 90000;
constexpr uint32_t kNeighbourMs = 20000;
// Of a time server's time in a status. Under walltime::kPageErrorMs, or a page would take over between two.
constexpr uint32_t kNtpErrorMs = 150;
constexpr uint8_t kRaceHeader = 0xFF;   // kCmdGetRace: the session, not rounds
constexpr size_t kMaxArgs = lorapkt::kMaxBody - 8 - 4;   // 4: a sealed packet's tag (seal.h)
constexpr size_t kPollBytes = lorapkt::kHeader + 8;   // a poll without a command, on the air
constexpr size_t kStatusBytes = lorapkt::kHeader + 55;   // a status, on the air; three more with kCmdNear and the bad packets
constexpr size_t kSlotsBytes = lorapkt::kHeader + 23;   // seats, on the air
// The longest reply, on the air: what the base station waits for. Polls
// may be longer (an update's manifest), replies never.
constexpr size_t kLongestReply = 64;

enum Cmd : uint8_t {
    kCmdNone = 0,
    kCmdRaceStart = 1,   // delay ms (2) [, laps (1): a final]: the round starts that long after the command
    kCmdRaceStop = 2,    // [the round's start ms (4): refused if another is staged or runs; an older timer stops any]
    kCmdSetSlot = 3,     // seat 0-7, on, MHz (2), threshold (2), gain (0-89, 255 unchanged); saved
    kCmdGetSlots = 4,    // first seat (0 or 4): the reply is kTypeSlots
    kCmdPower = 5,       // charge allowed (0/1), max mA (2), full mV (2); saved
    kCmdPowerOff = 6,    // turn off, if on battery (power.h)
    kCmdSaving = 7,      // flags (rest, Ethernet off, GPS sleep), rest minutes, looks a second; saved
    kCmdRaceFormat = 8,  // a race format (9); saved
    kCmdRaceClear = 9,   // forget the session's rounds
    kCmdLapRFRace = 10,  // a LapRF client's race state at the base station (0 stopped, 1-2 running), told
                         // again while it runs: forgotten after kLapRFRaceForgetMs without word
    kCmdGetRace = 11,    // first (kRaceHeader or a round index): the reply is kTypeGateRace, after waiting passes
    kCmdGetDetect = 12,  // first seat (0 or 4): the reply is kTypeGateDetect, after waiting passes
    kCmdDetect = 13,     // a detect::Change to the settings (detectArgs)
    kCmdCalibrate = 14,  // seats (bit each), detect::Step
    kCmdRestart = 15,    // restart normally; refused while a race runs or passes wait
    kCmdFind = 16,       // 1 starts the search for a channel, 0 ends it (channel_finder.h); refused during a race
    kCmdGetFind = 17,    // the reply is kTypeGateFind, after waiting passes
    kCmdUnpair = 18,     // forget this pair once this is answered (keeper.h): its owner's, or a guest's who is done; not done, so asked again, during a round
    kCmdTake = 19,       // its owner takes it back from a guest (keeper.h) [, 1: once the guest's round is over, and does not stop it]; nothing to do without a guest
    kCmdOwner = 20,      // the name of whoever has this base station (0 to pairing::kOwnerBytes bytes); saved
    kCmdGetOlder = 21,   // a pass id (2): the reply is kTypeGateOlder, after waiting passes
    kCmdGetSaved = 22,   // a place (4), 0: the newest: the reply is kTypeGateSaved, once no pass waits. Its owner's
    kCmdClearSaved = 23, // the area's id (2), a place (4): forget the saved laps up to it. Its owner's, not in a race
    kCmdTime = 24,       // the timer's boot (2) and ms (4), UTC then in seconds (4), walltime::From: only for the date of its saved laps. Its owner's
    kCmdGetModes = 25,   // a place (4), 0: the newest: the reply is kTypeGateModes, else as kCmdGetSaved. Its owner's
    kCmdNear = 26,       // the timer's ms (4), and ms (2): from then on at air::kNear, for as long as its polls are at most so far apart (timer_end.h); 0: back once this is answered. Its owner's
    kCmdListen = 27,     // 1: listen for who flies (who_flies.h), 0: no more; until a restart, and not while a race runs
    kCmdGetHeard = 28,   // the reply is kTypeGateHeard, after waiting passes
    kCmdOnlyOwn = 29,    // 1: nobody but its owner may use it (keeper.h), 0: anybody; saved. Its owner's
    kCmdMove = 30,       // a channel of a pair's (pair_record.h): its owner's pair is there from now on, once this is answered; saved. Its owner's, not in a race or while passes wait
    kCmdLast = kCmdMove,
    // Firmware updates (ota_proto.h), a block of their own so the commands
    // above can grow: each is answered with kTypeGateOta.
    kCmdOtaInfo = 0x40,    // the update state
    kCmdOtaBegin = 0x41,   // the manifest (ota::kManifestBytes)
    kCmdOtaFast = 0x42,    // the fast modulation (ota::fastArgs)
    kCmdOtaCommit = 0x43,  // start the new image
    kCmdOtaAbort = 0x44,   // leave update mode
    kCmdOtaConfirm = 0x45, // keep the running image (it is on trial)
};
// A poll for the seats without a command's number, which no link sends: a
// search asks so for timers from before pairing. It changes nothing in them.
// Others do not answer it.
struct Poll;
bool asksOlder(const Poll& p);
void askOlder(Poll& p);
inline bool otaCmd(uint8_t c) { return c >= kCmdOtaInfo && c <= kCmdOtaConfirm; }

// Why the timer did not carry out a command it took (kTypeStatus). A timer
// that says none of it (older) confirms a command it refuses all the same.
enum class Refusal : uint8_t {
    None = 0,
    Unknown,         // a command this timer does not know
    BadArgs,         // arguments out of range
    RoundOn,         // a round is staged or runs
    LapRFRace,       // a LapRF client runs a race
    NotOnBattery,
    Updating,        // in update mode only update commands are taken
    PassesWaiting,   // passes the base station does not have yet would be lost
    Failed,          // it did not work: may do so later
    AnotherRound,    // a stop, and another round is staged or runs than the one it names
    NotTuned,        // a calibration, and pass detection is not in mode tuned
    Borrowed,        // only its owner may (forGuests)
};
const char* refusalText(Refusal r);

// Whether a guest (keeper.h) may give this command: rounds, seats, the search
// for a channel and what it takes to follow the timer. All else is its owner's.
bool forGuests(uint8_t cmd);

constexpr uint16_t kNewestFirst = 1;   // a poll's ack without a boot; 0 from an older base station

enum Race : uint8_t { kRaceStopped = 0, kRaceStaging = 1, kRaceRunning = 2 };

struct Poll {
    uint16_t net = 0, boot = 0, ack = 0;
    uint8_t cmdSeq = 0, cmd = kCmdNone;
    uint8_t argLen = 0;
    uint8_t args[kMaxArgs] = {};
};
// Laps from the timer's flash (lap_store.h), or its power modes, the newest first: records that
// lie side by side, the first at first, each next one at the place before it.
constexpr unsigned kSavedPerReply = 4;
struct SavedPage {
    laps::Place before = 0;   // as asked
    uint16_t area = 0;
    bool clearing = false;    // cleared laps are not all overwritten yet
    bool missing = false;     // some of this start wait for room, or never got it
    laps::Place first = 0;
    uint8_t count = 0;        // 0: there is none before that place
    laps::Record records[kSavedPerReply];
};
// The arguments of kCmdGetSaved or kCmdGetModes, and of kCmdClearSaved; false if not of that command.
bool savedArgs(const Poll& p, laps::Place* before);
constexpr size_t kClearSavedArgs = 6;
void clearSavedArgs(uint16_t area, laps::Place upTo, uint8_t (&out)[kClearSavedArgs]);
bool clearSavedArgs(const Poll& p, uint16_t* area, laps::Place* upTo);
// Of kCmdTime, from and to a Kind::Date record.
constexpr size_t kTimeArgs = 11;
void timeArgs(const laps::Record& date, uint8_t (&out)[kTimeArgs]);
bool timeArgs(const Poll& p, laps::Record* date);
constexpr size_t kNearArgs = 6;
void nearArgs(uint32_t fromMs, uint16_t holdMs, uint8_t (&out)[kNearArgs]);
bool nearArgs(const Poll& p, uint32_t* fromMs, uint16_t* holdMs);

// The timer's race session, for kTypeGateRace and the status.
struct RaceView {
    racelogic::State state = racelogic::State::Idle;
    racelogic::Format format;
    uint32_t nextMs = 0;
    unsigned count = 0;
    const racelogic::Round* rounds = nullptr;   // count of them, the oldest first
    uint32_t changes = 0;
    uint8_t id = 1;
};
// raceSum: 1-255 from the session's change count.
inline uint8_t raceSum(uint32_t changes) { return (uint8_t)(changes % 255 + 1); }

struct Pass {
    uint16_t id = 0;
    uint8_t seat = 0;
    uint32_t ms = 0;
    uint16_t peak = 0;
    uint16_t mhz = 0;   // the seat's channel then, at the timer alone: not in a reply
};

struct Slot {
    bool on = false;
    uint16_t mhz = 0, threshold = 0;
    bool owners = false;   // to a guest: one of the owner's that is on, not to be taken without need
};
// A checksum of all seats, 1-255: a change made at the timer (its page,
// LapRF) shows in the status, and the base reads the seats again.
uint8_t seatsSum(const Slot (&slots)[kSeats]);

// Pass detection as it travels: levels, sens and drop in 16 wire units.
struct DetectSeat {
    bool own = false, adapt = false;
    detect::SeatState state = detect::SeatState::Off;
    uint8_t held = 0;
    bool atThreshold = false;   // detect::SeatView: enter is the seat's threshold, which the seats carry exactly
    detect::Cal cal = detect::Cal::Idle;
    // A level of 0: unknown. exit is heldTop where atThreshold is not set.
    uint8_t sens = 0, enter = 0, exit = 0, floor = 0, peak = 0;
};
struct Detect {
    detect::Mode mode = detect::Mode::Manual;
    bool linked = false, adapt = false;
    uint8_t sens = 0, drop = 0;   // detect::Common
    DetectSeat seats[kSeats];
};
Detect packDetect(const detect::Common& common, const detect::SeatView (&views)[kSeats]);
detect::Common commonSettings(const Detect& d);
detect::SeatView seatView(const DetectSeat& s);
// Whether b says something a page should hear of: a setting, a calibration
// step, or a level more than 1 dB away.
bool detectDiffers(const Detect& a, const Detect& b);

// who::View::Item::sinceMs of a kTypeGateHeard, from what it carries; nowMs is
// the timer's clock now. Of one that came less than 36 hours ago.
uint32_t heardSince(uint32_t sent, uint32_t nowMs);

// The name in a kTypeGateLent, at most (pairing::kOwnerBytes).
constexpr size_t kLentName = 24;
constexpr uint8_t kLentOther = 1;   // instead of those seats, to a guest: another guest has it, not its owner

// What the timer reports; filled by the caller for each reply.
struct State {
    uint32_t nowMs = 0, raceStartMs = 0;
    uint8_t race = kRaceStopped;
    uint8_t seatsOn = 0;
    int8_t pollRssi = 0;
    int8_t pollSnrQ = 0;     // the poll's SNR in quarter dB
    uint8_t pollsHeard = 0;  // polls for this timer heard since it started, the low byte
    bool countsBad = false;               // the two below are known
    uint8_t badCrc = 0, badHeader = 0;    // packets heard with one since it started, the low byte
    uint16_t levels[kSeats] = {};   // each seat's signal now, in LapRF units (0-4095)
    // False while the seats are unknown or a change to them is not applied
    // yet: a seat request is then left unanswered, and the base asks again.
    bool slotsCurrent = false;
    Slot slots[kSeats];
    hw::Power power;
    hw::GpsBrief gps;
    hw::SavingSettings saving;
    // False while pass detection is unknown or a change to it is not applied
    // yet: a request for it is then left unanswered, and the base asks again.
    bool detectCurrent = false;
    Detect detect;
    find::View find;
    who::View heard;
    ota::Info ota;   // the answer to an update command
    RaceView session;
    uint64_t utcMs = 0;   // UTC at nowMs, 0 unknown
    bool utcNtp = false;  // from a time server, not the GPS
    hw::Opt<bool> receiverStopped;   // the 5.8 GHz receiver: no pass can be seen
    bool resting = false;            // rest::active()
    bool givesSaved = false;         // laps are saved on its flash, and this base station may have them
    uint8_t savedAt = 0xFF;          // the last byte of their newest place, 255: none
    bool givesModes = false;            // the same of its power modes
    bool goesNear = false;              // takes kCmdNear now
    const SavedPage* saved = nullptr;   // the answer to kCmdGetSaved or kCmdGetModes, once read
};

struct Reply {
    uint8_t type = 0;
    uint16_t net = 0, boot = 0;
    uint8_t cmdAck = 0, race = 0;
    // kTypeStatus
    uint32_t nowMs = 0, raceStartMs = 0;
    uint8_t seatsOn = 0, waiting = 0;
    int8_t pollRssi = 0;
    bool haveLevels = false;
    uint16_t levels[kSeats] = {};   // to 16 units
    uint8_t seatsSum = 0;           // 0: unknown, or an older timer
    bool havePollLink = false;      // the two below; not from an older timer
    int8_t pollSnrQ = 0;
    uint8_t pollsHeard = 0;
    bool haveBad = false;           // the two below; not from an older timer
    uint8_t badCrc = 0, badHeader = 0;
    bool havePower = false;         // power and GPS; not from an older timer
    hw::Power power;                // what the status carries; mains voltages unknown
    hw::GpsBrief gps;
    bool haveSaving = false;        // not from an older timer, nor out of range
    hw::SavingSettings saving;
    bool haveRace = false;          // the two below; not from an older timer
    uint8_t raceSum = 0;
    uint64_t utcMs = 0;             // UTC at nowMs, 0 unknown
    bool haveRefused = false;       // the ones below; not from an older timer
    uint8_t refusedSeq = 0;         // the last command refused, 0 none
    Refusal refused = Refusal::None;
    hw::Opt<bool> receiverStopped;
    bool resting = false;
    bool givesSaved = false;        // answers kCmdGetSaved
    uint8_t savedAt = 0;            // the last byte of its newest place, 255: none
    bool givesModes = false;        // answers kCmdGetModes
    bool goesNear = false;          // takes kCmdNear
    bool listens = false;           // answers kCmdListen; then heard has on and changes
    SavedPage saved;                // kTypeGateSaved and kTypeGateModes
    bool olderKept = false;
    bool givesOlder = false;        // answers kCmdGetOlder
    uint8_t neighbours = 0;   // other sets the timer hears, 7: or more
    bool utcNtp = false;
    // kTypeStatus and kTypeGateDetect; 0: unknown, or an older timer
    uint8_t detectSum = 0;
    // kTypeGateDetect (first below): the shared set and seats from first
    Detect detect;
    // kTypeGateFind
    find::View find;
    // kTypeGateHeard, and what of it a status has
    who::View heard;
    // kTypePasses and kTypeGateOlder
    uint8_t count = 0;
    Pass passes[kPassesPerReply];
    // kTypeSlots
    uint8_t first = 0;
    Slot slots[kSlotsPerReply];
    // kTypeGateOta
    ota::Info ota;
    // kTypeGateLent: its guest, or its owner, by the name they gave, "" without one
    char lentTo[kLentName + 1] = "";
    bool lentMore = false;   // lentOff is known. An older timer is back by itself, or not at all without a kCmdTake
    uint8_t lentOff = 0;     // the owner's seats that are not on now, a bit each
    // kTypeGateRace: the session (first kRaceHeader) or rounds from index first
    uint8_t session = 0;
    racelogic::State raceState = racelogic::State::Idle;
    racelogic::Format format;
    uint32_t nextMs = 0;
    uint8_t roundCount = 0;
    racelogic::Round rounds[kRoundsPerReply];
};

// Base station side. Returns the packet size, 0 if args do not fit.
size_t encodePoll(const Poll& p, uint16_t seq, uint8_t* out, size_t cap);
// False for a packet that is not a reply of this format.
bool decodeReply(const lorapkt::Packet& in, Reply& out);
// Timer side.
size_t encodeLent(uint16_t net, uint16_t boot, uint8_t race, const char* to, uint8_t off, uint16_t seq, uint8_t* out, size_t cap);
bool decodePoll(const lorapkt::Packet& in, Poll& out);

struct SetSlot {
    uint8_t seat;
    bool on;
    uint16_t mhz, threshold;
    int gain;   // -1: unchanged
};
// The arguments of kCmdSetSlot; false if out of range.
bool setSlotArgs(const Poll& p, SetSlot& out);
bool raceStartDelay(const Poll& p, uint16_t* ms);
// A final's laps (1-50) from kCmdRaceStart, 0 for an ordinary round.
uint8_t raceStartFinalLaps(const Poll& p);
// The start of the round kCmdRaceStop is for; false if it names none.
bool raceStopStart(const Poll& p, uint32_t* startMs);
constexpr size_t kDetectArgs = 9;
void detectArgs(const detect::Change& c, uint8_t (&out)[kDetectArgs]);
// The arguments of kCmdDetect or kCmdCalibrate as the change to apply; false
// if not one of them or out of range.
bool detectChange(const Poll& p, detect::Change& out);
constexpr size_t kCalibrateArgs = 2;
void calibrateArgs(const detect::Change& c, uint8_t (&out)[kCalibrateArgs]);
constexpr size_t kRaceFormatArgs = 9;
void raceFormatArgs(const racelogic::Format& f, uint8_t (&out)[kRaceFormatArgs]);
// The arguments of kCmdRaceFormat; false if out of range (racelogic::valid).
bool raceFormatArgs(const Poll& p, racelogic::Format& out);
constexpr size_t kPowerArgs = 5;
void powerArgs(const hw::PowerSettings& s, uint8_t (&out)[kPowerArgs]);
// The arguments of kCmdPower; false if out of range (powerlogic::valid).
bool powerArgs(const Poll& p, hw::PowerSettings& out);
constexpr size_t kSavingArgs = 3;
// Out of range values are carried as they are: savingArgs(Poll) refuses them.
void savingArgs(const hw::SavingSettings& s, uint8_t (&out)[kSavingArgs]);
// The arguments of kCmdSaving; false if out of range (saving::valid).
bool savingArgs(const Poll& p, hw::SavingSettings& out);

// Whose a packet is, as it was on the air: the type and the net stand open in
// every version (seal.h). 0 for one of no set: a test's, and those of a
// pairing and of a search for timers, also from before pairing (asksOlder).
uint16_t netOnAir(const uint8_t* air, size_t n);

// The timer's end of the link: the passes not yet confirmed and the last
// command carried out. Not thread-safe: the caller serialises it.
class Station {
public:
    // Passes held while the base is away: a long race's worth, ~12 bytes each.
    static constexpr unsigned kKept = 256;
    static_assert(65536 % kKept == 0, "ids index the ring across their wrap");

    Station(uint16_t net, uint16_t boot) : net_(net), boot_(boot ? boot : 1) {}
    uint16_t net() const { return net_; }
    uint16_t boot() const { return boot_; }

    // Another base station from now on. A guest's: it may have the passes from
    // here on only. Else it is the owner's again: it may have all still kept,
    // and those of the guest's time it has not had.
    void serve(bool guest);
    // A pass from the timing chain. When kKept passes wait, the oldest goes.
    void addPass(uint8_t seat, uint32_t ms, uint16_t peak, uint16_t mhz = 0);
    // A poll for this network: takes its ack. True if its command is new
    // and must be carried out now (then call done(), even if it failed). A
    // base station that has just started (it names no boot) gets the newest
    // passes once more and any no base station has had, and asks for those
    // before them (kCmdGetOlder), so that a new pass does not wait behind the
    // old. An older base station cannot ask: it gets all still kept, but
    // while a race runs only those from raceFromMs on, the last before it and
    // any not had. The status says that there are more (olderKept). A race
    // start naming another boot is not carried out.
    bool accept(const Poll& p, const uint32_t* raceFromMs = nullptr);
    // A packet as it was on the air that was not for this timer: if another
    // set's, the statuses count it for kNeighbourMs (Reply::neighbours).
    void overhear(const uint8_t* air, size_t n, uint32_t nowMs);
    // Whether the reply to p can be the one its command asks for: else the
    // command is not done yet, and the base station sends it again.
    bool answers(const Poll& p, const State& s) const;
    void done(const Poll& p) { cmdAck_ = p.cmdSeq; }
    // The command was not carried out, and why; the next status says so.
    // done() goes with it.
    void refuse(const Poll& p, Refusal why) {
        refusedSeq_ = p.cmdSeq;
        refused_ = why;
    }
    // The reply to p: the update state to an update command, slots if
    // asked for and current, else waiting passes, else the race session or
    // pass detection if asked for, else status when due, else idle. Passes
    // given again come after those two and a status with news. After
    // kPassesBeforeNews replies with passes that status goes first, and after
    // kPassesBeforeStatus any.
    size_t reply(const Poll& p, const State& s, uint16_t seq, uint8_t* out, size_t cap);

    unsigned waiting() const { return (uint16_t)(next_ - first_); }
    // The next pass's number, and one of those before it: null once it is no longer kept.
    uint16_t next() const { return next_; }
    const Pass* kept(uint16_t id) const {
        const uint16_t back = (uint16_t)(next_ - id);
        return back && back <= (uint16_t)(next_ - oldest()) ? &kept_[id % kKept] : nullptr;
    }
    uint32_t dropped() const { return dropped_; }
    // Whether the oldest pass waiting is one a base station had before.
    bool again() const { return waiting() && (int16_t)(confirmed_ - first_) >= 0; }
    // Passes waiting that no base station has had: a restart loses them.
    unsigned unsent() const { return (uint16_t)(next_ - (again() ? confirmed_ + 1 : first_)); }

private:
    uint16_t oldest() const { return (uint16_t)(next_ - (full_ ? kKept : next_ - 1u)); }   // id of the oldest in kept_
    // The oldest one the base station may have.
    uint16_t given() const { return since_ && (uint16_t)(next_ - from_) < (uint16_t)(next_ - oldest()) ? from_ : oldest(); }

    uint16_t net_, boot_;
    uint8_t cmdAck_ = 0;
    uint8_t refusedSeq_ = 0;
    Refusal refused_ = Refusal::None;
    uint16_t next_ = 1;    // id of the next pass
    uint16_t first_ = 1;   // oldest id not yet confirmed
    uint32_t dropped_ = 0;
    bool olderKept_ = false;    // see accept()
    struct {
        uint16_t net = 0;       // 0: free
        uint32_t ms = 0;
    } others_[7];               // sets overheard, and when last
    bool full_ = false;         // every place in kept_ holds a pass
    uint16_t confirmed_ = 0;    // the newest id a base station has confirmed
    bool since_ = false;        // a guest, and passes from before that are still kept: from_ is the first since
    uint16_t from_ = 0;
    uint16_t ownerHas_ = 0;     // confirmed_, before the guest
    bool ownerOlder_ = false;   // olderKept_, before the guest: its owner may not have read them all yet
    bool guest_ = false;
    Pass kept_[kKept];
    // What the last status said that the base acts on, and when it is due.
    struct Said {
        uint8_t race = 0xFF, seatsOn = 0, seatsSum = 0, raceSum = 0, refusedSeq = 0, health = 0, detectSum = 0, heard = 0;
        uint32_t raceStartMs = 0;
        bool operator!=(const Said& o) const {
            return race != o.race || seatsOn != o.seatsOn || seatsSum != o.seatsSum || raceSum != o.raceSum ||
                   raceStartMs != o.raceStartMs || refusedSeq != o.refusedSeq || health != o.health ||
                   detectSum != o.detectSum || heard != o.heard;
        }
    } said_;
    unsigned statusLeft_ = 0, sinceStatus_ = 0;
    unsigned passesFirst_ = 0;   // replies with passes since the last status
    // Pass detection as last reported: held until it differs enough
    // (detectDiffers), so the noise floor's wander does not make the base
    // station read it again and again.
    Detect detect_;
    uint32_t detectChanges_ = 0;   // 0: none held yet
};

}  // namespace gate
