#include "last_start.h"

#include <stdio.h>
#include <string.h>

#include "esp_core_dump.h"
#include "esp_system.h"
#include "unused_parts.h"

namespace lastStart {
namespace {

char crash[300] = "null";

const char* reasonName(esp_reset_reason_t r) {
    switch (r) {
    case ESP_RST_POWERON: return "power on";
    case ESP_RST_EXT: return "reset pin";
    case ESP_RST_SW: return "restart";
    case ESP_RST_PANIC: return "crash";
    case ESP_RST_INT_WDT: return "interrupt watchdog";
    case ESP_RST_TASK_WDT: return "task watchdog";
    case ESP_RST_WDT: return "watchdog";
    case ESP_RST_BROWNOUT: return "low voltage";
    case ESP_RST_USB: return "USB";
    default: return "unknown";
    }
}

}  // namespace

void begin() {
    esp_core_dump_summary_t s;
    if (esp_core_dump_image_check() != ESP_OK || esp_core_dump_get_summary(&s) != ESP_OK) return;
    s.exc_task[sizeof s.exc_task - 1] = 0;
    for (char* c = s.exc_task; *c; ++c)
        if (*c < ' ' || *c > '~' || *c == '"' || *c == '\\') *c = '?';
    size_t at = 0;
    auto add = [&at](const char* fmt, auto... v) {
        int n = snprintf(crash + at, sizeof crash - at, fmt, v...);
        if (n > 0) at = at + (size_t)n < sizeof crash ? at + (size_t)n : sizeof crash - 1;
    };
    add("{\"task\":\"%s\",\"pc\":\"%08lx\",\"cause\":%lu,\"trace\":[", s.exc_task, (unsigned long)s.exc_pc,
        (unsigned long)s.ex_info.exc_cause);
    uint32_t depth = s.exc_bt_info.depth < 14 ? s.exc_bt_info.depth : 14;
    for (uint32_t i = 0; i < depth; ++i) add("%s\"%08lx\"", i ? "," : "", (unsigned long)s.exc_bt_info.bt[i]);
    // The id's first 16 digits, as an ELF id is shown elsewhere. It is text
    // here, cut to as many as the libraries keep.
    add("],\"id\":\"%.16s\"}", (const char*)s.app_elf_sha256);
}

size_t describe(uint32_t nowMs, char* out, size_t cap) {
    char strays[140] = "";   // four names of at most 33 characters
    for (size_t i = 0, at = 0; const char* name = unusedParts::called(i); i++)
        at += snprintf(strays + at, sizeof strays - at, i ? " %s" : "%s", name);
    int n = snprintf(out, cap, "{\"reason\":\"%s\",\"up_s\":%lu,\"heap_low\":%lu,\"unused_called\":\"%s\",\"crash\":%s}",
                     reasonName(esp_reset_reason()), (unsigned long)(nowMs / 1000),
                     (unsigned long)esp_get_minimum_free_heap_size(), strays, crash);
    return n < 0 ? 0 : ((size_t)n < cap ? (size_t)n : cap - 1);
}

}  // namespace lastStart
