// The base station on an ESP32-S3: polls the timer over the LoRa modem
// (UART1, RX GPIO4, TX GPIO5), and serves the web page and its API
// (common/base_link.h) on its own Wi-Fi network, on a USB network adapter
// (usb_net.h) and over the USB serial port, and answers LapRF clients on
// TCP 5403 (laprf_gate.h). When the Wi-Fi is on:
// common/wifi_policy.h. GET /api/station shows it and the USB state;
// POST /api/station wifi=auto|on|off changes it (kept across restarts).
//
// USB: one request per line, "GET /api/state?since=N" or
// "POST /api/cmd cmd=start&delay=3000"; the answer is one line,
// "@<HTTP status> <JSON>". Log lines start with "#". host/gate_bridge.py
// serves the page on a computer from this.
//
// The line "passthrough" turns the USB port into a plain bridge to the
// modem's UART until the next reset, at whatever baud rate the computer
// sets: esptool then flashes the modem board through it (../README.md).
#include <Arduino.h>
#include <Preferences.h>
#include <WebServer.h>
#include <WiFi.h>

#include "USB.h"
#include "esp_mac.h"

#include "base_link.h"
#include "modem_frame.h"
#include "page.h"
#include "laprf_gate.h"
#include "usb_guard.h"
#include "usb_net.h"
#include "wifi_policy.h"

namespace {

constexpr int kModemRx = 4, kModemTx = 5;
// Not a secret: it keeps passers-by from joining by accident. Anyone on
// this network can start races and change the timer's seats.
constexpr char kWifiPassword[] = "c5laptimer";
constexpr uint32_t kHelloEveryMs = 5000;
// The modem's radio: the timer's frequency (sx1281.h), and the SX1280's own
// output into the receiver's amplifier (modem_frame.h for the steps):
// -8 dBm, about +12 dBm out and 25 mW radiated, like the timer (lora_air.h).
constexpr modem::Radio kModemRadio = {sx::kFrequencyHz / 1000,
                                      air::kMaxEirpDbm - air::kAntennaDbi - modem::kAmpGainDb, air::kModulation};
static_assert(sx::kMaxPayload + 2 <= modem::kMaxData, "the longest packet fits a kRx frame");
static_assert(kModemRadio.dbm >= modem::kMinTxDbm && kModemRadio.dbm <= modem::kMaxTxDbm, "a step the modem takes");
constexpr size_t kAnswer = 8192;

base::Link station;
modem::Parser parser;
WebServer web(80);
char answer[kAnswer];
char usbLine[256];
size_t usbLen = 0;
bool modemConfigured = false;   // it answered kModemRadio
uint32_t helloAt = 0;
bool wasUp = false;
bool passthrough = false;
Preferences prefs;
base::WifiMode wifiMode = base::WifiMode::Auto;
bool wifiOn = false;
char ssid[24];
uint32_t computerSeenMs = 0;   // last time a computer had the USB port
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

void fromModem() {
    while (Serial1.available()) {
        if (!parser.feed((uint8_t)Serial1.read(), millis())) continue;
        const uint8_t* d = parser.data();
        size_t n = parser.size();
        switch (parser.type()) {
        case modem::kRx:
            if (n > 2) station.received(d + 2, n - 2, (int8_t)d[0], (int8_t)d[1] / 4.0f, millis());
            break;
        case modem::kTxDone:
            if (n == 1) station.sendDone(d[0] != 0, millis());
            break;
        case modem::kNoise:
            if (n == 2) station.noise((int8_t)d[0], (int8_t)d[1], millis());
            break;
        case modem::kInfo: {
            char text[modem::kMaxData + 1];
            memcpy(text, d, n);
            text[n] = 0;
            station.setModem(text);
            Serial.printf("# modem: %s\n", text);
            // A modem that has just started waits for its radio settings; one
            // that has not confirmed them (a frame lost) gets them again.
            size_t off = strlen(modem::kRadioOff);
            if (!modemConfigured || (n >= off && !memcmp(text + n - off, modem::kRadioOff, off))) {
                modemConfigured = false;
                uint8_t cfg[modem::kRadioBytes];
                sendModem(modem::kConfig, cfg, modem::encodeRadio(kModemRadio, cfg));
            }
            break;
        }
        case modem::kConfigured: {
            modem::Radio r;
            modemConfigured = modem::decodeRadio(d, n, &r) && r.khz == kModemRadio.khz && r.dbm == kModemRadio.dbm &&
                              r.mod == kModemRadio.mod;
            if (modemConfigured) Serial.printf("# modem radio at %lu kHz, %d dBm\n", (unsigned long)r.khz, r.dbm);
            else Serial.printf("# modem refused its radio settings\n");
            break;
        }
        default:
            break;
        }
    }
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

// The Wi-Fi network up or down as the mode and the USB port say.
void applyWifi(uint32_t now) {
    if ((bool)USB) computerSeenMs = now;
    bool want = base::wifiWanted(wifiMode, (bool)USB ? 0 : now - computerSeenMs);
    if (want == wifiOn) return;
    wifiOn = want;
    if (want) {
        WiFi.mode(WIFI_AP);
        WiFi.softAP(ssid, kWifiPassword);
        Serial.printf("# Wi-Fi %s on at %s\n", ssid, WiFi.softAPIP().toString().c_str());
    } else {
        WiFi.softAPdisconnect(true);
        WiFi.mode(WIFI_OFF);
        Serial.printf("# Wi-Fi off\n");
    }
}

// /api/station: GET the state, POST wifi=auto|on|off.
int stationApi(const char* method, const char* form, char* out, size_t cap, size_t* len) {
    if (!strcmp(method, "POST")) {
        char mode[8];
        base::WifiMode m;
        if (!base::formText(form, "wifi", mode, sizeof mode) || !base::parseWifiMode(mode, &m)) {
            *len = snprintf(out, cap, "{\"ok\":false,\"error\":\"wifi must be auto, on or off\"}");
            return 400;
        }
        wifiMode = m;
        prefs.putUChar("wifi", (uint8_t)m);
    }
    char net[128], repairs[96], laprf[160];
    usbNet::describe(net, sizeof net);
    usbGuard::describe(repairs, sizeof repairs);
    laprfGate::describe(laprf, sizeof laprf);
    int n = snprintf(out, cap,
                     "{\"wifi\":{\"mode\":\"%s\",\"on\":%s,\"ssid\":\"%s\",\"ip\":\"%s\",\"clients\":%d},"
                     "\"usb\":%s,\"usb_net\":%s,\"usb_repairs\":%s,\"laprf\":%s,\"radio\":{\"khz\":%lu,\"modem_dbm\":%d,"
                     "\"confirmed\":%s}}",
                     base::wifiModeName(wifiMode), wifiOn ? "true" : "false", ssid,
                     wifiOn ? WiFi.softAPIP().toString().c_str() : "", wifiOn ? WiFi.softAPgetStationNum() : 0,
                     (bool)USB ? "true" : "false", net, repairs, laprf, (unsigned long)kModemRadio.khz, kModemRadio.dbm,
                     modemConfigured ? "true" : "false");
    *len = n < 0 ? 0 : ((size_t)n < cap ? (size_t)n : cap - 1);
    return 200;
}

// Both APIs, from Wi-Fi or USB.
int api(const char* method, const char* path, const char* form, size_t* len) {
    if (!strcmp(path, "/api/station")) return stationApi(method, form, answer, sizeof answer, len);
    return station.api(method, path, form, millis(), answer, sizeof answer, len);
}

void serveApi() {
    size_t len;
    const char* method = web.method() == HTTP_POST ? "POST" : "GET";
    int status = api(method, web.uri().c_str(), form().c_str(), &len);
    web.sendHeader("Cache-Control", "no-store");
    web.send(status, "application/json", String(answer).substring(0, len));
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

void usbRequest(char* line) {
    // "<METHOD> <path>[?query][ <body>]"
    char* method = line;
    char* path = strchr(line, ' ');
    if (!path) return;
    *path++ = 0;
    char* body = strchr(path, ' ');
    if (body) *body++ = 0;
    char* query = strchr(path, '?');
    if (query) *query++ = 0;
    size_t len;
    int status = api(method, path, body ? body : (query ? query : ""), &len);
    Serial.printf("@%d ", status);
    Serial.write((const uint8_t*)answer, len);
    Serial.write('\n');
}

void fromUsb() {
    while (Serial.available()) {
        char c = (char)Serial.read();
        if (c == '\r') continue;
        if (c != '\n') {
            if (usbLen + 1 < sizeof usbLine) usbLine[usbLen++] = c;
            continue;
        }
        usbLine[usbLen] = 0;
        usbLen = 0;
        if (!strcmp(usbLine, "passthrough")) {
            Serial.printf("# passthrough to the modem until reset\n");
            Serial.flush();
            passthrough = true;
            return;
        }
        if (usbLine[0]) usbRequest(usbLine);
    }
}

}  // namespace

void setup() {
    station.setRun(esp_random());
    Serial.onEvent(onUsb);
    Serial.setRxBufferSize(32768);   // esptool sends 6 KB blocks in passthrough
    Serial.begin();
    Serial1.setRxBufferSize(8192);
    Serial1.begin(modem::kBaud, SERIAL_8N1, kModemRx, kModemTx);

    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    snprintf(ssid, sizeof ssid, "C5-Gate-%02X%02X", mac[4], mac[5]);
    prefs.begin("gate");
    uint8_t stored = prefs.getUChar("wifi", (uint8_t)base::WifiMode::Auto);
    wifiMode = stored <= (uint8_t)base::WifiMode::Off ? (base::WifiMode)stored : base::WifiMode::Auto;
    // The network stack, which the web server needs whether or not the Wi-Fi
    // is on (WiFi.mode() starts it only when it turns the Wi-Fi on).
    Network.begin();
    if (!usbNet::begin()) Serial.printf("# USB network failed\n");
    laprfGate::begin(station);
    const char* headers[] = {"If-None-Match"};
    web.collectHeaders(headers, 1);
    web.on("/", HTTP_GET, servePage);
    web.on("/api/state", HTTP_GET, serveApi);
    web.on("/api/cmd", HTTP_POST, serveApi);
    web.on("/api/station", serveApi);
    web.onNotFound(serveApi);   // the API's own 404
    web.begin();
    Serial.printf("# base station %s, Wi-Fi %s\n", ssid, base::wifiModeName(wifiMode));
}

void loop() {
    usbGuard::poll(millis());
    if (passthrough) {
        bridge();
        web.handleClient();
        return;
    }
    fromModem();
    uint32_t now = millis();   // after what came in: it may have queued commands
    uint8_t pkt[sx::kMaxPayload];
    size_t n = modemConfigured ? station.poll(now, pkt, sizeof pkt) : 0;   // its radio is off until then
    if (n) sendModem(modem::kTx, pkt, n);
    if (!modemConfigured && now - helloAt >= kHelloEveryMs) {   // its kInfo brings the settings
        helloAt = now;
        sendModem(modem::kHello, nullptr, 0);
    }
    bool up = station.linkUp(now);
    if (up != wasUp) {
        wasUp = up;
        Serial.printf("# timer %s (boot %u)\n", up ? "connected" : "lost", station.boot());
    }
    laprfGate::loop(now);
    fromUsb();
    applyWifi(now);
    web.handleClient();
    delay(1);
}
