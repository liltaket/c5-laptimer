// The base station on an ESP32-S3: polls the timer over the LoRa modem
// (UART1, RX GPIO4, TX GPIO5), and serves the web page and its API
// (common/base_link.h) on a USB network adapter (usb_net.h) and over the USB
// serial port, and answers LapRF clients on TCP 5403 (laprf_gate.h). It has
// no other way in: its Wi-Fi radio is for the goggles alone, and has no
// network. Pairing (/api/pair) relies on that. GET /api/station: its state.
//
// The timer it is paired with, and pairing a new one: common/pairs.h, GET and
// POST /api/pair. The radio is on the channel that one names. Others of its
// timers on that channel are followed beside it: common/crew.h, GET /api/timers.
//
// A POST from another web site's page is refused (firmware/src/origin.h).
//
// A firmware update for the timer (common/ota_update.h): the page's
// Settings, Timer firmware (/update leads there), uploads a package
// (POST /api/ota/package, kept in flash: ota_store.h) and drives the update
// through /api/ota. While the update has the air the modem runs the fast
// modulation it asks for.
//
// Its own firmware (self_flash.h): POST /api/station/firmware uploads a
// package, written into the other app slot, and the base station restarts
// into it, next to the timer's update once that is done (self_turn.h).
// GET /api/station says what it runs.
//
// Pilots' lap times go to their goggles (common/goggles.h, GET and POST
// /api/goggles) with the base station's own Wi-Fi radio (goggle_radio.h).
//
// GET and POST /api/course and /api/splits: split times and speeds between
// several timers (common/course_board.h).
//
// While it is a game controller for a flight simulator (common/sim_mode.h,
// GET and POST /api/sim) the receiver board follows the pilot's handset
// instead of being the modem: sim_usb.cpp has its UART, and for the link the
// timer is out of reach.
//
// The board's LED blinks cyan during either update (status_led.h).
//
// The modem, the link, the timer's update and the LapRF clients run in a
// task of their own (radioTask): the web server in loop() waits up to ten
// seconds on a client that has gone, and must not hold them up. What both
// use is behind one lock (Shared).
//
// USB: one request per line, "GET /api/state?since=N" or
// "POST /api/cmd cmd=start&delay=3000"; the answer is one line,
// "@<HTTP status> <JSON>". A line with no room (base::UsbLines) is answered 413
// and not done. Log lines start with "#". host/gate_bridge.py serves the page on
// a computer from this.
//
// The line "passthrough" turns the USB port into a plain bridge to the
// modem's UART until the next reset, at whatever baud rate the computer
// sets: esptool then flashes the modem board through it (../README.md).
#include <Arduino.h>
#include <Preferences.h>
#include <WebServer.h>
#include <lwip/sockets.h>
#include <stdarg.h>

#include <memory>
#include <new>

#include "USB.h"
#include "bootloader_random.h"
#include "esp_heap_caps.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "esp_rom_md5.h"

#include "base_link.h"
#include "ear_radio.h"
#include "goggle_radio.h"
#include "goggles.h"
#include "closed_ports.h"
#include "course_board.h"
#include "radio_turns.h"
#include "kept.h"
#include "lap_part.h"
#include "last_start.h"
#include "gate_api.h"
#include "dongle_number.h"
#include "modem_frame.h"
#include "ota_store.h"
#include "ota_update.h"
#include "own_number.h"
#include "page.h"
#include "page_files.h"
#include "pair_store.h"
#include "../../../firmware/src/origin.h"
#include "../../../firmware/src/rng.h"
#include "../../../firmware/src/text_out.h"
#include "self_flash.h"
#include "self_turn.h"
#include "held_answers.h"
#include "silent_clients.h"
#include "sim_mode.h"
#include "sim_usb.h"
#include "status_led.h"
#include "unused_parts.h"
#include "laprf_gate.h"
#include "local_name.h"
#include "usb_guard.h"
#include "usb_net.h"
#include "voice_store.h"

namespace {

constexpr int kModemRx = 4, kModemTx = 5;
// Not a secret: it keeps passers-by from joining by accident. Anyone on
// this network can start races and change the timer's seats.
constexpr uint32_t kHelloEveryMs = 5000;
// The modem's radio: the timer's frequency (sx1281.h), and the SX1280's own
// output into the receiver's amplifier (modem_frame.h for the steps):
// -8 dBm, about +12 dBm out and 25 mW radiated, like the timer (lora_air.h).
// The modulation is the link's, or an update's fast one, and the frequency
// the pair's (radioFor).
constexpr modem::Radio kModemRadio = {sx::kFrequencyHz / 1000,
                                      air::kMaxEirpDbm - air::kAntennaDbi - modem::kAmpGainDb, air::kModulation};
static_assert(sx::kMaxPayload + 2 <= modem::kMaxData, "the longest packet fits a kRx frame");
static_assert(kModemRadio.dbm >= modem::kMinTxDbm && kModemRadio.dbm <= modem::kMaxTxDbm, "a step the modem takes");
constexpr uint32_t kConfigAgainMs = 1000;   // kConfig not answered: sent again
constexpr unsigned kSendFails = 5;          // this many packets in a row not sent: the modem's radio is started again
constexpr uint32_t kDeafMs = 60000;         // so it is this often while no timer is heard: it may be deaf
constexpr uint32_t kTxDoneMs = 1500;        // kTx not answered (a frame lost): counted as not sent
constexpr uint32_t kCopyEveryMs = 100;   // lap_copy.h: tick()
constexpr size_t kAnswer = 16384;   // /api/state: the passes and a session of rounds

SemaphoreHandle_t sharedLock;
// Held while the link, the updater, the package, the LapRF bridge or what
// the modem said is used, by either task. Never while waiting for a client.
class Shared {
public:
    Shared() { xSemaphoreTake(sharedLock, portMAX_DELAY); }
    ~Shared() { xSemaphoreGive(sharedLock); }
    Shared(const Shared&) = delete;
    Shared& operator=(const Shared&) = delete;
};

base::Link station;
base::LapCopy lapCopy;   // of the laps saved on the timers
base::LapCopy modeCopy;   // and of their power modes
goggles::Goggles goggleLaps;
kept::Kept keptItems;
constexpr char kCourseKey[] = "course";   // one that no page writes itself (kept.h: kOwn)
// What a course must leave free: the longest text from a page, the pilots'
// list, and the network's packets come and go in it.
constexpr size_t kLeaveFree = kept::kMaxBody + 16 * 1024;
struct CourseKeep : course::Board::Keep {
    void* take(size_t n) override { return heap_caps_get_free_size(MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL) >= n + kLeaveFree ? malloc(n) : nullptr; }
    const char* save(const char* text) override { return keptItems.set(kCourseKey, text, millis()); }
} courseKeep;
course::Board courseBoard(courseKeep);
base::Updater updater(station, ota::kPublicKey);
Preferences prefs;
PairStore pairStore;   // never in the log or an answer
base::Pairs pairs(station, rng::fill, pairStore);
base::Crew crew(station, pairs, rng::fill, [] { return (size_t)esp_get_free_heap_size(); });   // its other timers
base::Gate gate{station, updater, pairs, crew};
selfUpdate::Turn turn;   // loop()'s: the base station's own new image
otaStore::Store package;
bool haveStore = false;
// Why the last upload to each address was no good, or null. Between uploads
// it says that none came, for a request without a file.
constexpr char kNoFile[] = "send the file as a multipart form";
const char* uploadError = kNoFile;
modem::Parser parser;
bool asks(NetworkClient& client) {
    char said[base::kHead];
    const int n = lwip_recv(client.fd(), said, sizeof said, MSG_PEEK | MSG_DONTWAIT);
    return n > 0 && base::wholeRequest(said, (size_t)n, (size_t)client.available());
}
// The library's server, which waits for the request of one connection at a
// time; here the one with a request comes first (common/silent_clients.h).
class Web : public WebServer {
public:
    using WebServer::WebServer;
    void begin(uint16_t port) override {
        // As many as a browser opens at once: one that finds no room tries
        // again after 1 s. Not more, for two pages: lwIP's own queue has 6
        // places, and what does not fit there is refused.
        static_assert(Clients::kPlaces <= CONFIG_LWIP_TCP_ACCEPTMBOX_SIZE);
        _server = NetworkServer(port, Clients::kPlaces);
        WebServer::begin(port);
    }
    void handleClient() override {
        if (_currentStatus == HC_NONE) {
            const uint32_t now = millis();
            clients_.take([this] { return _server.accept(); }, now);
            _currentClient = clients_.next(now);
            if (!_currentClient) {
                delay(1);   // as the library's does
                return;
            }
            _currentStatus = HC_WAIT_READ;
            _statusChange = now;
        }
        WebServer::handleClient();
    }
    // Answers a request that was kept, as its handler would have. Only
    // between() two requests.
    template <typename Answer>
    void answer(const NetworkClient& client, Answer send) {
        _currentClient = client;
        _contentLength = CONTENT_LENGTH_NOT_SET;
        _clearResponseHeaders();
        send();
        _currentClient = NetworkClient();
    }
    bool between() const { return _currentStatus == HC_NONE; }

    using Clients = base::SilentClients<NetworkClient, asks>;

private:
    Clients clients_;
};
Web web;
base::HeldAnswers<NetworkClient> held;   // questions for the state that wait for news
// Beside the silent, the held and the one being answered: who listens for the
// page, for LapRF and for the name, and LapRF's own and one refused.
static_assert(Web::Clients::kPlaces + decltype(held)::kPlaces + 1 + 5 <= CONFIG_LWIP_MAX_SOCKETS, "a page could be refused");
char answer[kAnswer];
base::UsbLines usbLines;
bool modemConfigured = false;   // it answered the radio settings below
air::Modulation modemMod = air::kModulation;   // the modulation and the frequency it confirmed
uint32_t modemKhz = 0, wantedKhz = kModemRadio.khz;
bool configSent = false;
uint32_t configAt = 0;
unsigned sendFails = 0;
// The simulator: whom to follow, whether it is wanted, and since when.
sim::Choice simChoice;
volatile bool simWanted = false;
uint32_t simAt = 0, simPressedUs = 0;
bool simWas = false;   // radioTask's: sim_usb.cpp has had the UART
// The kTx the modem has not answered yet: the link's poll, one of the other timers', the update's or pairing's.
enum class Tx : uint8_t { None, Link, Update, Pairs } txOwner = Tx::None;
uint32_t txAt = 0;
uint32_t helloAt = 0;
bool wasUp = false;
volatile bool passthrough = false;
bool passthroughDue = false;   // once the simulator is off
constexpr char kLogKey[] = "otalog";   // the last update's log, kept across restarts
constexpr char kGogglesKey[] = "goggles";   // goggles::Settings
constexpr char kShowsKey[] = "goggles_show";   // goggles::Shows
constexpr char kNoEarKey[] = "ear_off";   // true: do not listen to pilots' radios
uint32_t logSaved = 0;   // the logSerial() that is stored
uint32_t logTriedAt = 0;
constexpr uint32_t kLogAgainMs = 1000;
using LogText = std::unique_ptr<char[]>;   // of Updater::kLogText, only while it is stored or read
LogText logText() { return LogText(new (std::nothrow) char[base::Updater::kLogText]); }
volatile uint32_t wantedBaud = modem::kBaud;
uint32_t currentBaud = modem::kBaud;

void onUsb(void*, esp_event_base_t base, int32_t id, void* data) {
    if (base == ARDUINO_USB_CDC_EVENTS && id == ARDUINO_USB_CDC_LINE_CODING_EVENT) {
        auto* d = static_cast<arduino_usb_cdc_event_data_t*>(data);
        if (d->line_coding.bit_rate >= 9600) wantedBaud = d->line_coding.bit_rate;
    }
}

// USB <-> modem UART, byte for byte.
void bridge() {
    if (wantedBaud != currentBaud) {
        currentBaud = wantedBaud;
        Serial1.flush();
        Serial1.updateBaudRate(currentBaud);
    }
    uint8_t buf[512];
    size_t n = Serial.available();
    if (n) Serial1.write(buf, Serial.read(buf, n > sizeof buf ? sizeof buf : n));
    n = Serial1.available();
    if (n) Serial.write(buf, Serial1.read(buf, n > sizeof buf ? sizeof buf : n));
}

void sendModem(uint8_t type, const uint8_t* data, size_t n) {
    uint8_t frame[modem::kMaxFrame];
    size_t len = modem::encode(type, data, n, frame, sizeof frame);
    if (len) Serial1.write(frame, len);
}

modem::Radio radioFor(const air::Modulation& m) {
    modem::Radio r = kModemRadio;
    r.mod = m;
    r.khz = wantedKhz;
    return r;
}

// A log line from the radio task, printed by loop(): written here it could
// land inside an answer loop() is sending to the USB port.
QueueHandle_t said;
struct Line {
    char text[160];
};
void say(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void say(const char* fmt, ...) {
    Line l;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(l.text, sizeof l.text, fmt, ap);
    va_end(ap);
    xQueueSend(said, &l, 0);   // full: the computer does not read them
}

void txDone(bool ok, uint32_t now) {
    Tx owner = txOwner;
    txOwner = Tx::None;
    sendFails = ok ? 0 : sendFails + 1;
    if (sendFails >= kSendFails) {   // its radio may have lost its settings
        sendFails = 0;
        modemConfigured = configSent = false;
        say("# modem sends nothing: starting its radio again");
    }
    if (owner == Tx::Update) updater.sendDone(ok, now);
    else if (owner == Tx::Link) crew.sendDone(ok, now);
    else if (owner == Tx::Pairs) pairs.sendDone(now);
}

void fromModem() {
    while (Serial1.available()) {
        if (!parser.feed((uint8_t)Serial1.read(), millis())) continue;
        const uint8_t* d = parser.data();
        size_t n = parser.size();
        switch (parser.type()) {
        case modem::kRx:
            if (n > 2 && !updater.received(d + 2, n - 2, millis()) && !pairs.received(d + 2, n - 2, (int8_t)d[0], millis()) &&
                !crew.received(d + 2, n - 2, (int8_t)d[0], (int8_t)d[1] / 4.0f, millis()))
                station.received(d + 2, n - 2, (int8_t)d[0], (int8_t)d[1] / 4.0f, millis());
            break;
        case modem::kTxDone:
            if (n == 1) txDone(d[0] != 0, millis());
            break;
        case modem::kNoise:
            if (n == 2) station.noise((int8_t)d[0], (int8_t)d[1], millis());
            break;
        case modem::kInfo: {
            char text[modem::kMaxData + 1];
            memcpy(text, d, n);
            text[n] = 0;
            station.setModem(text);
            say("# modem: %s", text);
            // A modem that has just started waits for its radio settings
            // (configureModem sends them).
            size_t off = strlen(modem::kRadioOff);
            if (n >= off && !memcmp(text + n - off, modem::kRadioOff, off)) {
                modemConfigured = configSent = false;
                if (txOwner != Tx::None) txDone(false, millis());   // a restarted modem answers nothing sent before
            }
            break;
        }
        case modem::kConfigured: {
            modem::Radio r;
            configSent = false;
            modemConfigured = modem::decodeRadio(d, n, &r) && r.dbm == kModemRadio.dbm;
            if (modemConfigured) {
                // Said once, not at each turn of a search on two channels.
                const bool news = !modemKhz || !(modemMod == r.mod);
                modemMod = r.mod;
                modemKhz = r.khz;
                updater.modemConfigured(r.mod);
                if (news) say("# modem radio at %lu kHz, %d dBm, SF%u %lu kHz wide", (unsigned long)r.khz, r.dbm,
                              r.mod.sf, (unsigned long)(r.mod.bwHz / 1000));
            } else {
                say("# modem refused its radio settings");
            }
            break;
        }
        default:
            break;
        }
    }
}

// Its new firmware is about to start, or may still go back.
bool ownUpdate() { return selfFlash::restarting() || selfFlash::mayGoBack(); }

// The channel for the pair, and for what an update or pairing does now.
void tune(uint32_t now) {
    gate.follow(ownUpdate(), now);
    wantedKhz = pairs.khz(!(updater.modemWanted() == air::kModulation), updater.away(now), updater.moving(now), now);
}

// The modem on the modulation wanted (the links', or an update's) and the
// pair's channel, between packets. True when it runs them.
bool configureModem(uint32_t now) {
    if (txOwner == Tx::None) tune(now);
    const air::Modulation& want = updater.modemWanted() == air::kModulation ? crew.modulation() : updater.modemWanted();
    // Asked and not confirmed: it may be on either.
    if (!configSent && modemConfigured && modemMod == want && modemKhz == wantedKhz) {
        if (want == crew.modulation()) crew.tuned(now);
        return true;
    }
    if (txOwner == Tx::None && (!configSent || now - configAt >= kConfigAgainMs)) {
        uint8_t cfg[modem::kRadioBytes];
        sendModem(modem::kConfig, cfg, modem::encodeRadio(radioFor(want), cfg));
        configSent = true;
        configAt = now;
    }
    return false;
}

// The request's fields as one "a=1&b=2" text, whatever way they came.
String form() {
    String f;
    for (int i = 0; i < web.args(); ++i) {
        if (web.argName(i) == "plain") continue;
        if (f.length()) f += '&';
        f += web.argName(i) + "=" + web.arg(i);
    }
    if (web.hasArg("plain")) {
        if (f.length()) f += '&';
        f += web.arg("plain");
    }
    return f;
}

bool noEar = false;   // kNoEarKey's, loop()'s

// The Wi-Fi radio, for the pilots' goggles and to hear their radios (common/radio_turns.h).
void followGoggles() {
    struct {
        void turn(bool wanted) { goggleRadio::turn(wanted); }
        bool on() { return goggleRadio::state().on; }
    } radio;
    struct {
        void turn(bool wanted) { earRadio::turn(wanted); }
    } ear;
    bool any;
    {
        Shared shared;
        any = goggleLaps.settings().any();
    }
    followRadio(any, simWanted || simUsb::on(), !noEar, radio, ear);
}

void md5(const uint8_t* data, size_t n, uint8_t* out) {
    md5_context_t c;
    esp_rom_md5_init(&c);
    esp_rom_md5_update(&c, data, n);
    esp_rom_md5_final(out, &c);
}

// /api/goggles (common/goggles.h).
int gogglesApi(const char* method, const char* form, char* out, size_t cap, size_t* len) {
    bool save;
    int status = goggleLaps.api(method, form, station, millis(), md5, goggleRadio::state(), &save, out, cap, len);
    const goggles::Shows shows = goggleLaps.shows();
    if (save && (prefs.putBytes(kGogglesKey, &goggleLaps.settings(), sizeof(goggles::Settings)) != sizeof(goggles::Settings) ||
                 prefs.putBytes(kShowsKey, &shows, sizeof shows) != sizeof shows)) {
        return base::reply(500, "{\"ok\":false,\"error\":\"the base station could not keep it: gone after a restart\"}", out, cap, len);
    }
    return status;
}

// goggle_radio.cpp's task asks for each packet.
bool nextForGoggles(uint32_t round, goggles::Uid* to, uint8_t* data, size_t* n) {
    if (simWanted || simUsb::on()) return false;   // no laps, and the sticks come on this band
    Shared shared;
    return goggleLaps.next(millis(), round, to, data, n);
}
void toldOfGoggles(bool answered) {
    Shared shared;
    goggleLaps.told(answered);
}

// The largest piece of free memory now, and the bytes of each task's stack
// that have never been used. Only when asked for: FreeRTOS reads them all in
// one go, and the rest waits meanwhile.
void taskStacks(TextOut& j) {
    const UBaseType_t room = uxTaskGetNumberOfTasks() + 2;   // one may start meanwhile
    const std::unique_ptr<TaskStatus_t[]> tasks(new (std::nothrow) TaskStatus_t[room]);
    const UBaseType_t count = tasks ? uxTaskGetSystemState(tasks.get(), room, nullptr) : 0;
    j.add(",\"heap_largest\":%lu,\"stacks\":", (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL));
    if (!count) return j.add("null");
    j.add("{");
    for (UBaseType_t i = 0; i < count; ++i)
        j.add("%s\"%s\":%lu", i ? "," : "", tasks[i].pcTaskName, (unsigned long)tasks[i].usStackHighWaterMark);
    j.add("}");
}

// GET /api/station: the state.
int stationApi(const char* form, char* out, size_t cap, size_t* len) {
    char net[128], repairs[224], laprf[160], firmware[240];
    usbNet::describe(net, sizeof net);
    selfFlash::describe(turn.waits(), firmware, sizeof firmware);
    usbGuard::describe(repairs, sizeof repairs);
    laprfGate::describe(laprf, sizeof laprf);
    TextOut j{out, cap};
    j.add("{\"usb_net\":%s,\"usb_repairs\":%s,\"laprf\":%s,\"radio\":{\"khz\":%lu,\"modem_dbm\":%d,"
          "\"confirmed\":%s},\"firmware\":%s,\"package_room\":%lu,\"sim\":%s,\"start\":",
          net, repairs, laprf, (unsigned long)modemKhz, kModemRadio.dbm,
          modemConfigured ? "true" : "false", firmware,
          (unsigned long)(haveStore ? package.capacity() : 0), simWanted ? "true" : "false");
    j.wrote(lastStart::describe(millis(), j.at(), j.room()));
    char stacks[4];
    if (base::formText(form, "stacks", stacks, sizeof stacks)) taskStacks(j);
    j.add("}");
    *len = j.length();
    return j.full ? 500 : 200;
}

constexpr char kNotInSim[] = "the base station is a simulator's game controller now: turn that off first";

// The restart into a new number, once the answer is out.
constexpr uint32_t kNumberRestartMs = 250;
bool numberDue = false;
uint8_t numberNext = 1;
uint32_t numberDueAt = 0;
const char* numberRefused = nullptr;

// The restart that puts the simulator's controller into the USB device, or
// takes it out, once the answer is out.
constexpr uint32_t kSimRestartMs = 250;
bool simDue = false, simKeep = false, simInto = false;   // simInto: and into the mode
bool simRoom = false;   // sim_usb.cpp has the memory it needs, if the controller is there
uint32_t simDueAt = 0;
const char* simRefused = nullptr;

// Why it may not leave its normal work now, or null.
const char* simAgainst(bool restartOnly) {
    if (const char* why = gate.simAgainst(ownUpdate() || turn.waits(), millis())) return why;
    return restartOnly ? nullptr : sim::boardAgainst(station.modem());
}

// Of the pilot in simChoice. False: none any more.
bool simUid(goggles::Uid* uid) {
    const goggles::Settings& s = goggleLaps.settings();
    int at = s.find(simChoice.pilot);
    if (at >= 0) *uid = s.pilots[at].uid;
    return at >= 0;
}

// Ended by somebody, or it cannot go on: not again after a restart either.
void simEnds() {
    simWanted = false;   // radioTask ends it
    simUsb::forget();
}

const char* simChange(const sim::Request& r) {
    uint32_t pressedUs = (uint32_t)esp_timer_get_time();
    switch (r.what) {
    case sim::Request::Reset:
        if (!simUsb::on()) return "the simulator is not on";
        simUsb::resetNumbers();
        return nullptr;
    case sim::Request::Off:
        simEnds();
        return nullptr;
    case sim::Request::Controller:
        if (r.keep == simUsb::controller() && simRoom) return nullptr;   // else stored but not there: again
        if (const char* why = simAgainst(true)) return why;
        simEnds();
        break;
    case sim::Request::On:
        if (!simWanted)
            if (const char* why = simAgainst(false)) return why;
        simChoice = r.choice;
        if (simUsb::controller() && simRoom) {
            goggles::Uid uid;
            simPressedUs = pressedUs;
            simUsb::keep(simChoice);
            if (simUsb::on() && simUid(&uid)) simUsb::follow(simChoice, uid, pressedUs);
            simWanted = true;   // radioTask starts it
            return nullptr;
        }
        break;
    }
    simDue = true;
    simInto = r.what == sim::Request::On;
    simKeep = simInto || r.keep;
    simDueAt = millis() + kSimRestartMs;
    return nullptr;
}

// /api/sim (common/sim_mode.h).
int simApi(const char* method, const char* form, char* out, size_t cap, size_t* len) {
    if (strcmp(method, "POST")) {
        sim::View v;
        v.on = simWanted;
        v.controller = simUsb::controller();
        v.restarting = simDue;
        v.refused = simRefused;
        v.board = station.modem();
        v.choice = simChoice;
        const sim::Pad* pad = v.on ? &simUsb::look(&v) : nullptr;
        *len = sim::describe(v, pad, out, cap);
        return *len ? 200 : 500;
    }
    sim::Request r;
    const char* why = simDue || numberDue ? "the base station is restarting" : sim::readRequest(form, goggleLaps.settings(), &r);
    if (!why) why = simChange(r);
    if (why) return base::error(why, out, cap, len);
    simRefused = nullptr;
    return base::reply(200, simDue ? "{\"ok\":true,\"restarting\":true}" : "{\"ok\":true,\"restarting\":false}", out, cap, len);
}

// The restart once it is due, unless something has begun meanwhile.
void simStep(uint32_t now) {
    if (!simDue || (int32_t)(now - simDueAt) < 0) return;
    simDue = false;
    {
        Shared shared;
        simRefused = simAgainst(!simInto);
    }
    if (!simRefused && !simUsb::keepController(simKeep)) simRefused = "the base station could not store it";
    if (simRefused) {
        Serial.printf("# simulator's controller: %s\n", simRefused);
        return;
    }
    if (simInto) simUsb::restartInto(simChoice);
    esp_restart();
}

const char* numberAgainst() { return simWanted ? kNotInSim : simAgainst(true); }

// /api/address (common/dongle_number.h).
int numberApi(const char* method, const char* form, char* out, size_t cap, size_t* len) {
    if (strcmp(method, "POST")) {
        *len = nr::describe(ownNumber::get(), numberDue, numberRefused, out, cap);
        return *len ? 200 : 500;
    }
    const uint8_t n = nr::readNumber(form);
    const bool other = n != ownNumber::get();
    const char* why = simDue || numberDue ? "the base station is restarting" : !n ? "number must be 1 to 9" : other ? numberAgainst() : nullptr;
    if (why) return base::error(why, out, cap, len);
    numberRefused = nullptr;
    if (other) {
        numberDue = true;
        numberNext = n;
        numberDueAt = millis() + kNumberRestartMs;
    }
    *len = nr::accepted(n, other, out, cap);
    return *len ? 200 : 500;
}

// The restart once it is due, unless something has begun meanwhile.
void numberStep(uint32_t now) {
    if (!numberDue || (int32_t)(now - numberDueAt) < 0) return;
    numberDue = false;
    {
        Shared shared;
        numberRefused = numberAgainst();
    }
    if (!numberRefused && !ownNumber::keep(numberNext)) numberRefused = "the base station could not store it";
    if (!numberRefused) esp_restart();
    Serial.printf("# new number: %s\n", numberRefused);
}

// Both APIs, from the USB network or the serial port.
int api(const char* method, const char* path, const char* form, size_t* len) {
    Shared shared;
    if (!strcmp(path, "/api/station") && !strcmp(method, "GET")) return stationApi(form, answer, sizeof answer, len);
    if (!strcmp(path, "/api/course") || !strcmp(path, "/api/splits")) return courseBoard.api(method, path, form, answer, sizeof answer, len);
    if (!strcmp(path, "/api/goggles") && gate.otherTimer(form, answer, sizeof answer, len)) return 400;
    if (!strcmp(path, "/api/goggles")) return gogglesApi(method, form, answer, sizeof answer, len);
    if (!strcmp(path, "/api/address")) return numberApi(method, form, answer, sizeof answer, len);
    if (!strcmp(path, "/api/sim")) return simApi(method, form, answer, sizeof answer, len);
    return gate.api(method, path, form, ownUpdate(), simWanted, millis(), answer, sizeof answer, len);
}

// Whether a POST comes from this base station's own page, or no browser.
bool ownPage() { return web.method() != HTTP_POST || origin::allowed(web.header("Origin").c_str(), web.hostHeader().c_str()); }

// At every esp_restart(): for the simulator, an update or a stuck cable. Who
// asks for one may have the lock; then the list is as it was last saved.
void saveKept() {
    if (xSemaphoreTake(sharedLock, pdMS_TO_TICKS(500)) != pdTRUE) return;
    keptItems.beforeRestart();
    xSemaphoreGive(sharedLock);
}

// X-Kept and X-Splits: a page that has read another one reads /api/kept or
// /api/splits again.
void sendTag() {
    char tag[kept::kTagLen], splits[course::kTag];
    bool works, onCourse;
    {
        Shared shared;
        if ((works = keptItems.works())) keptItems.tag(tag);
        onCourse = courseBoard.tag(splits);
    }
    if (works) web.sendHeader("X-Kept", tag);
    if (onCourse) web.sendHeader("X-Splits", splits);
}

void serveApi() {
    size_t len;
    if (!ownPage()) return web.send(403, "application/json", origin::kRefused);
    const char* method = web.method() == HTTP_POST ? "POST" : "GET";
    int status = api(method, web.uri().c_str(), form().c_str(), &len);
    sendTag();
    web.sendHeader("Cache-Control", "no-store");
    web.send_P(status, "application/json", answer, len);   // from where it is: only loop() answers, one at a time
}

// Another number when a page should be told at once. Under Shared.
uint32_t newsNow(uint32_t now) { return ((station.news(now) * 31 + crew.news(now)) * 31 + keptItems.rev()) * 31 + courseBoard.news(); }

// The state, for a page that asks with wait= (common/held_answers.h). atOnce:
// it need not rest before it asks again.
void sendState(uint32_t since, bool atOnce) {
    char form[24];
    snprintf(form, sizeof form, "since=%lu", (unsigned long)since);
    size_t len;
    int status;
    uint32_t news;
    {
        Shared shared;
        const uint32_t now = millis();
        status = gate.api("GET", "/api/state", form, ownUpdate(), simWanted, now, answer, sizeof answer, &len);
        news = newsNow(now);
    }
    sendTag();
    web.sendHeader("X-News", String(news));
    if (atOnce && status == 200) web.sendHeader("X-Ask", "0");
    web.sendHeader("Cache-Control", "no-store");
    web.send_P(status, "application/json", answer, len);
}

void serveState() {
    if (!web.hasArg("wait") || web.hasArg("timer") || !ownPage()) return serveApi();   // an older page, one of the other timers, or a refusal
    const uint32_t now = millis(), since = strtoul(web.arg("since").c_str(), nullptr, 10);
    bool quiet, knows;
    uint32_t news;
    {
        Shared shared;
        news = newsNow(now);
        quiet = simWanted || updater.active();   // the page has nothing to wait for then
        knows = station.passCount() <= since && strtoul(web.arg("news").c_str(), nullptr, 10) == news;
    }
    if (quiet || !knows) return sendState(since, !quiet);
    if (!held.hold(web.client(), since, news, strtoul(web.arg("wait").c_str(), nullptr, 10), now)) sendState(since, false);
}

// The answers that waited, once there is news or they have waited enough.
void answerHeld() {
    if (!held.count() || !web.between()) return;
    const uint32_t now = millis();
    uint32_t news;
    {
        Shared shared;
        news = newsNow(now);
    }
    for (decltype(held)::Held h; held.next(news, now, &h);) web.answer(h.client, [&h] { sendState(h.since, true); });
}

// /api/kept (common/kept.h).
void serveKept() {
    if (!ownPage()) return web.send(403, "application/json", origin::kRefused);
    web.sendHeader("Cache-Control", "no-store");
    if (web.method() == HTTP_POST) {
        char line[kept::kHeadLen];
        const String body = web.arg("plain"), store = web.arg("store"), read = web.arg("read");
        int status;
        {
            Shared shared;
            status = keptItems.change(store.c_str(), body.c_str(), body.length(), millis(), line, read.c_str());
        }
        sendTag();
        return web.send(status, "application/json", line);
    }
    static_assert(kept::kTextLen <= sizeof answer);
    bool works;
    size_t len;
    {
        Shared shared;
        works = keptItems.works();
        len = keptItems.text(answer);
    }
    if (!len) return web.send(503, "application/json", works ? "{\"ok\":false,\"error\":\"the list could not be read\"}" : "{\"ok\":false,\"error\":\"no storage\"}");
    sendTag();
    web.send_P(200, "text/plain; charset=utf-8", answer, len);
}

void servePage() {
    if (web.header("If-None-Match") == kPageEtag) {
        web.send(304);
        return;
    }
    web.sendHeader("Content-Encoding", "gzip");
    web.sendHeader("ETag", kPageEtag);
    web.send_P(200, "text/html", (const char*)kPage, kPageSize);
}

// /api/ear: what pilots' radios said of their channel (ear_radio.h). POST on=0 or on=1, kept over a restart.
void serveEar() {
    if (!ownPage()) return web.send(403, "application/json", origin::kRefused);
    if (web.method() == HTTP_POST) {
        const String on = web.arg("on");
        if (on != "0" && on != "1") return web.send(400, "application/json", "{\"error\":\"on must be 0 or 1\"}");
        if (!prefs.putBool(kNoEarKey, on == "0")) return web.send(500, "application/json", "{\"error\":\"the base station could not keep it\"}");
        noEar = on == "0";
        followGoggles();
    }
    const size_t n = earRadio::json(answer, sizeof answer);
    if (!n) return web.send(500, "application/json", "{\"error\":\"the answer did not fit\"}");
    web.sendHeader("Cache-Control", "no-store");
    web.send_P(200, "application/json", answer, n);
}

// What the page loads when it needs it (firmware/tools/page_files.py). Its path changes with what is in it, so the
// browser keeps it and does not ask again.
void servePageFile(const PageFile& f) {
    web.sendHeader("Cache-Control", "max-age=31536000, immutable");
    if (f.gzipped)
        web.sendHeader("Content-Encoding", "gzip");
    web.send_P(200, f.type, (const char*)f.data, f.size);
}

// The page's own section for it (web/index.html, #update).
void serveUpdatePage() {
    web.sendHeader("Location", "/#update");
    web.send(302, "text/plain", "");
}


// The web server calls an upload's function for any other body too, and then
// it has no upload to give.
bool isUpload() { return web.header("Content-Type").startsWith("multipart/"); }

// POST /api/ota/package, a multipart upload: the package into flash, then
// loaded (signatures checked). Not while an update runs.
void uploadPackage() {
    if (!isUpload()) return;
    HTTPUpload& u = web.upload();
    const char* why = nullptr;
    switch (u.status) {
    case UPLOAD_FILE_START: {
        uploadError = ownPage() ? nullptr : "sent by a page of another site";
        if (!uploadError && simWanted) uploadError = kNotInSim;   // each flash erase would hold the sticks up
        if (uploadError) break;
        Shared shared;
        if (updater.active()) {
            uploadError = "an update is running";
            break;
        }
        updater.unload();   // from here on only this task uses the package
        if (!haveStore || !package.writeBegin()) uploadError = "the base station has no room for packages";
        Serial.printf("# update package: receiving %s\n", u.filename.c_str());
        break;
    }
    case UPLOAD_FILE_WRITE:
        if (!uploadError && !package.write(u.buf, u.currentSize, &why)) uploadError = why;
        break;
    case UPLOAD_FILE_END: {
        Shared shared;
        if (!uploadError && !package.writeFinish(&why)) uploadError = why;
        if (!uploadError && !updater.load(&package, &why)) uploadError = why;
        Serial.printf("# update package: %lu bytes, %s\n", (unsigned long)u.totalSize, uploadError ? uploadError : "good");
        break;
    }
    case UPLOAD_FILE_ABORTED: {
        Shared shared;
        uploadError = "upload interrupted";
        if (ownPage() && !updater.active()) package.writeFinish(&why);
        break;
    }
    }
}

void uploadDone() {
    web.sendHeader("Cache-Control", "no-store");
    if (uploadError) {
        char text[160];
        snprintf(text, sizeof text, "{\"ok\":false,\"error\":\"%s\"}", uploadError);
        web.send(400, "application/json", text);
    } else {
        web.send(200, "application/json", "{\"ok\":true}");
    }
    uploadError = kNoFile;
}

// POST /api/station/firmware, a multipart upload: the base station's own
// firmware into its other app slot; it restarts into it once the answer is
// out, or, next to the timer's update, once the timer has kept its own
// (self_turn.h). Not while a race runs or the timer's pieces are sent: each
// flash erase holds both tasks up, and the restart drops LapRF clients.
const char* selfRefused = kNoFile;
// Of any timer: the restart loses what each of them tells meanwhile. Under Shared.
const char* anyRace() {
    const char* race = station.raceHold(millis());   // now may be from before the last answer
    return race ? race : crew.raceHold(millis());
}
uint32_t selfFrom = 0;
const char* selfAgainst(bool begins = false) {
    if (simWanted) return kNotInSim;
    Shared shared;
    const char* race = anyRace();
    return begins ? turn.begin(updater.step(), race) : turn.against(updater.step(), race);
}
// What is written and may start now does; one that may not is dropped.
void selfStep(uint32_t now) {
    selfUpdate::Turn::Go go;
    const char* why = nullptr;
    {
        Shared shared;
        go = turn.step(updater.step(), anyRace(), &why);
        if (go == selfUpdate::Turn::Go::Drop) updater.note(now, "base station: its new image dropped, it stays as it is");
        if (go == selfUpdate::Turn::Go::Start) updater.note(now, "base station: restarts into its new image");
    }
    if (go == selfUpdate::Turn::Go::Start) selfFlash::start(now);
    if (go == selfUpdate::Turn::Go::Drop) selfFlash::drop(why);
}
void uploadFirmware() {
    if (!isUpload()) return;
    HTTPUpload& u = web.upload();
    switch (u.status) {
    case UPLOAD_FILE_START:
        selfRefused = !ownPage() ? "sent by a page of another site"
                      : selfFlash::restarting() ? "it restarts into its new firmware" : selfAgainst(true);
        selfFrom = millis();
        if (!selfRefused) selfFlash::uploadStart();
        break;
    case UPLOAD_FILE_WRITE:
        if (!selfRefused && (selfRefused = selfAgainst())) selfFlash::uploadAborted(selfRefused);
        if (!selfRefused) selfFlash::uploadWrite(u.buf, u.currentSize);
        statusLed::tick(millis(), !selfRefused);   // the upload holds the loop
        break;
    case UPLOAD_FILE_END: {
        if (selfRefused || !selfFlash::uploadEnd()) break;
        turn.written();
        uint32_t now = millis();
        char line[64];
        snprintf(line, sizeof line, "base station: its new image written in %.1f s", (now - selfFrom) / 1000.0f);
        {
            Shared shared;
            updater.note(now, line);
        }
        selfStep(now);   // a race may have started, or the timer's update ended, during the upload
        break;
    }
    case UPLOAD_FILE_ABORTED:
        if (!selfRefused) selfFlash::uploadAborted("upload interrupted");
        break;
    }
}

void firmwareDone() {
    web.sendHeader("Cache-Control", "no-store");
    const char* why = selfRefused ? selfRefused : selfFlash::uploadError();
    if (why) {
        char text[160];
        snprintf(text, sizeof text, "{\"ok\":false,\"error\":\"%s\"}", why);
        web.send(400, "application/json", text);
    } else {
        web.send(200, "application/json", turn.waits() ? "{\"ok\":true,\"waits\":true}" : "{\"ok\":true,\"waits\":false}");
    }
    selfRefused = kNoFile;
}

void usbRequest(char* line) {
    const base::UsbRequest r(line);
    if (!r.good()) return;
    size_t len;
    int status = api(r.method, r.path, r.form, &len);
    Serial.printf("@%d ", status);
    Serial.write((const uint8_t*)answer, len);
    Serial.write('\n');
}

void fromUsb() {
    while (Serial.available()) {
        const base::UsbLines::Got got = usbLines.add((char)Serial.read());
        if (got == base::UsbLines::Got::More) continue;
        if (got == base::UsbLines::Got::TooLong) {
            Serial.printf("@413 {\"ok\":false,\"error\":\"the request is too long: nothing was done\"}\n");
            continue;
        }
        char* const line = usbLines.line();
        if (!strcmp(line, "passthrough")) {
            Serial.printf("# passthrough to the modem until reset\n");
            Serial.flush();
            simEnds();
            passthroughDue = true;
            return;
        }
        if (line[0]) usbRequest(line);
    }
}

// The update's log, also one that failed. Without memory for it, it is stored
// as soon as there is; until then /api/ota still has it.
void keepLog(uint32_t now) {
    if (updater.logSerial() == logSaved || (logTriedAt && now - logTriedAt < kLogAgainMs)) return;
    LogText text = logText();
    if (!text) {
        if (!logTriedAt) say("# no memory to keep the update log: trying again");
        logTriedAt = now | 1;
        return;
    }
    logTriedAt = 0;
    logSaved = updater.logSerial();
    updater.logText(text.get(), base::Updater::kLogText);
    if (!prefs.putString(kLogKey, text.get())) say("# could not keep the update log");
}

// One round of the modem's and the link's work.
void radioStep() {
    fromModem();
    uint32_t now = millis();   // after what came in: it may have queued commands
    updater.tick(now);
    keepLog(now);
    if (txOwner != Tx::None && now - txAt >= kTxDoneMs) {
        say("# modem did not answer a packet");
        txDone(false, now);
    }
    if (modemConfigured && !updater.active() && !station.linkUp(now) && !crew.anyUp(now) && now - configAt >= kDeafMs)
        modemConfigured = false;
    // Its radio is off until configured; one packet at a time, the update's
    // first, and no more of them when the simulator is about to have the board.
    if (configureModem(now) && txOwner == Tx::None && !simWanted) {
        uint8_t pkt[sx::kMaxPayload];
        size_t n = updater.poll(now, pkt, sizeof pkt);
        Tx owner = Tx::Update;
        if (!n) n = pairs.poll(now, pkt, sizeof pkt), owner = Tx::Pairs;
        if (!n && !pairs.active() && !pairs.closed()) n = station.poll(now, pkt, sizeof pkt), owner = Tx::Link;
        if (!n) n = crew.poll(now, pkt, sizeof pkt), owner = Tx::Link;
        if (n) {
            sendModem(modem::kTx, pkt, n);
            if (owner != Tx::Update) goggleRadio::polling(air::airtimeUs(modemMod, n) / 1000);
            txOwner = owner;
            txAt = now;
        }
    }
    if (!modemConfigured && now - helloAt >= (simWanted ? kConfigAgainMs / 10 : kHelloEveryMs)) {   // its kInfo names it (updates need version 6)
        helloAt = now;
        sendModem(modem::kHello, nullptr, 0);
    }
    bool up = station.linkUp(now);
    if (up != wasUp) {
        wasUp = up;
        say("# timer %s (boot %u)", up ? "connected" : "lost", station.boot());
    }
    laprfGate::loop(now, pairs.forgetting());
    goggleLaps.follow(station, now);
    earRadio::follow(goggleLaps.settings(), station, now);
    courseBoard.follow(station, pairs.inUse(), goggleLaps.settings().minLapMs, goggleLaps.settings().maxLapMs, now);
    for (unsigned i = 0; i < base::Crew::kOthers; ++i)
        if (const base::Link* other = crew.link(i)) courseBoard.followOther(*other, crew.id(i), now);
    static uint32_t copyMs = 0;
    if (now - copyMs >= kCopyEveryMs) {
        copyMs = now;
        // An erase stops both cores: not while anything is on the air or about to be.
        const bool mayErase = txOwner == Tx::None && !station.busy(now) && !updater.active() && !pairs.active();
        lapCopy.tick(now, mayErase);
        modeCopy.tick(now, mayErase);
        for (base::LapCopy* copy : {&lapCopy, &modeCopy}) {
            const base::LapCopy::Full full = copy->full();
            const char* what = copy == &lapCopy ? "saved laps" : "power modes";
            if (full.gone && full.timer) say("# %s: those of %08lX, which is not paired, made room for another timer's", what, (unsigned long)full.timer);
            else if (full.gone) say("# %s: area %u, which no paired timer has, made room for another timer's", what, full.gone);
            else if (full.area) say("# %s: no room for one more timer's: all here are of timers that are paired, or may be", what);
        }
        keptItems.tick(now, mayErase && !simWanted && !station.raceHold(now) && !crew.raceHold(now));   // nor while a round or the sticks would feel it
    }
    char text[80];
    if (station.wall().news(text, sizeof text)) say("# time: %s", text);
}

// The board to the simulator once its last packet is out, whoever sent it, and
// it has said what it is, and back to the pair's channel. True while it is there: for the link the timer is
// then out of reach.
bool simHasBoard(uint32_t now) {
    if (simUsb::on()) {
        if (!simWanted) {
            tune(now);
            simUsb::stop(radioFor(updater.modemWanted()));
        } else if (now - simAt >= sim::kSteadyMs) {
            simUsb::steady();
        }
        simWas = true;
        laprfGate::loop(now);
        return true;
    }
    if (simWas) {   // its settings are sent
        simWas = false;
        parser = modem::Parser();
        modemConfigured = false;
        configSent = true;
        configAt = now;
    }
    // A board that does not answer may still come: after a restart nobody
    // asked for, that must not end the mode.
    if (!simWanted || txOwner != Tx::None || !station.modem()[0]) return false;
    goggles::Uid uid;
    const char* why = sim::canFollow(station.modem()) ? nullptr : "the receiver board cannot follow a handset";
    if (!simUid(&uid)) why = "this pilot has no UID any more";
    if (why) {
        simRefused = why;
        simEnds();
        return false;
    }
    modemConfigured = false;
    station.radioLeaves();
    crew.radioLeaves(now);
    simUsb::start(simChoice, uid, simPressedUs);
    simAt = now;
    return true;
}

// Above loop(), on its core: it runs when it has work, whatever loop() does.
constexpr int kRadioPriority = 2;
constexpr uint32_t kRadioStack = 8192;
void radioTask(void*) {
    for (;;) {
        usbGuard::poll(millis());
        if (!passthrough) {   // then loop() has the modem's UART
            Shared shared;
            if (!passthrough && !simHasBoard(millis())) radioStep();
        }
        delay(1);
    }
}

}  // namespace

void setup() {
    bootloader_random_enable();   // before the goggles' radio, which must not run meanwhile
    rng::gather(esp_fill_random, esp_rom_delay_us);
    bootloader_random_disable();
    sharedLock = xSemaphoreCreateMutex();
    said = xQueueCreate(8, sizeof(Line));
    station.setRun(esp_random());
    Serial.onEvent(onUsb);
    Serial.setRxBufferSize(32768);   // esptool sends 6 KB blocks in passthrough
    Serial.begin();
    Serial1.setRxBufferSize(8192);
    Serial1.begin(modem::kBaud, SERIAL_8N1, kModemRx, kModemTx);

    prefs.begin("gate");
    if (prefs.isKey(kLogKey)) {
        LogText text = logText();
        if (text && prefs.getString(kLogKey, text.get(), base::Updater::kLogText)) updater.restoreLog(text.get());
        else Serial.printf("# the last update's log could not be read\n");
    }
    goggles::Settings kept;
    size_t keptSize = prefs.isKey(kGogglesKey) ? prefs.getBytes(kGogglesKey, &kept, sizeof kept) : 0;
    if (prefs.isKey(kGogglesKey) && !goggleLaps.restore(&kept, keptSize)) Serial.printf("# the goggles' settings could not be read\n");
    goggles::Shows shows;
    if (prefs.isKey(kShowsKey)) goggleLaps.restoreShows(&shows, prefs.getBytes(kShowsKey, &shows, sizeof shows));
    noEar = prefs.getBool(kNoEarKey, false);
    pairs.begin(millis());
    lastStart::begin();
    goggleRadio::begin(nextForGoggles, toldOfGoggles);
    Network.begin();   // the network stack, for the web server, and the events the goggles' radio needs
    haveStore = package.begin();
    const char* why = nullptr;
    if (!haveStore) Serial.printf("# no partition for update packages\n");
    else if (package.size() && !updater.load(&package, &why)) Serial.printf("# update package kept: %s\n", why);
    selfFlash::begin();
    statusLed::begin();
    if (!usbNet::begin()) Serial.printf("# USB network failed\n");
    if (!localName::begin()) Serial.printf("# no %s.local\n", ownNumber::names().host);
    laprfGate::begin(station);
    const bool voice = voiceStore::begin();
    if (laps::Flash* part = voice ? lapPart::area() : nullptr; part && lapCopy.begin(*part, esp_random(), &pairs)) station.keepLaps(lapCopy);
    else Serial.printf("# saved laps: no copy here\n");
    if (laps::Flash* part = lapPart::modesArea(); part && modeCopy.begin(*part, esp_random(), &pairs)) station.keepModes(modeCopy);
    else Serial.printf("# power modes: no copy here\n");
    if (esp_register_shutdown_handler(saveKept) != ESP_OK) Serial.printf("# pilots and settings: not saved before a restart\n");
    if (!keptItems.begin(voice ? lapPart::keptArea() : nullptr, esp_random(), esp_random())) Serial.printf("# pilots and settings: no storage\n");
    const char* headers[] = {"If-None-Match", "Content-Type", "Content-Length", "Origin"};
    web.collectHeaders(headers, 4);
    web.on("/", HTTP_GET, servePage);
    for (const PageFile& f : kPageFiles)
        web.on(f.path, HTTP_GET, [&f] { servePageFile(f); });
    web.on("/update", HTTP_GET, serveUpdatePage);
    web.on("/api/ota/package", HTTP_POST, uploadDone, uploadPackage);
    web.on("/api/station/firmware", HTTP_POST, firmwareDone, uploadFirmware);
    web.on("/api/ota", serveApi);
    web.on("/api/state", HTTP_GET, serveState);
    web.on("/api/cmd", HTTP_POST, serveApi);
    web.on("/api/time", serveApi);
    web.on("/api/laps", serveApi);
    web.on("/api/modes", serveApi);
    web.on("/api/station", serveApi);
    web.on("/api/goggles", serveApi);
    web.on("/api/ear", serveEar);
    web.on("/api/kept", serveKept);
    web.on("/api/course", serveApi);
    web.on("/api/timers", serveApi);
    web.on("/api/splits", serveApi);
    web.on("/api/pair", serveApi);
    web.on("/api/sim", serveApi);
    web.on("/api/address", serveApi);
    voiceStore::registerHandlers(web);
    web.onNotFound(serveApi);   // the API's own 404
    web.begin(80);
    simRoom = simUsb::begin();
    if (!simRoom) {
        simRefused = "not enough memory for the simulator";
        simUsb::forget();
    } else if (simUsb::controller()) {
        switch (simUsb::howStarted(&simChoice)) {
        case sim::Start::Normal: break;
        case sim::Start::Planned:
        case sim::Start::Back:
            simRefused = simAgainst(true);   // a timer that was being added is asked again at a start
            simWanted = !simRefused;
            if (simRefused) simUsb::forget();
            break;
        case sim::Start::GivenUp:
            simRefused = "the base station restarted by itself again and again while it was on";
            break;
        }
    }
    if (simRefused) Serial.printf("# simulator: %s\n", simRefused);
    if (xTaskCreatePinnedToCore(radioTask, "radio", kRadioStack, nullptr, kRadioPriority, nullptr, xPortGetCoreID()) != pdPASS) {
        Serial.printf("# no memory for the radio task: restarting\n");
        Serial.flush();
        esp_restart();
    }
    followGoggles();
    // The course last: it may only have what all of the above leaves (kLeaveFree).
    static_assert(kept::kValueLen < sizeof answer);
    const char* notUsed;
    {
        Shared shared;
        const int n = keptItems.get(kCourseKey, answer, &notUsed);
        if (n >= 0 && !courseBoard.restore(answer, n)) notUsed = courseBoard.noRoom() ? "no memory" : "it could not be read";
    }
    if (notUsed) Serial.printf("# the course is not in use: %s\n", notUsed);
}

void loop() {
    if (passthrough) {
        bridge();
        web.handleClient();
        return;
    }
    if (passthroughDue && !simUsb::on()) {
        Shared shared;
        passthrough = true;
        return;
    }
    uint32_t now = millis();
    bool updating, modemReady;
    {
        Shared shared;
        updating = updater.active();
        modemReady = modemConfigured;
    }
    for (Line l; xQueueReceive(said, &l, 0);) Serial.printf("%s\n", l.text);
    static size_t strays = 0;
    for (; const char* name = unusedParts::called(strays); strays++) Serial.printf("# called, but left out of the image: %s\n", name);
    selfStep(now);
    simStep(now);
    numberStep(now);
    selfFlash::loop(now, modemReady);
    statusLed::tick(now, updating || selfFlash::restarting());
    fromUsb();
    followGoggles();
    static uint32_t secondAt = 0;
    if (now - secondAt >= 1000) {
        secondAt = now;
        closedPorts::release();
        lastStart::watchMemory(now);
    }
    web.handleClient();
    answerHeld();
    delay(1);
}
