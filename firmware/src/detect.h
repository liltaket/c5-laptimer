// Pass detection for the timer's seats: where a pass starts and ends, when
// it happened and how sure it is, with the noise floor and each seat's peak
// learned along the way (calibration). The LapRF core hands it every reading
// (laprf::PassFinder) and reports what it finds. No ESP-IDF in here: the PC
// tests (test/test_detect.cpp) drive this exact code.
//
// Levels are LapRF wire units, 64 per dB.
//
// Per seat:
// - The floor follows the noise: down quickly, up at most kFloorRisePerS,
//   frozen during a pass, and never more than kFloorMaxRise above a
//   calibrated floor.
// - The peak comes from a fly-through (calibrate Fly) or a known value
//   (setPeak), then follows confident passes when adapt is on: at most
//   kPeakStep per pass and kPeakRange from the calibrated peak.
// - Auto: a pass starts sens below the peak and ends drop below its start,
//   at least kMinEnterOverFloor and kMinExitOverFloor above the floor.
//   A peak that is only learned from passes never moves the start above the
//   seat's LapRF threshold (LiveTime's or the page's t=): one close first
//   pass must not hide the wider ones after it. Without a peak yet, or with
//   auto off, a pass starts at that threshold.
// - A dip below the end that rises above the start again within kMergeUs is
//   the same pass (multipath, a low pass under the gate). Less than
//   kMinPassUs over the start is no pass (a spike).
// - The pass time is the centroid of the pass above its start, weighted by
//   the height over it, not the time of its single highest reading. Of a
//   drone that waits by the gate before its pass, or lands there after it,
//   only the time near the top counts (kTopUs).
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "laprf_usb.h"

namespace detect {

constexpr unsigned kSeats = laprf::kSeats;
constexpr float kDb = 64.0f;   // wire units per dB

// Settings ranges, wire units. kDefaultDrop is the pass end the LapRF core
// used before this module, so a timer keeps its behaviour.
constexpr uint16_t kDefaultSens = 640, kMinSens = 64, kMaxSens = 2560;
constexpr uint16_t kDefaultDrop = 160, kMinDrop = 16, kMaxDrop = 2048;

constexpr float kMinEnterOverFloor = 6 * kDb;
constexpr float kMinExitOverFloor = 3 * kDb;
constexpr uint64_t kMergeUs = 300000;
constexpr uint64_t kMinPassUs = 30000;
constexpr uint64_t kLongPassUs = 3000000;   // longer: a drone parked near the gate
constexpr float kFloorFallUs = 500000;      // time constant down
constexpr float kFloorRisePerS = 0.25f * kDb;
constexpr float kFloorMaxRise = 8 * kDb;
constexpr float kPeakStep = 1.5f * kDb;
constexpr float kPeakRange = 8 * kDb;
constexpr uint8_t kLearnConfidence = 60;    // only passes this sure move the peak
// How far from its highest reading a pass counts for its time.
constexpr uint64_t kTopUs = 750000;
constexpr float kTopDb = 3 * kDb;           // a pass's top, whatever was outside of it
// Calibration. The floor step goes on to the fly-through by itself.
constexpr uint64_t kFloorCalUs = 2000000;
constexpr float kFloorCalSpread = 6 * kDb;  // more above the mean: a transmitter is on
// Counted from the floor step's end: every pilot has to power the drone, get
// video, arm and fly through.
constexpr uint64_t kFlyCalUs = 180000000;
constexpr float kFlyMinHeight = 12 * kDb;   // a fly-through rises at least this over the floor
// Longer over half its height is no fly-through: a transmitter turned on or
// carried around beside the timer. The step waits on for a real one.
constexpr uint64_t kFlyMaxUs = 5000000;
// Another seat this much stronger at the same moment: its drone leaks into
// this channel, or into the reading (measured in the meter: 36-41 dB down
// one Raceband channel away).
constexpr float kLeakDb = 30 * kDb;
constexpr uint64_t kLeakFreshUs = 50000;    // how old the other seat's reading may be
constexpr uint64_t kSaveRetryUs = 5000000;
// A pass's points for its time, decimated two to one when full.
constexpr unsigned kPoints = 32;

struct Settings {
    bool autoOn = true;   // the start follows the floor and peak
    bool adapt = true;    // the peak follows the passes
    uint16_t sens = kDefaultSens;
    uint16_t drop = kDefaultDrop;
    bool valid() const { return sens >= kMinSens && sens <= kMaxSens && drop >= kMinDrop && drop <= kMaxDrop; }
};

enum class Cal : uint8_t { Idle, Floor, Fly, Done, Failed };
enum class CalError : uint8_t { None, Signal, Timeout };
enum class Step : uint8_t { Floor, Fly, Cancel };
// A change from the page or a base station (detect_json.h): the fields in
// `has` only, applied to what the finder holds then.
struct Change {
    enum : uint8_t { kLinked = 1, kOwn = 2, kAuto = 4, kAdapt = 8, kSens = 16, kDrop = 32, kPeak = 64 };
    bool calibrate;   // a calibration step on `seats`; else settings
    int8_t seat;      // settings: -1 the shared set, else the seat's own
    uint8_t has;
    bool linked, own, autoOn, adapt;
    uint16_t sens, drop, peak;
    uint8_t seats;    // bit per seat
    Step step;
};

const char* calName(Cal c);
const char* calErrorName(CalError e);   // nullptr for None

// One seat as the page shows it. Values that are not known yet are NaN.
struct SeatView {
    bool own;
    Settings set;        // its own set (in force when own and not linked)
    float enter, exit;   // in force now
    bool atThreshold;    // enter is the seat's LapRF threshold, not from the peak or the floor
    float floor, peak;
    Cal cal;
    CalError error;
    bool hasCalAt;
    uint64_t calAtUs;
    uint8_t lastConfidence;   // of the last pass found, 0 before one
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

constexpr size_t kStoredSize = 1 + 1 + 5 + kSeats * 10 + 2;

class Detector : public laprf::PassFinder {
public:
    explicit Detector(Store* store = nullptr) : store_(store) {}
    // Defaults, then what the store holds.
    void begin();

    bool linked() const { return linked_; }
    const Settings& shared() const { return shared_; }
    // The set in force for a seat.
    const Settings& settings(unsigned seat) const;
    // Linked: every seat follows the shared set; linking ends every seat's
    // own set.
    void setLinked(bool linked);
    bool setShared(const Settings& s);   // false (no change) out of range
    // A seat's own set starts as a copy of the shared one, and unlinks.
    bool setOwn(unsigned seat, bool own);
    // The seat's own set (in force while it is own); false out of range.
    bool setOwnSettings(unsigned seat, const Settings& s);
    // A known peak, e.g. from a pilot's profile; 0 forgets the peak.
    bool setPeak(unsigned seat, uint16_t wire);
    // seatMask: bit per seat. Floor and Fly start over on each seat in it,
    // and Floor goes on to Fly; Cancel ends a step under way.
    void calibrate(uint8_t seatMask, Step step, uint64_t nowUs);
    // False if a value was out of range (the rest still applied).
    bool apply(const Change& c, uint64_t nowUs);
    // Every scan step: calibration timeouts, and saving. maySave false holds
    // a save back (a race runs): writing the flash stalls the scan.
    void tick(uint64_t nowUs, bool maySave = true);

    SeatView view(unsigned seat) const;
    // Saves the store refused (they are tried again kSaveRetryUs later).
    uint32_t saveFailures() const { return saveFailures_; }

    // laprf::PassFinder
    bool sample(unsigned seat, uint16_t wire, uint64_t tUs, float threshold, laprf::PassFinder::Pass* out) override;
    void stop(unsigned seat, bool armed) override;
    void retuned(unsigned seat) override;
    float enter(unsigned seat, float threshold) const override;

private:
    enum class Phase : uint8_t { Clear, Crossing, Holding };
    struct Seat {
        bool own = false;
        Settings set;
        // Learned.
        bool hasFloor = false, hasCalFloor = false, hasPeak = false, hasCalPeak = false;
        float floor = 0, calFloor = 0, peak = 0, calPeak = 0;
        bool sampled = false;
        uint64_t lastUs = 0;
        uint16_t last = 0;
        float threshold = 0;   // the LapRF threshold last seen
        // Detection.
        Phase phase = Phase::Clear;
        bool armed = true;
        uint64_t passUs = 0, endUs = 0;   // over the start, and under the end again
        uint64_t startUs = 0;             // the points' times count from here
        float top = 0;
        uint64_t topUs = 0;
        float outside = 0;       // the highest level left out of the points
        uint8_t lobes = 0;
        unsigned count = 0, stride = 1, pending = 0;
        uint32_t pointUs[kPoints];
        uint16_t pointLevel[kPoints];
        uint64_t pendingUs = 0;      // sums over the readings of the point under way
        uint32_t pendingLevel = 0;
        uint8_t lastConfidence = 0;
        // Calibration.
        Cal cal = Cal::Idle;
        CalError error = CalError::None;
        uint64_t calStartUs = 0;
        bool hasCalAt = false;
        uint64_t calAtUs = 0;
        double calSum = 0;
        uint32_t calCount = 0;
        float calLast[2] = {};   // the two readings before this one
        float calMax = 0;
        bool calReady = false;   // Fly: it was low, so a rise is a fly-through's
        float calOther = 0;      // Fly: the strongest other seat at calMax
        uint64_t calHighUs = 0;  // Fly: when the rise began
        uint64_t calLowUs = 0;   // when the level fell back, 0 while high
    };

    Store* store_;
    bool linked_ = true;
    Settings shared_;
    Seat seats_[kSeats];
    bool dirty_ = false;
    bool saveFailed_ = false;
    uint64_t failedSaveUs_ = 0;
    uint32_t saveFailures_ = 0;

    float enterFor(const Seat& s, float threshold) const;
    float exitFor(const Seat& s, float enter) const;
    void trackFloor(Seat& s, float x, uint64_t dtUs);
    void calibrationSample(Seat& s, float x, uint64_t tUs);
    void startFly(Seat& s, uint64_t tUs);
    float strongestOther(const Seat& s, uint64_t tUs) const;
    void beginPoints(Seat& s, uint64_t tUs);
    void push(Seat& s, uint16_t level, uint64_t tUs);
    void flushPoint(Seat& s);
    bool finish(Seat& s, float enter, laprf::PassFinder::Pass* out);
    void learn(Seat& s, float passPeak);
    void forget(Seat& s);
    Cal settledCal(const Seat& s) const;
    size_t serialize(uint8_t* out) const;
    bool restore(const uint8_t* in, size_t size);
};

}  // namespace detect
