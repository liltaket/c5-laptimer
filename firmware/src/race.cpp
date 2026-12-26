#include "race.h"

#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "gate_link.h"
#include "leds.h"
#include "storage.h"

namespace race {
namespace {

const char* kTag = "race";
constexpr uint8_t kStoredVersion = 1;
struct Stored {
    uint8_t version;
    racelogic::Format format;
};

portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
racelogic::Session session;
uint8_t lapRFHere = 0, lapRFLink = 0;
uint32_t lapRFLinkMs = 0;   // when a base station last told it
uint8_t lapRF = 0;   // either's, what the rounds wait for
bool unsaved = false;   // the owner's format
bool guested = false;   // a guest has the timer
bool owed = false;      // it left in a round, and its format is still in force
racelogic::Format owners;   // while guested or owed
esp_timer_handle_t startTimer;

const char* const kLapRFRuns = "a LapRF client (LiveTime) runs a race";
const char* const kRoundRuns = "a round is staged or runs";
// With the lock held.
const char* blockedBy() { return lapRF ? kLapRFRuns : session.busy() ? kRoundRuns : nullptr; }

// Either's race into lapRF, with the lock held. True: it changed.
bool joinLapRF() {
    const uint8_t was = lapRF;
    lapRF = lapRFHere ? lapRFHere : lapRFLink;
    return lapRF != was;
}

// The owner's format, with the lock held.
const racelogic::Format& ownersFormat() { return guested || owed ? owners : session.format(); }

uint32_t nowMs() { return (uint32_t)(esp_timer_get_time() / 1000); }

// What a step of the session did, outside the lock.
void after(uint8_t events) {
    if (events & racelogic::kEnded) {
        leds::raceState(0);
        ESP_LOGW(kTag, "round ended");
    }
    if (events & racelogic::kStarted) leds::raceState(1);
}

void onStart(void*) {
    portENTER_CRITICAL(&lock);
    uint8_t e = session.step(nowMs(), 0, lapRF != 0);
    portEXIT_CRITICAL(&lock);
    after(e);
}

// Times the start signal of a staged round.
void armStart(uint32_t startMs) {
    if (!startTimer) return;
    esp_timer_stop(startTimer);   // fails harmlessly if it is not running
    int32_t wait = (int32_t)(startMs - nowMs());
    if (wait <= 0) onStart(nullptr);
    else if (esp_timer_start_once(startTimer, (uint64_t)wait * 1000) != ESP_OK)
        ESP_LOGE(kTag, "round start not timed: it starts at the next poll");
}

void save() {
    portENTER_CRITICAL(&lock);
    Stored s = {kStoredVersion, ownersFormat()};
    bool toSave = unsaved && !blockedBy();   // a flash write stalls the scan
    portEXIT_CRITICAL(&lock);
    if (!toSave) return;
    const bool ok = storage::save("c5ui", "race", &s, sizeof s);
    static bool failed = false;
    if (!ok && !failed) ESP_LOGE(kTag, "race format in force, but not saved (tried again every poll)");
    failed = !ok;
    if (!ok) return;
    portENTER_CRITICAL(&lock);
    if (ownersFormat() == s.format) unsaved = false;   // not changed meanwhile
    portEXIT_CRITICAL(&lock);
}

}  // namespace

bool begin() {
    Stored s;
    const esp_err_t e = storage::load("c5ui", "race", &s, sizeof s);
    if (e == ESP_OK && s.version == kStoredVersion && session.setFormat(s.format))
        ESP_LOGI(kTag, "race format read");
    else if (e != ESP_ERR_NVS_NOT_FOUND)
        ESP_LOGE(kTag, "stored race format unreadable: the default applies");
    esp_timer_create_args_t a = {};
    a.callback = onStart;
    a.name = "race start";
    if (esp_timer_create(&a, &startTimer) == ESP_OK) return true;
    ESP_LOGE(kTag, "no race start timer: rounds start at the next poll");
    startTimer = nullptr;
    return false;
}

// Tells the LEDs of the round that is staged, if one is, and times its start
// signal. Another task may end it meanwhile, or stage another: then that one.
static void prepareStaged() {
    uint32_t told = 0;
    for (;;) {
        portENTER_CRITICAL(&lock);
        const bool gone = lapRF || !session.busy();
        const uint32_t startMs = !gone && session.state() == racelogic::State::Staging ? session.current()->startMs : 0;
        portEXIT_CRITICAL(&lock);
        if (told && gone) {
            leds::raceCalledOff();
            told = 0;
            continue;
        }
        if (!startMs || startMs == told) return;
        leds::raceStaged(startMs);
        armStart(startMs);
        told = startMs;
    }
}

const char* start(int32_t delayMs, bool final, uint8_t finalLaps) {
    uint32_t startMs = 0, random = esp_random();
    const char* why = nullptr;
    portENTER_CRITICAL(&lock);
    uint32_t delay = delayMs < 0 ? racelogic::delayFor(session.format(), random) : (uint32_t)delayMs;
    why = blockedBy();
    if (!why && !session.start(nowMs(), delay, final, finalLaps)) why = "delay 0-60000 ms, final laps 1-50";
    if (!why) startMs = session.current()->startMs;
    portEXIT_CRITICAL(&lock);
    if (why) return why;
    prepareStaged();
    const int32_t wait = (int32_t)(startMs - nowMs());   // without a delay it has started by now
    ESP_LOGW(kTag, "%s starts in %ld ms", final ? "final" : "round", (long)(wait > 0 ? wait : 0));
    return nullptr;
}

bool stop(const uint32_t* startMs) {
    portENTER_CRITICAL(&lock);
    const racelogic::State was = session.state();
    const bool another = startMs && session.anotherRound(*startMs);
    if (!another) session.stop(nowMs());
    portEXIT_CRITICAL(&lock);
    if (another) {
        ESP_LOGW(kTag, "a stop for another round came too late");
        return false;
    }
    // The start timer may go on: with no round staged it does nothing, and the
    // next one sets it anew.
    if (was == racelogic::State::Running || was == racelogic::State::Finishing) leds::raceState(0);
    if (was == racelogic::State::Staging) leds::raceCalledOff();
    prepareStaged();   // the next one, if it came before that
    ESP_LOGW(kTag, "race stopped");
    return true;
}

bool clear() {
    portENTER_CRITICAL(&lock);
    bool ok = session.clear();
    portEXIT_CRITICAL(&lock);
    return ok;
}

bool setFormat(const racelogic::Format& f) {
    portENTER_CRITICAL(&lock);
    bool ok = session.setFormat(f);
    if (ok && !guested) unsaved = true, owed = false;
    portEXIT_CRITICAL(&lock);
    return ok;
}

// With the lock held.
static void giveBack() {
    if (!owed || !session.setFormat(owners)) return;
    owed = false;
    if (session.state() == racelogic::State::Waiting) session.stop(nowMs());
}

void guest(bool on) {
    portENTER_CRITICAL(&lock);
    if (on != guested) {
        if (on && !owed) owners = session.format();
        guested = on;
        owed = !on;
        giveBack();
        if (session.state() == racelogic::State::Waiting) session.stop(nowMs());
    }
    portEXIT_CRITICAL(&lock);
}

racelogic::Format format() {
    portENTER_CRITICAL(&lock);
    racelogic::Format f = session.format();
    portEXIT_CRITICAL(&lock);
    return f;
}

void pass(uint8_t seat, uint64_t atUs) {
    portENTER_CRITICAL(&lock);
    uint8_t e = session.pass(seat, (uint32_t)(atUs / 1000));
    portEXIT_CRITICAL(&lock);
    after(e);
}

void hold(uint8_t seats) {
    portENTER_CRITICAL(&lock);
    uint8_t e = session.hold(seats);
    portEXIT_CRITICAL(&lock);
    after(e);
}

void poll() {
    uint32_t r = esp_random();
    portENTER_CRITICAL(&lock);
    uint8_t e = session.step(nowMs(), r, lapRF != 0);
    giveBack();
    portEXIT_CRITICAL(&lock);
    after(e);
    if (e & racelogic::kStaged) {
        prepareStaged();
        ESP_LOGW(kTag, "next round staged");
    }
    portENTER_CRITICAL(&lock);
    const bool forget = lapRFLink && nowMs() - lapRFLinkMs > gate::kLapRFRaceForgetMs;
    if (forget) lapRFLink = 0;
    const bool changed = joinLapRF();
    const uint8_t now = lapRF;
    portEXIT_CRITICAL(&lock);
    if (forget)
        ESP_LOGW(kTag, "a base station's LapRF race not heard of for %lu s: forgotten",
                 (unsigned long)(gate::kLapRFRaceForgetMs / 1000));
    if (changed) leds::raceState(now);
    save();
}

namespace {
void setLapRF(uint8_t* which, uint8_t state) {
    portENTER_CRITICAL(&lock);
    *which = state;
    if (which == &lapRFLink) lapRFLinkMs = nowMs();
    const bool changed = joinLapRF();
    const uint8_t now = lapRF;
    portEXIT_CRITICAL(&lock);
    if (changed) leds::raceState(now);
}
}  // namespace

void setLapRFRace(uint8_t state) { setLapRF(&lapRFHere, state); }
void setLinkLapRFRace(uint8_t state) { setLapRF(&lapRFLink, state); }

uint8_t lapRFRace() {
    portENTER_CRITICAL(&lock);
    uint8_t s = lapRF;
    portEXIT_CRITICAL(&lock);
    return s;
}

bool active() {
    portENTER_CRITICAL(&lock);
    bool a = lapRF || session.state() != racelogic::State::Idle;
    portEXIT_CRITICAL(&lock);
    return a;
}

const char* underWay() {
    portENTER_CRITICAL(&lock);
    const char* why = blockedBy();
    portEXIT_CRITICAL(&lock);
    return why;
}

void snapshot(uint8_t* state, uint32_t* startMs) {
    portENTER_CRITICAL(&lock);
    racelogic::State s = session.state();
    const racelogic::Round* r = session.current();
    *startMs = r ? r->startMs : 0;
    portEXIT_CRITICAL(&lock);
    *state = s == racelogic::State::Staging                                          ? gate::kRaceStaging
             : s == racelogic::State::Running || s == racelogic::State::Finishing ? gate::kRaceRunning
                                                                                   : gate::kRaceStopped;
}

void view(View& out) {
    portENTER_CRITICAL(&lock);
    out.state = session.state();
    out.format = session.format();
    out.count = session.roundCount();
    for (unsigned i = 0; i < out.count; ++i) out.rounds[i] = session.round(i);
    out.nextMs = session.nextMs();
    out.changes = session.changes();
    out.id = session.id();
    portEXIT_CRITICAL(&lock);
}

bool roundAfter(const uint32_t* afterMs, racelogic::Round* out) {
    portENTER_CRITICAL(&lock);
    const unsigned n = session.roundCount() - (session.state() == racelogic::State::Staging);
    bool found = false;
    for (unsigned i = 0; i < n && !found; ++i) {
        found = !afterMs || (int32_t)(session.round(i).startMs - *afterMs) > 0;
        if (found) *out = session.round(i);
    }
    portEXIT_CRITICAL(&lock);
    return found;
}

bool roundEnded(uint32_t startMs, racelogic::Round* out) {
    portENTER_CRITICAL(&lock);
    bool found = false;
    for (unsigned i = 0; i < session.roundCount() && !found; ++i) {
        found = session.round(i).startMs == startMs && session.round(i).endMs;
        if (found) *out = session.round(i);
    }
    portEXIT_CRITICAL(&lock);
    return found;
}

}  // namespace race
