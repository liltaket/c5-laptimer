#include "usb_guard.h"

#include <stdio.h>

#include "esp_attr.h"
#include "esp_intr_alloc.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "sim_usb.h"
#include "soc/interrupts.h"
#include "tusb.h"
#include "usb_stuck.h"

extern "C" {
esp_err_t __real_esp_intr_alloc(int source, int flags, intr_handler_t handler, void* arg, intr_handle_t* ret);
bool __real_dcd_edpt_xfer(uint8_t rhport, uint8_t ep_addr, uint8_t* buffer, uint16_t total_bytes);
bool __real_dcd_edpt_open(uint8_t rhport, const tusb_desc_endpoint_t* desc);
}

namespace {

// The controller's registers (ESP32-S3 TRM, USB OTG).
constexpr uint32_t kBase = 0x60080000;
constexpr uint32_t kGrstctl = 0x010, kDieptxf0 = 0x028, kDieptxf1 = 0x104, kDiepempmsk = 0x834;
constexpr uint32_t kAhbIdle = 1u << 31, kTxFlush = 1u << 5, kAllTxFifos = 0x10u << 6;
inline volatile uint32_t& reg(uint32_t off) { return *reinterpret_cast<volatile uint32_t*>(kBase + off); }
inline uint32_t inCtl(int ep) { return 0x900 + 0x20 * ep; }
inline uint32_t inTsiz(int ep) { return 0x910 + 0x20 * ep; }
inline uint32_t inFifoFree(int ep) { return 0x918 + 0x20 * ep; }

// TX FIFOs: start and depth in words, by FIFO number, all above the receive
// FIFO (62 words with these endpoints) and below 200. Endpoint n uses FIFO
// n; IN 5 gets FIFO 2, which no endpoint uses. The receive FIFO is as large
// in simulator mode: it goes by the largest packet and the endpoints the
// controller has, not by those in use.
using Layout = uint16_t[5][2];
constexpr Layout kNormal = {{0x50, 16}, {0x60, 32}, {0x80, 16}, {0x90, 16}, {0xA0, 32}};
// In simulator mode (sim_usb.h) the endpoints are 1 the controller's, 2 the
// network's notification and 3 its data; there is no 4 and no 5.
constexpr Layout kSimulator = {{0x50, 16}, {0x60, 16}, {0x70, 16}, {0x80, 32}, {0xA0, 16}};
constexpr bool fits(const Layout& f) {
    for (int i = 1; i < 5; i++)
        if (f[i][0] < f[i - 1][0] + f[i - 1][1]) return false;
    return f[4][0] + f[4][1] <= 200;
}
static_assert(fits(kNormal) && fits(kSimulator), "none over another, and the controller has 200 words of FIFO");
const Layout& layout() { return simUsb::on() ? kSimulator : kNormal; }
constexpr int kNotifyEp = 5, kNotifyFifo = 2;   // the serial port's
constexpr int kInEndpoints = 4;   // 1 to 4: the two data and the network's notification endpoint; one not open is Ok
constexpr uint32_t kCheckEveryMs = 20, kGoneMs = 5000;

portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
intr_handler_t usbHandler;   // TinyUSB's, set before USB starts
usbStuck::Watch watches[kInEndpoints + 1];
uint32_t refills, checkedAt, unmountedAt;
bool wasMounted;

// Restarts for USB since power-up, kept across them.
enum class Why : uint32_t { Lost = 1, Gone = 2 };
struct Restarts {
    uint32_t magic, count, why;
};
RTC_NOINIT_ATTR Restarts restarts;
constexpr uint32_t kMagic = 0x55534752;

const char* whyName(uint32_t why) {
    return why == (uint32_t)Why::Lost ? "packets lost" : why == (uint32_t)Why::Gone ? "computer gone" : "";
}

// A new connection (tud_disconnect, tud_connect) brings the endpoints back
// at first, but after a few the computer stops seeing the device at all
// until it is unplugged; a restart has not.
[[noreturn]] void restart(Why why) {
    restarts.count = restarts.magic == kMagic ? restarts.count + 1 : 1;
    restarts.why = (uint32_t)why;
    restarts.magic = kMagic;
    esp_restart();
}

void lockedHandler(void* arg) {
    portENTER_CRITICAL_ISR(&lock);
    usbHandler(arg);
    portEXIT_CRITICAL_ISR(&lock);
}

// With the lock held and no IN transfer under way: endpoints are opened
// while the computer configures the device.
void layOutFifos() {
    const Layout& fifo = layout();
    reg(kDieptxf0) = ((uint32_t)fifo[0][1] << 16) | fifo[0][0];
    for (int f = 1; f < 5; f++) reg(kDieptxf1 + 4 * (f - 1)) = ((uint32_t)fifo[f][1] << 16) | fifo[f][0];
    if (!simUsb::on()) {
        uint32_t ctl = reg(inCtl(kNotifyEp));
        reg(inCtl(kNotifyEp)) = (ctl & ~(0xFu << 22)) | ((uint32_t)kNotifyFifo << 22);
    }
    while (!(reg(kGrstctl) & kAhbIdle)) {
    }
    reg(kGrstctl) = kAllTxFifos | kTxFlush;
    while (reg(kGrstctl) & kTxFlush) {
    }
}

}  // namespace

extern "C" esp_err_t __wrap_esp_intr_alloc(int source, int flags, intr_handler_t handler, void* arg,
                                           intr_handle_t* ret) {
    if (source != ETS_USB_INTR_SOURCE) return __real_esp_intr_alloc(source, flags, handler, arg, ret);
    usbHandler = handler;
    return __real_esp_intr_alloc(source, flags, lockedHandler, arg, ret);
}

extern "C" bool __wrap_dcd_edpt_xfer(uint8_t rhport, uint8_t ep_addr, uint8_t* buffer, uint16_t total_bytes) {
    portENTER_CRITICAL(&lock);
    bool ok = __real_dcd_edpt_xfer(rhport, ep_addr, buffer, total_bytes);
    portEXIT_CRITICAL(&lock);
    return ok;
}

extern "C" bool __wrap_dcd_edpt_open(uint8_t rhport, const tusb_desc_endpoint_t* desc) {
    portENTER_CRITICAL(&lock);
    bool ok = __real_dcd_edpt_open(rhport, desc);
    if (ok && tu_edpt_dir(desc->bEndpointAddress) == TUSB_DIR_IN) layOutFifos();
    portEXIT_CRITICAL(&lock);
    return ok;
}

namespace usbGuard {

void poll(uint32_t now) {
    if (now - checkedAt < kCheckEveryMs) return;
    checkedAt = now;
    bool lost = false;
    portENTER_CRITICAL(&lock);
    uint32_t mask = reg(kDiepempmsk);
    for (int ep = 1; ep <= kInEndpoints; ep++) {
        usbStuck::InEndpoint e = {reg(inCtl(ep)), reg(inTsiz(ep)), reg(inFifoFree(ep)) & 0xFFFFu, layout()[ep][1],
                                  (mask & (1u << ep)) != 0};
        switch (watches[ep].check(e)) {
            case usbStuck::State::NoRefill:
                reg(kDiepempmsk) = (mask |= 1u << ep);
                refills++;
                break;
            case usbStuck::State::Lost:
                lost = true;
                break;
            case usbStuck::State::Ok:
                break;
        }
    }
    portEXIT_CRITICAL(&lock);
    if (lost) restart(Why::Lost);   // the transfer can never finish
    // Configured by a computer once, and then not for kGoneMs: it no longer
    // sees the device. Unplugged, the device has no power at all.
    if (tud_mounted()) {
        wasMounted = true;
        unmountedAt = 0;
    } else if (wasMounted) {
        if (!unmountedAt) unmountedAt = now | 1;
        else if (now - unmountedAt > kGoneMs) restart(Why::Gone);
    }
}

size_t describe(char* out, size_t cap) {
    bool any = restarts.magic == kMagic;
    int n = snprintf(out, cap, "{\"refills\":%lu,\"restarts\":%lu,\"last_restart\":\"%s\"}", (unsigned long)refills,
                     any ? (unsigned long)restarts.count : 0ul, any ? whyName(restarts.why) : "");
    return n < 0 ? 0 : ((size_t)n < cap ? (size_t)n : cap - 1);
}

}  // namespace usbGuard
