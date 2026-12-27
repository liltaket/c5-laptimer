// Pass detection for the timer's seats: when each pass happened. The LapRF
// core hands it every reading (laprf::PassFinder) and reports what it finds.
// No ESP-IDF in here: the PC tests (test/test_detect.cpp,
// test/test_detect_modes.cpp) drive this exact code.
//
// Levels are LapRF wire units, 64 per dB.
//
// Three modes, for all seats:
// - Manual, the default: a pass starts above the seat's LapRF threshold
//   (LiveTime's or the page's t=) and ends drop under it. That can be on the
//   way to the top, or at a fade: so it is handed over kAfterTopUs after the
//   top, or once the signal is gone, with the time of the whole top
//   (pass_shape.h). More of them until then are the same pass. One much weaker
//   than the seat's usual ones waits for a stronger one, and a drone that
//   stays by the gate gives one, not many (pass_judge.h).
// - Auto: no setting at all (auto_finder.h). The first passes of a seat are
//   handed over late, once a later one shows that they were passes.
// - Tuned: as Auto, but the passes' usual top is known from the start, from a
//   fly-through (calibrate) or as a value (setPeak), so they count at once;
//   and a seat can set how far under it a pass may be (sens), and whether it
//   follows the passes (adapt). A seat without a known top is as in Auto.
// In Manual the Auto finder also follows the signal, and when it finds other
// passes the seat says so (SeatState::Unsure). So it does when the noise lies
// over the level where a pass ends: then none ever counts.
//
// A new channel or gain on a seat makes its known top worthless: it is
// forgotten, also when LiveTime does it by loading its own settings.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "auto_finder.h"
#include "laprf_usb.h"
#include "pass_judge.h"
#include "pass_shape.h"

namespace detect {

constexpr unsigned kSeats = laprf::kSeats;
constexpr float kDb = 64.0f;   // wire units per dB
constexpr float kNoLevel = 4096;   // over every reading

// Settings ranges, wire units. kDefaultDrop is the pass end the LapRF core
// used before this module, so a timer keeps its behaviour.
constexpr uint16_t kDefaultSens = (uint16_t)AutoFinder::kUnder, kMinSens = 64, kMaxSens = 2560;
constexpr uint16_t kDefaultDrop = 160, kMinDrop = 16, kMaxDrop = 2048;

// Manual waits this long after a pass's top, for the rest of it, and no longer
// than kWaitUs after the highest reading it had when it ended.
constexpr uint64_t kAfterTopUs = 500000, kWaitUs = 2500000;
static_assert(AutoFinder::kGapUs > kWaitUs);

constexpr uint32_t kFloorFallUs = 500000;   // time constant down
constexpr uint32_t kFloorRiseUs = 4000000 / 64;   // for each unit up: a quarter of a dB a second
// A fly-through takes a while to come: every pilot has to power the drone, get
// video, arm and fly.
constexpr uint64_t kFlyCalUs = 180000000;
constexpr uint64_t kLeakFreshUs = 50000;    // how old another seat's reading may be, to be compared with
constexpr uint64_t kSaveRetryUs = 5000000;
// Unsure: this many laps in a row found otherwise than by the Auto finder.
constexpr uint8_t kUnsureLaps = 2;
constexpr uint64_t kSamePassUs = 1000000;
// Manual: a crossing shorter than this is a flutter over the threshold on the
// way up to a top or down from it, and has that top's time. Not on the way
// down when it is at most kAlikeTop under the top, wire units (3 dB): a pass.
constexpr uint64_t kFlutterUs = 100000;
constexpr int kAlikeTop = 3 * 64;
// A pass held back from this long before a LiveTime race is not one of it.
// The race state can reach the timer late, over the radio link.
constexpr uint64_t kBeforeRaceUs = 2000000;

enum class Mode : uint8_t { Manual, Auto, Tuned };
const char* modeName(Mode m);

// A seat's set for Tuned.
struct Settings {
    bool adapt = true;    // the usual top follows the passes
    uint16_t sens = kDefaultSens;
    bool valid() const { return sens >= kMinSens && sens <= kMaxSens; }
};

// What holds for every seat.
struct Common {
    Mode mode = Mode::Manual;
    bool linked = true;   // every seat follows `set`
    Settings set;
    uint16_t drop = kDefaultDrop;   // Manual's pass end, under the threshold
};

// How the seat's passes are found: Learning holds them back so far; Unsure,
// the mode misses passes or finds others than there seem to be.
enum class SeatState : uint8_t { Off, Learning, Ok, Unsure };
const char* stateName(SeatState s);   // nullptr for Off, a seat without readings

enum class Cal : uint8_t { Idle, Fly, Done, Failed };   // Failed: no fly-through came
enum class Step : uint8_t { Fly, Cancel };
// A change from the page or a base station (detect_json.h): the fields in
// `has` only, applied to what the finder holds then.
struct Change {
    enum : uint8_t { kLinked = 1, kOwn = 2, kMode = 4, kAdapt = 8, kSens = 16, kDrop = 32, kPeak = 64 };
    bool calibrate;   // a calibration step on `seats`; else settings
    int8_t seat;      // settings: -1 the shared set, else the seat's own
    uint8_t has;
    bool linked, own, adapt;
    Mode mode;
    uint16_t sens, drop, peak;
    uint8_t seats;    // bit per seat
    Step step;
    // Not while a race runs: it would change how its passes are found.
    bool notInRace() const { return calibrate ? step != Step::Cancel : (has & kMode) != 0; }
};

const char* calName(Cal c);

// One seat as the page shows it. Values that are not known yet are NaN.
struct SeatView {
    bool own;
    Settings set;        // its own set (in force when own and not linked)
    SeatState state;
    uint8_t held;        // humps held back that can still be passes
    float heldTop;       // the newest one's top, NaN without
    // In force now. Manual: the start and the end. Else the lowest top that
    // counts, NaN while learning, and no end.
    float enter, exit;
    bool atThreshold;    // enter is the seat's LapRF threshold
    float floor, peak;   // the noise, and the passes' usual top
    Cal cal;
    bool hasCalAt;
    uint64_t calAtUs;
};

// Optional store for the settings and calibration.
class Store {
public:
    virtual ~Store() {}
    virtual bool load(uint8_t* data, size_t size) = 0;
    virtual bool save(const uint8_t* data, size_t size) = 0;
    // The pass end saved before this module (wire units), used once when
    // nothing is stored yet.
    virtual bool loadLegacyDrop(uint16_t* wire) {
        (void)wire;
        return false;
    }
};

constexpr size_t kStoredSize = 1 + 1 + 3 + 2 + kSeats * 6 + 2;

class Detector : public laprf::PassFinder {
public:
    explicit Detector(Store* store = nullptr) : store_(store) {}
    // Defaults, then what the store holds.
    void begin();

    const Common& common() const { return common_; }
    Mode mode() const { return common_.mode; }
    bool linked() const { return common_.linked; }
    const Settings& shared() const { return common_.set; }
    // Starts every seat anew: a pass under way and what was learned are
    // forgotten, a calibration ends.
    void setMode(Mode m);
    // The set in force for a seat.
    const Settings& settings(unsigned seat) const;
    // Linked: every seat follows the shared set; linking ends every seat's
    // own set.
    void setLinked(bool linked);
    bool setShared(const Settings& s);   // false (no change) out of range
    bool setDrop(uint16_t drop);         // likewise
    // A seat's own set starts as a copy of the shared one, and unlinks.
    bool setOwn(unsigned seat, bool own);
    // The seat's own set (in force while it is own); false out of range.
    bool setOwnSettings(unsigned seat, const Settings& s);
    // A known usual top, e.g. from a pilot's profile; 0 forgets it.
    bool setPeak(unsigned seat, uint16_t wire);
    // seatMask: bit per seat. Fly takes each seat's next pass as its
    // fly-through; Cancel ends that. False (and nothing done) for Fly
    // outside Tuned.
    bool calibrate(uint8_t seatMask, Step step, uint64_t nowUs);
    // False if a value was out of range (the rest still applied), or for a
    // calibration the mode has none of.
    bool apply(const Change& c, uint64_t nowUs);
    // Every scan step: the calibration's timeout, and saving. maySave false holds
    // a save back (a race runs): writing the flash stalls the scan. In a race
    // Auto and Tuned also take a drone's start near the gate for its first pass.
    // liveTime: a LapRF client runs a race: from its start on, no pass from
    // before it is handed over late.
    void tick(uint64_t nowUs, bool maySave = true, bool liveTime = false);
    // A guest has the timer: from now on only what held at true is saved, and
    // with false it holds again. A guest's channel would else make the owner's
    // calibration forgotten for good (retuned()). The same twice does nothing.
    void guest(bool on);

    SeatView view(unsigned seat) const;
    // Bit per seat with passes from sinceUs on that are held back, and may
    // still be handed over.
    uint8_t holding(uint64_t sinceUs, uint64_t nowUs) const;
    // Saves the store refused (they are tried again kSaveRetryUs later).
    uint32_t saveFailures() const { return saveFailures_; }

    // laprf::PassFinder
    bool sample(unsigned seat, uint16_t wire, uint64_t tUs, float threshold, laprf::PassFinder::Pass* out) override;
    void stop(unsigned seat, bool armed) override;
    void retuned(unsigned seat) override;
    float enter(unsigned seat, float threshold) const override;
    bool last(unsigned seat, laprf::PassFinder::Pass* out) override;
    bool usesThreshold() const override { return common_.mode == Mode::Manual; }

private:
    // Widest first, for no gaps.
    struct Seat {
        AutoFinder finder;     // in every mode
        Shape shape;           // the hump under way
        PassJudge judge;       // Manual
        uint64_t lastUs = 0;
        // Manual: the highest reading, first and last; its last pass since
        // the finder's last one.
        uint64_t topFirstUs = 0, topLastUs = 0;
        uint64_t foundUs = 0;
        uint64_t waitUs = 0;   // Manual's pass that waits for its time: its highest reading
        uint64_t crossUs = 0;  // when the crossing began
        uint64_t waitFromUs = 0;   // when the crossing of the pass that waits began
        uint64_t timedUs = 0;  // the top of the hump that gave a pass its time last
        uint64_t calStartUs = 0, calAtUs = 0;
        float threshold = 0;   // the LapRF threshold last seen
        float floor = 0;       // the noise, while hasFloor
        Settings set;
        uint16_t last = 0;
        uint16_t known = 0;    // the usual top from the fly-through or setPeak, 0 none
        uint16_t top = 0;      // Manual's highest reading
        uint16_t waitTop = 0;  // of the pass that waits
        uint8_t found = 0;     // Manual's passes since the finder's last one
        uint8_t offLaps = 0;   // laps in a row that the finder found otherwise
        Cal cal = Cal::Idle;
        bool own = false, sampled = false, hasFloor = false, hasCalAt = false;
        bool crossing = false, armed = true;   // Manual
        enum class Wait : uint8_t { No, Flutter, Pass } waits = Wait::No;   // the pass that waits: its crossing was shorter than kFlutterUs, or not
        bool fresh = false, waitFresh = false;   // the drone came from away: for the crossing, and the pass that waits
    };

    Store* store_;
    Common common_;
    bool round_ = false;        // a race runs
    bool liveTime_ = false;
    uint64_t liveTimeUs_ = 0;   // since then
    Seat seats_[kSeats];
    bool dirty_ = false;
    bool saveFailed_ = false;
    uint64_t failedSaveUs_ = 0;
    uint32_t saveFailures_ = 0;
    bool guest_ = false;
    uint8_t owners_[kStoredSize];   // while guest_, as it is stored

    float exitFor(float threshold) const;
    void trackFloor(Seat& s, uint32_t dtUs);
    uint16_t strongestOther(const Seat& s, uint64_t tUs) const;
    bool sampleManual(Seat& s, uint16_t wire, uint64_t tUs, laprf::PassFinder::Pass* out);
    bool waiting(const Seat& s, uint64_t nowUs) const {
        return s.waits != Seat::Wait::No && nowUs - s.waitUs < (s.waits == Seat::Wait::Flutter ? kWaitUs : kAfterTopUs);
    }
    bool timed(Seat& s, uint64_t tUs, laprf::PassFinder::Pass* out);
    void handOver(Seat& s, laprf::PassFinder::Pass* out);
    bool fromBefore(uint64_t us) const { return liveTime_ && us + kBeforeRaceUs < liveTimeUs_; }
    bool sampleFinder(Seat& s, uint16_t wire, uint64_t tUs, uint32_t sinceUs, laprf::PassFinder::Pass* out);
    void agree(Seat& s, const AutoFinder::Pass& p);
    SeatState stateOf(const Seat& s) const;
    void clear(Seat& s);
    void serialize(uint8_t* out) const;   // kStoredSize bytes
    // What is stored of a seat.
    struct Kept {
        bool own;
        Settings set;
        uint16_t known;
    };
    static bool read(const uint8_t* in, Common* common, Kept (&seats)[kSeats]);
    bool restore(const uint8_t* in);
};

}  // namespace detect
