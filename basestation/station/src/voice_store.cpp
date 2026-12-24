#include "voice_store.h"

#include <Arduino.h>
#include <WebServer.h>
#include <stdlib.h>
#include <uri/UriBraces.h>

#include <memory>
#include <new>

#include "esp_partition.h"
#include "voice_flash.h"

namespace voiceStore {
namespace {

class PartitionBackend : public voiceFlash::Backend {
public:
    bool init() {
        part_ = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, nullptr);
        return part_ != nullptr;
    }
    uint32_t partitionSize() const override { return part_ ? part_->size : 0; }
    bool read(uint32_t offset, uint8_t* out, size_t n) override {
        return part_ && esp_partition_read(part_, offset, out, n) == ESP_OK;
    }
    bool eraseSector(uint32_t offset) override {
        return part_ && esp_partition_erase_range(part_, offset, voiceFlash::kSector) == ESP_OK;
    }
    bool write(uint32_t offset, const uint8_t* data, size_t n) override {
        return part_ && esp_partition_write(part_, offset, data, n) == ESP_OK;
    }

private:
    const esp_partition_t* part_ = nullptr;
};

PartitionBackend backend;
voiceFlash::Store store;

struct UploadState {
    bool seen = false;
    bool active = false;
    int status = 400;
    const char* error = nullptr;
    uint32_t written = 0;
};

UploadState up;

void sendJson(WebServer& web, int code, const char* body) {
    web.sendHeader("Cache-Control", "no-store");
    web.send(code, "application/json", body);
}

void sendError(WebServer& web, int code, const char* msg) {
    char buf[128];
    snprintf(buf, sizeof buf, "{\"ok\":false,\"error\":\"%s\"}", msg);
    sendJson(web, code, buf);
}

constexpr char kNoSeat[] = "seat must be 0-5";

// The last two channels had a place until the pilots' list took it: a page asks for all eight, and takes a 501 quietly.
int noSeat(WebServer& web) { return web.pathArg(0) == "6" || web.pathArg(0) == "7" ? 501 : 400; }

// The slot of the pilot named in the request's address.
bool pilotSlot(WebServer& web, voiceFlash::Slot* slot) {
    const String arg = web.pathArg(0);
    return arg.length() == 1 && arg[0] >= '0' && arg[0] <= '9' && voiceFlash::pilotSlot(arg[0] - '0', slot);
}

bool parseContentLength(const String& raw, uint64_t* out) {
    if (!raw.length()) return false;
    const char* s = raw.c_str();
    if (*s < '0' || *s > '9') return false;
    char* end = nullptr;
    unsigned long long v = strtoull(s, &end, 10);
    if (!end || *end != '\0') return false;
    *out = static_cast<uint64_t>(v);
    return true;
}

void serveSlot(WebServer& web, voiceFlash::Slot slot, const char* cacheControl, const char* missingMsg) {
    if (!store.ready()) {
        sendError(web, 503, "storage unavailable");
        return;
    }
    voiceFlash::Entry e = store.entry(slot);
    if (e.size == 0) {
        sendError(web, 404, missingMsg);
        return;
    }
    char etag[24];
    voiceFlash::formatEtag(e, etag);
    if (web.header("If-None-Match") == etag) {
        web.sendHeader("Cache-Control", cacheControl);
        web.sendHeader("ETag", etag);
        web.send(304);
        return;
    }
    constexpr size_t cap = 4096;
    const std::unique_ptr<uint8_t[]> buf(new (std::nothrow) uint8_t[cap]);
    if (!buf) return sendError(web, 503, "not enough memory now: try again");
    const char* type = store.contentType(slot);
    web.sendHeader("Cache-Control", cacheControl);
    web.sendHeader("ETag", etag);
    web.setContentLength(e.size);
    web.send(200, type, "");

    NetworkClient client = web.client();
    uint32_t off = 0;
    while (off < e.size && client.connected()) {
        size_t n = e.size - off;
        if (n > cap) n = cap;
        if (!store.read(slot, off, buf.get(), n)) break;
        size_t sent = 0;
        while (sent < n && client.connected()) {
            size_t w = client.write(buf.get() + sent, n - sent);
            if (w == 0) break;
            sent += w;
        }
        if (sent < n) break;
        off += static_cast<uint32_t>(n);
        yield();
    }
}

void handleRawUpload(WebServer& web, voiceFlash::Slot slot, bool slotValid, const char* invalidMsg) {
    HTTPRaw& raw = web.raw();
    if (raw.status == RAW_START) {
        if (up.active) store.writeAbort();
        up = UploadState{};
        up.seen = true;
        up.status = 200;

        if (!slotValid) {
            up.status = noSeat(web);
            up.error = invalidMsg;
            return;
        }
        if (!store.ready()) {
            up.status = 503;
            up.error = "storage unavailable";
            return;
        }
        uint64_t declared = 0;
        if (parseContentLength(web.header("Content-Length"), &declared)) {
            if (declared > store.maxSlotSize(slot)) {
                up.status = 413;
                up.error = "payload too large";
                return;
            }
        }
        String ct = web.header("Content-Type");
        if (!store.writeBegin(slot, ct.c_str(), static_cast<uint32_t>(declared), &up.status, &up.error)) {
            return;
        }
        up.active = true;
    } else if (raw.status == RAW_WRITE) {
        if (!up.active || up.status != 200) return;
        if (!store.write(raw.buf, raw.currentSize, &up.status, &up.error)) {
            store.writeAbort();
            up.active = false;
        }
    } else if (raw.status == RAW_END) {
        if (up.active && up.status == 200) {
            store.writeFinish(&up.written, &up.status, &up.error);
        }
        up.active = false;
    } else if (raw.status == RAW_ABORTED) {
        if (up.active) {
            store.writeAbort();
            up.active = false;
        }
        up.status = 400;
        up.error = "upload aborted";
    }
}

void finishUpload(WebServer& web) {
    if (!up.seen) {
        sendError(web, 400, "expected raw binary body");
        return;
    }
    int status = up.status;
    uint32_t written = up.written;
    const char* err = up.error;
    up = UploadState{};
    if (status == 200) {
        char buf[64];
        snprintf(buf, sizeof buf, "{\"ok\":true,\"bytes\":%lu}", static_cast<unsigned long>(written));
        sendJson(web, 200, buf);
    } else {
        sendError(web, status, err ? err : "upload failed");
    }
}

void handlePilotGet(WebServer& web) {
    voiceFlash::Slot slot = voiceFlash::Slot::Pilot0;
    if (!pilotSlot(web, &slot)) return sendError(web, noSeat(web), kNoSeat);
    serveSlot(web, slot, "no-cache", "no custom clip for seat");
}

void handlePilotDelete(WebServer& web) {
    voiceFlash::Slot slot = voiceFlash::Slot::Pilot0;
    if (!pilotSlot(web, &slot)) return sendError(web, noSeat(web), kNoSeat);
    const char* why = nullptr;
    if (!store.remove(slot, &why)) {
        sendError(web, store.ready() ? 500 : 503, why ? why : "flash write failed");
        return;
    }
    sendJson(web, 200, "{\"ok\":true}");
}

}  // namespace

bool begin() {
    if (!backend.init() || !store.begin(&backend)) {
        Serial.printf("# voice store: unavailable (need spiffs >= 0x%lx)\n",
                      static_cast<unsigned long>(voiceFlash::kRegionEnd));
        return false;
    }
    const voiceFlash::Entry mp3 = store.entry(voiceFlash::Slot::PackMp3);
    const voiceFlash::Entry json = store.entry(voiceFlash::Slot::PackJson);
    Serial.printf("# voice store: ready (mp3 %lu B, json %lu B)\n", static_cast<unsigned long>(mp3.size),
                  static_cast<unsigned long>(json.size));
    return true;
}

void registerHandlers(WebServer& web) {
    web.on("/voice/pack.mp3", HTTP_GET, [&web]() {
        serveSlot(web, voiceFlash::Slot::PackMp3, "public, max-age=86400", "voice pack not uploaded");
    });
    web.on("/voice/pack.json", HTTP_GET, [&web]() {
        serveSlot(web, voiceFlash::Slot::PackJson, "public, max-age=86400", "voice pack manifest not uploaded");
    });
    web.on("/voice/pack.mp3", HTTP_PUT, [&web]() { finishUpload(web); },
           [&web]() { handleRawUpload(web, voiceFlash::Slot::PackMp3, true, ""); });
    web.on("/voice/pack.json", HTTP_PUT, [&web]() { finishUpload(web); },
           [&web]() { handleRawUpload(web, voiceFlash::Slot::PackJson, true, ""); });

    web.on(UriBraces("/api/voice/pilot/{}"), HTTP_GET, [&web]() { handlePilotGet(web); });
    web.on(UriBraces("/api/voice/pilot/{}"), HTTP_PUT, [&web]() { finishUpload(web); }, [&web]() {
        voiceFlash::Slot slot = voiceFlash::Slot::Pilot0;
        const bool valid = pilotSlot(web, &slot);
        handleRawUpload(web, slot, valid, kNoSeat);
    });
    web.on(UriBraces("/api/voice/pilot/{}"), HTTP_DELETE, [&web]() { handlePilotDelete(web); });
}

}  // namespace voiceStore
