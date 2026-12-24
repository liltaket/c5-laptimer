#include "ota_unpack.h"

#include <stdlib.h>
#include <string.h>

#include "miniz.h"

namespace ota {

bool Unpacker::begin(Kind kind, uint32_t imageSize, uint32_t fromSize, Source* from, Sink* sink) {
    end();
    error_ = Error::None;
    kind_ = kind;
    imageSize_ = imageSize;
    written_ = 0;
    sink_ = sink;
    from_ = from;
    fromSize_ = fromSize;
    fromAt_ = 0;
    fromBufAt_ = -1;
    step_ = Step::Header;
    left_ = value_ = 0;
    shift_ = 0;
    negative_ = inSize_ = false;
    outN_ = 0;
    finished_ = false;
    windowAt_ = 0;
    if (!sink || !imageSize || (kind == Kind::Delta && (!from || !fromSize))) return fail(Error::BadManifest);
    inflater_ = malloc(sizeof(tinfl_decompressor));
    if (!inflater_) return fail(Error::Memory);
    tinfl_init((tinfl_decompressor*)inflater_);
    started_ = true;
    return true;
}

void Unpacker::end() {
    free(inflater_);
    free(window_);
    inflater_ = nullptr;
    window_ = nullptr;
    started_ = false;
}

// first: the stream's first byte, its method (deflate: 8) and its window's size.
bool Unpacker::openWindow(uint8_t first) {
    if ((first & 0x0F) != 8 || first >> 4 > 7) return fail(Error::Payload);
    windowBytes_ = (size_t)256 << (first >> 4);
    window_ = (uint8_t*)malloc(windowBytes_);
    return window_ || fail(Error::Memory);
}

bool Unpacker::feed(const uint8_t* p, size_t n, bool last) {
    if (!started_ || error_ != Error::None) return fail(Error::Payload);
    if (!window_ && n && !openWindow(*p)) return false;
    if (!window_) return last ? fail(Error::Payload) : true;   // nothing has come yet
    if (finished_) return n ? fail(Error::Payload) : true;   // bytes past the stream's end
    const mz_uint32 flags = TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_COMPUTE_ADLER32 |
                            (last ? 0 : TINFL_FLAG_HAS_MORE_INPUT);
    for (;;) {
        size_t in = n, outBytes = windowBytes_ - windowAt_;
        tinfl_status st = tinfl_decompress((tinfl_decompressor*)inflater_, p, &in, window_, window_ + windowAt_,
                                           &outBytes, flags);
        p += in;
        n -= in;
        if (outBytes && !emit(window_ + windowAt_, outBytes)) return false;
        windowAt_ = (windowAt_ + outBytes) & (windowBytes_ - 1);
        if (st == TINFL_STATUS_DONE) {
            finished_ = true;
            if (n) return fail(Error::Payload);   // bytes after the stream
            if (!out(nullptr, 0)) return false;
            if (kind_ == Kind::Delta && step_ != Step::End) return fail(Error::Payload);
            return written_ == imageSize_ ? true : fail(Error::Size);
        }
        if (st < 0) return fail(Error::Payload);
        if (st == TINFL_STATUS_HAS_MORE_OUTPUT) continue;
        // Needs more input.
        if (!n) return last ? fail(Error::Payload) : true;
    }
}

bool Unpacker::emit(const uint8_t* p, size_t n) {
    return kind_ == Kind::Full ? out(p, n) : patch(p, n);
}

// Image bytes, buffered for the sink; p = nullptr flushes.
bool Unpacker::out(const uint8_t* p, size_t n) {
    if (written_ + outN_ + n > imageSize_) return fail(Error::Size);
    while (n) {
        size_t k = sizeof outBuf_ - outN_ < n ? sizeof outBuf_ - outN_ : n;
        memcpy(outBuf_ + outN_, p, k);
        outN_ += k, p += k, n -= k;
        if (outN_ == sizeof outBuf_) {
            if (!sink_->write(outBuf_, outN_)) return fail(Error::Flash);
            written_ += (uint32_t)outN_;
            outN_ = 0;
        }
    }
    if (p == nullptr && outN_) {   // flush
        if (!sink_->write(outBuf_, outN_)) return fail(Error::Flash);
        written_ += (uint32_t)outN_;
        outN_ = 0;
    }
    return true;
}

bool Unpacker::fromByte(uint8_t* b) {
    if (fromAt_ < 0 || fromAt_ >= fromSize_) return fail(Error::Payload);
    if (fromBufAt_ < 0 || fromAt_ < fromBufAt_ || fromAt_ >= fromBufAt_ + (int64_t)kFromBuf) {
        uint32_t n = fromSize_ - (uint32_t)fromAt_ < kFromBuf ? fromSize_ - (uint32_t)fromAt_ : kFromBuf;
        if (!from_->read((uint32_t)fromAt_, fromBuf_, n)) return fail(Error::Flash);
        fromBufAt_ = fromAt_;
    }
    *b = fromBuf_[fromAt_ - fromBufAt_];
    ++fromAt_;
    return true;
}

bool Unpacker::size(uint8_t b, int64_t* value) {
    if (!inSize_) {
        inSize_ = true;
        negative_ = b & 0x40;
        value_ = b & 0x3F;
        shift_ = 6;
    } else {
        if (shift_ > 48) return fail(Error::Payload);
        value_ |= (int64_t)(b & 0x7F) << shift_;
        shift_ += 7;
    }
    if (b & 0x80) return false;
    inSize_ = false;
    *value = negative_ ? -value_ : value_;
    return true;
}

bool Unpacker::patch(const uint8_t* p, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        uint8_t b = p[i];
        int64_t v;
        switch (step_) {
        case Step::Header:
            if (b != 0x00) return fail(Error::Payload);   // sequential, no compression
            step_ = Step::ToSize;
            break;
        case Step::ToSize:
            if (!size(b, &v)) break;
            if (v != imageSize_) return fail(Error::Size);
            step_ = Step::DataFormat;
            break;
        case Step::DataFormat:   // detools' data format patch: none
            if (!size(b, &v)) break;
            if (v != 0) return fail(Error::Payload);
            step_ = Step::DiffSize;
            break;
        case Step::DiffSize:
            if (!size(b, &v)) break;
            if (v < 0 || written_ + outN_ + v > imageSize_) return fail(Error::Payload);
            left_ = v;
            step_ = v ? Step::Diff : Step::ExtraSize;
            break;
        case Step::Diff: {
            uint8_t f;
            if (!fromByte(&f)) return false;
            uint8_t o = (uint8_t)(b + f);
            if (!out(&o, 1)) return false;
            if (!--left_) step_ = Step::ExtraSize;
            break;
        }
        case Step::ExtraSize:
            if (!size(b, &v)) break;
            if (v < 0 || written_ + outN_ + v > imageSize_) return fail(Error::Payload);
            left_ = v;
            step_ = v ? Step::Extra : Step::Adjust;
            break;
        case Step::Extra: {
            size_t k = (size_t)(left_ < (int64_t)(n - i) ? left_ : (int64_t)(n - i));
            if (!out(p + i, k)) return false;
            i += k - 1;
            left_ -= (int64_t)k;
            if (!left_) step_ = Step::Adjust;
            break;
        }
        case Step::Adjust:
            if (!size(b, &v)) break;
            fromAt_ += v;
            if (fromAt_ < 0 || fromAt_ > fromSize_) return fail(Error::Payload);
            step_ = written_ + outN_ == imageSize_ ? Step::End : Step::DiffSize;
            break;
        case Step::End:
            return fail(Error::Payload);   // bytes after the image is complete
        }
    }
    return true;
}

}  // namespace ota
