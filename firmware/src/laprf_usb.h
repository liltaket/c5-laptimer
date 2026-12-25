#ifndef MULTIPILOT_LAPRF_USB_H
#define MULTIPILOT_LAPRF_USB_H

#include <stddef.h>
#include <stdint.h>

namespace laprf {

constexpr unsigned kSeats = 8;
constexpr size_t kMaxFrameSize = 512;
constexpr uint64_t kFrameTimeoutUs = 100000;
constexpr size_t kStoredConfigurationSize = 102;
constexpr uint16_t kNeutralGain = 59;
// A client's race is forgotten this long after its connection ended.
constexpr uint32_t kRaceForgetMs = 90000;

class Port {
public:
    virtual ~Port() {}
    // The implementation should write the whole packet or return false. The
    // core never retries a failed write, so event sequence numbers stay clear.
    // A transport may still hold passing records back for a client that
    // reconnects and deliver them once, numbers unchanged (laprf_outbox.h).
    virtual bool write(const uint8_t* data, size_t size) = 0;
    // Frequencies are in MHz. A disabled slot is passed as zero.
    virtual void frequencies(const uint16_t* mhz) = 0;
    // Each seat's LapRF gain (0-89, kNeutralGain = the scanner's default
    // receive gain), at start and whenever one changes. The port sets the
    // radio's real receive gain from it.
    virtual void gains(const uint16_t* gain) { (void)gain; }
    // Optional persistent settings store. Implementations must report false
    // when the stored blob is missing, has a different size, or cannot be
    // read/written. Existing ports remain valid without storage support.
    virtual bool loadConfiguration(uint8_t* data, size_t size) {
        (void)data;
        (void)size;
        return false;
    }
    virtual bool saveConfiguration(const uint8_t* data, size_t size) {
        (void)data;
        (void)size;
        return false;
    }
};

struct Counters {
    uint32_t validPackets = 0;
    uint32_t badPackets = 0;
    uint32_t writeDrops = 0;
    uint32_t rxFrames = 0;
    uint32_t txFrames = 0;
    uint32_t timeouts = 0;
};

// CRC-16/ARC, reflected polynomial 0xA001, init 0, xorout 0.
uint16_t crc16Arc(const uint8_t* data, size_t size);

// Stable decoder IDs use the low four MAC bytes in network order. The mask
// keeps bytes that can resemble legacy DA09 field tags out of the ID.
uint32_t decoderIdFromMac(const uint8_t mac[6]);

// The radio's receive gain index for a seat's LapRF gain: one LapRF step is
// one index, and kNeutralGain is neutralIndex. Clamped to 0..maxIndex.
int receiveGain(uint16_t laprfGain, int neutralIndex, int maxIndex);

// Escaped frames as a client sends them, for injectFrame(): the frame's
// size, or 0 if out cannot hold it. encodeFrame adds the start, length, CRC
// and end marks; liveTime also escapes 0x11 and 0x13, as LiveTime does.
size_t encodeFrame(uint16_t type, const uint8_t* payload, size_t size, uint8_t* out, size_t cap,
                   bool liveTime = false);
// An RF setup for one seat (1-8) with an explicit frequency (band and
// channel 0); gain negative leaves it unchanged. A frequency outside the
// LapRF range on a disabled seat goes as 0.
size_t rfSetupFrame(uint8_t slot1Based, bool enabled, uint16_t mhz, float threshold, int gain, uint8_t* out,
                    size_t cap);
// Saves the RF settings, like LiveTime's Save (settings record, tag 0x25).
size_t saveFrame(uint8_t* out, size_t cap);

// Set in a pass's peak: perhaps no lap. The readings are multiples of 4, so it
// fits wherever the peak goes, over the radio link and into the saved laps too.
// The pass counts as any other; LiveTime is given its peak without it.
constexpr uint16_t kDoubt = 1;
constexpr uint16_t levelOf(uint16_t peak) { return peak & (uint16_t)~kDoubt; }

// Finds passes in the seats' signal (detect.h on the timer). The core hands
// it every reading of an enabled seat and reports what it finds; without
// one the core finds no passes itself (a base station, whose passes come
// over its radio link through reportPass).
class PassFinder {
public:
    struct Pass {
        uint64_t peakUs;   // monotonic
        uint16_t peak;     // wire units, with kDoubt
    };
    virtual ~PassFinder() {}
    // One reading (wire units) at tUs; threshold: the seat's LapRF threshold.
    // True with a finished pass in *out.
    virtual bool sample(unsigned seat, uint16_t wire, uint64_t tUs, float threshold, Pass* out) = 0;
    // Drops a pass under way. armed: a new one may start at once; else only
    // after the signal has fallen below a pass's end.
    virtual void stop(unsigned seat, bool armed) = 0;
    // The seat's frequency or gain changed: what it learned of the signal no
    // longer holds.
    virtual void retuned(unsigned seat) = 0;
    // Where a pass starts now, wire units; over the scale while no level does.
    virtual float enter(unsigned seat, float threshold) const = 0;
    // The seat is about to be changed: a pass that is over, and has only not
    // been handed over yet. True with it in *out: ask again, there can be more.
    virtual bool last(unsigned seat, Pass* out) { (void)seat, (void)out; return false; }
    // Whether the threshold has a part in what is a pass.
    virtual bool usesThreshold() const { return true; }
};

// Read-only view of one receiver slot, for a local display.
struct SeatInfo {
    bool enabled;
    uint8_t band, channel;
    uint16_t frequency, gain;
    float threshold;   // the LapRF threshold, as a client set it
    float enter;       // where a pass starts now (the finder's, else threshold)
    uint16_t rssi;
    uint32_t passCount;
};

class Core {
public:
    explicit Core(Port& port) : port_(port) {}

    // Called for every reported passage (after the minimum lap check), with
    // the peak's monotonic time. For local displays; may stay null.
    void (*onPass)(uint8_t slot0Based, uint64_t peakMonoUs, uint16_t peak) = nullptr;
    // Called whenever a client sets the race state (0 stopped, 1-2 running),
    // for local signals. May stay null.
    void (*onRaceState)(uint8_t state) = nullptr;
    // Whether a client is connected, for a port that can tell (else it is
    // taken to be). The race it runs outlives its connection by
    // kRaceForgetMs, so that it can come back to it; then the race counts as
    // stopped (onRaceState).
    void setClient(bool connected, uint64_t nowUs);
    // Whether the receiver works, for the status record.
    void setRadioReady(bool ready) { radioReady_ = ready; }
    // A client has set the clock since begin(): passes carry its time.
    bool timeSet() const { return timeSet_; }
    SeatInfo seatInfo(unsigned slot0Based) const;
    uint32_t minimumLapMs() const { return minimumLapMs_; }
    // May stay null (no passes from sample()). Set before begin().
    void setFinder(PassFinder* finder) { finder_ = finder; }
    // Handles one complete escaped frame from a local source (a web page)
    // exactly as if it had arrived on the port, without disturbing a frame
    // the port's client is part way through. Replies go to the port.
    void injectFrame(const uint8_t* frame, size_t size, uint64_t nowUs);

    // Call after the scanner/node core is booted. nowUs is monotonic time.
    // A nonzero supported startup frequency selects slot 1 and disables the
    // remaining slots. The optional threshold, in wire units (0..4096), is every slot's.
    // Zero frequency preserves the generic Raceband defaults.
    void begin(uint64_t nowUs, bool radioReady = true, uint16_t startupFrequency = 0,
               uint16_t startupThreshold = 3200, bool liveTimeMode = false);
    void feed(uint8_t byte, uint64_t nowUs);
    void tick(uint64_t nowUs);
    void sample(uint8_t slot0Based, uint16_t rssi0to1023, uint64_t sampleUs);
    // A pass another timer found (one at the far end of a radio link), at the
    // peak's monotonic time: reported as one sample() found would be, after
    // the same minimum lap check. False if it was not reported.
    bool reportPass(uint8_t slot0Based, uint64_t peakMonoUs, uint16_t peak);
    void setDecoderId(uint32_t decoderId) { decoderId_ = decoderId; }
    // A guest has the seats: from now on a save stores nothing, and with
    // false every setting is again as it was at true, on the radio too. The
    // same twice does nothing.
    void guest(bool on, uint64_t nowUs);
    Counters counters() const { return counters_; }

private:
    // What a client sets for a seat, and what is stored of it.
    struct Setup {
        float threshold = 3200.0f;  // 800 raw scanner units in 4x wire units
        uint16_t gain = kNeutralGain;   // the radio's receive gain, through Port::gains
        uint16_t frequency = 5658;
        bool enabled = true;
        uint8_t band = 2;       // FREBAL: Raceband
        uint8_t channel = 1;
        bool operator==(const Setup& o) const {
            return threshold == o.threshold && gain == o.gain && frequency == o.frequency && enabled == o.enabled &&
                   band == o.band && channel == o.channel;
        }
    };
    struct Seat : Setup {
        bool sampled = false;
        bool hasLastPass = false;
        uint16_t rssi = 0;
        // Of the readings since the last report of them.
        uint16_t rssiMinimum = 0;
        uint16_t rssiMaximum = 0;
        uint32_t passCount = 0;
        uint64_t rssiSum = 0;
        uint64_t rssiSamples = 0;
        uint64_t sampleUs = 0;
        uint64_t settleStartUs = 0;   // its last change: no pass for a moment
        uint64_t lastPassMonoUs = 0;

        Setup& setup() { return *this; }
        void forgetReadings() {
            rssiSum = rssiSamples = 0;
            rssiMinimum = rssiMaximum = 0;
        }
    };
    // The frame that is coming in.
    struct Parser {
        uint8_t bytes[kMaxFrameSize] = {};
        size_t size = 0;
        uint16_t expected = 0;   // its whole size, once known
        bool escaped = false;    // the next byte is
        uint64_t lastByteUs = 0;
    };

    Port& port_;
    PassFinder* finder_ = nullptr;
    Seat seats_[kSeats];
    Counters counters_;
    Parser parser_;
    uint8_t raceState_ = 0;
    bool radioReady_ = true;
    bool timeSet_ = false;
    bool rssiStreaming_ = false;
    bool liveTimeMode_ = false;
    uint32_t decoderId_ = 0;
    uint32_t sequence_ = 0;
    uint16_t statusIntervalMs_ = 1000;
    uint32_t rssiIntervalMs_ = 1000;
    uint32_t minimumLapMs_ = 1000;
    bool client_ = true;
    uint64_t clientGoneUs_ = 0;
    uint64_t nextStatusUs_ = 0;
    uint64_t nextRssiUs_ = 0;
    uint64_t rtcAnchorMonoUs_ = 0;
    uint64_t rtcAnchorEpochUs_ = 0;
    bool guest_ = false;
    struct {
        Setup seats[kSeats];
        uint16_t statusIntervalMs;
        uint32_t minimumLapMs;
    } owners_ = {};   // while guest_

    void resetParser();
    void rejectPacket(bool timeout = false);
    void acceptFrame(uint64_t nowUs);
    bool handlePacket(uint16_t type, const uint8_t* payload, size_t size, uint64_t nowUs);
    bool sendFrame(uint16_t type, const uint8_t* payload, size_t size);
    bool sendRfSetupReadback(uint8_t slot0Based);
    void sendRejectedRfSetupReadbacks(const uint8_t* payload, size_t size);
    bool sendStatus();
    bool sendRssi(uint8_t seat);
    bool sendPassing(uint8_t seat, uint64_t peakMonoUs, uint16_t peak);
    uint64_t protocolTimeUs(uint64_t monoUs) const;
    void take(const Setup (&next)[kSeats], uint64_t nowUs);
    void sendGains();
    void setRaceState(uint8_t state);
    void frequencyList(uint16_t* out) const;
    bool restoreConfiguration();
    bool persistConfiguration(uint16_t statusIntervalMs, uint32_t minimumLapMs) const;
};

}  // namespace laprf

#endif
