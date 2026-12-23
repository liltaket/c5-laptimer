#include "last_start.h"

#include <stdio.h>
#include <string.h>

#include <type_traits>

#include "esp32-hal.h"
#include "esp_app_desc.h"
#include "esp_attr.h"
#include "esp_core_dump.h"
#include "esp_debug_helpers.h"
#include "esp_private/panic_internal.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "unused_parts.h"
#include "usb_guard.h"
#include "xtensa_context.h"

namespace lastStart {
namespace {

char crash[300] = "null";

constexpr unsigned kCores = 2, kDepth = 12;
struct Core {
    char task[16];
    uint32_t trace[kDepth];   // the instruction it was at, then its callers; 0 ends it
};
struct Fault {
    uint32_t magic, handled, reason, cause;
    Core cores[kCores];
    usbGuard::Registers usb;
    char id[17];
};
static_assert(std::is_trivially_default_constructible_v<Fault>, "or start-up clears it");
RTC_NOINIT_ATTR Fault left;   // by the panic handler, for the next start
Fault fault;                  // the last one there was
constexpr uint32_t kMagic = 0x46415531;
constexpr char kSpace[] = "gate", kKey[] = "fault";   // main.cpp's settings

void ownId(char (&out)[17]) { esp_app_get_elf_sha256(out, sizeof out); }

// As the panic handler prints it: a return address names its call.
uint32_t callOf(uint32_t pc) { return ((pc & 0x3FFFFFFFu) | 0x40000000u) - 3; }

void walk(const XtExcFrame* f, uint32_t (&out)[kDepth]) {
    out[0] = f->pc;
    esp_backtrace_frame_t at = {};
    at.pc = f->pc, at.sp = f->a1, at.next_pc = f->a0, at.exc_frame = f;
    for (unsigned i = 1; i < kDepth && at.next_pc; ++i) {
        if (!esp_backtrace_get_next_frame(&at)) break;
        out[i] = callOf(at.pc);
    }
}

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

void readDump() {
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

bool byWatchdog(esp_reset_reason_t r) { return r == ESP_RST_INT_WDT || r == ESP_RST_TASK_WDT || r == ESP_RST_WDT; }

// To flash, which outlives being unplugged, once for each fault.
void keepFault() {
    nvs_handle_t h;
    if (nvs_open(kSpace, NVS_READWRITE, &h) != ESP_OK) return;
    const esp_reset_reason_t reason = esp_reset_reason();
    bool news = left.magic == kMagic;
    if (news) {
        fault = left;
    } else if (byWatchdog(reason)) {   // the handler did not get to run
        fault = {};
        fault.magic = kMagic;
        fault.usb.inside = usbGuard::insideAtRestart();
        ownId(fault.id);
        news = true;
    }
    left.magic = 0;
    if (news) {
        fault.reason = (uint32_t)reason;
        if (nvs_set_blob(h, kKey, &fault, sizeof fault) != ESP_OK || nvs_commit(h) != ESP_OK)
            printf("# the last fault could not be kept\n");
    } else {
        size_t n = sizeof fault;
        if (nvs_get_blob(h, kKey, &fault, &n) != ESP_OK || n != sizeof fault) fault = {};
    }
    nvs_close(h);
}

size_t describeFault(char* out, size_t cap) {
    size_t at = 0;
    auto add = [&](const char* fmt, auto... v) {
        int n = snprintf(out + at, cap - at, fmt, v...);
        if (n > 0) at = at + (size_t)n < cap ? at + (size_t)n : cap - 1;
    };
    if (fault.magic != kMagic) {
        add("null");
        return at;
    }
    add("{\"why\":\"%s\",\"handled\":%s,\"cause\":%lu,\"cores\":[", reasonName((esp_reset_reason_t)fault.reason),
        fault.handled ? "true" : "false", (unsigned long)fault.cause);
    for (unsigned c = 0; c < kCores; ++c) {
        add("%s{\"task\":\"%.15s\",\"trace\":[", c ? "," : "", fault.cores[c].task);
        for (unsigned i = 0; i < kDepth && fault.cores[c].trace[i]; ++i)
            add("%s\"%08lx\"", i ? "," : "", (unsigned long)fault.cores[c].trace[i]);
        add("]}");
    }
    add("],\"usb\":[");
    const uint32_t* r = &fault.usb.inside;
    for (unsigned i = 0; i < sizeof fault.usb / sizeof *r; ++i) add("%s\"%lx\"", i ? "," : "", (unsigned long)r[i]);
    add("],\"id\":\"%.16s\"}", fault.id);
    return at;
}

// From the panic handler, after it has stopped the other core and before it
// writes the dump. Interrupts are off and the scheduler is stopped: nothing
// here may wait or allocate.
void onPanic(arduino_panic_info_t* info, void*) {
    left = {};
    left.handled = 1;
    if (const void* f = g_exc_frames[info->core]) left.cause = panic_get_cause(f);
    for (unsigned c = 0; c < kCores; ++c) {
        const char* name = pcTaskGetName(xTaskGetCurrentTaskHandleForCore(c));
        for (unsigned i = 0; i + 1 < sizeof left.cores[c].task && name[i] >= ' ' && name[i] <= '~' && name[i] != '"' && name[i] != '\\'; ++i)
            left.cores[c].task[i] = name[i];
    }
    usbGuard::read(&left.usb);
    ownId(left.id);
    left.magic = kMagic;   // the walks read memory that may be damaged
    for (unsigned c = 0; c < kCores; ++c)
        if (g_exc_frames[c]) walk(static_cast<const XtExcFrame*>(g_exc_frames[c]), left.cores[c].trace);
}

}  // namespace

void begin() {
    readDump();
    keepFault();
    set_arduino_panic_handler(onPanic, nullptr);
}

size_t describe(uint32_t nowMs, char* out, size_t cap) {
    char strays[140] = "";   // four names of at most 33 characters
    for (size_t i = 0, at = 0; const char* name = unusedParts::called(i); i++)
        at += snprintf(strays + at, sizeof strays - at, i ? " %s" : "%s", name);
    int n = snprintf(out, cap, "{\"reason\":\"%s\",\"up_s\":%lu,\"heap_low\":%lu,\"unused_called\":\"%s\",\"crash\":%s,\"fault\":",
                     reasonName(esp_reset_reason()), (unsigned long)(nowMs / 1000),
                     (unsigned long)esp_get_minimum_free_heap_size(), strays, crash);
    if (n > 0 && (size_t)n < cap) n += describeFault(out + n, cap - n);
    if (n > 0 && (size_t)n < cap) n += snprintf(out + n, cap - n, "}");
    return n < 0 ? 0 : ((size_t)n < cap ? (size_t)n : cap - 1);
}

}  // namespace lastStart
