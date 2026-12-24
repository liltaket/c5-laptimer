#include "saving.h"

#include "c5lt.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "lora.h"
#include "power.h"
#include "rest.h"
#include "saving_logic.h"
#include "storage.h"

namespace saving {
namespace {

const char* kTag = "saving";
constexpr uint8_t kStoredVersion = 1;
struct Stored {
    uint8_t version;
    hw::SavingSettings settings;
};

portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
hw::SavingSettings current;   // in force; saved by poll() when unsaved
bool unsaved = false;

}  // namespace

void begin() {
    Stored stored;
    const esp_err_t e = storage::load("c5ui", "saving", &stored, sizeof stored);
    if (e == ESP_ERR_NVS_NOT_FOUND) return;
    if (e != ESP_OK || stored.version != kStoredVersion || !valid(stored.settings)) {
        ESP_LOGE(kTag, "stored settings unreadable: the defaults apply");
        return;
    }
    portENTER_CRITICAL(&lock);
    current = stored.settings;
    portEXIT_CRITICAL(&lock);
}

hw::SavingSettings get() {
    portENTER_CRITICAL(&lock);
    hw::SavingSettings s = current;
    portEXIT_CRITICAL(&lock);
    return s;
}

bool set(const hw::SavingSettings& s) {
    if (!valid(s)) return false;
    portENTER_CRITICAL(&lock);
    current = s;
    unsaved = true;
    portEXIT_CRITICAL(&lock);
    ESP_LOGW(kTag, "rest %s after %u min, %u looks/s; Ethernet off with no cable %s; GPS asleep on battery %s",
             s.rest ? "on" : "off", s.restMin, s.looksPerS, s.ethOff ? "on" : "off", s.gpsSleep ? "on" : "off");
    return true;
}

plan::Parts parts() {
    plan::Facts f;
    f.outside = !power::batteryOnly() || eth::online();
    f.resting = rest::active();
    f.base = lora::heardWithin(plan::kBaseMs);
    return plan::parts(f, get());
}

namespace {

// Once for each change.
void tell() {
    static plan::Parts told = {plan::Gps::On, plan::Cable::Always};
    const plan::Parts p = parts();
    if (p.gps == told.gps && p.cable == told.cable) return;
    told = p;
    ESP_LOGW(kTag, "GPS %s, a cable looked for %s",
             p.gps == plan::Gps::On ? "on" : p.gps == plan::Gps::Off ? "off" : "now and then",
             p.cable == plan::Cable::Always ? "all the time" : p.cable == plan::Cable::Often ? "often" : "seldom");
}

}  // namespace

void poll() {
    tell();
    portENTER_CRITICAL(&lock);
    const bool toSave = unsaved;
    const hw::SavingSettings s = current;
    portEXIT_CRITICAL(&lock);
    if (!toSave) return;
    const Stored stored = {kStoredVersion, s};
    const bool ok = storage::save("c5ui", "saving", &stored, sizeof stored);
    static bool failed = false;
    if (!ok && !failed) ESP_LOGE(kTag, "settings in force, but not saved (tried again every poll)");
    else if (ok && failed) ESP_LOGW(kTag, "settings saved");
    failed = !ok;
    if (!ok) return;
    portENTER_CRITICAL(&lock);
    if (current.rest == s.rest && current.restMin == s.restMin && current.looksPerS == s.looksPerS &&
        current.ethOff == s.ethOff && current.gpsSleep == s.gpsSleep)
        unsaved = false;   // not changed meanwhile
    portEXIT_CRITICAL(&lock);
}

}  // namespace saving
