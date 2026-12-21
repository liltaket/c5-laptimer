// The base station's own update (common/self_update.cpp): a package read as
// it is uploaded, in pieces of any size, against the test fixtures
// (firmware/test/fixtures/ota/make_fixtures.py: update.c5u carries new.bin
// whole first, signed with test_key.pub's key; its images say chip 0).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>
#include <vector>

#include "self_update.h"

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

using Bytes = std::vector<uint8_t>;

static Bytes load(const char* name) {
    std::string path = std::string("../firmware/test/fixtures/ota/") + name;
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
static Bytes newImage, package;

struct MemSink : ota::Sink {
    Bytes b;
    bool full = false;   // the flash refuses
    bool write(const uint8_t* p, size_t n) override {
        if (full) return false;
        b.insert(b.end(), p, p + n);
        return true;
    }
};

// Feeds data in pieces of piece bytes; the result of finish(), or false once a feed refused.
static bool run(selfUpdate::Reader& r, MemSink& s, const Bytes& data, size_t piece, uint32_t slot = 0x140000) {
    r.begin(&s, slot);
    for (size_t at = 0; at < data.size(); at += piece) {
        size_t n = data.size() - at < piece ? data.size() - at : piece;
        if (!r.feed(data.data() + at, n)) return false;
    }
    return r.finish();
}

int main() {
    Bytes k = load("test_key.pub");
    memcpy(key, k.data(), sizeof key);
    newImage = load("new.bin");
    package = load("update.c5u");
    const uint16_t chip = (uint16_t)(newImage[12] | newImage[13] << 8);

    // Whole, in any piece size: the image comes out as built.
    for (size_t piece : {1, 7, 240, 4096, 1 << 20}) {
        selfUpdate::Reader r(key, chip);
        MemSink s;
        CHECK(run(r, s, package, piece));
        CHECK(s.b == newImage && r.manifest().imageSize == newImage.size());
        CHECK(!memcmp(r.manifest().id, newImage.data() + 176, ota::kIdBytes));
    }
    // An image for another chip (a timer package at the base station).
    {
        selfUpdate::Reader r(key, (uint16_t)(chip + 9));
        MemSink s;
        CHECK(!run(r, s, package, 4096) && strstr(r.why(), "another board"));
        CHECK(s.b.empty());
    }
    // Signed with another key.
    {
        Bytes bad = package;
        bad[8 + 20] ^= 1;   // a signed byte of the first manifest
        selfUpdate::Reader r(key, chip);
        MemSink s;
        CHECK(!run(r, s, bad, 4096) && strstr(r.why(), "signed"));
        CHECK(s.b.empty());
    }
    // A damaged payload: refused, whatever came out before.
    {
        Bytes bad = package;
        bad[8 + ota::kManifestBytes + 300] ^= 0x5A;
        selfUpdate::Reader r(key, chip);
        MemSink s;
        CHECK(!run(r, s, bad, 4096) && r.why());
    }
    // Cut short.
    {
        Bytes cut(package.begin(), package.begin() + 8 + ota::kManifestBytes + 500);
        selfUpdate::Reader r(key, chip);
        MemSink s;
        CHECK(!run(r, s, cut, 4096) && strstr(r.why(), "ended early"));
    }
    // Not a package at all, and a slot too small for the image.
    {
        selfUpdate::Reader r(key, chip);
        MemSink s;
        CHECK(!run(r, s, newImage, 4096) && strstr(r.why(), "not an update package"));
        CHECK(!run(r, s, package, 4096, (uint32_t)newImage.size() - 1) && strstr(r.why(), "larger"));
    }
    // The flash refuses a write.
    {
        selfUpdate::Reader r(key, chip);
        MemSink s;
        s.full = true;
        CHECK(!run(r, s, package, 4096) && strstr(r.why(), "flash"));
    }
    printf("test_self_update: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
