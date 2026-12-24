#include "self_update.h"

#include <string.h>

namespace selfUpdate {
namespace {

constexpr uint8_t kPackageMagic[4] = {'C', '5', 'U', 'P'};
constexpr size_t kPackageHeader = 8;
constexpr size_t kChipAt = 12;   // esp_image_header_t.chip_id, little-endian
constexpr const char* kNoMemory = "no memory to unpack it. Unplug the dongle and plug it in, then try again";

}  // namespace

void Reader::begin(ota::Sink* sink, uint32_t slotBytes) {
    sink_ = sink;
    slotBytes_ = slotBytes;
    step_ = Step::Header;
    why_ = nullptr;
    have_ = 0;
    payloadLeft_ = 0;
    imageAt_ = 0;
    manifest_ = ota::Manifest();
    unpacker_.end();
    hash_ = ota::Hash();
    check_.r = this;
}

bool Reader::fail(const char* why) {
    if (step_ != Step::Failed) why_ = why;
    step_ = Step::Failed;
    unpacker_.end();
    return false;
}

bool Reader::Check::write(const uint8_t* p, size_t n) {
    Reader& d = *r;
    for (size_t k = 0; k < n && d.imageAt_ + k < sizeof d.head_; ++k) d.head_[d.imageAt_ + k] = p[k];
    uint32_t before = d.imageAt_;
    d.imageAt_ += (uint32_t)n;
    if (before < sizeof d.head_ && d.imageAt_ >= sizeof d.head_) {
        uint16_t chip = (uint16_t)(d.head_[kChipAt] | d.head_[kChipAt + 1] << 8);
        if (d.head_[0] != 0xE9) return d.fail("not a firmware image"), false;
        if (chip != d.chip_) return d.fail("firmware for another board (the timer's?)"), false;
    }
    d.hash_.add(p, n);
    if (!d.sink_->write(p, n)) return d.fail("the base station could not write its flash"), false;
    return true;
}

bool Reader::feed(const uint8_t* p, size_t n) {
    while (n && step_ != Step::Failed) {
        if (step_ == Step::Header || step_ == Step::Manifest) {
            size_t want = step_ == Step::Header ? kPackageHeader : ota::kManifestBytes;
            size_t take = want - have_ < n ? want - have_ : n;
            memcpy(buf_ + have_, p, take);
            have_ += take, p += take, n -= take;
            if (have_ < want) return true;
            have_ = 0;
            if (step_ == Step::Header) {
                if (memcmp(buf_, kPackageMagic, 4) || buf_[4] != 1 || !buf_[5]) return fail("not an update package");
                step_ = Step::Manifest;
                continue;
            }
            if (!ota::decode(buf_, ota::kManifestBytes, manifest_)) return fail("not an update package");
            if (!ota::verify(buf_, key_)) return fail("not signed with the update key");
            if (manifest_.kind != ota::Kind::Full) return fail("the package does not start with a whole image");
            if (manifest_.imageSize > slotBytes_) return fail("the image is larger than the base station's slot");
            if (!unpacker_.begin(ota::Kind::Full, manifest_.imageSize, 0, nullptr, &check_))
                return fail(kNoMemory);
            payloadLeft_ = manifest_.payloadSize;
            step_ = Step::Payload;
            continue;
        }
        if (step_ == Step::Done) return true;   // the parts after the first: not for the base station
        size_t take = payloadLeft_ < n ? payloadLeft_ : n;
        payloadLeft_ -= (uint32_t)take;
        if (!unpacker_.feed(p, take, payloadLeft_ == 0)) {
            if (step_ != Step::Failed)
                fail(unpacker_.error() == ota::Error::Memory ? kNoMemory
                     : unpacker_.error() == ota::Error::Size ? "the image came out the wrong size"
                                                             : "the package is damaged");
            return false;
        }
        p += take, n -= take;
        if (!payloadLeft_) step_ = Step::Done;
    }
    return step_ != Step::Failed;
}

bool Reader::finish() {
    if (step_ == Step::Failed) return false;
    if (step_ != Step::Done || !unpacker_.complete()) return fail("the upload ended early");
    uint8_t got[ota::kHashBytes];
    hash_.done(got);
    unpacker_.end();
    if (memcmp(got, manifest_.imageHash, sizeof got)) return fail("the image does not match its signature");
    return true;
}

}  // namespace selfUpdate
