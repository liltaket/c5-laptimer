// Raw flash voice storage (common/voice_flash.cpp): shared spiffs partition
// tail bounds, streaming sector writes, atomic header commits, MIME
// sanitization, ETag generation, and failure/abort safety.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <new>
#include <string>
#include <vector>

#include "voice_flash.h"

// All the arrays asked for: how many are there now, and whether there is memory for one that may fail.
static int arrays = 0;
static bool noMemory = false;
void* operator new[](size_t n, const std::nothrow_t&) noexcept {
    void* p = noMemory ? nullptr : malloc(n);
    arrays += p != nullptr;
    return p;
}
void* operator new[](size_t n) {
    ++arrays;
    return malloc(n);
}
void operator delete[](void* p) noexcept {
    arrays -= p != nullptr;
    free(p);
}
void operator delete[](void* p, size_t) noexcept { operator delete[](p); }

static int checks = 0, fails = 0;
#define CHECK(c)                                                                       \
    do {                                                                               \
        ++checks;                                                                      \
        if (!(c)) {                                                                    \
            ++fails;                                                                   \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                        \
        }                                                                              \
    } while (0)

namespace {

class SimFlash : public voiceFlash::Backend {
public:
    explicit SimFlash(uint32_t size) : mem_(size, 0xFF) {}

    uint32_t partitionSize() const override { return static_cast<uint32_t>(mem_.size()); }

    bool read(uint32_t offset, uint8_t* out, size_t n) override {
        if (offset > mem_.size() || n > mem_.size() - offset) return false;
        memcpy(out, mem_.data() + offset, n);
        return true;
    }

    bool eraseSector(uint32_t offset) override {
        ++eraseCalls;
        if ((offset % voiceFlash::kSector) != 0) return false;
        if (offset < voiceFlash::kRegionStart || offset + voiceFlash::kSector > mem_.size()) {
            touchedOtaRegion = true;
            return false;
        }
        if (failNextErase) {
            failNextErase = false;
            return false;
        }
        memset(mem_.data() + offset, 0xFF, voiceFlash::kSector);
        return true;
    }

    bool write(uint32_t offset, const uint8_t* data, size_t n) override {
        ++writeCalls;
        if (offset < voiceFlash::kRegionStart || offset > mem_.size() || n > mem_.size() - offset) {
            touchedOtaRegion = true;
            return false;
        }
        if (failNextWrite) {
            failNextWrite = false;
            return false;
        }
        // Enforce real NOR flash semantics: writing can only clear 1 -> 0 bits.
        for (size_t i = 0; i < n; ++i) {
            if ((mem_[offset + i] & data[i]) != data[i]) {
                norViolation = true;
                return false;
            }
            mem_[offset + i] &= data[i];
        }
        return true;
    }

    // Fill the OTA region with a sentinel pattern to prove voice_store never touches it.
    void fillOtaSentinel() {
        for (uint32_t i = 0; i < voiceFlash::kRegionStart && i < mem_.size(); ++i) {
            mem_[i] = static_cast<uint8_t>((i * 31u + 7u) & 0xFFu);
        }
    }

    bool otaSentinelIntact() const {
        for (uint32_t i = 0; i < voiceFlash::kRegionStart && i < mem_.size(); ++i) {
            if (mem_[i] != static_cast<uint8_t>((i * 31u + 7u) & 0xFFu)) return false;
        }
        return true;
    }

    void corruptByte(uint32_t offset, uint8_t v) { mem_[offset] = v; }

    // The header where 0.1.0-alpha.9 kept it, and none at today's place (its format is the same).
    void moveHeaderToAlpha9() {
        memcpy(mem_.data() + voiceFlash::kAlpha9HeaderOffset, mem_.data() + voiceFlash::kHeaderOffset,
               voiceFlash::kSector);
        memset(mem_.data() + voiceFlash::kHeaderOffset, 0xFF, voiceFlash::kSector);
    }

    // As if the pack in it had this size.
    void packSize(uint32_t size) { entrySize(static_cast<size_t>(voiceFlash::Slot::PackMp3), size); }
    void entrySize(size_t entry, uint32_t size) {
        voiceFlash::Header h;
        memcpy(&h, mem_.data() + voiceFlash::kHeaderOffset, sizeof h);
        h.entries[entry].size = size;
        uint32_t sum = 2166136261u;
        for (size_t i = 0; i < offsetof(voiceFlash::Header, headerFnv1a); ++i) sum = (sum ^ reinterpret_cast<const uint8_t*>(&h)[i]) * 16777619u;
        h.headerFnv1a = sum;
        memcpy(mem_.data() + voiceFlash::kHeaderOffset, &h, sizeof h);
    }

    int eraseCalls = 0;
    int writeCalls = 0;
    bool touchedOtaRegion = false;
    bool norViolation = false;
    bool failNextErase = false;
    bool failNextWrite = false;

private:
    std::vector<uint8_t> mem_;
};

std::vector<uint8_t> makePattern(size_t n, uint32_t seed) {
    std::vector<uint8_t> v(n);
    uint32_t x = seed;
    for (size_t i = 0; i < n; ++i) {
        x = x * 1664525u + 1013904223u;
        v[i] = static_cast<uint8_t>(x >> 24);
    }
    return v;
}

bool streamUpload(voiceFlash::Store& store, voiceFlash::Slot slot, const std::vector<uint8_t>& data, size_t chunkSize,
                  const char* contentType, uint32_t declaredSize, int* statusOut, uint32_t* bytesOut) {
    int status = 200;
    const char* why = nullptr;
    if (!store.writeBegin(slot, contentType, declaredSize, &status, &why)) {
        if (statusOut) *statusOut = status;
        return false;
    }
    for (size_t off = 0; off < data.size(); off += chunkSize) {
        size_t n = data.size() - off;
        if (n > chunkSize) n = chunkSize;
        if (!store.write(data.data() + off, n, &status, &why)) {
            store.writeAbort();
            if (statusOut) *statusOut = status;
            return false;
        }
    }
    uint32_t written = 0;
    if (!store.writeFinish(&written, &status, &why)) {
        if (statusOut) *statusOut = status;
        return false;
    }
    if (statusOut) *statusOut = 200;
    if (bytesOut) *bytesOut = written;
    return true;
}

void testSmallPartitionFailsClosed() {
    SimFlash small(voiceFlash::kRegionEnd - voiceFlash::kSector);
    voiceFlash::Store s;
    CHECK(!s.begin(&small));
    CHECK(!s.ready());
    int status = 0;
    const char* why = nullptr;
    CHECK(!s.writeBegin(voiceFlash::Slot::PackMp3, "audio/mpeg", 10, &status, &why));
    CHECK(status == 503);
}

void testLayoutAndMimeSanitization() {
    CHECK(voiceFlash::kRegionStart == 0x100000);
    CHECK(voiceFlash::kRegionEnd == 0x160000);
    CHECK(voiceFlash::slotSpec(voiceFlash::Slot::PackMp3)->offset == 0x100000);
    CHECK(voiceFlash::slotSpec(voiceFlash::Slot::PackMp3)->maxSize == 212992);
    CHECK(voiceFlash::slotSpec(voiceFlash::Slot::PackJson)->offset == 0x13C000);
    CHECK(voiceFlash::slotSpec(voiceFlash::Slot::PackJson)->maxSize == 12288);
    for (int seat = 0; seat < voiceFlash::kPilotCount; ++seat) {
        voiceFlash::Slot sl;
        CHECK(voiceFlash::pilotSlot(seat, &sl));
        const auto* sp = voiceFlash::slotSpec(sl);
        CHECK(sp != nullptr);
        CHECK(sp->offset == 0x140000u + static_cast<uint32_t>(seat) * 0x4000u);
        CHECK(sp->maxSize == 16384u);
    }
    voiceFlash::Slot bad;
    CHECK(!voiceFlash::pilotSlot(-1, &bad));
    CHECK(!voiceFlash::pilotSlot(6, &bad));

    char clean[24];
    CHECK(voiceFlash::sanitizeAudioType("AUDIO/MPEG; charset=utf-8", clean) && !strcmp(clean, "audio/mpeg"));
    CHECK(voiceFlash::sanitizeAudioType("audio/ogg", clean) && !strcmp(clean, "audio/ogg"));
    CHECK(voiceFlash::sanitizeAudioType("audio/x-wav", clean) && !strcmp(clean, "audio/x-wav"));
    CHECK(!voiceFlash::sanitizeAudioType("text/html", clean));
    CHECK(!voiceFlash::sanitizeAudioType("audio/", clean));
    CHECK(!voiceFlash::sanitizeAudioType("audio/bad type", clean));
    CHECK(!voiceFlash::sanitizeAudioType("audio/way-too-long-subtype-name", clean));
    CHECK(!voiceFlash::sanitizeAudioType("", clean));
    CHECK(!voiceFlash::sanitizeAudioType(nullptr, clean));
}

void testUploadReadPersistAndRemove() {
    SimFlash flash(voiceFlash::kRegionEnd);
    flash.fillOtaSentinel();

    voiceFlash::Store store;
    CHECK(store.begin(&flash));
    CHECK(store.ready());
    CHECK(store.entry(voiceFlash::Slot::PackMp3).size == 0);

    // A full-sized voice pack MP3 in 1436-byte HTTP_RAW_BUFLEN chunks.
    auto mp3 = makePattern(voiceFlash::kPackMp3MaxSize, 1);
    auto manifest = makePattern(2383, 2);
    int status = 0;
    uint32_t written = 0;
    CHECK(streamUpload(store, voiceFlash::Slot::PackMp3, mp3, 1436, "audio/mpeg", mp3.size(), &status, &written));
    CHECK(status == 200 && written == mp3.size());
    CHECK(streamUpload(store, voiceFlash::Slot::PackJson, manifest, 512, "application/json", manifest.size(), &status,
                       &written));
    CHECK(status == 200 && written == manifest.size());

    // Upload all pilot clips including exact max size (16,384 B) on seat 5.
    std::vector<std::vector<uint8_t>> pilots(voiceFlash::kPilotCount);
    for (int seat = 0; seat < voiceFlash::kPilotCount; ++seat) {
        voiceFlash::Slot sl;
        CHECK(voiceFlash::pilotSlot(seat, &sl));
        size_t sz = (seat == 5) ? voiceFlash::kPilotMaxSize : (1000u + static_cast<size_t>(seat) * 777u);
        pilots[seat] = makePattern(sz, 100u + seat);
        const char* ct = (seat == 3) ? "AUDIO/OGG; codecs=opus" : (seat == 4 ? "text/plain" : "audio/wav");
        CHECK(streamUpload(store, sl, pilots[seat], 1436, ct, sz, &status, &written));
        CHECK(status == 200 && written == sz);
    }

    CHECK(!flash.touchedOtaRegion);
    CHECK(!flash.norViolation);
    CHECK(flash.otaSentinelIntact());

    // Re-open from simulated flash (reboot persistence).
    voiceFlash::Store rebooted;
    CHECK(rebooted.begin(&flash));
    CHECK(rebooted.entry(voiceFlash::Slot::PackMp3).size == mp3.size());
    CHECK(rebooted.entry(voiceFlash::Slot::PackJson).size == manifest.size());
    CHECK(!strcmp(rebooted.contentType(voiceFlash::Slot::PackMp3), "audio/mpeg"));
    CHECK(!strcmp(rebooted.contentType(voiceFlash::Slot::PackJson), "application/json"));

    // Verify full readback of MP3 and JSON.
    std::vector<uint8_t> gotMp3(mp3.size());
    CHECK(rebooted.read(voiceFlash::Slot::PackMp3, 0, gotMp3.data(), gotMp3.size()));
    CHECK(gotMp3 == mp3);
    std::vector<uint8_t> gotJson(manifest.size());
    CHECK(rebooted.read(voiceFlash::Slot::PackJson, 0, gotJson.data(), gotJson.size()));
    CHECK(gotJson == manifest);

    // Verify ETag format.
    char etag[24];
    voiceFlash::formatEtag(rebooted.entry(voiceFlash::Slot::PackMp3), etag);
    CHECK(etag[0] == '"' && etag[strlen(etag) - 1] == '"');
    CHECK(std::string(etag).find("212992-") == 1);

    // Verify pilot content types and readback.
    for (int seat = 0; seat < voiceFlash::kPilotCount; ++seat) {
        voiceFlash::Slot sl;
        CHECK(voiceFlash::pilotSlot(seat, &sl));
        CHECK(rebooted.entry(sl).size == pilots[seat].size());
        std::vector<uint8_t> got(pilots[seat].size());
        CHECK(rebooted.read(sl, 0, got.data(), got.size()));
        CHECK(got == pilots[seat]);
        if (seat == 3) CHECK(!strcmp(rebooted.contentType(sl), "audio/ogg"));
        else if (seat == 4) CHECK(!strcmp(rebooted.contentType(sl), "audio/mpeg"));   // invalid type falls back
        else CHECK(!strcmp(rebooted.contentType(sl), "audio/wav"));
    }

    // Remove pilot 3, verify others untouched and second remove does no flash erase.
    const char* why = nullptr;
    CHECK(rebooted.remove(voiceFlash::Slot::Pilot3, &why));
    CHECK(rebooted.entry(voiceFlash::Slot::Pilot3).size == 0);
    int erasesBefore = flash.eraseCalls;
    CHECK(rebooted.remove(voiceFlash::Slot::Pilot3, &why));
    CHECK(flash.eraseCalls == erasesBefore);
    CHECK(rebooted.entry(voiceFlash::Slot::Pilot5).size == voiceFlash::kPilotMaxSize);
    CHECK(flash.otaSentinelIntact());
}

void testErrorsAbortsAndOversize() {
    SimFlash flash(voiceFlash::kRegionEnd);
    flash.fillOtaSentinel();
    voiceFlash::Store store;
    CHECK(store.begin(&flash));

    auto clip = makePattern(5000, 77);
    auto mp3 = makePattern(10000, 88);
    int status = 0;
    uint32_t written = 0;
    CHECK(streamUpload(store, voiceFlash::Slot::PackMp3, mp3, 1436, "audio/mpeg", mp3.size(), &status, &written));
    CHECK(streamUpload(store, voiceFlash::Slot::Pilot0, clip, 1436, "audio/mpeg", clip.size(), &status, &written));

    // Oversize rejected at declaredSize check with 413 without erasing existing slot.
    int erasesBefore = flash.eraseCalls;
    auto tooBig = makePattern(voiceFlash::kPilotMaxSize + 1, 99);
    CHECK(!streamUpload(store, voiceFlash::Slot::Pilot0, tooBig, 1436, "audio/mpeg", tooBig.size(), &status, &written));
    CHECK(status == 413);
    CHECK(flash.eraseCalls == erasesBefore);
    CHECK(store.entry(voiceFlash::Slot::Pilot0).size == clip.size());

    // Empty upload rejected with 400 without erasing existing slot.
    std::vector<uint8_t> empty;
    CHECK(!streamUpload(store, voiceFlash::Slot::Pilot0, empty, 1436, "audio/mpeg", 0, &status, &written));
    CHECK(status == 400);
    CHECK(flash.eraseCalls == erasesBefore);
    CHECK(store.entry(voiceFlash::Slot::Pilot0).size == clip.size());

    // Oversize without declaredSize fails mid-stream with 413, clears only Pilot0, keeps PackMp3 intact!
    CHECK(!streamUpload(store, voiceFlash::Slot::Pilot0, tooBig, 1436, "audio/mpeg", 0, &status, &written));
    CHECK(status == 413);
    CHECK(store.entry(voiceFlash::Slot::Pilot0).size == 0);
    CHECK(store.entry(voiceFlash::Slot::PackMp3).size == mp3.size());
    std::vector<uint8_t> gotMp3(mp3.size());
    CHECK(store.read(voiceFlash::Slot::PackMp3, 0, gotMp3.data(), gotMp3.size()));
    CHECK(gotMp3 == mp3);

    // Corrupt header sector fails safe to empty entries.
    flash.corruptByte(voiceFlash::kHeaderOffset + 8, 0x00);
    voiceFlash::Store afterCorrupt;
    CHECK(afterCorrupt.begin(&flash));
    CHECK(afterCorrupt.entry(voiceFlash::Slot::PackMp3).size == 0);
    CHECK(!flash.touchedOtaRegion);
    CHECK(!flash.norViolation);
    CHECK(flash.otaSentinelIntact());
}

// After the self-update from 0.1.0-alpha.9 the uploaded pilot clips are still there.
void testKeepsAlpha9PilotClips() {
    SimFlash flash(voiceFlash::kRegionEnd);
    voiceFlash::Store before;
    CHECK(before.begin(&flash));
    auto clip = makePattern(5000, 5);
    auto mp3 = makePattern(10000, 6);
    int status = 0;
    uint32_t written = 0;
    CHECK(streamUpload(before, voiceFlash::Slot::PackMp3, mp3, 1436, "audio/mpeg", mp3.size(), &status, &written));
    CHECK(streamUpload(before, voiceFlash::Slot::Pilot2, clip, 1436, "audio/ogg", clip.size(), &status, &written));
    flash.moveHeaderToAlpha9();

    voiceFlash::Store updated;
    CHECK(updated.begin(&flash));
    CHECK(updated.entry(voiceFlash::Slot::PackMp3).size == 0);   // the pack moved
    CHECK(updated.entry(voiceFlash::Slot::Pilot2).size == clip.size());
    CHECK(!strcmp(updated.contentType(voiceFlash::Slot::Pilot2), "audio/ogg"));
    std::vector<uint8_t> got(clip.size());
    CHECK(updated.read(voiceFlash::Slot::Pilot2, 0, got.data(), got.size()));
    CHECK(got == clip);
    CHECK(!flash.touchedOtaRegion);

    // Written at once, so it survives the package that overwrites the old header.
    flash.corruptByte(voiceFlash::kAlpha9HeaderOffset, 0);
    voiceFlash::Store later;
    CHECK(later.begin(&flash));
    CHECK(later.entry(voiceFlash::Slot::Pilot2).size == clip.size());
}

// From when the last two channels had a place too: what the header says of those goes, once, and the other clips stay.
void testGivesUpTheLastTwoClips() {
    for (size_t entry : {8, 9}) {
        SimFlash flash(voiceFlash::kRegionEnd);
        voiceFlash::Store before;
        CHECK(before.begin(&flash));
        auto clip = makePattern(5000, 5);
        int status = 0;
        uint32_t written = 0;
        CHECK(streamUpload(before, voiceFlash::Slot::Pilot5, clip, 1436, "audio/ogg", clip.size(), &status, &written));
        flash.entrySize(entry, 5000);
        voiceFlash::Store updated, later;
        int erases = flash.eraseCalls;
        CHECK(updated.begin(&flash) && updated.entry(voiceFlash::Slot::Pilot5).size == clip.size());
        CHECK(flash.eraseCalls == erases + 1);
        CHECK(later.begin(&flash) && later.entry(voiceFlash::Slot::Pilot5).size == clip.size());
        CHECK(flash.eraseCalls == erases + 1);
    }
}

// From when a pack had 240 KiB: it goes with its manifest, at once and for
// good, and the pilots' clips stay.
void testDropsALargerPack() {
    SimFlash flash(voiceFlash::kRegionEnd);
    voiceFlash::Store before;
    CHECK(before.begin(&flash));
    auto clip = makePattern(5000, 5);
    auto part = makePattern(2000, 6);
    int status = 0;
    uint32_t written = 0;
    CHECK(streamUpload(before, voiceFlash::Slot::PackMp3, part, 1436, "audio/mpeg", part.size(), &status, &written));
    CHECK(streamUpload(before, voiceFlash::Slot::PackJson, part, 1436, "application/json", part.size(), &status, &written));
    CHECK(streamUpload(before, voiceFlash::Slot::Pilot2, clip, 1436, "audio/ogg", clip.size(), &status, &written));
    flash.packSize(245760);

    voiceFlash::Store updated;
    CHECK(updated.begin(&flash) && !updated.entry(voiceFlash::Slot::PackMp3).size && !updated.entry(voiceFlash::Slot::PackJson).size);
    std::vector<uint8_t> got(clip.size());
    CHECK(updated.read(voiceFlash::Slot::Pilot2, 0, got.data(), got.size()) && got == clip);
    const int erases = flash.eraseCalls;
    voiceFlash::Store later;
    CHECK(later.begin(&flash) && !later.entry(voiceFlash::Slot::PackMp3).size && later.entry(voiceFlash::Slot::Pilot2).size == clip.size());
    CHECK(flash.eraseCalls == erases && !flash.touchedOtaRegion);

    // It cannot be written: nobody may take its place then.
    flash.packSize(voiceFlash::kPackMp3MaxSize + 1);
    flash.failNextErase = true;
    voiceFlash::Store stuck;
    CHECK(!stuck.begin(&flash) && !stuck.ready());
}

// The sector an upload is gathered in is there while it goes on and no longer; without memory for it nothing is erased.
void testUploadMemory() {
    using voiceFlash::Slot;
    SimFlash flash(voiceFlash::kRegionEnd);
    voiceFlash::Store store;
    CHECK(store.begin(&flash));
    const std::vector<uint8_t> clip(5000, 0x5A);
    const int before = arrays;
    int status = 200;
    const char* why = nullptr;
    uint32_t written = 0;
    auto begins = [&] { return store.writeBegin(Slot::Pilot0, "audio/wav", 5000, &status, &why); };
    auto writes = [&] { return store.write(clip.data(), clip.size(), &status, &why); };

    CHECK(begins() && arrays == before + 1);
    CHECK(writes() && store.writeFinish(&written, &status, &why) && written == 5000 && arrays == before);

    noMemory = true;
    const int erased = flash.eraseCalls;
    CHECK(!begins() && status == 503 && why && *why);
    CHECK(!writes() && !store.writeFinish(&written, &status, &why));
    store.writeAbort();
    noMemory = false;
    CHECK(flash.eraseCalls == erased && store.entry(Slot::Pilot0).size == 5000);
    uint8_t back[16];
    CHECK(store.read(Slot::Pilot0, 4990, back, 10) && back[9] == 0x5A);

    CHECK(begins());
    store.writeAbort();
    CHECK(arrays == before);
    CHECK(begins() && begins() && arrays == before + 1);   // the client of the first was gone
    CHECK(!store.writeFinish(&written, &status, &why) && arrays == before);   // empty
    CHECK(begins());
    flash.failNextErase = true;
    CHECK(!writes() && status == 500);
    store.writeAbort();
    CHECK(arrays == before);
    CHECK(begins() && !store.writeBegin(Slot::Pilot0, "audio/wav", 1 << 20, &status, &why) && status == 413);
    CHECK(arrays == before);   // the refused one took over from the first
}

// The voices in the repository fit the slots the page uploads them into.
void testVoicePacksFit() {
    const struct {
        const char* ext;
        voiceFlash::Slot slot;
    } kinds[] = {{"mp3", voiceFlash::Slot::PackMp3}, {"json", voiceFlash::Slot::PackJson}};
    for (const char* voice : {"no", "en"}) {
        for (const auto& k : kinds) {
            const std::string path = std::string("../firmware/webui-dev/voice-pack/voice_") + voice + "." + k.ext;
            FILE* f = fopen(path.c_str(), "rb");
            CHECK(f != nullptr);
            if (!f) continue;
            fseek(f, 0, SEEK_END);
            const long n = ftell(f);
            fclose(f);
            CHECK(n > 0 && n <= static_cast<long>(voiceFlash::slotSpec(k.slot)->maxSize));
        }
    }
}

}  // namespace

int main() {
    testSmallPartitionFailsClosed();
    testLayoutAndMimeSanitization();
    testUploadReadPersistAndRemove();
    testErrorsAbortsAndOversize();
    testKeepsAlpha9PilotClips();
    testGivesUpTheLastTwoClips();
    testDropsALargerPack();
    testUploadMemory();
    testVoicePacksFit();
    printf("test_voice_store: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
