// UART frames between the base station and its modem (common/modem_frame.cpp).
#include <stdio.h>
#include <string.h>

#include "modem_frame.h"

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static uint32_t now = 0;

// One burst of bytes, after a pause.
static int feedAll(modem::Parser& p, const uint8_t* b, size_t n) {
    now += modem::kGapMs + 1;
    int frames = 0;
    for (size_t i = 0; i < n; ++i) frames += p.feed(b[i], now);
    return frames;
}

int main() {
    // The ExpressLRS bootloader frame's CRC (same polynomial) as a check value.
    const uint8_t crsf[] = {0x32, 0x62, 0x6C};
    CHECK(modem::crc8(crsf, sizeof crsf) == 0x0A);

    uint8_t frame[modem::kMaxFrame];
    const uint8_t data[] = {1, 2, modem::kSync, 4};
    size_t n = modem::encode(modem::kTx, data, sizeof data, frame, sizeof frame);
    CHECK(n == 8 && frame[0] == modem::kSync && frame[1] == modem::kTx && frame[2] == 4);

    modem::Parser p;
    // Boot noise with a sync byte in it first, then the frame.
    const uint8_t noise[] = {0x00, 0x72, 0xA5, 0xFF, 0x13};
    CHECK(feedAll(p, noise, sizeof noise) == 0);
    CHECK(feedAll(p, frame, n) == 1);
    // Without a pause the noise would have swallowed it.
    modem::Parser q;
    for (uint8_t b : noise) q.feed(b, now);
    int got = 0;
    for (size_t i = 0; i < n; ++i) got += q.feed(frame[i], now);
    CHECK(got == 0);
    CHECK(p.type() == modem::kTx && p.size() == 4 && !memcmp(p.data(), data, 4));

    // A damaged frame is refused and the next good one taken.
    uint8_t bad[modem::kMaxFrame];
    memcpy(bad, frame, n);
    bad[4] ^= 1;
    CHECK(feedAll(p, bad, n) == 0 && p.badFrames() >= 1);
    CHECK(feedAll(p, frame, n) == 1);

    // Empty frames, and the size limit.
    n = modem::encode(modem::kHello, nullptr, 0, frame, sizeof frame);
    CHECK(n == 4 && feedAll(p, frame, n) == 1 && p.type() == modem::kHello && p.size() == 0);
    uint8_t big[modem::kMaxData + 1] = {};
    CHECK(modem::encode(modem::kTx, big, sizeof big, frame, sizeof frame) == 0);
    CHECK(modem::encode(modem::kTx, big, modem::kMaxData, frame, sizeof frame) == modem::kMaxFrame);
    CHECK(modem::encode(modem::kTx, big, 4, frame, 7) == 0);
    // The longest frame, an update's piece with kRx's two bytes, comes through whole.
    for (size_t i = 0; i < sizeof big; ++i) big[i] = (uint8_t)(i * 7);
    n = modem::encode(modem::kRx, big, modem::kMaxData, frame, sizeof frame);
    CHECK(feedAll(p, frame, n) == 1 && p.type() == modem::kRx && p.size() == modem::kMaxData &&
          !memcmp(p.data(), big, modem::kMaxData));

    // The radio settings the base station sends, and the limits the modem keeps.
    uint8_t cfg[modem::kRadioBytes];
    modem::Radio r;
    CHECK(modem::encodeRadio({2479000, -3, {9, 406250}}, cfg) == modem::kRadioBytes);
    CHECK(modem::decodeRadio(cfg, sizeof cfg, &r) && r.khz == 2479000 && r.dbm == -3 && r.mod.sf == 9 && r.mod.bwHz == 406250);
    modem::encodeRadio({2479000, -3, {9, 400000}}, cfg);   // not an SX1280 bandwidth
    CHECK(!modem::decodeRadio(cfg, sizeof cfg, &r));
    modem::encodeRadio({2479000, -3, {13, 406250}}, cfg);
    CHECK(!modem::decodeRadio(cfg, sizeof cfg, &r));
    CHECK(!modem::decodeRadio(cfg, sizeof cfg - 1, &r));
    modem::encodeRadio({2479000, 2}, cfg);   // over the receiver's 100 mW step
    CHECK(!modem::decodeRadio(cfg, sizeof cfg, &r));
    modem::encodeRadio({2479000, -11}, cfg);
    CHECK(!modem::decodeRadio(cfg, sizeof cfg, &r));
    modem::encodeRadio({2483500, 0}, cfg);   // half of it outside the band
    CHECK(!modem::decodeRadio(cfg, sizeof cfg, &r));
    // An update's fast modulation at the link's frequency fits; 1625 kHz wide
    // at the band's last 812.5 kHz does not.
    modem::encodeRadio({2482000, -8, {6, 1625000}}, cfg);
    CHECK(modem::decodeRadio(cfg, sizeof cfg, &r) && r.mod.sf == 6);
    modem::encodeRadio({2483000, -8, {6, 1625000}}, cfg);
    CHECK(!modem::decodeRadio(cfg, sizeof cfg, &r));
    modem::encodeRadio({2400500, -8, {7, 812500}}, cfg);
    CHECK(modem::decodeRadio(cfg, sizeof cfg, &r));
    modem::encodeRadio({2479000, -3, {9, 406250}}, cfg);
    CHECK(modem::decodeRadio(cfg, sizeof cfg, &r));
    CHECK(r.khz == 2479000 && r.dbm == -3);   // a refused one leaves out alone

    // The bootloader command, found in the middle of other bytes, also after
    // a start of it that led nowhere.
    modem::LoaderCommand loader;
    const uint8_t line[] = {0xA5, 0xEC, 0x04, 0x32, 0xEC, 0xEC, 0x04, 0x32, 0x62, 0x6C, 0x0A, 0x00};
    int asked = 0, askedAt = -1;
    for (int i = 0; i < (int)sizeof line; ++i) if (loader.feed(line[i])) ++asked, askedAt = i;
    CHECK(asked == 1 && askedAt == 10);
    for (int i = 5; i < 10; ++i) CHECK(!loader.feed(line[i]));
    CHECK(loader.feed(line[10]));

    // Half a frame, then another speed of the line: the next frame is whole.
    modem::Parser changed;
    const uint8_t two[] = {1, 2};
    uint8_t whole[8];
    size_t len = modem::encode(modem::kInfo, two, sizeof two, whole, sizeof whole);
    for (int i = 0; i < 4; ++i) CHECK(!changed.feed(whole[i], 5));
    changed.drop();
    int after = 0;
    for (size_t i = 0; i < len; ++i) after += changed.feed(whole[i], 5);
    CHECK(after == 1 && changed.size() == 2 && changed.badFrames() == 0);

    printf("test_modem_frame: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
