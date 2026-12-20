// The base station's end of the gate link (firmware/src/gate_link.h): when
// to poll the timer, what a reply means, the passes collected, the commands
// waiting for the timer to confirm them, and the JSON API the web page uses.
// The same API answers over Wi-Fi and over USB (station/), so one page works
// from the base station's own Wi-Fi and from a computer on its USB port.
//
//   GET  /api/state?since=N   link, timer, seats, and the passes numbered
//                             above N (at most kPassesPerAnswer)
//   POST /api/cmd             cmd=start&delay=ms | cmd=stop |
//                             cmd=slot&seat=0-7&on=0|1&mhz=&t=[&g=0-89]
//
// The timer answers the same two itself (firmware/src/webui.cpp); the shape
// is in the page's header comment (web/index.html). Passes keep the timer's
// boot and clock: a page works out laps from them.
// No Arduino here: test/test_base_link.cpp.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "../../firmware/src/gate_link.h"   // the timer's end of the link, shared

namespace base {

// Each end may transmit a fifth of the time (air::Budget). The base station
// keeps its own budget and a copy of the timer's, from the packets it hears
// (the longest reply for one it missed). A command goes at once, kQuickGapMs
// after the last reply at the least; so do polls for passes waiting at the
// timer, while it can still afford the longest reply. Otherwise polls go every
// kIdleShare idle polls' airtime (kPollEveryMs at the least), and only while
// the timer keeps kIdleReserve longest replies in hand for its pushes.
constexpr uint32_t kPollEveryMs = 200;
constexpr uint32_t kQuickGapMs = 10;
constexpr uint32_t kIdleShare = 15;
constexpr uint32_t kIdleReserve = 3;
constexpr uint32_t kReplyTurnMs = 100;   // a reply's wait past both packets' airtime: UARTs, the timer's work
constexpr uint32_t kCmdExpireMs = 5000;  // a start that comes later than this is worse than none
constexpr uint32_t kLinkLostMs = 2000;   // or four polls, if longer
constexpr unsigned kDirSamples = 16;     // statuses the loss each way is counted over
constexpr unsigned kPasses = 256;
constexpr unsigned kPassesPerAnswer = 64;
constexpr unsigned kCmds = 6;
constexpr uint32_t kNoiseStaleMs = 10000;   // the modem's last noise reading, shown this long

struct StoredPass {
    uint32_t n;      // this base station's number for it, from 1
    uint16_t boot;   // the timer boot it came from
    gate::Pass pass;
};

class Link {
public:
    explicit Link(uint16_t net = gate::kDefaultNet) : net_(net) { setModulation(air::kModulation); }

    // The link's modulation, which the poll timing follows.
    void setModulation(const air::Modulation& m);
    const air::Modulation& modulation() const { return mod_; }
    // From one idle poll to the next.
    uint32_t pollEveryMs() const { return idleMs_; }

    // The poll to transmit now (its size), or 0.
    size_t poll(uint32_t nowMs, uint8_t* out, size_t cap);
    // A packet the modem heard, with its RSSI (dBm) and SNR (dB).
    void received(const uint8_t* data, size_t n, int rssi, float snr, uint32_t nowMs);
    // The modem's word on the last poll: sent, or it could not be.
    void sendDone(bool ok) {
        if (ok) return void(++sent_);
        awaiting_ = false;
        ++sendFails_;
    }
    void setModem(const char* info);
    // The modem's receiver noise (modem_frame.h: kNoise), dBm.
    void noise(int8_t meanDbm, int8_t peakDbm, uint32_t nowMs) {
        noiseDbm_ = meanDbm;
        noisePeakDbm_ = peakDbm;
        noiseAtMs_ = nowMs;
        haveNoise_ = true;
    }
    // A random number for this start of the base station: pass numbers start
    // again with it, so a page that sees a new one asks for them from 0.
    void setRun(uint32_t run) { run_ = run; }

    // Queues a command for the timer; false if the queue is full.
    bool command(uint8_t cmd, const uint8_t* args, uint8_t n, uint32_t nowMs);

    // One API request. form: the query (GET) or the form body (POST).
    // Returns the HTTP status; the JSON body is in out (len bytes).
    int api(const char* method, const char* path, const char* form, uint32_t nowMs, char* out, size_t cap,
            size_t* len);

    // For tests and logs.
    bool linkUp(uint32_t nowMs) const { return replies_ && nowMs - lastReplyMs_ < linkLostMs_; }
    uint16_t boot() const { return boot_; }
    uint8_t race() const { return race_; }
    uint32_t passCount() const { return nextN_ - 1; }
    const StoredPass* pass(uint32_t n) const;
    // The timer's seats once all have been read back, else null.
    const gate::Slot* slots() const { return slotPages_ == kAllPages ? slots_ : nullptr; }
    // A time on the timer's clock (a pass's ms) on this clock (nowMs), false
    // before a status reply from this timer boot. The offset is the smallest
    // seen, the reply that came quickest; it may creep up 1 ms per 10 s, as
    // the two crystals drift apart.
    bool toLocalMs(uint32_t timerMs, uint32_t* localMs) const;
    unsigned pendingCommands() const { return cmdCount_; }
    uint32_t failedCommands() const { return cmdFailed_; }

private:
    static constexpr uint8_t kAllPages = (1u << (gate::kSeats / gate::kSlotsPerReply)) - 1;
    static constexpr uint32_t kOffsetCreepMs = 10000;
    struct Cmd {
        uint8_t cmd, seq, argLen;
        uint8_t args[gate::kMaxArgs];
        uint32_t queuedMs;
    };

    void store(const gate::Pass& p);
    void popCommand();
    bool slotsAsked() const;   // a seat read or change still queued
    void lostPoll(uint32_t nowMs);
    // False if a push skipped passes not held yet (they are not stored).
    bool storePasses(const gate::Reply& r, bool inOrder);
    void countDirections(const gate::Reply& r);
    int state(const char* form, uint32_t nowMs, char* out, size_t cap, size_t* len) const;
    int cmd(const char* form, uint32_t nowMs, char* out, size_t cap, size_t* len);

    uint16_t net_;
    air::Modulation mod_;
    uint32_t maxAirUs_ = 0, idleMs_ = 0, replyWaitMs_ = 0, linkLostMs_ = 0;
    air::Budget own_, timer_;   // this end's time on the air, and the timer's as heard
    uint32_t pushes_ = 0;       // passes the timer sent without a poll
    // the timer
    uint16_t boot_ = 0;
    uint16_t lastId_ = 0;   // newest pass id held from boot_
    // Pushed passes that came before one missed, by id % kEarly (0: none).
    static constexpr unsigned kEarly = 16;
    gate::Pass early_[kEarly];
    uint16_t earlyIds_[kEarly] = {};
    uint8_t race_ = 0, seatsOn_ = 0, waiting_ = 0;
    uint32_t timerMs_ = 0, timerAtMs_ = 0, raceStartMs_ = 0;
    bool haveOffset_ = false;
    uint32_t offset_ = 0, offsetAtMs_ = 0;   // this clock minus the timer's
    bool haveStatus_ = false, haveLevels_ = false;
    uint16_t levels_[gate::kSeats] = {};
    gate::Slot slots_[gate::kSeats];
    uint8_t slotPages_ = 0;   // bit per page of kSlotsPerReply seats received
    // the link
    bool awaiting_ = false, quick_ = false;
    uint32_t sentMs_ = 0, lastReplyMs_ = 0;
    uint32_t rttMs_ = 0, rttMaxMs_ = 0;   // poll to reply, the last and the longest
    uint32_t polls_ = 0, sent_ = 0, replies_ = 0, lost_ = 0, sendFails_ = 0, foreign_ = 0, gaps_ = 0;
    uint32_t lossBits_ = 0;
    unsigned lossSeen_ = 0;
    int rssi_ = 0, upRssi_ = 0;
    float snr_ = 0, upSnr_ = 0;
    bool haveUpSnr_ = false;
    int8_t noiseDbm_ = 0, noisePeakDbm_ = 0;
    uint32_t noiseAtMs_ = 0;
    bool haveNoise_ = false;
    // Each way: per status, polls the modem sent, the timer heard, and
    // replies that came back, since the status before.
    struct DirSample {
        uint16_t sent, heard, replies;
    };
    DirSample dir_[kDirSamples] = {};
    unsigned dirCount_ = 0, dirNext_ = 0;
    bool haveHeard_ = false;
    uint8_t lastHeard_ = 0;
    uint32_t sentAtStatus_ = 0, repliesAtStatus_ = 0;
    uint16_t seq_ = 0;
    char modem_[64] = "";
    // commands, oldest first
    Cmd cmds_[kCmds];
    unsigned cmdCount_ = 0;
    uint8_t nextSeq_ = 1;
    uint32_t cmdFailed_ = 0;
    const char* cmdError_ = nullptr;
    // passes
    StoredPass passes_[kPasses];
    uint32_t nextN_ = 1;
    uint32_t run_ = 0;
};

// Form helpers (shared with the HTTP glue): the value of key in
// "a=1&b=2", false if absent or not a whole number.
bool formInt(const char* form, const char* key, long* out);
bool formText(const char* form, const char* key, char* out, size_t cap);

}  // namespace base
