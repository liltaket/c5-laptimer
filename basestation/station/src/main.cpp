// The base station on an ESP32-S3: polls the timer over the LoRa modem
// (UART1, RX GPIO4, TX GPIO5), and serves the web page and its API
// (common/base_link.h) on its own Wi-Fi network and over USB.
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
#include <WebServer.h>
#include <WiFi.h>

#include "USB.h"

#include "base_link.h"
#include "modem_frame.h"
#include "page.h"

namespace {

constexpr int kModemRx = 4, kModemTx = 5;
// Not a secret: it keeps passers-by from joining by accident. Anyone on
// this network can start races and change the timer's seats.
constexpr char kWifiPassword[] = "c5laptimer";
constexpr uint32_t kHelloEveryMs = 5000;
constexpr size_t kAnswer = 8192;

base::Link station;
modem::Parser parser;
WebServer web(80);
char answer[kAnswer];
char usbLine[256];
size_t usbLen = 0;
bool modemHeard = false;
uint32_t helloAt = 0;
bool wasUp = false;
bool passthrough = false;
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
            if (n == 1 && !d[0]) station.sendFailed();
            break;
        case modem::kInfo: {
            char text[modem::kMaxData + 1];
            memcpy(text, d, n);
            text[n] = 0;
            station.setModem(text);
            modemHeard = true;
            Serial.printf("# modem: %s\n", text);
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

void serveApi() {
    size_t len;
    const char* method = web.method() == HTTP_POST ? "POST" : "GET";
    int status = station.api(method, web.uri().c_str(), form().c_str(), millis(), answer, sizeof answer, &len);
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
    int status = station.api(method, path, body ? body : (query ? query : ""), millis(), answer, sizeof answer, &len);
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
    Serial.onEvent(onUsb);
    Serial.setRxBufferSize(32768);   // esptool sends 6 KB blocks in passthrough
    Serial.begin();
    Serial1.setRxBufferSize(8192);
    Serial1.begin(modem::kBaud, SERIAL_8N1, kModemRx, kModemTx);

    uint8_t mac[6];
    WiFi.macAddress(mac);
    char ssid[24];
    snprintf(ssid, sizeof ssid, "C5-Gate-%02X%02X", mac[4], mac[5]);
    WiFi.mode(WIFI_AP);
    WiFi.softAP(ssid, kWifiPassword);
    const char* headers[] = {"If-None-Match"};
    web.collectHeaders(headers, 1);
    web.on("/", HTTP_GET, servePage);
    web.on("/api/state", HTTP_GET, serveApi);
    web.on("/api/cmd", HTTP_POST, serveApi);
    web.onNotFound(serveApi);   // the API's own 404
    web.begin();
    Serial.printf("# base station: Wi-Fi %s at %s\n", ssid, WiFi.softAPIP().toString().c_str());
}

void loop() {
    if (passthrough) {
        bridge();
        web.handleClient();
        return;
    }
    uint32_t now = millis();
    fromModem();
    uint8_t pkt[sx::kMaxPayload];
    size_t n = station.poll(now, pkt, sizeof pkt);
    if (n) sendModem(modem::kTx, pkt, n);
    if (!modemHeard && now - helloAt >= kHelloEveryMs) {
        helloAt = now;
        sendModem(modem::kHello, nullptr, 0);
    }
    bool up = station.linkUp(now);
    if (up != wasUp) {
        wasUp = up;
        Serial.printf("# timer %s (boot %u)\n", up ? "connected" : "lost", station.boot());
    }
    fromUsb();
    web.handleClient();
    delay(1);
}
