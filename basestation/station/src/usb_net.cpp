#include "usb_net.h"

#include <atomic>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "class/net/ncm.h"
#include "device/usbd_pvt.h"
#include "esp32-hal-tinyusb.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_netif_defaults.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "ncm_requests.h"
#include "../../../firmware/src/text_out.h"

// transmit() waits on the TinyUSB task, which hands received frames to lwIP.
// That only works while lwIP queues them for its own task.
#ifdef CONFIG_LWIP_TCPIP_CORE_LOCKING_INPUT
#error "usb_net needs lwIP to queue received frames (CONFIG_LWIP_TCPIP_CORE_LOCKING_INPUT off)"
#endif

extern "C" bool __real_netd_control_xfer_cb(uint8_t rhport, uint8_t stage, tusb_control_request_t const* request);

namespace {

constexpr uint32_t kIp = ESP_IP4TOADDR(192, 168, 7, 1), kMask = ESP_IP4TOADDR(255, 255, 255, 0);
constexpr uint32_t kTxWaitMs = 20;   // how long a frame may wait for the one before to go out

std::atomic<esp_netif_t*> netif{nullptr};
// Frame counts for /api/station. A retry is a frame that waited 1 ms for the
// one before it.
std::atomic<uint32_t> rxFrames{0}, rxDropped{0}, txFrames{0}, txFailed{0}, txRetries{0};
SemaphoreHandle_t txDone;
uint8_t controlItf = 0xFF;    // the adapter's control interface
ncm::Requests requests(CFG_TUD_NCM_IN_NTB_MAX_SIZE);   // in TinyUSB's task
bool heardTooEarly;           // in TinyUSB's task: a frame before begin()
char hostMacText[13];   // the string descriptor keeps this pointer

// The station's own address, and the computer's side of the link: the same
// with the locally administered bit set and one more bit flipped, so the two
// never match.
void macs(uint8_t own[6], uint8_t host[6]) {
    esp_read_mac(own, ESP_MAC_ETH);
    memcpy(host, own, 6);
    host[0] = (own[0] | 0x02) ^ 0x04;
}

// Runs inside USB.begin(). A 0 here fails the whole USB device, serial port
// included; the endpoints are the same on every boot, so that shows at once.
uint16_t descriptor(uint8_t* dst, uint8_t* itf) {
    uint8_t own[6], host[6];
    macs(own, host);
    snprintf(hostMacText, sizeof hostMacText, "%02X%02X%02X%02X%02X%02X", host[0], host[1], host[2], host[3],
             host[4], host[5]);
    uint8_t name = tinyusb_add_string_descriptor("C5 Gate network");
    uint8_t mac = tinyusb_add_string_descriptor(hostMacText);
    uint8_t notify = tinyusb_get_free_in_endpoint();
    uint8_t in = tinyusb_get_free_in_endpoint();
    uint8_t out = tinyusb_get_free_out_endpoint();
    if (!name || !mac || !notify || !in || !out) return 0;
    uint8_t d[TUD_CDC_NCM_DESC_LEN] = {TUD_CDC_NCM_DESCRIPTOR(*itf, name, mac, (uint8_t)(0x80 | notify), 64, out,
                                                              (uint8_t)(0x80 | in), CFG_TUD_NET_ENDPOINT_SIZE,
                                                              CFG_TUD_NET_MTU)};
    if (!ncm::setCapabilities(d, sizeof d)) return 0;
    memcpy(dst, d, sizeof d);
    controlItf = *itf;
    *itf += 2;
    return sizeof d;
}

// The core starts USB before setup() (ARDUINO_USB_CDC_ON_BOOT), so the
// interface goes in from a constructor, as USBCDC's does. After the serial
// port in the descriptor: interfaces 2 and 3, or 1 and 2 after the
// controller in simulator mode (sim_usb.h).
const esp_err_t registered = tinyusb_enable_interface(USB_INTERFACE_CUSTOM, TUD_CDC_NCM_DESC_LEN, descriptor);

// The prebuilt lwIP names this station as DNS server in every DHCP reply when
// none is set (CONFIG_LWIP_DHCPS_ADD_DNS), and the computer could then send
// its name lookups here. Pad that option out of replies from port 67; the UDP
// checksum goes to 0, "none", which IPv4 allows.
void dropDnsOption(uint8_t* f, size_t len) {
    constexpr size_t kEth = 14, kBootp = 236 + 4;   // fixed BOOTP fields, magic cookie
    if (len < kEth + 20 || f[12] != 0x08 || f[13] != 0x00) return;   // IPv4
    uint8_t* ip = f + kEth;
    size_t ihl = (ip[0] & 0x0Fu) * 4u;
    if (ihl < 20 || ip[9] != 17 || len < kEth + ihl + 8 + kBootp) return;   // UDP
    uint8_t* udp = ip + ihl;
    if (udp[0] != 0 || udp[1] != 67) return;
    uint8_t* end = f + len;
    bool changed = false;
    for (uint8_t* o = udp + 8 + kBootp; o < end && *o != 255;) {
        if (*o == 0) {   // pad
            ++o;
            continue;
        }
        if (end - o < 2 || end - o < 2 + o[1]) break;
        size_t n = 2u + o[1];
        if (*o == 6) {
            memset(o, 0, n);
            changed = true;
        }
        o += n;
    }
    if (changed) udp[6] = udp[7] = 0;
}

struct Frame {
    const void* data;
    uint16_t len;
    bool sent;
};

// In the TinyUSB task, the only one that may touch the NCM driver.
void trySend(void* arg) {
    auto* f = static_cast<Frame*>(arg);
    f->sent = tud_ready() && tud_network_can_xmit(f->len);
    if (f->sent) tud_network_xmit(f, 0);
    xSemaphoreGive(txDone);
}

// lwIP's output, one frame at a time. The driver has room for one batch of
// frames while it goes out, so a frame may wait for the one before; one that
// still does not fit after kTxWaitMs is dropped and lwIP told so.
esp_err_t transmit(void*, void* buffer, size_t len) {
    if (len > CFG_TUD_NET_MTU) return ESP_ERR_INVALID_SIZE;
    Frame f{buffer, (uint16_t)len, false};
    for (uint32_t waited = 0; tud_ready(); ++waited) {
        usbd_defer_func(trySend, &f, false);
        xSemaphoreTake(txDone, portMAX_DELAY);   // the task always runs it, so f outlives it
        if (f.sent) {
            txFrames++;
            return ESP_OK;
        }
        txRetries++;
        if (waited == kTxWaitMs) break;
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    txFailed++;
    return ESP_FAIL;
}

// In the TinyUSB task. An iPhone asks for an address only once after it was
// told that the network is up (espressif/esp-idf issue 18079), and USB is up
// some time before begin(). Whoever has asked by then is told once more.
void askAgain(void*) {
    if (!heardTooEarly || !tud_ready()) return;
    tud_network_link_state(0, false);
    tud_network_link_state(0, true);
}

void freeRx(void*, void* buffer) {
    free(buffer);
}

}  // namespace

// TinyUSB's control requests to the adapter: what this version of it does not
// know is answered here (common/ncm_requests.h).
extern "C" bool __wrap_netd_control_xfer_cb(uint8_t rhport, uint8_t stage, tusb_control_request_t const* request) {
    constexpr uint8_t kSetInterface = TUSB_REQ_SET_INTERFACE, kGetParameters = 0x80;
    const auto type = request->bmRequestType_bit.type;
    if (stage == CONTROL_STAGE_SETUP &&
        ((type == TUSB_REQ_TYPE_STANDARD && request->bRequest == kSetInterface && !request->wValue) ||
         (type == TUSB_REQ_TYPE_CLASS && request->bRequest == kGetParameters)))
        requests.reset();   // the adapter closed, or a computer that has just come
    if (type != TUSB_REQ_TYPE_CLASS || request->wIndex != controlItf)
        return __real_netd_control_xfer_cb(rhport, stage, request);
    static bool receiving;
    if (stage != CONTROL_STAGE_SETUP) {
        const bool data = stage == CONTROL_STAGE_DATA && receiving;
        receiving = false;
        return data ? requests.received() : __real_netd_control_xfer_cb(rhport, stage, request);
    }
    using Answer = ncm::Requests::Answer;
    const Answer a = requests.setup(request->bmRequestType_bit.direction == TUSB_DIR_IN, request->bRequest, request->wLength);
    receiving = a.what == Answer::Receive;
    if (a.what == Answer::Pass) return __real_netd_control_xfer_cb(rhport, stage, request);
    return a.what != Answer::Refuse && tud_control_xfer(rhport, request, a.data, a.len);
}

extern "C" uint16_t tud_network_xmit_cb(uint8_t* dst, void* ref, uint16_t) {
    auto* f = static_cast<Frame*>(ref);
    memcpy(dst, f->data, f->len);
    dropDnsOption(dst, f->len);
    return f->len;
}

// In the TinyUSB task, with each frame from the computer. lwIP keeps its
// buffer until done, so it gets a copy and the driver its buffer back now. A
// frame with no memory for it is dropped: refusing it would stall the driver.
extern "C" bool tud_network_recv_cb(const uint8_t* src, uint16_t size) {
    esp_netif_t* n = netif.load();
    if (!n) heardTooEarly = true;
    void* frame = n && size ? malloc(size) : nullptr;
    if (!frame && n && size) rxDropped++;
    if (frame) {
        rxFrames++;
        memcpy(frame, src, size);
        esp_netif_receive(n, frame, size, frame);   // frees it through freeRx, also on error
    }
    tud_network_recv_renew();   // the next frame; the driver allows this from here
    return true;
}

namespace usbNet {

Frames frames() { return {txFrames.load(), txFailed.load(), rxFrames.load()}; }

size_t describe(char* out, size_t cap) {
    int n = snprintf(out, cap, "{\"up\":%s,\"rx\":%lu,\"rx_dropped\":%lu,\"tx\":%lu,\"tx_failed\":%lu,\"tx_retries\":%lu}",
                     netif.load() ? "true" : "false", (unsigned long)rxFrames.load(), (unsigned long)rxDropped.load(),
                     (unsigned long)txFrames.load(), (unsigned long)txFailed.load(), (unsigned long)txRetries.load());
    return textLength(n, cap);
}

bool begin() {
    if (registered != ESP_OK) return false;
    txDone = xSemaphoreCreateBinary();
    if (!txDone) return false;

    // No gateway: the computer gets no route beyond this link.
    static const esp_netif_ip_info_t ip = {
        .ip = {.addr = kIp},
        .netmask = {.addr = kMask},
        .gw = {.addr = 0},
    };
    esp_netif_inherent_config_t base = {};
    base.flags = (esp_netif_flags_t)(ESP_NETIF_DHCP_SERVER | ESP_NETIF_FLAG_AUTOUP);
    base.ip_info = &ip;
    base.if_key = "USB_NCM";
    base.if_desc = "usb";
    base.route_prio = 1;
    esp_netif_driver_ifconfig_t driver = {};
    driver.handle = &netif;   // esp_netif wants one that is not null; there is only this adapter
    driver.transmit = transmit;
    driver.driver_free_rx_buffer = freeRx;
    esp_netif_config_t cfg = {};
    cfg.base = &base;
    cfg.driver = &driver;
    cfg.stack = ESP_NETIF_NETSTACK_DEFAULT_ETH;
    esp_netif_t* n = esp_netif_new(&cfg);
    if (!n) return false;

    uint8_t own[6], host[6];
    macs(own, host);
    // Leave the router out of DHCP replies even if a gateway is set one day.
    uint8_t offer = 0;
    if (esp_netif_set_mac(n, own) != ESP_OK ||
        esp_netif_dhcps_option(n, ESP_NETIF_OP_SET, ESP_NETIF_ROUTER_SOLICITATION_ADDRESS, &offer, sizeof offer) !=
            ESP_OK) {
        esp_netif_destroy(n);
        return false;
    }
    esp_netif_action_start(n, nullptr, 0, nullptr);
    netif.store(n);
    usbd_defer_func(askAgain, nullptr, false);
    esp_netif_dhcp_status_t dhcps;
    return esp_netif_dhcps_get_status(n, &dhcps) == ESP_OK && dhcps == ESP_NETIF_DHCP_STARTED;
}

}  // namespace usbNet
