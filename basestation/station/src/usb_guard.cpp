#include "usb_guard.h"

#include <stdio.h>

#include <atomic>

#include "esp_attr.h"
#include "esp_intr_alloc.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "self_flash.h"
#include "sim_usb.h"
#include "soc/interrupts.h"
#include "tusb.h"
#include "usb_net.h"
#include "usb_stuck.h"
#include "../../../firmware/src/text_out.h"

extern "C" {
esp_err_t __real_esp_intr_alloc(int source, int flags, intr_handler_t handler, void* arg, intr_handle_t* ret);
bool __real_dcd_edpt_xfer(uint8_t rhport, uint8_t ep_addr, uint8_t* buffer, uint16_t total_bytes, bool is_isr);
bool __real_dcd_edpt_xfer_fifo(uint8_t rhport, uint8_t ep_addr, tu_fifo_t* ff, uint16_t total_bytes, bool is_isr);
void __real_dcd_edpt_clear_stall(uint8_t rhport, uint8_t ep_addr);
bool __real_dcd_edpt_open(uint8_t rhport, const tusb_desc_endpoint_t* desc);
}

namespace {

// The controller's registers (ESP32-S3 TRM, USB OTG).
constexpr uint32_t kBase = 0x60080000;
constexpr uint32_t kGintsts = 0x014, kGintmsk = 0x018, kDaint = 0x818;
constexpr uint32_t kGrstctl = 0x010, kDieptxf0 = 0x028, kDieptxf1 = 0x104, kDsts = 0x808, kDiepempmsk = 0x834;
constexpr uint32_t kAhbIdle = 1u << 31, kTxFlush = 1u << 5, kAllTxFifos = 0x10u << 6;
inline volatile uint32_t& reg(uint32_t off) { return *reinterpret_cast<volatile uint32_t*>(kBase + off); }
inline uint32_t inCtl(int ep) { return 0x900 + 0x20 * ep; }
inline uint32_t inInt(int ep) { return 0x908 + 0x20 * ep; }
inline uint32_t inTsiz(int ep) { return 0x910 + 0x20 * ep; }
inline uint32_t inFifoFree(int ep) { return 0x918 + 0x20 * ep; }
constexpr uint32_t kOut0Ctl = 0xB00, kOut0Int = 0xB08;

// TX FIFOs: start and depth in words, by FIFO number, all above the receive
// FIFO (62 words with these endpoints) and below 200. Endpoint n uses FIFO
// n, but IN 5 has none of its own. The receive FIFO is as large with the
// controller: it goes by the largest packet and the endpoints the chip has,
// not by those in use.
using Layout = uint16_t[5][2];
// 1 the network's data, 3 its notification, 4 the serial port's data; FIFO 2,
// which no endpoint uses, for IN 5.
constexpr Layout kNormal = {{0x50, 16}, {0x60, 32}, {0x80, 16}, {0x90, 16}, {0xA0, 32}};
// With the simulator's controller (sim_usb.h): 1 the network's notification,
// 2 its data, 3 the controller, 4 the serial port's data. IN 5 shares FIFO 1:
// it is never given anything to send.
constexpr Layout kController = {{0x50, 16}, {0x60, 16}, {0x70, 32}, {0x90, 16}, {0xA0, 32}};
constexpr bool fits(const Layout& f) {
    for (int i = 1; i < 5; i++)
        if (f[i][0] < f[i - 1][0] + f[i - 1][1]) return false;
    return f[4][0] + f[4][1] <= 200;
}
static_assert(fits(kNormal) && fits(kController), "none over another, and the chip has 200 words of FIFO");
const Layout& layout() { return simUsb::controller() ? kController : kNormal; }
constexpr int kNotifyEp = 5;   // the serial port's
int netEp() { return simUsb::controller() ? 2 : 1; }   // the network's data
uint32_t notifyFifo() { return simUsb::controller() ? 1 : 2; }
constexpr int kInEndpoints = 4;   // 1 to 4, all that send; one not open is Ok
constexpr uint32_t kCheckEveryMs = 20, kGoneMs = 5000;

portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
intr_handler_t usbHandler;   // TinyUSB's, set before USB starts
usbStuck::Watch watches[kInEndpoints + 1];
usbStuck::Silence silence;
uint32_t refills, checkedAt, unmountedAt;
std::atomic<uint32_t> cleared{0};   // endpoints the computer cleared, as after a transfer error
bool wasMounted;

// Restarts for USB since power-up, kept across them.
enum class Why : uint32_t { Lost = 1, Gone = 2, Silent = 3 };
struct Restarts {
    uint32_t magic, count, why;
    uint32_t cleared, dsts, mask, ctl, intr, tsiz, fifoFree;   // the network's data endpoint then
};
RTC_NOINIT_ATTR Restarts restarts;
constexpr uint32_t kMagic = 0x55534753;

const char* whyName(uint32_t why) {
    return why == (uint32_t)Why::Lost ? "packets lost" : why == (uint32_t)Why::Gone ? "computer gone" : why == (uint32_t)Why::Silent ? "network silent" : "";
}

// A new connection (tud_disconnect, tud_connect) brings the endpoints back
// at first, but after a few the computer stops seeing the device at all
// until it is unplugged; a restart has not.
[[noreturn]] void restart(Why why) {
    restarts.count = restarts.magic == kMagic ? restarts.count + 1 : 1;
    restarts.why = (uint32_t)why;
    restarts.cleared = cleared;
    restarts.dsts = reg(kDsts), restarts.mask = reg(kDiepempmsk);
    restarts.ctl = reg(inCtl(netEp())), restarts.intr = reg(inInt(netEp()));
    restarts.tsiz = reg(inTsiz(netEp())), restarts.fifoFree = reg(inFifoFree(netEp()));
    restarts.magic = kMagic;
    selfFlash::tryAgain();
    esp_restart();
}

RTC_NOINIT_ATTR uint32_t inside;   // kInside while TinyUSB's interrupt runs
constexpr uint32_t kInside = 0x494E5349;
bool wasInside;   // at the last restart

void lockedHandler(void* arg) {
    portENTER_CRITICAL_ISR(&lock);
    inside = kInside;
    usbHandler(arg);
    inside = 0;
    portEXIT_CRITICAL_ISR(&lock);
}

// With the lock held and no IN transfer under way: endpoints are opened
// while the computer configures the device.
void layOutFifos() {
    const Layout& fifo = layout();
    reg(kDieptxf0) = ((uint32_t)fifo[0][1] << 16) | fifo[0][0];
    for (int f = 1; f < 5; f++) reg(kDieptxf1 + 4 * (f - 1)) = ((uint32_t)fifo[f][1] << 16) | fifo[f][0];
    uint32_t ctl = reg(inCtl(kNotifyEp));
    reg(inCtl(kNotifyEp)) = (ctl & ~(0xFu << 22)) | (notifyFifo() << 22);
    while (!(reg(kGrstctl) & kAhbIdle)) {
    }
    reg(kGrstctl) = kAllTxFifos | kTxFlush;
    while (reg(kGrstctl) & kTxFlush) {
    }
}

// The serial port's notification endpoint, as TinyUSB's dcd_edpt_open()
// would, but without a FIFO: it counts five IN endpoints with number 0 and
// refuses this sixth. The chip has the endpoint, and answers for it that
// there is nothing.
void openNotify(const tusb_desc_endpoint_t* desc) {
    constexpr uint32_t kActive = 1u << 15, kData0 = 1u << 28;
    reg(inCtl(kNotifyEp)) = tu_edpt_packet_size(desc) | kActive | (uint32_t)desc->bmAttributes.xfer << 18 | kData0;
}

}  // namespace

extern "C" esp_err_t __wrap_esp_intr_alloc(int source, int flags, intr_handler_t handler, void* arg,
                                           intr_handle_t* ret) {
    if (source != ETS_USB_INTR_SOURCE) return __real_esp_intr_alloc(source, flags, handler, arg, ret);
    usbHandler = handler;
    wasInside = inside == kInside;
    inside = 0;
    return __real_esp_intr_alloc(source, flags, lockedHandler, arg, ret);
}

extern "C" bool __wrap_dcd_edpt_xfer(uint8_t rhport, uint8_t ep_addr, uint8_t* buffer, uint16_t total_bytes, bool is_isr) {
    portENTER_CRITICAL(&lock);
    bool ok = __real_dcd_edpt_xfer(rhport, ep_addr, buffer, total_bytes, is_isr);
    portEXIT_CRITICAL(&lock);
    return ok;
}

extern "C" bool __wrap_dcd_edpt_xfer_fifo(uint8_t rhport, uint8_t ep_addr, tu_fifo_t* ff, uint16_t total_bytes, bool is_isr) {
    portENTER_CRITICAL(&lock);
    bool ok = __real_dcd_edpt_xfer_fifo(rhport, ep_addr, ff, total_bytes, is_isr);
    portEXIT_CRITICAL(&lock);
    return ok;
}

extern "C" void __wrap_dcd_edpt_clear_stall(uint8_t rhport, uint8_t ep_addr) {
    cleared++;
    portENTER_CRITICAL(&lock);
    __real_dcd_edpt_clear_stall(rhport, ep_addr);
    portEXIT_CRITICAL(&lock);
}

extern "C" bool __wrap_dcd_edpt_open(uint8_t rhport, const tusb_desc_endpoint_t* desc) {
    portENTER_CRITICAL(&lock);
    bool ok = true;
    if (simUsb::controller() && desc->bEndpointAddress == (TUSB_DIR_IN_MASK | kNotifyEp)) openNotify(desc);
    else ok = __real_dcd_edpt_open(rhport, desc);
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
    const usbNet::Frames f = usbNet::frames();
    if (silence.check(now, f.sent, f.givenUp, f.heard)) restart(Why::Silent);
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

void read(Registers* r) {
    r->inside = inside == kInside;
    r->gintsts = reg(kGintsts), r->gintmsk = reg(kGintmsk), r->daint = reg(kDaint);
    r->grstctl = reg(kGrstctl), r->dsts = reg(kDsts), r->diepempmsk = reg(kDiepempmsk);
    r->in0Ctl = reg(inCtl(0)), r->in0Int = reg(inInt(0)), r->in0Tsiz = reg(inTsiz(0));
    r->out0Ctl = reg(kOut0Ctl), r->out0Int = reg(kOut0Int);
}

uint32_t insideAtRestart() { return wasInside; }

size_t describe(char* out, size_t cap) {
    bool any = restarts.magic == kMagic;
    int n = snprintf(out, cap, "{\"refills\":%lu,\"cleared\":%lu,\"restarts\":%lu,\"last_restart\":\"%s\"", (unsigned long)refills,
                     (unsigned long)cleared.load(), any ? (unsigned long)restarts.count : 0ul, any ? whyName(restarts.why) : "");
    if (any && n > 0 && (size_t)n < cap)
        n += snprintf(out + n, cap - n, ",\"registers\":\"%lu %lx %lx %lx %lx %lx %lx\"", (unsigned long)restarts.cleared,
                      (unsigned long)restarts.dsts, (unsigned long)restarts.mask, (unsigned long)restarts.ctl,
                      (unsigned long)restarts.intr, (unsigned long)restarts.tsiz, (unsigned long)restarts.fifoFree);
    if (n > 0 && (size_t)n < cap) n += snprintf(out + n, cap - n, "}");
    return textLength(n, cap);
}

}  // namespace usbGuard
