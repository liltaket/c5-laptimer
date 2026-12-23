#include "sim_talk.h"

namespace sim {

void Talk::send(uint8_t type, const uint8_t* data, size_t n) {
    uint8_t frame[4 + 16];
    size_t len = modem::encode(type, data, n, frame, sizeof frame);
    if (len) line_.write(frame, len);
}

void Talk::sendSpeed(uint32_t baud) {
    uint8_t data[kSpeedBytes];
    send(kSpeed, data, encodeSpeed(baud, data));
}

void Talk::change(uint32_t baud) {
    if (baud != baud_) line_.speed(baud);
    baud_ = baud;
    agreed_ = false;
}

// The faster speed is asked for right behind the order, so that no stick
// packet falls between the two.
void Talk::sendOrder(uint32_t ms) {
    orderAtMs_ = ms;
    uint8_t data[kFollowBytes];
    send(kFollow, data, encodeFollow(order_, data));
    if (baud_ != modem::kBaud || tries_ >= kSpeedTries) return;
    ++tries_;
    sendSpeed(kFastBaud);
    change(kFastBaud);
    speedAtMs_ = ms;
}

void Talk::slow(uint32_t ms) {
    change(modem::kBaud);
    taken_ = false;
    sendOrder(ms);
}

void Talk::begin(const Follow& f, uint32_t ms) {
    baud_ = modem::kBaud;
    tries_ = 0;
    order(f, ms);
}

void Talk::order(const Follow& f, uint32_t ms) {
    order_ = f;
    taken_ = false;
    heardAtMs_ = ms;
    sendOrder(ms);
}

void Talk::end(const modem::Radio& radio) {
    uint8_t data[modem::kRadioBytes];
    send(modem::kConfig, data, modem::encodeRadio(radio, data));
    change(modem::kBaud);
    taken_ = false;
}

void Talk::tick(uint32_t ms) {
    if (ms - heardAtMs_ >= kSilentMostMs) {
        heardAtMs_ = ms;
        tries_ = 0;
        return slow(ms);
    }
    if (baud_ != modem::kBaud) {
        if (!agreed_ && ms - speedAtMs_ >= kEchoMs) return slow(ms);
        if (agreed_ && ms - speedAtMs_ >= kSpeedAgainMs) {
            speedAtMs_ = ms;
            sendSpeed(baud_);
        }
    }
    if (!taken_ && ms - orderAtMs_ >= kOrderAgainMs) sendOrder(ms);
}

void Talk::heard(uint8_t type, const uint8_t* data, size_t n, uint32_t ms) {
    heardAtMs_ = ms;
    uint32_t baud;
    Status s;
    if (type == kSpeedIs && decodeSpeed(data, n, &baud) && baud == baud_) {
        agreed_ = true;
        if (baud != modem::kBaud) tries_ = 0;
    } else if (type == kStatus && decodeStatus(data, n, &s)) {
        taken_ = s.id == order_.id;
    } else if (type == modem::kInfo) {   // it has restarted
        taken_ = false;
    }
}

void Talk::broken(uint32_t total, uint32_t ms) {
    if (ms - brokenAtMs_ >= kBrokenWithinMs) {
        brokenAtMs_ = ms;
        broken_ = total;
    }
    if (total - broken_ <= kBrokenMost || !agreed_ || baud_ == modem::kBaud) return;
    tries_ = kSpeedTries;
    sendSpeed(modem::kBaud);   // so that the board need not find out
    change(modem::kBaud);
}

}  // namespace sim
