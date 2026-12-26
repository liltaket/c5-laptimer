#include "ear_radio.h"

#include <Arduino.h>
#include <string.h>

#include "../../../firmware/src/text_out.h"
#include "ear_news.h"
#include "esp_wifi.h"

namespace earRadio {
namespace {

constexpr size_t kCheckSum = 4;   // sig_len has it, read() does not want it
static_assert(goggles::kPilots <= radioEar::News::kPilots);

radioEar::News news;
portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;   // the Wi-Fi task counts, others read
volatile bool on, failed;

void heard(void* buf, wifi_promiscuous_pkt_type_t type) {
    if (type != WIFI_PKT_MGMT) return;
    const auto* p = (const wifi_promiscuous_pkt_t*)buf;
    if (p->rx_ctrl.rx_state || p->rx_ctrl.sig_len < kCheckSum) return;
    const uint32_t now = millis();
    portENTER_CRITICAL(&lock);
    news.take(p->payload, p->rx_ctrl.sig_len - kCheckSum, p->rx_ctrl.rssi, p->rx_ctrl.rate, now);
    portEXIT_CRITICAL(&lock);
}

bool start() {
    const wifi_promiscuous_filter_t only = {WIFI_PROMIS_FILTER_MASK_MGMT};
    return esp_wifi_set_promiscuous_filter(&only) == ESP_OK && esp_wifi_set_promiscuous_rx_cb(heard) == ESP_OK && esp_wifi_set_promiscuous(true) == ESP_OK;
}

}  // namespace

void turn(bool wanted) {
    static bool was = false;
    if (wanted == was) return;
    was = wanted;
    if (wanted) {
        on = start();
        failed = !on;
    } else {
        failed = on && esp_wifi_set_promiscuous(false) != ESP_OK;
        on = false;
    }
}

void follow(const goggles::Settings& pilots, const base::Link& link, uint32_t nowMs) {
    uint8_t uids[goggles::kPilots][6];
    unsigned n = 0;
    for (const goggles::Settings::Pilot& p : pilots.pilots)
        if (p.id[0]) memcpy(uids[n++], p.uid.b, 6);
    radioEar::News::Timer timer = {link.boot(), 0, nullptr, 0};
    const bool known = link.toLocalMs(0, &timer.offset);
    timer.heard = link.heard(&timer.readMs);
    portENTER_CRITICAL(&lock);
    news.pilots(uids, n);
    news.follow(known ? &timer : nullptr, nowMs);
    portEXIT_CRITICAL(&lock);
}

size_t json(char* out, size_t cap) {
    static radioEar::News now;   // loop()'s: too large for its stack
    portENTER_CRITICAL(&lock);
    now = news;
    portEXIT_CRITICAL(&lock);
    TextOut j{out, cap};
    j.add("{\"on\":%s,\"failed\":%s,\"now\":%lu,", on ? "true" : "false", failed ? "true" : "false", (unsigned long)millis());
    j.wrote(now.json(j.at(), j.room()));
    j.add("}");
    return j.length();
}

}  // namespace earRadio
