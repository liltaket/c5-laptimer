// Turns an update's payload (ota_manifest.h) back into the new image, as it
// comes in: a zlib stream (the ESP32-C5's ROM inflater, tinfl), and for a
// delta then a detools sequential patch against the running image. The
// image goes to a Sink in order, never more than the manifest's size.
//
// The patch: a header byte (0: sequential, no compression), the new size,
// the size of a data format patch (0: none), then until the image is
// complete: a diff (size, then bytes added to the
// running image's bytes from the current position, which then moves on), an
// extra (size, then bytes as they are), and an adjustment of the position
// (signed). Sizes: 6 bits and a sign in the first byte, 7 bits in each next
// one, bit 7 set while more follow.
//
// Memory: the inflater's state (about 11 KB), taken in begin(), and its window,
// taken when the stream's first byte has said how large it is: up to 32 KB,
// 4 KB for the base station's own image (tools/ota_package.py). Both are given
// back by end() or the destructor.
//
// No ESP-IDF here: test/test_ota.cpp.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "ota_manifest.h"
#include "ota_proto.h"

namespace ota {

class Sink {
public:
    virtual ~Sink() {}
    virtual bool write(const uint8_t* p, size_t n) = 0;
};

// The image a delta applies to (the one running).
class Source {
public:
    virtual ~Source() {}
    virtual bool read(uint32_t offset, uint8_t* out, size_t n) = 0;
};

class Unpacker {
public:
    Unpacker() {}
    ~Unpacker() { end(); }
    Unpacker(const Unpacker&) = delete;
    Unpacker& operator=(const Unpacker&) = delete;

    // from: the running image, for a delta (fromSize bytes of it).
    bool begin(Kind kind, uint32_t imageSize, uint32_t fromSize, Source* from, Sink* sink);
    void end();
    // The next payload bytes; last: no more follow. False once it failed
    // (error() says why).
    bool feed(const uint8_t* p, size_t n, bool last);
    // The stream ended, and with it the image, exactly.
    bool complete() const { return finished_ && written_ == imageSize_; }
    uint32_t written() const { return written_; }
    Error error() const { return error_; }

private:
    static constexpr size_t kFromBuf = 256;
    enum class Step : uint8_t { Header, ToSize, DataFormat, DiffSize, Diff, ExtraSize, Extra, Adjust, End };

    bool fail(Error e) {
        if (error_ == Error::None) error_ = e;
        return false;
    }
    bool emit(const uint8_t* p, size_t n);   // inflated bytes
    bool out(const uint8_t* p, size_t n);    // image bytes
    bool patch(const uint8_t* p, size_t n);  // patch bytes
    bool fromByte(uint8_t* b);
    // A size, a byte at a time: true once whole (in value).
    bool size(uint8_t b, int64_t* value);

    bool openWindow(uint8_t first);

    void* inflater_ = nullptr;   // tinfl_decompressor
    uint8_t* window_ = nullptr;
    size_t windowBytes_ = 0, windowAt_ = 0;
    bool started_ = false, finished_ = false;
    Error error_ = Error::None;
    Kind kind_ = Kind::Full;
    uint32_t imageSize_ = 0, written_ = 0;
    Sink* sink_ = nullptr;
    // the patch
    Source* from_ = nullptr;
    uint32_t fromSize_ = 0;
    int64_t fromAt_ = 0;
    uint8_t fromBuf_[kFromBuf];
    int64_t fromBufAt_ = -1;   // offset of fromBuf_[0]; -1: empty
    Step step_ = Step::Header;
    int64_t left_ = 0;          // bytes left in the diff or extra
    int64_t value_ = 0;         // the size being read
    int shift_ = 0;
    bool negative_ = false, inSize_ = false;
    uint8_t outBuf_[256];
    size_t outN_ = 0;
};

}  // namespace ota
