// What a computer or phone may ask the USB network adapter beside what the
// prebuilt TinyUSB 0.20.1 answers, without Arduino: which frames it wants
// (SetEthernetPacketFilter) and how large the blocks sent to it may be
// (Get/SetNtbInputSize). USB CDC NCM 1.0, chapter 6.2.
//
// Since iOS 26 an iPhone refuses an adapter without them in most tries, and
// gets no address. TinyUSB answers them from version 0.21.0 on
// (hathach/tinyusb pull request 3630, issue 3505): with that version in the
// Arduino core this file, its use in station/src/usb_net.cpp and the --wrap in
// platformio.ini are to be removed. Not tried on a real iPhone.
// test/test_ncm_requests.cpp.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace ncm {

// Of the NCM functional descriptor's bmNetworkCapabilities: what is answered here.
constexpr uint8_t kCapabilities = 0x01 | 0x20;   // SetEthernetPacketFilter, and 8 bytes of NTB input size

// Sets them in an adapter's descriptors. False without an NCM functional descriptor.
bool setCapabilities(uint8_t* descriptors, size_t len);

class Requests {
   public:
    // most: the largest block the driver sends.
    explicit constexpr Requests(uint32_t most) : most_(most), size_(most) {}

    struct Answer {
        enum What : uint8_t {
            Pass,      // not one of these: the driver's
            Refuse,
            Done,      // no data
            Send,      // len bytes at data
            Receive,   // len bytes into data, then received()
        } what;
        uint8_t* data = nullptr;
        uint16_t len = 0;
    };
    // A class request to the adapter, at its setup stage.
    Answer setup(bool toHost, uint8_t request, uint16_t length);
    // The data of a Receive is in. False: refused, and the size stays.
    bool received();
    // The computer begins anew: as it is without a wish.
    void reset() { size_ = most_; }

    // The driver has one buffer to send from, so each block is one frame, less
    // than the least a computer may ask for (kLeast), whatever this is. What
    // may lie together are frames from before the computer opened the adapter:
    // a few short broadcasts.
    uint32_t size() const { return size_; }
    static constexpr uint32_t kLeast = 2048;

   private:
    uint32_t most_, size_;
    uint8_t buf_[8] = {};   // the NTB input size structure
};

}  // namespace ncm
