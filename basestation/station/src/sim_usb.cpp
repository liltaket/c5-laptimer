#include "sim_usb.h"

#include <string.h>

#include "device/usbd_pvt.h"
#include "driver/uart.h"
#include "driver/uart_select.h"
#include "esp32-hal-tinyusb.h"
#include "esp_attr.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

extern "C" {
esp_err_t __real_tinyusb_enable_interface(tinyusb_interface_t interface, uint16_t descriptor_len,
                                          tinyusb_descriptor_cb_t cb);
esp_err_t __real_tinyusb_init(tinyusb_device_config_t* config);
}

namespace {

// Windows keeps what it learned of a device by its vendor and product id, so
// a device of other parts needs another one than the base station's 0x0002.
// This is the id Espressif's own TinyUSB component takes for a HID device
// (esp_tinyusb, usb_descriptors.c: 0x4000 and a bit for each class; the
// network has none).
constexpr uint16_t kProductId = 0x4004;
constexpr char kProduct[] = "C5 Gate simulator controller";
constexpr uint8_t kPacketSize = 32, kEveryMs = 1;
static_assert(sizeof(sim::Report) <= kPacketSize, "a report is one USB packet");

RTC_NOINIT_ATTR sim::Handover handover;

constexpr uart_port_t kUart = UART_NUM_1;
// Over loop() (1), the radio's task (2) and lwIP (18), under TinyUSB's (24),
// which it hands to. It cannot hold them up: it sleeps until bytes come, and
// 42 of them a millisecond are the most there can be.
constexpr int kPriority = 20;
constexpr uint32_t kStack = 4096;
constexpr uint32_t kCareMs = 100, kOrderAgainMs = 500, kHelloMs = 1000;

portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;   // all of these
sim::Pad pad;
sim::Status status;
uint32_t statusAtUs;
bool anyStatus;
sim::Follow order;
bool boardHas;   // a status has named an order for this UID: its sticks are the pilot's
char boardInfo[64];
bool boardNews;

TaskHandle_t task;
volatile uint32_t rxAtUs;     // the last bytes from the board
volatile bool givePending;    // give() is on its way to TinyUSB's task
modem::Parser parser;

uint32_t nowUs() { return (uint32_t)esp_timer_get_time(); }

uint16_t descriptor(uint8_t* dst, uint8_t* itf) {
    uint8_t name = tinyusb_add_string_descriptor(kProduct);
    uint8_t in = tinyusb_get_free_in_endpoint();
    if (!name || !in) return 0;
    uint8_t d[TUD_HID_DESC_LEN] = {TUD_HID_DESCRIPTOR(*itf, name, HID_ITF_PROTOCOL_NONE,
                                                      (uint16_t)sim::kReportDescriptorBytes, (uint8_t)(0x80 | in),
                                                      kPacketSize, kEveryMs)};
    memcpy(dst, d, sizeof d);
    *itf += 1;
    return sizeof d;
}

// In TinyUSB's task, the only one that gives reports: a report given is
// fetched before the next is.
void give(void*) {
    givePending = false;
    if (!tud_hid_ready()) return;   // the one before is not fetched yet: tud_hid_report_complete_cb() comes here
    sim::Report r;
    portENTER_CRITICAL(&lock);
    bool any = pad.take(&r, nowUs());
    portEXIT_CRITICAL(&lock);
    if (!any || tud_hid_report(0, &r, sizeof r)) return;
    portENTER_CRITICAL(&lock);
    pad.refused();
    portEXIT_CRITICAL(&lock);
}

void askToGive() {
    if (givePending || !tud_ready()) return;
    givePending = true;
    usbd_defer_func(give, nullptr, false);
}

// In the UART's interrupt, after the bytes went into its buffer.
void IRAM_ATTR onUart(uart_port_t, uart_select_notif_t what, BaseType_t* woken) {
    if (what != UART_SELECT_READ_NOTIF) return;
    rxAtUs = (uint32_t)esp_timer_get_time();
    vTaskNotifyGiveFromISR(task, woken);
}

void send(uint8_t type, const uint8_t* data, size_t n) {
    uint8_t frame[16];
    size_t len = modem::encode(type, data, n, frame, sizeof frame);
    if (len) uart_write_bytes(kUart, frame, len);
}

void frameIn(uint32_t atUs) {
    const uint8_t* d = parser.data();
    size_t n = parser.size();
    switch (parser.type()) {
    case sim::kSticks: {
        sim::Sticks s;
        if (!sim::decodeSticks(d, n, &s)) break;
        portENTER_CRITICAL(&lock);
        bool ours = boardHas;
        if (ours) pad.packet(s, atUs);
        portEXIT_CRITICAL(&lock);
        if (ours) askToGive();
        break;
    }
    case sim::kStatus: {
        sim::Status s;
        if (!sim::decodeStatus(d, n, &s)) break;
        portENTER_CRITICAL(&lock);
        status = s;
        statusAtUs = atUs;
        anyStatus = true;
        if (s.id == order.id) boardHas = true;
        else if (!s.id) boardHas = false;   // it has restarted
        portEXIT_CRITICAL(&lock);
        break;
    }
    case modem::kInfo: {
        size_t len = n < sizeof boardInfo ? n : sizeof boardInfo - 1;
        portENTER_CRITICAL(&lock);
        memcpy(boardInfo, d, len);
        boardInfo[len] = 0;
        boardNews = true;
        portEXIT_CRITICAL(&lock);
        break;
    }
    default:
        break;
    }
}

// The order again until the board's status names it, and who it is while
// that is not known.
void care() {
    static uint32_t orderAtMs = 0, helloAtMs = 0;
    uint32_t ms = (uint32_t)(esp_timer_get_time() / 1000);
    portENTER_CRITICAL(&lock);
    sim::Follow f = order;
    bool taken = anyStatus && status.id == f.id;
    bool isSim = sim::boardOf(boardInfo) == sim::Board::Sim;
    portEXIT_CRITICAL(&lock);
    if (f.id && !taken && ms - orderAtMs >= kOrderAgainMs) {
        orderAtMs = ms;
        uint8_t data[sim::kFollowBytes];
        send(sim::kFollow, data, sim::encodeFollow(f, data));
    }
    if (!isSim && ms - helloAtMs >= kHelloMs) {
        helloAtMs = ms;
        send(modem::kHello, nullptr, 0);
    }
    askToGive();   // a report that came while no computer was there
}

void run(void*) {
    uint32_t careAtMs = 0;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(kCareMs));
        uint8_t buf[64];
        for (int n; (n = uart_read_bytes(kUart, buf, sizeof buf, 0)) > 0;) {
            uint32_t atUs = rxAtUs, ms = millis();
            for (int i = 0; i < n; ++i)
                if (parser.feed(buf[i], ms)) frameIn(atUs);
        }
        uint32_t ms = millis();
        if (ms - careAtMs >= kCareMs) {
            careAtMs = ms;
            care();
        }
    }
}

// What the last restart left, read once, by the first who asks.
struct Start {
    bool on;
    sim::Choice choice;
    Start() { on = sim::collect(&handover, &choice); }
};
const Start& start() {
    static const Start s;
    return s;
}

}  // namespace

// From the serial port's constructor (USBCDC.cpp), before setup().
extern "C" esp_err_t __wrap_tinyusb_enable_interface(tinyusb_interface_t interface, uint16_t descriptor_len,
                                                     tinyusb_descriptor_cb_t cb) {
    if (interface == USB_INTERFACE_CDC && start().on)
        return __real_tinyusb_enable_interface(USB_INTERFACE_HID, TUD_HID_DESC_LEN, descriptor);
    return __real_tinyusb_enable_interface(interface, descriptor_len, cb);
}

extern "C" esp_err_t __wrap_tinyusb_init(tinyusb_device_config_t* config) {
    if (start().on) {
        config->pid = kProductId;
        config->product_name = kProduct;
    }
    return __real_tinyusb_init(config);
}

extern "C" uint8_t const* tud_hid_descriptor_report_cb(uint8_t) { return sim::kReportDescriptor; }

extern "C" uint16_t tud_hid_get_report_cb(uint8_t, uint8_t, hid_report_type_t type, uint8_t* buffer, uint16_t cap) {
    if (type != HID_REPORT_TYPE_INPUT || cap < sizeof(sim::Report)) return 0;
    portENTER_CRITICAL(&lock);
    sim::Report r = pad.report();
    portEXIT_CRITICAL(&lock);
    memcpy(buffer, &r, sizeof r);
    return sizeof r;
}

extern "C" void tud_hid_report_complete_cb(uint8_t, uint8_t const*, uint16_t) {
    portENTER_CRITICAL(&lock);
    pad.fetched(nowUs());
    portEXIT_CRITICAL(&lock);
    give(nullptr);
}

namespace simUsb {

bool on() { return start().on; }
const sim::Choice& startedWith() { return start().choice; }

bool begin(int rxPin, int txPin) {
    const uart_config_t cfg = {
        .baud_rate = (int)modem::kBaud,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .rx_flow_ctrl_thresh = 0,
        .source_clk = UART_SCLK_DEFAULT,
        .flags = {},
    };
    if (uart_driver_install(kUart, 1024, 0, 0, nullptr, 0) != ESP_OK || uart_param_config(kUart, &cfg) != ESP_OK ||
        uart_set_pin(kUart, txPin, rxPin, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE) != ESP_OK)
        return false;
    if (xTaskCreatePinnedToCore(run, "sticks", kStack, nullptr, kPriority, &task, xPortGetCoreID()) != pdPASS) return false;
    // A stick packet's frame wakes with its last byte; what is not a
    // multiple of that, the board's status, one byte's time after it.
    if (uart_set_rx_full_threshold(kUart, sim::kSticksFrame) != ESP_OK || uart_set_rx_timeout(kUart, 1) != ESP_OK) return false;
    uart_set_select_notif_callback(kUart, onUart);
    return true;
}

void follow(const sim::Choice& c, const goggles::Uid& uid) {
    static uint8_t id = (uint8_t)esp_random();   // the board may still know one from before a restart
    if (!++id) ++id;
    portENTER_CRITICAL(&lock);
    if (memcmp(order.uid, uid.b, sizeof order.uid)) {
        pad = sim::Pad();
        boardHas = false;
    } else {
        pad.resetTimes();
    }
    order.id = id;
    order.rate = c.rate;
    memcpy(order.uid, uid.b, sizeof order.uid);
    portEXIT_CRITICAL(&lock);
}

void resetNumbers() {
    portENTER_CRITICAL(&lock);
    pad.resetTimes();
    if (!++order.id) ++order.id;
    portEXIT_CRITICAL(&lock);
}

bool boardSaid(char* out, size_t cap) {
    portENTER_CRITICAL(&lock);
    bool news = boardNews;
    boardNews = false;
    strlcpy(out, boardInfo, cap);
    portEXIT_CRITICAL(&lock);
    return news;
}

void look(sim::View* v, sim::Pad* copy) {
    v->usb = tud_ready();
    portENTER_CRITICAL(&lock);
    *copy = pad;
    v->status = status;
    v->nowUs = nowUs();
    v->answers = anyStatus && v->nowUs - statusAtUs < sim::kSilentMs * 1000;
    v->taken = boardHas;
    v->counted = status.id == order.id;
    portEXIT_CRITICAL(&lock);
}

void restartInto(const sim::Choice& c) {
    sim::leave(&handover, c);
    esp_restart();
}

}  // namespace simUsb
