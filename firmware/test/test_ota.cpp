// Firmware updates over the gate link, the timer's end: the signed
// manifest, unpacking a whole image and a delta, and the update steps with
// pieces lost and out of order (ota_manifest.cpp, ota_proto.cpp,
// ota_unpack.cpp, ota_device.cpp). The fixtures come from
// tools/ota_package.py with a test key (fixtures/ota/make_fixtures.py).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <atomic>
#include <chrono>
#include <string>
#include <thread>
#include <vector>

#include "gate_link.h"
#include "third_party/monocypher/monocypher-ed25519.h"
#include "ota_device.h"
#include "ota_manifest.h"
#include "ota_proto.h"
#include "ota_unpack.h"

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

using Bytes = std::vector<uint8_t>;

static Bytes load(const char* name) {
    std::string path = std::string("test/fixtures/ota/") + name;
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) {
        printf("missing fixture %s\n", path.c_str());
        exit(1);
    }
    Bytes b;
    uint8_t buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) b.insert(b.end(), buf, buf + n);
    fclose(f);
    return b;
}

static uint8_t key[ota::kPublicKeyBytes];
static Bytes oldImage, newImage, fullManifest, fullPayload, deltaManifest, deltaPayload;

static uint32_t rnd() {
    static uint32_t x = 12345;
    x ^= x << 13, x ^= x >> 17, x ^= x << 5;
    return x;
}

struct VecSink : ota::Sink {
    Bytes out;
    bool write(const uint8_t* p, size_t n) override {
        out.insert(out.end(), p, p + n);
        return true;
    }
};

struct VecSource : ota::Source {
    const Bytes& b;
    explicit VecSource(const Bytes& bytes) : b(bytes) {}
    bool read(uint32_t offset, uint8_t* out, size_t n) override {
        if (offset + n > b.size()) return false;
        memcpy(out, b.data() + offset, n);
        return true;
    }
};

static void testManifest() {
    ota::Manifest m;
    CHECK(ota::decode(fullManifest.data(), fullManifest.size(), m));
    CHECK(m.kind == ota::Kind::Full && m.imageSize == newImage.size() && m.payloadSize == fullPayload.size());
    CHECK(!strcmp(m.version, "test-1.0.0+c5") && m.id[0] == 0x11 && m.fromSize == 0);
    CHECK(ota::verify(fullManifest.data(), key));
    // Encoding gives back the bytes signed.
    uint8_t again[ota::kManifestBytes];
    ota::encode(m, again);
    CHECK(!memcmp(again, fullManifest.data(), sizeof again));
    // Any byte changed, the signature fails.
    for (size_t at : {0u, 9u, 20u, 100u, 131u, 140u}) {
        Bytes bad = fullManifest;
        bad[at] ^= 0x01;
        CHECK(!ota::verify(bad.data(), key));
    }
    uint8_t otherKey[ota::kPublicKeyBytes];
    memcpy(otherKey, key, sizeof otherKey);
    otherKey[3] ^= 0x80;
    CHECK(!ota::verify(fullManifest.data(), otherKey));
    CHECK(ota::decode(deltaManifest.data(), deltaManifest.size(), m));
    CHECK(m.kind == ota::Kind::Delta && m.fromSize == oldImage.size() && m.fromId[0] == 0x01);
    CHECK(ota::verify(deltaManifest.data(), key));
    // Format checks.
    Bytes bad = fullManifest;
    bad[3] = '2';
    CHECK(!ota::decode(bad.data(), bad.size(), m));
    bad = fullManifest;
    bad[4] = 3;
    CHECK(!ota::decode(bad.data(), bad.size(), m));
    CHECK(!ota::decode(fullManifest.data(), fullManifest.size() - 1, m));
    bad = deltaManifest;
    memset(bad.data() + 48, 0, 4);   // a delta without its from image
    CHECK(!ota::decode(bad.data(), bad.size(), m));
    // The hash is SHA-512's first 32 bytes, as the tool makes it.
    ota::Hash h;
    h.add(newImage.data(), 100);
    h.add(newImage.data() + 100, newImage.size() - 100);
    uint8_t got[ota::kHashBytes];
    h.done(got);
    CHECK(ota::decode(fullManifest.data(), fullManifest.size(), m) && !memcmp(got, m.imageHash, sizeof got));
}

// Feeds payload in pieces of random size; the sink's bytes and the verdict.
static bool unpack(ota::Kind kind, const Bytes& payload, uint32_t imageSize, Bytes* out, ota::Error* err,
                   const Bytes* from = nullptr) {
    VecSink sink;
    VecSource src(from ? *from : oldImage);
    ota::Unpacker u;
    if (!u.begin(kind, imageSize, from ? (uint32_t)from->size() : 0, from ? &src : nullptr, &sink)) return false;
    size_t at = 0;
    bool ok = true;
    while (ok && at < payload.size()) {
        size_t n = 1 + rnd() % 300;
        if (n > payload.size() - at) n = payload.size() - at;
        ok = u.feed(payload.data() + at, n, at + n == payload.size());
        at += n;
    }
    *out = sink.out;
    *err = u.error();
    return ok && u.complete();
}

static void testUnpack() {
    Bytes out;
    ota::Error err;
    CHECK(unpack(ota::Kind::Full, fullPayload, (uint32_t)newImage.size(), &out, &err));
    CHECK(out == newImage && err == ota::Error::None);
    CHECK(unpack(ota::Kind::Delta, deltaPayload, (uint32_t)newImage.size(), &out, &err, &oldImage));
    CHECK(out == newImage && err == ota::Error::None);

    // Truncated: never complete.
    Bytes cut(fullPayload.begin(), fullPayload.end() - 10);
    CHECK(!unpack(ota::Kind::Full, cut, (uint32_t)newImage.size(), &out, &err) && err == ota::Error::Payload);
    // A byte changed: the zlib stream or its checksum fails.
    for (size_t at : {2u, 500u, 6000u}) {
        Bytes bad = fullPayload;
        bad[at] ^= 0x55;
        CHECK(!unpack(ota::Kind::Full, bad, (uint32_t)newImage.size(), &out, &err));
    }
    // Bytes after the stream.
    Bytes more = fullPayload;
    more.push_back(0);
    CHECK(!unpack(ota::Kind::Full, more, (uint32_t)newImage.size(), &out, &err) && err == ota::Error::Payload);
    // The wrong size: a smaller image is refused before it overflows.
    CHECK(!unpack(ota::Kind::Full, fullPayload, (uint32_t)newImage.size() - 1, &out, &err) && err == ota::Error::Size);
    CHECK(out.size() <= newImage.size() - 1);
    CHECK(!unpack(ota::Kind::Full, fullPayload, (uint32_t)newImage.size() + 1, &out, &err) && err == ota::Error::Size);
    // A delta against another image comes out different (the hash catches it).
    Bytes other = oldImage;
    other[3000] ^= 0xFF;
    CHECK(unpack(ota::Kind::Delta, deltaPayload, (uint32_t)newImage.size(), &out, &err, &other) && out != newImage);
    // A delta from an image that is too short: the patch reads past its end.
    Bytes shorter(oldImage.begin(), oldImage.begin() + 1000);
    CHECK(!unpack(ota::Kind::Delta, deltaPayload, (uint32_t)newImage.size(), &out, &err, &shorter) &&
          err == ota::Error::Payload);
    // The whole image taken as a delta: not a patch.
    CHECK(!unpack(ota::Kind::Delta, fullPayload, (uint32_t)newImage.size(), &out, &err, &oldImage));
}

// The timer's flash and restarts, in memory.
struct FakePlatform : ota::Platform {
    Bytes runningImage = oldImage;
    uint8_t id[ota::kIdBytes] = {1, 2, 3, 4, 5, 6, 7, 8};
    bool trial = false;
    ota::Error may = ota::Error::None;
    Bytes slot;
    bool slotOpen = false, slotDone = false, activated = false, aborted = false, failWrite = false, failImage = false;
    uint32_t slotFor = 0;
    Bytes kept;
    int restarts = 0, updateRestarts = 0, confirms = 0;
    void running(uint8_t (&outId)[ota::kIdBytes], char (&version)[ota::kInfoVersion + 1], bool* onTrial) override {
        memcpy(outId, id, sizeof id);
        snprintf(version, sizeof version, "test-0.9");
        *onTrial = trial;
    }
    bool readRunning(uint32_t offset, uint8_t* out, size_t n) override {
        if (offset + n > runningImage.size()) return false;
        memcpy(out, runningImage.data() + offset, n);
        return true;
    }
    uint32_t slotSize() override { return 0x1E0000; }
    bool slotBegin(uint32_t size) override {
        slot.clear();
        slotOpen = true;
        slotFor = size;
        return true;
    }
    bool slotWrite(const uint8_t* p, size_t n) override {
        if (!slotOpen || failWrite || slot.size() + n > slotFor) return false;
        slot.insert(slot.end(), p, p + n);
        return true;
    }
    bool slotFinish() override {
        slotDone = slotOpen && slot.size() == slotFor && !failImage;
        return slotDone;
    }
    void slotAbort() override {
        aborted = true;
        slotOpen = false;
    }
    bool slotActivate() override { return activated = slotDone; }
    bool keepManifest(const uint8_t* raw) override {
        kept.assign(raw, raw + ota::kManifestBytes);
        return true;
    }
    void restart(bool updateMode) override {
        ++restarts;
        if (updateMode) ++updateRestarts;
    }
    void confirm() override { ++confirms; }
    ota::Error mayUpdate() override { return may; }
};

static void cmd(ota::Device& d, uint8_t c, const Bytes& args = {}, uint32_t now = 0) {
    d.command(c, args.data(), args.size(), now);
}

static Bytes fastArgs(uint8_t sf, uint32_t bw) {
    uint8_t a[ota::kFastArgs];
    ota::fastArgs({sf, bw}, a);
    return Bytes(a, a + sizeof a);
}

// Sends the payload in bursts within the room the acks give, losing some
// pieces; returns the acks it took.
static int transfer(ota::Device& d, const Bytes& payload, unsigned lossPercent, uint32_t* now) {
    const uint32_t total = ota::pieces((uint32_t)payload.size());
    int acks = 0;
    ota::Ack a = d.ack(1, 2);
    for (int round = 0; round < 10000 && a.next < total; ++round) {
        unsigned sent = 0;
        for (uint32_t i = a.next; i < (uint32_t)a.next + a.room && i < total && sent < 16; ++i) {
            uint32_t k = i - a.next;
            if (k < ota::kAckBits && (a.bits >> k & 1)) continue;   // it holds that one
            ota::Data p;
            p.net = 1, p.boot = 2, p.piece = (uint16_t)i;
            p.len = (uint8_t)ota::pieceBytes((uint32_t)payload.size(), i);
            p.bytes = payload.data() + i * ota::kPieceBytes;
            ++sent;
            p.ackNow = sent == 16 || i + 1 == total;
            if (rnd() % 100 < lossPercent) continue;
            d.piece(p, true, *now);
            *now += 20;
            // The worker keeps up, mostly.
            if (rnd() % 3) d.work();
        }
        while (d.work()) {
        }
        *now += 30;
        d.ackRequested(*now);
        if (rnd() % 100 < lossPercent) continue;   // the ack lost: ask again
        a = d.ack(1, 2);
        ++acks;
    }
    for (int i = 0; i < 10 && d.work(); ++i) {
    }
    return acks;
}

static void testUpdate(const Bytes& manifest, const Bytes& payload, unsigned loss) {
    FakePlatform p;
    uint32_t now = 1000;
    {
        ota::Device normal(p, key);
        ota::Info i = normal.info();
        CHECK(i.state == ota::State::Idle && !i.updateMode && i.id[0] == 1 && !strcmp(i.version, "test-0.9"));
        cmd(normal, gate::kCmdOtaBegin, manifest, now);
        i = normal.info();
        CHECK(i.state == ota::State::Restarting && i.error == ota::Error::None);
        CHECK(p.updateRestarts == 1 && p.kept == manifest);
        // A resend after that changes nothing.
        cmd(normal, gate::kCmdOtaBegin, manifest, now);
        CHECK(p.restarts == 1);
    }
    // The start into update mode.
    ota::Device d(p, key);
    CHECK(d.startUpdate(p.kept.data(), now) && d.updateMode());
    CHECK(d.info().state == ota::State::Preparing && d.ack(1, 2).room == 0);
    air::Modulation m;
    CHECK(!d.fast(&m));
    // Fast before it is ready: not yet.
    cmd(d, gate::kCmdOtaFast, fastArgs(6, 1625000), now);
    CHECK(!d.fast(&m));
    CHECK(!d.work() && d.info().state == ota::State::Ready && p.slotOpen && p.slotFor == newImage.size());
    cmd(d, gate::kCmdOtaFast, fastArgs(6, 1625000), now);
    CHECK(d.fast(&m) && m.sf == 6 && m.bwHz == 1625000);
    ota::Ack a = d.ack(1, 2);
    CHECK(a.next == 0 && a.room == ota::Device::kRing && a.bits == 0 && a.net == 1 && a.boot == 2);
    transfer(d, payload, loss, &now);
    ota::Info i = d.info();
    CHECK(i.state == ota::State::Done && i.error == ota::Error::None && i.done == payload.size());
    CHECK(p.slot == newImage && p.slotDone && !p.activated);
    // All in: after a quiet second the timer goes back to the link's modulation.
    d.tick(now + 500);
    CHECK(d.fast(&m));
    d.tick(now + ota::Device::kDoneSilenceMs + 10);
    CHECK(!d.fast(&m));
    cmd(d, gate::kCmdOtaCommit, {}, now + 2000);
    CHECK(p.activated && d.info().state == ota::State::Committing && p.restarts == 2 && p.updateRestarts == 1);
    cmd(d, gate::kCmdOtaCommit, {}, now + 2000);
    CHECK(p.restarts == 2);

    // The new image starts on trial; the base station confirms it.
    p.trial = true;
    ota::Device after(p, key);
    CHECK(after.info().onTrial && !after.info().confirmed);
    cmd(after, gate::kCmdOtaConfirm);
    CHECK(p.confirms == 1 && !after.info().onTrial && after.info().confirmed);
    cmd(after, gate::kCmdOtaConfirm);
    CHECK(p.confirms == 1);
}

// The radio's task and the worker, at once, as on the timer: a piece may be
// sent again just when the worker is done with it.
static void testTwoTasks() {
    // More pieces than the ring holds: zlib with one stored block.
    Bytes image(30000), payload = {0x78, 0x01, 0x01, 30000 & 0xFF, 30000 >> 8, ~30000 & 0xFF, ~30000 >> 8 & 0xFF};
    for (uint8_t& b : image) b = (uint8_t)rnd();
    payload.insert(payload.end(), image.begin(), image.end());
    uint32_t one = 1, two = 0;   // Adler-32
    for (uint8_t b : image) one = (one + b) % 65521, two = (two + one) % 65521;
    for (unsigned v : {two >> 8, two & 0xFF, one >> 8, one & 0xFF}) payload.push_back((uint8_t)v);
    ota::Manifest m;
    m.kind = ota::Kind::Full;
    m.imageSize = (uint32_t)image.size(), m.payloadSize = (uint32_t)payload.size();
    uint8_t seed[32], secret[64], pub[32], raw[ota::kManifestBytes];
    for (unsigned i = 0; i < sizeof seed; ++i) seed[i] = (uint8_t)i;   // the test key's (make_fixtures.py)
    crypto_ed25519_key_pair(secret, pub, seed);
    ota::encode(m, raw);
    crypto_ed25519_sign(raw + ota::kSignedBytes, secret, raw, ota::kSignedBytes);
    const uint32_t total = ota::pieces(m.payloadSize);
    CHECK(total > ota::Device::kRing);
    unsigned stopped = 0;
    for (int round = 0; round < 200 && !stopped; ++round) {
        FakePlatform p;
        ota::Device d(p, key);
        CHECK(d.startUpdate(raw, 1000) && !d.work() && d.info().state == ota::State::Ready);
        std::atomic<bool> over{false};
        std::thread worker([&] {
            while (!over) d.work();
        });
        const auto send = [&](uint32_t i) {
            ota::Data piece;
            piece.net = 1, piece.boot = 2, piece.piece = (uint16_t)i;
            piece.len = (uint8_t)ota::pieceBytes(m.payloadSize, i);
            piece.bytes = payload.data() + i * ota::kPieceBytes;
            d.piece(piece, true, 1000);
        };
        const auto from = std::chrono::steady_clock::now();
        // All of it is in then; only its hash is none.
        while (d.info().state != ota::State::Failed) {
            const ota::Ack a = d.ack(1, 2);
            for (uint32_t i = a.next; i < total && i < a.next + 4u; ++i) send(i);
            // The one the worker has now, again and again.
            for (unsigned k = 0; k < 50; ++k)
                if (const uint32_t i = d.info().done / ota::kPieceBytes; i < total) send(i);
            if (std::chrono::steady_clock::now() - from < std::chrono::seconds(5)) continue;
            printf("  stands still at piece %u of %u\n", (unsigned)a.next, (unsigned)total);
            ++stopped;
            break;
        }
        over = true;
        worker.join();
        CHECK(stopped || (p.slot == image && d.info().error == ota::Error::Hash));
    }
    CHECK(!stopped);
}

static void testRefused() {
    auto begin = [](FakePlatform& p, const Bytes& manifest) {
        ota::Device d(p, key);
        cmd(d, gate::kCmdOtaBegin, manifest);
        return d.info();
    };
    FakePlatform p;
    ota::Info i;
    Bytes bad = fullManifest;
    bad[10] ^= 1;
    i = begin(p, bad);
    CHECK(i.state == ota::State::Failed && i.error == ota::Error::BadSignature && !p.restarts && p.kept.empty());
    i = begin(p, Bytes(fullManifest.begin(), fullManifest.end() - 1));
    CHECK(i.error == ota::Error::BadManifest);
    p.may = ota::Error::Racing;
    CHECK(begin(p, fullManifest).error == ota::Error::Racing);
    p.may = ota::Error::Battery;
    CHECK(begin(p, fullManifest).error == ota::Error::Battery);
    p.may = ota::Error::None;
    p.trial = true;
    CHECK(begin(p, fullManifest).error == ota::Error::OnTrial);
    p.trial = false;
    // Kept since it started (online): the next command sees it.
    {
        p.trial = true;
        ota::Device d(p, key);
        CHECK(d.info().onTrial);
        p.trial = false;
        cmd(d, gate::kCmdOtaInfo);
        CHECK(!d.info().onTrial && !d.info().confirmed);
    }
    // A delta for another image than the one running.
    p.id[0] = 9;
    CHECK(begin(p, deltaManifest).error == ota::Error::WrongFrom);
    p.id[0] = 1;
    CHECK(!p.restarts);
    // An abort clears a refusal.
    ota::Device d(p, key);
    cmd(d, gate::kCmdOtaBegin, bad);
    cmd(d, gate::kCmdOtaAbort);
    CHECK(d.info().state == ota::State::Idle && d.info().error == ota::Error::None);
    // Update steps outside update mode do nothing.
    cmd(d, gate::kCmdOtaFast, fastArgs(6, 1625000));
    cmd(d, gate::kCmdOtaCommit);
    air::Modulation m;
    CHECK(!d.fast(&m) && !p.activated && !p.restarts);
    // A kept manifest that no longer checks: a normal start.
    ota::Device u(p, key);
    CHECK(!u.startUpdate(bad.data(), 0) && !u.updateMode());
}

// The battery rule both ends use.
static void testBattery() {
    hw::Power p;
    CHECK(ota::batteryAllows(p));   // unknown source: not a battery
    p.source = hw::Source::Poe;
    CHECK(ota::batteryAllows(p));
    p.source = hw::Source::Battery;
    CHECK(!ota::batteryAllows(p));   // voltage unknown
    p.batMv.set(ota::kMinBatteryMv);
    CHECK(ota::batteryAllows(p));
    p.batMv.set(ota::kMinBatteryMv - 20);
    CHECK(!ota::batteryAllows(p));
    p.batMv.set(4100);
    p.turningOff = true;
    CHECK(!ota::batteryAllows(p));
    p.turningOff = false;
    p.low = true;
    CHECK(!ota::batteryAllows(p));
}

static void testFailures() {
    // The running image differs from the delta's from image.
    {
        FakePlatform p;
        p.runningImage[100] ^= 1;
        ota::Device d(p, key);
        CHECK(d.startUpdate(deltaManifest.data(), 0));
        d.work();
        CHECK(d.info().state == ota::State::Failed && d.info().error == ota::Error::FromHash);
        d.work();
        CHECK(p.aborted);
        cmd(d, gate::kCmdOtaAbort);
        CHECK(p.restarts == 1 && p.updateRestarts == 0);
    }
    // A damaged piece (the radio's CRC let it through): unpacking or the hash fails.
    {
        FakePlatform p;
        ota::Device d(p, key);
        d.startUpdate(fullManifest.data(), 0);
        d.work();
        Bytes bad = fullPayload;
        bad[3000] ^= 0x10;
        uint32_t now = 0;
        transfer(d, bad, 0, &now);
        ota::Info i = d.info();
        CHECK(i.state == ota::State::Failed && (i.error == ota::Error::Payload || i.error == ota::Error::Hash));
        CHECK(!p.slotDone);
        cmd(d, gate::kCmdOtaCommit);
        CHECK(!p.activated);
    }
    // The flash fails.
    {
        FakePlatform p;
        p.failWrite = true;
        ota::Device d(p, key);
        d.startUpdate(fullManifest.data(), 0);
        d.work();
        uint32_t now = 0;
        transfer(d, fullPayload, 0, &now);
        CHECK(d.info().state == ota::State::Failed && d.info().error == ota::Error::Flash);
    }
    // The image check fails (esp_ota_end).
    {
        FakePlatform p;
        p.failImage = true;
        ota::Device d(p, key);
        d.startUpdate(fullManifest.data(), 0);
        d.work();
        uint32_t now = 0;
        transfer(d, fullPayload, 0, &now);
        CHECK(d.info().state == ota::State::Failed && d.info().error == ota::Error::Image);
    }
    // A fast modulation outside the list.
    {
        FakePlatform p;
        ota::Device d(p, key);
        d.startUpdate(fullManifest.data(), 0);
        d.work();
        cmd(d, gate::kCmdOtaFast, fastArgs(10, 406250));
        CHECK(d.info().state == ota::State::Failed && d.info().error == ota::Error::BadModulation);
    }
    // Silence: back to the link's modulation, and after a while to a normal start.
    {
        FakePlatform p;
        ota::Device d(p, key);
        d.startUpdate(fullManifest.data(), 0);
        d.work();
        cmd(d, gate::kCmdOtaFast, fastArgs(7, 812500), 100);
        air::Modulation m;
        d.tick(100 + ota::kFastSilenceMs - 10);
        CHECK(d.fast(&m));
        d.tick(100 + ota::kFastSilenceMs + 10);
        CHECK(!d.fast(&m) && d.info().state == ota::State::Ready);
        // The base station switches it back on.
        cmd(d, gate::kCmdOtaFast, fastArgs(7, 812500), 5000);
        CHECK(d.fast(&m));
        d.tick(5000 + ota::Device::kIdleMs + 10);
        CHECK(p.restarts == 1 && !p.updateRestarts && d.info().error == ota::Error::Timeout);
        d.tick(5000 + 2 * ota::Device::kIdleMs);
        CHECK(p.restarts == 1);
    }
    // Pieces outside the room, of the wrong length, or repeated are ignored.
    {
        FakePlatform p;
        ota::Device d(p, key);
        d.startUpdate(fullManifest.data(), 0);
        d.work();
        ota::Data x;
        x.piece = ota::Device::kRing;   // past the room
        x.len = ota::kPieceBytes;
        x.bytes = fullPayload.data();
        CHECK(!d.piece(x, true, 0) && d.ack(0, 0).bits == 0);
        x.piece = 1;
        x.len = 10;   // too short
        d.piece(x, true, 0);
        CHECK(d.ack(0, 0).bits == 0);
        x.len = ota::kPieceBytes;
        x.bytes = fullPayload.data() + ota::kPieceBytes;
        x.ackNow = true;
        CHECK(d.piece(x, true, 0));
        ota::Ack a = d.ack(0, 0);
        CHECK(a.next == 0 && a.bits == 2 && a.room == ota::Device::kRing && d.info().state == ota::State::Receiving);
        x.piece = 0;
        x.bytes = fullPayload.data();
        d.piece(x, true, 0);
        a = d.ack(0, 0);
        CHECK(a.next == 2 && a.bits == 0 && a.room == ota::Device::kRing - 2);
        CHECK(a.heard == 4);   // every piece heard counts, kept or not
        d.work();   // two pieces unpacked, then nothing waits
        a = d.ack(0, 0);
        CHECK(a.next == 2 && a.room == ota::Device::kRing && d.info().done == 2 * ota::kPieceBytes);
        d.piece(x, true, 0);   // piece 0 again: already taken
        CHECK(d.ack(0, 0).next == 2);
    }
}

// Pieces anybody may have sent (a paired timer's have no tag) do not hold a
// timer in update mode: only what its own base station says does.
static void testStrangersPieces() {
    for (bool trusted : {false, true}) {
        FakePlatform p;
        ota::Device d(p, key);
        d.startUpdate(fullManifest.data(), 0);
        d.work();
        ota::Data x;
        x.len = ota::kPieceBytes;
        for (uint32_t now = 0; now < 2 * ota::Device::kIdleMs; now += 10000, ++x.piece) {
            CHECK((x.piece + 1u) * ota::kPieceBytes < fullPayload.size());
            x.bytes = fullPayload.data() + x.piece * ota::kPieceBytes;
            d.piece(x, trusted, now);
            d.work();
            d.tick(now);
        }
        CHECK((p.restarts + p.updateRestarts == 0) == trusted);
    }
}

static void testProto() {
    ota::Info i;
    i.state = ota::State::Receiving;
    i.error = ota::Error::Hash;
    i.updateMode = true, i.confirmed = true;
    i.protocol = 5;
    i.done = 123456;
    i.id[7] = 0xEE;
    const char* longText = "a version longer than twenty-four bytes";
    memcpy(i.version, longText, ota::kInfoVersion);
    uint8_t raw[ota::kInfoBytes];
    ota::encodeInfo(i, raw);
    ota::Info o;
    CHECK(ota::decodeInfo(raw, sizeof raw, o));
    CHECK(o.state == i.state && o.error == i.error && o.updateMode && !o.onTrial && o.confirmed && o.protocol == 5 &&
          o.done == 123456);
    CHECK(o.id[7] == 0xEE && !strcmp(o.version, "a version longer than tw"));
    // Older timers leave protocol bits 0: decoded as protocol 1.
    uint8_t legacy[ota::kInfoBytes + 4] = {};
    memcpy(legacy, raw, sizeof raw);
    legacy[3] &= 0x07;
    CHECK(ota::decodeInfo(legacy, ota::kInfoBytes, o) && o.protocol == 1);
    // Newer timers may append trailing bytes: still decoded cleanly.
    CHECK(ota::decodeInfo(legacy, sizeof legacy, o) && o.state == i.state && o.protocol == 1);
    raw[1] = 200;
    CHECK(!ota::decodeInfo(raw, sizeof raw, o));

    uint8_t pkt[sx::kMaxPayload];
    uint8_t bytes[ota::kPieceBytes];
    for (size_t k = 0; k < sizeof bytes; ++k) bytes[k] = (uint8_t)k;
    ota::Data d;
    d.net = 0xC5A7, d.boot = 77, d.piece = 65000, d.ackNow = true, d.len = (uint8_t)ota::kPieceBytes, d.bytes = bytes;
    size_t n = ota::encodeData(d, 9, pkt, sizeof pkt);
    CHECK(n == sx::kMaxPayload);
    lorapkt::Packet lp;
    ota::Data e;
    CHECK(lorapkt::decode(pkt, n, lp) && ota::decodeData(lp, e));
    CHECK(e.net == d.net && e.boot == 77 && e.piece == 65000 && e.ackNow && e.len == d.len && !memcmp(e.bytes, bytes, d.len));
    d.len = (uint8_t)(ota::kPieceBytes + 1);
    CHECK(ota::encodeData(d, 9, pkt, sizeof pkt) == 0);

    ota::Ack a;
    a.net = 1, a.boot = 2, a.next = 300, a.room = 40, a.bits = 0x80000001u, a.state = ota::State::Ready;
    a.heard = 201, a.badCrc = 7;
    n = ota::encodeAck(a, 1, pkt, sizeof pkt);
    ota::Ack b;
    CHECK(lorapkt::decode(pkt, n, lp) && ota::decodeAck(lp, b));
    CHECK(b.next == 300 && b.room == 40 && b.bits == 0x80000001u && b.state == ota::State::Ready && b.boot == 2);
    CHECK(b.heard == 201 && b.badCrc == 7);
    uint16_t net, boot;
    n = ota::encodeAckReq(5, 6, 1, pkt, sizeof pkt);
    CHECK(lorapkt::decode(pkt, n, lp) && ota::decodeAckReq(lp, &net, &boot) && net == 5 && boot == 6);
    CHECK(!ota::decodeData(lp, e) && !ota::decodeAck(lp, b));

    CHECK(ota::fastAllowed({6, 1625000}) && ota::fastAllowed({5, 1625000}) && ota::fastAllowed({8, 812500}));
    CHECK(!ota::fastAllowed({10, 406250}) && !ota::fastAllowed({7, 406250}) && !ota::fastAllowed({9, 812500}));
    CHECK(ota::pieces(1) == 1 && ota::pieces(ota::kPieceBytes) == 1 && ota::pieces(ota::kPieceBytes + 1) == 2);
    CHECK(ota::pieceBytes(ota::kPieceBytes + 1, 1) == 1);

    // The update state as a gate link reply, the answer to any update command.
    gate::Station st(gate::kDefaultNet, 42);
    gate::Poll q;
    q.net = gate::kDefaultNet, q.cmdSeq = 3, q.cmd = gate::kCmdOtaInfo;
    gate::State s;
    s.ota = i;
    n = st.reply(q, s, 1, pkt, sizeof pkt);
    gate::Reply r;
    CHECK(n > 0 && n <= gate::kLongestReply && lorapkt::decode(pkt, n, lp) && gate::decodeReply(lp, r));
    CHECK(r.type == lorapkt::kTypeGateOta && r.boot == 42 && r.ota.state == ota::State::Receiving && r.ota.done == 123456);
    // The manifest fits a poll.
    q.cmd = gate::kCmdOtaBegin;
    q.argLen = ota::kManifestBytes;
    memcpy(q.args, fullManifest.data(), ota::kManifestBytes);
    n = gate::encodePoll(q, 1, pkt, sizeof pkt);
    gate::Poll back;
    CHECK(n > 0 && lorapkt::decode(pkt, n, lp) && gate::decodePoll(lp, back) && back.argLen == ota::kManifestBytes &&
          !memcmp(back.args, fullManifest.data(), ota::kManifestBytes));
}

int main() {
    Bytes k = load("test_key.pub");
    memcpy(key, k.data(), sizeof key);
    oldImage = load("old.bin");
    newImage = load("new.bin");
    fullManifest = load("full.manifest");
    fullPayload = load("full.payload");
    deltaManifest = load("delta.manifest");
    deltaPayload = load("delta.payload");
    testManifest();
    testUnpack();
    testStrangersPieces();
    testProto();
    testUpdate(fullManifest, fullPayload, 0);
    testUpdate(fullManifest, fullPayload, 20);
    testUpdate(deltaManifest, deltaPayload, 0);
    testUpdate(deltaManifest, deltaPayload, 30);
    testTwoTasks();
    testRefused();
    testBattery();
    testFailures();
    printf("test_ota: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
