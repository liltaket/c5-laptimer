// The lap timer's scan: for each enabled slot, in slot order, one fast
// retune and one short I/Q dump, filtered and mapped to the 0-1023 RSSI
// scale the LapRF core takes. The scan mode of FPVGate C5MK's RF node
// (node_core.cpp of liltaket/esp32-c5-laprf-timer at a42d261), without its
// UART protocol.
//
// No ESP-IDF in here: the radio is reached through RadioPort, so the PC
// tests (test/test_scan_core.cpp) drive this exact code.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "channels.h"
#include "meter.h"

namespace scan {

// Up to Raceband R8 (5917), the highest frequency checked with a carrier.
constexpr int kMinMhz = channels::kMinMhz, kMaxMhz = channels::kMaxMhz;
constexpr int kSlots = 8;
// The receive gain index the scan starts with, and the one LapRF's neutral
// gain stands for (FPVGate C5MK's default).
constexpr int kDefaultGain = 30;
// This many consecutive failed dumps (five per slot of a full list) stop
// the scan (State::ErrRf).
constexpr int kFailsForErrRf = 5 * kSlots;
// In ErrRf the radio is checked this often, and at once after a new
// frequency list; the scan goes on when it is live again.
constexpr uint32_t kRecheckUs = 3000000;
// No round starts sooner than this after the one before. With all seats on a
// round takes about as long. With fewer the readings would come closer, and
// the filter and the pass finder, which are set for this pace, would follow
// every fade of a drone.
constexpr uint32_t kRoundUs = 1000;

class RadioPort {
public:
    virtual ~RadioPort() {}
    // Retune to mhz with this gain as fast as possible; settled on return,
    // ready for one measure().
    virtual void hop(int mhz, int gain) = 0;
    // One power measurement at the current frequency. tUs: the clock at the
    // middle of the measurement (set even when it fails).
    virtual bool measure(float* db, uint32_t* tUs) = 0;
    // Whether the receiver works, after trying to bring it back: a few ms.
    // Leaves the tuning anywhere.
    virtual bool check() = 0;
    virtual int gainMax() = 0;
};

enum class State : uint8_t { Idle, Scan, ErrRf };
const char* stateName(State s);

class Core {
public:
    // radioOk false starts in ErrRf.
    Core(RadioPort& radio, int gain, bool radioOk);

    // kSlots entries in MHz, 0 = slot off. All or nothing: a frequency
    // outside kMinMhz..kMaxMhz rejects the list and the old one stays. A
    // slot whose frequency stays keeps its filter. Never ends ErrRf by itself.
    bool setFrequencies(const uint16_t* mhz);
    // The receive gain index for one slot; -1, or a value above gainMax(),
    // goes back to the shared gain.
    void setSlotGain(int slot, int gain);
    int slotGain(int slot) const;
    int gainMax() { return radio_.gainMax(); }

    // One pass over the enabled slots (in State::Scan) when it is due
    // (kRoundUs); in ErrRf the radio check when that is.
    void cycle(uint32_t nowUs);
    // In ErrRf: checks the radio when that is due, and leaves ErrRf if it
    // works. For a caller that does not run cycle() (rest).
    void recheck(uint32_t nowUs);
    // One reading of an enabled slot as RSSI, outside the filter and
    // onSample (rest_logic.h: rest looks). False if the slot is off, the
    // scan is not running or the dump failed.
    bool probe(int slot, uint16_t* rssi);
    // One reading at any frequency, in dB, between cycles: the next cycle
    // tunes back by itself. False with the radio at fault or a failed dump.
    bool measureAt(uint16_t mhz, float* db);

    // dB -> 0..1023 (kDbLo maps to 0, kDbHi to 1023), clamped.
    static uint16_t rssiFromDb(float db);

    // Every successful measurement: the slot, its filtered RSSI and the
    // clock at the middle of its dump.
    void (*onSample)(unsigned slot, uint16_t rssi, uint32_t tUs) = nullptr;

    State state() const { return state_; }
    uint8_t mask() const { return mask_; }
    uint16_t frequency(int slot) const { return slot >= 0 && slot < kSlots ? mhz_[slot] : 0; }

    uint32_t samples = 0, failedDumps = 0, cycles = 0;

private:
    static constexpr float kDbLo = -10.0f, kDbHi = 53.75f;   // 16 counts per dB; idle about 116
    static constexpr float kAlpha = 0.3f;

    RadioPort& radio_;
    int gain_;
    State state_;
    uint16_t mhz_[kSlots] = {};
    uint8_t mask_ = 0;
    int16_t slotGain_[kSlots] = {-1, -1, -1, -1, -1, -1, -1, -1};
    int failRun_ = 0;
    bool recheckNow_ = false;
    bool rechecked_ = false;   // recheckedUs_ is set
    uint32_t recheckedUs_ = 0;
    bool begun_ = false;       // the last round, at roundUs_
    uint32_t roundUs_ = 0;
    mp::PilotFilter filt_[kSlots];
};

}  // namespace scan
