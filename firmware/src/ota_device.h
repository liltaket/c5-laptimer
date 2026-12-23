// The timer's end of a firmware update over the gate link (ota_proto.h):
// the update commands, the pieces as they come in, the slow work of erasing
// and writing the other app slot, and when to leave update mode. The flash,
// the restart and the conditions come from a Platform (ota_esp.cpp on the
// timer, a fake in test/test_ota.cpp).
//
// Two tasks share it: the LoRa task calls everything but work(), which a
// worker task calls (it writes the flash, which takes long). The pieces pass
// between them through a ring of kRing pieces, filled by the LoRa task and
// emptied in order by the worker, so neither waits for the other.
//
// No ESP-IDF here: test/test_ota.cpp.
#pragma once

#include <atomic>
#include <stddef.h>
#include <stdint.h>

#include "ota_manifest.h"
#include "ota_proto.h"
#include "ota_unpack.h"

namespace ota {

class Platform {
public:
    virtual ~Platform() {}
    // The running image: its ELF id and version text, and whether it is on
    // trial (boot_policy.h).
    virtual void running(uint8_t (&id)[kIdBytes], char (&version)[kInfoVersion + 1], bool* onTrial) = 0;
    virtual bool readRunning(uint32_t offset, uint8_t* out, size_t n) = 0;
    virtual uint32_t slotSize() = 0;
    // The other app slot: erased for the image, written in order, checked
    // as an app image, and made the one to start next.
    virtual bool slotBegin(uint32_t imageSize) = 0;
    virtual bool slotWrite(const uint8_t* p, size_t n) = 0;
    virtual bool slotFinish() = 0;
    virtual void slotAbort() = 0;
    virtual bool slotActivate() = 0;
    // The manifest, kept for the start into update mode.
    virtual bool keepManifest(const uint8_t* raw) = 0;
    // A restart once the reply now going out is on the air.
    virtual void restart(bool updateMode) = 0;
    // Keep the running image (it is on trial).
    virtual void confirm() = 0;
    // Whether an update may start now: Error::None, Racing or Battery.
    virtual Error mayUpdate() = 0;
};

class Device {
public:
    static constexpr unsigned kRing = 64;               // pieces, about 15 KB
    static constexpr uint32_t kIdleMs = 120000;          // update mode with no word from the base station
    static constexpr uint32_t kDoneSilenceMs = 1000;     // all pieces in: back to the link's modulation

    Device(Platform& p, const uint8_t (&key)[kPublicKeyBytes]);
    ~Device();
    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;

    // A start into update mode with the manifest kept: false if it is not a
    // good one any more (then start normally).
    bool startUpdate(const uint8_t* raw, uint32_t nowMs);
    bool updateMode() const { return updateMode_; }
    // The running image is on trial. Of the task that calls tick().
    bool onTrial() const { return onTrial_; }

    // LoRa task. A new update command (gate::kCmdOta*), carried out.
    void command(uint8_t cmd, const uint8_t* args, size_t n, uint32_t nowMs);
    Info info() const;
    // A piece for this timer: true if an ack is due now.
    // trusted: only this timer's base station can have sent it, so the update
    // goes on waiting for more.
    bool piece(const Data& d, bool trusted, uint32_t nowMs);
    void ackRequested(uint32_t nowMs) { heard(nowMs, true); }
    Ack ack(uint16_t net, uint16_t boot) const;
    // The modulation for the radio now: true and m while fast.
    bool fast(air::Modulation* m) const;
    void tick(uint32_t nowMs);

    // Worker task: one step of the slow work. True if more waits.
    bool work();

private:
    class SlotSink : public Sink {
    public:
        explicit SlotSink(Device& d) : d_(d) {}
        bool write(const uint8_t* p, size_t n) override;

    private:
        Device& d_;
    };
    class RunningSource : public Source {
    public:
        explicit RunningSource(Platform& p) : p_(p) {}
        bool read(uint32_t offset, uint8_t* out, size_t n) override { return p_.readRunning(offset, out, n); }

    private:
        Platform& p_;
    };

    void fail(Error e);
    void heard(uint32_t nowMs, bool fastPacket);
    void begin(const uint8_t* args, size_t n);
    bool prepare();
    bool unpack();
    bool check();
    uint32_t total() const { return pieces(manifest_.payloadSize); }

    Platform& p_;
    const uint8_t (&key_)[kPublicKeyBytes];
    uint8_t id_[kIdBytes] = {};
    char version_[kInfoVersion + 1] = {};
    bool onTrial_ = false, confirmed_ = false;
    bool updateMode_ = false, restarting_ = false, cleaned_ = false;
    std::atomic<uint8_t> state_{(uint8_t)State::Idle};
    std::atomic<uint8_t> error_{(uint8_t)Error::None};
    Manifest manifest_;
    // update mode
    uint32_t heardMs_ = 0, fastMs_ = 0;
    bool fastOn_ = false;
    air::Modulation fastMod_ = air::kModulation;
    uint8_t* ring_ = nullptr;                  // kRing x kPieceBytes, kept until the restart
    std::atomic<uint8_t> held_[kRing];         // 1: the slot holds the piece below
    uint16_t pieceOf_[kRing] = {};
    std::atomic<uint32_t> taken_{0};           // pieces the worker has unpacked
    uint8_t heardPieces_ = 0;                  // Ack::heard
    Unpacker unpacker_;
    SlotSink sink_{*this};
    RunningSource source_{p_};
    Hash hash_;
};

}  // namespace ota
