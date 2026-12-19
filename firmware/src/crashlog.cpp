// C5 lap timer board: why the last run crashed, in /log. With no console
// the panic handler's report goes nowhere, and there is no room for a core
// dump partition (the partition table cannot change over an update). The
// link wraps esp_panic_handler() (-Wl,--wrap, src/CMakeLists.txt): this
// writes the reason, the registers that locate it, and the code addresses
// found on the stack into the log ring, which survives the reset (weblog.cpp),
// then hands over to the normal handler. Turn the addresses into functions
// with: riscv32-esp-elf-addr2line -pfe firmware.elf <addresses>
//
// It runs with the system stopped and maybe a damaged stack: no printf, no
// locks, no heap, a small buffer, and memory read only where RAM is.
#include <stddef.h>
#include <stdint.h>

#include "c5lt.h"
#include "esp_private/panic_internal.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "riscv/rvruntime-frames.h"
#include "soc/soc.h"

extern "C" {
extern int _text_start, _text_end, _iram_text_start, _iram_text_end;   // linker script
void __real_esp_panic_handler(panic_info_t* info);
void __wrap_esp_panic_handler(panic_info_t* info);
}

namespace {

constexpr int kStackWords = 128;   // looked through above the stack pointer
constexpr int kMaxAddresses = 10;

struct Line {
    char text[160];
    size_t n = 0;
    void add(const char* s) {
        while (s && *s && n < sizeof text - 2) text[n++] = *s++;
    }
    void hex(uint32_t v) {
        add("0x");
        for (int shift = 28; shift >= 0; shift -= 4) {
            if (n < sizeof text - 2) text[n++] = "0123456789abcdef"[(v >> shift) & 15];
        }
    }
    void flush() {
        text[n++] = '\n';
        text[n] = 0;
        c5lt::logPanic(text);
        n = 0;
    }
};

bool isCode(uint32_t v) {
    return (v >= (uint32_t)&_text_start && v < (uint32_t)&_text_end) ||
           (v >= (uint32_t)&_iram_text_start && v < (uint32_t)&_iram_text_end);
}

bool entered = false;

}  // namespace

void __wrap_esp_panic_handler(panic_info_t* info) {
    if (!entered) {
        entered = true;
        Line l;
        l.add("\n*** CRASH: ");
        if (g_panic_abort && g_panic_abort_details) {
            l.add(g_panic_abort_details);
        } else {
            l.add(info->reason);
            if (info->description) {
                l.add(". ");
                l.add(info->description);
            }
        }
        l.flush();
        const RvExcFrame* f = (const RvExcFrame*)info->frame;
        l.add("    task ");
        TaskHandle_t task = xTaskGetCurrentTaskHandle();
        l.add(task ? pcTaskGetName(task) : "?");
        if (f) {
            l.add(", pc ");
            l.hex((uint32_t)f->mepc);
            l.add(" ra ");
            l.hex((uint32_t)f->ra);
            l.add(" sp ");
            l.hex((uint32_t)f->sp);
            l.add(" mcause ");
            l.hex((uint32_t)f->mcause);
            l.add(" mtval ");
            l.hex((uint32_t)f->mtval);
        }
        l.flush();
        if (f) {
            // Return addresses saved on the stack: a rough backtrace (some may be
            // stale values, so read it from the first ones on).
            l.add("    stack:");
            uint32_t sp = (uint32_t)f->sp;
            int found = 0;
            if (sp >= SOC_DRAM_LOW && sp < SOC_DRAM_HIGH && (sp & 3) == 0) {
                for (int i = 0; i < kStackWords && found < kMaxAddresses; ++i) {
                    uint32_t at = sp + 4 * i;
                    if (at >= SOC_DRAM_HIGH) break;
                    uint32_t v = *(const volatile uint32_t*)at;
                    if (!isCode(v)) continue;
                    l.add(" ");
                    l.hex(v);
                    ++found;
                }
            }
            if (!found) l.add(" (nothing readable)");
            l.flush();
        }
    }
    __real_esp_panic_handler(info);
}
