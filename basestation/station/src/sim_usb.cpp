#include "sim_usb.h"

#include <Arduino.h>
#include <string.h>

#include <new>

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
#include "nvs.h"
#include "nvs_flash.h"
#include "own_number.h"
#include "sim_talk.h"

extern "C" esp_err_t __real_tinyusb_init(tinyusb_device_config_t* config);

namespace {

// Windows keeps what it learned of a device by its vendor and product id, so
// a device of other parts needs another one than the base station's 0x0002.
// This is the id Espressif's own TinyUSB component takes for a serial port
// and a HID device together (esp_tinyusb, usb_descriptors.c: 0x4000 and a
// bit for each class; the network has none).
constexpr uint16_t kProductId = 0x4005;
constexpr char kName[] = "C5 Gate simulator controller";
// A game may know the controller by the device's name, and ask for a new
// calibration when it changes: with the controller it is what it always was.
constexpr char kDeviceName[] = "C5 Gate";
constexpr uint8_t kPacketSize = 32, kEveryMs = 1;
static_assert(sizeof(sim::Report) <= kPacketSize, "a report is one USB packet");

constexpr char kSpace[] = "gate", kKey[] = "controller";   // main.cpp's settings
RTC_NOINIT_ATTR sim::Kept kept;

constexpr uart_port_t kUart = UART_NUM_1;   // Serial1's
// Over loop() (1), the radio's task (2) and lwIP (18), under TinyUSB's (24),
// which it hands to. It cannot hold them up: it sleeps until bytes come, and
// 200 of them a millisecond are the most there can be.
constexpr int kPriority = 20;
constexpr uint32_t kStack = 4096;
constexpr uint32_t kCareMs = 20, kIdleMs = 200;
// Serial1's own: when its driver is told of bytes received.
constexpr uint8_t kSerialFull = 120, kSerialTimeout = 1;

enum class Mode : uint8_t { Off, Starting, On, Stopping };

portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;   // all of these
volatile Mode mode = Mode::Off;
sim::Pad* pad;      // there from the start with the controller, whose reports it makes
sim::Pad* copied;   // look()'s, too large for its stack
sim::Status status;
uint32_t statusAtUs;
bool anyStatus;
sim::Follow order;
bool orderNews;
bool boardHas;   // a status has named an order for this UID: its sticks are the pilot's
modem::Radio after;   // Stopping
uint32_t pressedAtUs, firstUs;
uint32_t lineBaud = modem::kBaud, brokenFrames;

TaskHandle_t task;
volatile uint32_t rxAtUs;     // the last bytes from the board
volatile bool givePending;    // give() is on its way to TinyUSB's task

uint32_t nowUs() { return (uint32_t)esp_timer_get_time(); }

uint16_t descriptor(uint8_t* dst, uint8_t* itf) {
    uint8_t name = tinyusb_add_string_descriptor(kName);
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
    bool any = pad->take(&r, nowUs());
    portEXIT_CRITICAL(&lock);
    if (!any || tud_hid_report(0, &r, sizeof r)) return;
    portENTER_CRITICAL(&lock);
    pad->refused();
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

// The rest is the task's own.
modem::Parser parser;
struct Uart : sim::Talk::Line {
    void write(const uint8_t* frame, size_t n) override { Serial1.write(frame, n); }
    void speed(uint32_t baud) override {
        Serial1.flush();
        Serial1.updateBaudRate(baud);
        parser.drop();
    }
} uart;
sim::Talk talk(uart);

void frameIn(uint32_t atUs) {
    const uint8_t* d = parser.data();
    size_t n = parser.size();
    talk.heard(parser.type(), d, n, millis());
    if (parser.type() == sim::kSticks) {
        sim::Sticks s;
        if (!sim::decodeSticks(d, n, &s)) return;
        portENTER_CRITICAL(&lock);
        bool ours = boardHas;
        if (ours) pad->packet(s, atUs, sim::wireUs(sim::kSticksFrame, talk.baud()));
        portEXIT_CRITICAL(&lock);
        if (ours) askToGive();
    } else if (parser.type() == sim::kStatus) {
        sim::Status s;
        if (!sim::decodeStatus(d, n, &s)) return;
        portENTER_CRITICAL(&lock);
        status = s;
        statusAtUs = atUs;
        anyStatus = true;
        if (s.id == order.id) boardHas = true;
        else if (!s.id) boardHas = false;   // it has restarted
        portEXIT_CRITICAL(&lock);
    }
}

// The UART from the radio's task, or back to it.
void takeUart(bool take) {
    if (!take) uart_set_select_notif_callback(kUart, nullptr);
    // A stick packet's frame wakes with its last byte; what is not a
    // multiple of that, the board's status, one byte's time after it.
    Serial1.setRxFIFOFull(take ? sim::kSticksFrame : kSerialFull);
    Serial1.setRxTimeout(kSerialTimeout);
    if (take) uart_set_select_notif_callback(kUart, onUart);
}

void changeMode() {
    portENTER_CRITICAL(&lock);
    Mode m = mode;
    sim::Follow f = order;
    bool news = orderNews;
    orderNews = false;
    modem::Radio radio = after;
    portEXIT_CRITICAL(&lock);
    if (m == Mode::Starting) {
        takeUart(true);
        parser = modem::Parser();
        talk.begin(f, millis());
        portENTER_CRITICAL(&lock);
        if (mode == Mode::Starting) mode = Mode::On;
        portEXIT_CRITICAL(&lock);
    } else if (m == Mode::On && news) {
        talk.order(f, millis());
    } else if (m == Mode::Stopping) {
        talk.end(radio);
        takeUart(false);
        portENTER_CRITICAL(&lock);
        pad->rest();
        order = sim::Follow();
        anyStatus = boardHas = false;
        mode = Mode::Off;
        portEXIT_CRITICAL(&lock);
        askToGive();
    }
}

void care(uint32_t ms) {
    talk.broken(parser.badFrames(), ms);
    talk.tick(ms);
    portENTER_CRITICAL(&lock);
    pad->tick(nowUs());
    lineBaud = talk.baud();
    brokenFrames = parser.badFrames();
    portEXIT_CRITICAL(&lock);
    askToGive();
}

void run(void*) {
    uint32_t careAtMs = 0;
    bool there = false;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(mode == Mode::Off ? kIdleMs : kCareMs));
        if (mode == Mode::On) {
            uint8_t buf[64];
            for (int n; (n = uart_read_bytes(kUart, buf, sizeof buf, 0)) > 0;) {
                uint32_t atUs = rxAtUs, ms = millis();
                for (int i = 0; i < n; ++i)
                    if (parser.feed(buf[i], ms)) frameIn(atUs);
            }
        }
        changeMode();
        uint32_t ms = millis();
        if (mode == Mode::On && ms - careAtMs >= kCareMs) {
            careAtMs = ms;
            care(ms);
        }
        // A computer that has just come has had no report at all.
        if (tud_ready() != there) {
            there = !there;
            portENTER_CRITICAL(&lock);
            if (there) pad->again();
            portEXIT_CRITICAL(&lock);
            askToGive();
        }
    }
}

// What is stored, and what the last restart left: read once, before the core
// has started anything. Plain variables, which usb_guard.cpp reads with its
// lock held: a static in a function costs a mutex on this chip, each time.
bool isController;
sim::Start how;
sim::Choice startChoice;
bool noRoom;   // the controller is wanted, but its memory was not to be had

void readStart() {
    nvs_handle_t h;
    uint8_t v = 0;
    // Settings that cannot be read are initArduino()'s to repair.
    if (nvs_flash_init() == ESP_OK && nvs_open(kSpace, NVS_READONLY, &h) == ESP_OK) {
        isController = nvs_get_u8(h, kKey, &v) == ESP_OK && v;
        nvs_close(h);
    }
    // All it needs is taken here or in begin(), or it is not there at all.
    if (isController) {
        pad = new (std::nothrow) sim::Pad;
        copied = new (std::nothrow) sim::Pad;
        noRoom = !pad || !copied;
        isController = !noRoom;
        if (noRoom) delete pad, delete copied;
    }
    if (!isController) sim::forget(&kept);
    how = sim::atStart(&kept, esp_reset_reason() == ESP_RST_POWERON, &startChoice);
}

uint8_t orderId;   // random at the start: the board may still know one from before a restart

void setOrder(const sim::Choice& c, const goggles::Uid& uid, uint32_t pressedUs) {   // with the lock
    if (!++orderId) ++orderId;
    if (memcmp(order.uid, uid.b, sizeof order.uid)) {
        pad->restart();
        boardHas = false;
        pressedAtUs = pressedUs;
        firstUs = 0;
    } else {
        pad->resetTimes();
    }
    order.id = orderId;
    order.rate = c.rate;
    memcpy(order.uid, uid.b, sizeof order.uid);
    orderNews = true;
}

}  // namespace

// From USB.begin(), before setup(). The serial port and the network adapter
// are in from their constructors; whatever comes later is loaded in the
// core's order, in which the controller is the first.
extern "C" esp_err_t __wrap_tinyusb_init(tinyusb_device_config_t* config) {
    readStart();
    ownNumber::begin();
    config->product_name = ownNumber::names().usb;   // where its page is
    if (isController &&
        tinyusb_enable_interface(USB_INTERFACE_HID, TUD_HID_DESC_LEN, descriptor) == ESP_OK) {
        config->pid = kProductId;
        config->product_name = kDeviceName;
    }
    return __real_tinyusb_init(config);
}

extern "C" uint8_t const* tud_hid_descriptor_report_cb(uint8_t) { return sim::kReportDescriptor; }

extern "C" uint16_t tud_hid_get_report_cb(uint8_t, uint8_t, hid_report_type_t type, uint8_t* buffer, uint16_t cap) {
    if (type != HID_REPORT_TYPE_INPUT || cap < sizeof(sim::Report)) return 0;
    portENTER_CRITICAL(&lock);
    sim::Report r = pad->report();
    portEXIT_CRITICAL(&lock);
    memcpy(buffer, &r, sizeof r);
    return sizeof r;
}

extern "C" void tud_hid_report_complete_cb(uint8_t, uint8_t const*, uint16_t) {
    portENTER_CRITICAL(&lock);
    uint32_t now = nowUs();
    if (pad->fetched(now) && !firstUs) firstUs = now - pressedAtUs;
    portEXIT_CRITICAL(&lock);
    give(nullptr);
}

namespace simUsb {

bool controller() { return isController; }

bool keepController(bool keep) {
    nvs_handle_t h;
    if (nvs_open(kSpace, NVS_READWRITE, &h) != ESP_OK) return false;
    bool ok = nvs_set_u8(h, kKey, keep) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
}

sim::Start howStarted(sim::Choice* c) {
    *c = startChoice;
    return how;
}

void keep(const sim::Choice& c) {
    portENTER_CRITICAL(&lock);
    sim::keep(&kept, c, false);
    portEXIT_CRITICAL(&lock);
}

void forget() {
    portENTER_CRITICAL(&lock);
    sim::forget(&kept);
    portEXIT_CRITICAL(&lock);
}

void steady() {
    portENTER_CRITICAL(&lock);
    sim::steady(&kept);
    portEXIT_CRITICAL(&lock);
}

bool begin() {
    if (!isController) return !noRoom;
    orderId = (uint8_t)esp_random();
    return xTaskCreatePinnedToCore(run, "sticks", kStack, nullptr, kPriority, &task, xPortGetCoreID()) == pdPASS;
}

void start(const sim::Choice& c, const goggles::Uid& uid, uint32_t pressedUs) {
    portENTER_CRITICAL(&lock);
    pad->restart();
    setOrder(c, uid, pressedUs);
    pressedAtUs = pressedUs;
    firstUs = 0;
    mode = Mode::Starting;
    portEXIT_CRITICAL(&lock);
    xTaskNotifyGive(task);
}

bool on() { return mode != Mode::Off; }

void stop(const modem::Radio& radio) {
    portENTER_CRITICAL(&lock);
    bool was = mode != Mode::Off;
    if (was) {
        after = radio;
        mode = Mode::Stopping;
    }
    portEXIT_CRITICAL(&lock);
    if (was) xTaskNotifyGive(task);
}

void follow(const sim::Choice& c, const goggles::Uid& uid, uint32_t pressedUs) {
    portENTER_CRITICAL(&lock);
    setOrder(c, uid, pressedUs);
    portEXIT_CRITICAL(&lock);
    xTaskNotifyGive(task);
}

void resetNumbers() {
    portENTER_CRITICAL(&lock);
    sim::Choice c{};
    c.rate = order.rate;
    goggles::Uid same;
    memcpy(same.b, order.uid, sizeof same.b);
    setOrder(c, same, 0);
    portEXIT_CRITICAL(&lock);
    xTaskNotifyGive(task);
}

const sim::Pad& look(sim::View* v) {
    v->usb = tud_ready();
    portENTER_CRITICAL(&lock);
    *copied = *pad;
    v->status = status;
    v->answers = anyStatus && nowUs() - statusAtUs < sim::kSilentMs * 1000;
    v->taken = boardHas;
    v->counted = status.id == order.id;
    v->baud = lineBaud;
    v->broken = brokenFrames;
    v->firstUs = firstUs;
    v->back = sim::timesBack(kept);
    portEXIT_CRITICAL(&lock);
    return *copied;
}

void restartInto(const sim::Choice& c) {
    sim::keep(&kept, c, true);
    esp_restart();
}

}  // namespace simUsb
