// Log ring buffer: the board has no console on PoE, so ESP_LOGx output is
// kept here and served at /log (eth.cpp). The ring lives in LP SRAM
// (RTC_NOINIT), so it costs no heap and survives a crash or a restart: the
// log of the run before, including a failed firmware update, can still be read.
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "boot_policy.h"
#include "c5lt.h"
#include "esp_app_desc.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"

namespace c5lt {
namespace {

constexpr size_t kSize = 6144;
constexpr uint32_t kMagic = 0xC51A6001;

struct Ring {
    uint32_t magic;
    uint32_t head;      // next write position
    uint32_t wrapped;
    uint32_t boots;
    char text[kSize];
    uint32_t failed;        // starts in a row that are not good (yet), this one too: boot_policy.h
    uint32_t failedImage;   // what the last of them ran (imageId)
};
RTC_NOINIT_ATTR Ring ring;
portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
bool safe = false;
vprintf_like_t previous = nullptr;   // the console (if one is configured)

void putUnlocked(const char* s, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        ring.text[ring.head++] = s[i];
        if (ring.head >= kSize) {
            ring.head = 0;
            ring.wrapped = 1;
        }
    }
}

void put(const char* s, size_t len) {
    portENTER_CRITICAL(&lock);
    putUnlocked(s, len);
    portEXIT_CRITICAL(&lock);
}

int capture(const char* fmt, va_list ap) {
    if (previous) {
        va_list copy;
        va_copy(copy, ap);
        previous(fmt, copy);
        va_end(copy);
    }
    char line[200];
    int n = vsnprintf(line, sizeof line, fmt, ap);
    if (n > 0) put(line, (size_t)n < sizeof line ? (size_t)n : sizeof line - 1);
    return n;
}

// The running image: the first bytes of its ELF hash.
uint32_t imageId() {
    uint32_t id;
    memcpy(&id, esp_app_get_description()->app_elf_sha256, sizeof id);
    return id;
}

const char* resetName(esp_reset_reason_t r) {
    switch (r) {
        case ESP_RST_POWERON: return "power on";
        case ESP_RST_SW: return "restart";
        case ESP_RST_PANIC: return "CRASH (panic)";
        case ESP_RST_INT_WDT: return "CRASH (interrupt watchdog)";
        case ESP_RST_TASK_WDT: return "CRASH (task watchdog)";
        case ESP_RST_WDT: return "CRASH (watchdog)";
        case ESP_RST_BROWNOUT: return "brownout";
        case ESP_RST_DEEPSLEEP: return "deep sleep";
        default: return "other";
    }
}

}  // namespace

void logBegin() {
    esp_reset_reason_t why = esp_reset_reason();
    if (why == ESP_RST_POWERON || ring.magic != kMagic || ring.head >= kSize) {
        memset(&ring, 0, sizeof ring);
        ring.magic = kMagic;
    }
    // Runs that started but never reached markGood: they crashed or could not
    // get online. After some of them only the network starts, so /log can be read.
    const uint32_t image = imageId();
    const bool failed = ring.failed != 0, same = ring.failedImage == image;
    const bootpolicy::Start start = bootpolicy::start(ring.failed, ring.failedImage, image);
    safe = start.safe;
    ring.failed = start.failed;
    ring.failedImage = image;
    ring.boots++;
    char line[120];
    int n = snprintf(line, sizeof line, "\n===== boot %lu: reset reason %d, %s =====\n", (unsigned long)ring.boots,
                     (int)why, resetName(why));
    if (n > 0) put(line, (size_t)n);
    if (safe) {
        static const char kSafe[] =
            "SAFE MODE: the starts before this one failed (see above); only Ethernet, the battery guard and the web server run.\n";
        put(kSafe, sizeof kSafe - 1);
    } else if (failed && same) {
        static const char kAgain[] = "The previous start failed (see above): a normal start all the same, safe mode if this one fails too.\n";
        put(kAgain, sizeof kAgain - 1);
    } else if (failed) {
        static const char kBack[] = "The previous start ran another firmware and failed (see above): a normal start of this one.\n";
        put(kBack, sizeof kBack - 1);
    }
    previous = esp_log_set_vprintf(capture);
}

// The panic handler runs with interrupts off and may have stopped the
// system inside put(): no lock here.
void logPanic(const char* s) {
    if (ring.magic == kMagic && ring.head < kSize) putUnlocked(s, strlen(s));
}

bool safeMode() { return safe; }
void markGood() { ring.failed = 0; }

const char* resetReason() { return resetName(esp_reset_reason()); }

size_t logRead(size_t from, char* out, size_t cap) {
    size_t n = 0;
    portENTER_CRITICAL(&lock);
    size_t start = ring.wrapped ? ring.head : 0;
    size_t count = ring.wrapped ? kSize : ring.head;
    while (from + n < count && n < cap) {
        out[n] = ring.text[(start + from + n) % kSize];
        ++n;
    }
    portEXIT_CRITICAL(&lock);
    return n;
}

}  // namespace c5lt
