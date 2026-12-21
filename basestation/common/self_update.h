// A firmware update for the base station itself, read as it is uploaded: a
// package as firmware/tools/ota_package.py makes it (ota_manifest.h), of
// which it takes the first part, the whole image. The part's manifest must
// carry the update key's signature; the image then goes to a Sink as it
// unpacks, and counts only if it is for this chip, fits the app slot and
// comes out with the manifest's size and hash. The station writes the sink
// to its other app slot (station/src/self_flash.cpp).
//
// Package: "C5UP", version (1), count (1), 2 reserved bytes, then the parts.
//
// No ESP-IDF here: test/test_self_update.cpp.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "../../firmware/src/ota_manifest.h"
#include "../../firmware/src/ota_unpack.h"

namespace selfUpdate {

class Reader {
public:
    // chip: the image header's chip id this base station runs (ESP32-S3: 9).
    Reader(const uint8_t (&key)[ota::kPublicKeyBytes], uint16_t chip) : key_(key), chip_(chip) {}

    // slotBytes: the app slot the image goes to.
    void begin(ota::Sink* sink, uint32_t slotBytes);
    // The next uploaded bytes. False once the package is refused (why()).
    bool feed(const uint8_t* p, size_t n);
    // The upload ended: true if the image came whole and checked.
    bool finish();
    const char* why() const { return why_; }
    // Once the manifest is read: what the image is.
    const ota::Manifest& manifest() const { return manifest_; }
    bool haveManifest() const { return step_ >= Step::Payload; }

private:
    enum class Step : uint8_t { Header, Manifest, Payload, Done, Failed };
    class Check : public ota::Sink {   // between the unpacker and the sink: chip and hash
    public:
        Reader* r = nullptr;
        bool write(const uint8_t* p, size_t n) override;
    };
    bool fail(const char* why);

    const uint8_t (&key_)[ota::kPublicKeyBytes];
    uint16_t chip_;
    uint32_t slotBytes_ = 0;
    ota::Sink* sink_ = nullptr;
    Step step_ = Step::Header;
    const char* why_ = nullptr;
    uint8_t buf_[ota::kManifestBytes];
    size_t have_ = 0;
    uint32_t payloadLeft_ = 0;
    ota::Manifest manifest_;
    ota::Unpacker unpacker_;
    ota::Hash hash_;
    Check check_;
    uint8_t head_[14];   // the image header up to its chip id
    uint32_t imageAt_ = 0;
};

}  // namespace selfUpdate
