// The battery guard, the charge limits and rest against a charger that
// misbehaves: src/power.cpp, saving.cpp and rest.cpp as they are, a model of
// the BQ25895 and of the cells behind it, and a clock that runs only here.
// Each start is a process of its own, so that everything but the memory a
// restart leaves (RTC_NOINIT_ATTR) begins anew.
#include <math.h>
#include <stdarg.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include <initializer_list>

#include "board.h"
#include "c5lt.h"
#include "leds.h"
#include "lora.h"
#include "mode_log.h"
#include "power.h"
#include "power_logic.h"
#include "power_stub.h"
#include "radio.h"
#include "rest.h"
#include "saving.h"

static int checks = 0, fails = 0;
#define CHECK(x) (++checks, (x) ? (void)0 : (void)(++fails, printf("line %d: %s\n", __LINE__, #x)))

extern "C" char __start_rtc_kept[], __stop_rtc_kept[];

struct Charger {
    uint8_t reg[0x15];
};

// Shared with the starts.
struct World {
    int64_t us;
    Charger charger;
    // The board around it.
    bool cable;          // outside power reaches the charger
    int poeMv;           // what the PoE sense reads, -1: it does not answer
    float batMv, drainMvPerH;
    float tempC;
    bool tempWorks;
    int offAtS;          // the battery is disconnected then, -1: not asked
    bool dead;
    // Faults, in 1/1000 of what is read or written.
    int silent;          // the charger does not answer
    int wrong;           // it answers, and the byte is another
    uint8_t wrongByte;   // 0: any
    int jump;            // the battery's reading alone jumps, anywhere
    bool silentNow;      // does not answer at all
    int wrongReg;        // of this register alone, not 0,
    int wrongHere;       // so many in 1000 are another byte,
    bool neverTwice;     // or no two in a row are the same
    int oddIn;           // one read alone, so many from here, 0: none,
    int oddReg;          // counting those of this register, 0: of any,
    uint8_t oddByte;     // gives this
    uint32_t random;
    // What was seen.
    int chargedCold, coldRun, longestCold, overLimit, strayBits, awakenings, restS, errors, restedOnCable;
    uint8_t rtc[256];
    struct {
        char name[32];
        uint8_t data[64];
        size_t size;
    } nvs[4];
    bool nvsFull;
    int nvsWrites;
    char lastLog[200];
};
static World* w;

static uint32_t dice() {
    w->random = w->random * 1664525u + 1013904223u;
    return w->random >> 8;
}
static bool chance(int permille) { return permille && (int)(dice() % 1000) < permille; }

// ---- ESP-IDF ----

void said(char level, const char* tag, const char* format, ...) {
    va_list ap;
    va_start(ap, format);
    char text[200];
    vsnprintf(text, sizeof text, format, ap);
    va_end(ap);
    if (level == 'E') ++w->errors, snprintf(w->lastLog, sizeof w->lastLog, "%s", text);
    if (getenv("LOUD")) printf("%7.1f %c %s: %s\n", (double)w->us / 1e6, level, tag, text);
}
int64_t esp_timer_get_time() { return w->us; }
void esp_restart() {}
int gpio_get_level(gpio_num_t) { return 0; }
int gpio_set_level(gpio_num_t, uint32_t) { return 0; }
int spi_device_transmit(spi_device_handle_t, spi_transaction_t*) { return ESP_OK; }

esp_err_t nvs_open(const char*, nvs_open_mode_t, nvs_handle_t* h) { return *h = 1, ESP_OK; }
void nvs_close(nvs_handle_t) {}
esp_err_t nvs_commit(nvs_handle_t) { return ESP_OK; }
esp_err_t nvs_get_blob(nvs_handle_t, const char* key, void* out, size_t* n) {
    for (auto& e : w->nvs)
        if (!strcmp(e.name, key)) {
            if (*n < e.size) return ESP_ERR_NVS_INVALID_LENGTH;
            memcpy(out, e.data, *n = e.size);
            return ESP_OK;
        }
    return ESP_ERR_NVS_NOT_FOUND;
}
esp_err_t nvs_set_blob(nvs_handle_t, const char* key, const void* d, size_t n) {
    ++w->nvsWrites;
    if (w->nvsFull) return ESP_FAIL;
    for (auto& e : w->nvs)
        if (!e.name[0] || !strcmp(e.name, key)) {
            snprintf(e.name, sizeof e.name, "%s", key);
            memcpy(e.data, d, e.size = n);
            return ESP_OK;
        }
    return ESP_FAIL;
}

esp_err_t temperature_sensor_install(const temperature_sensor_config_t*, temperature_sensor_handle_t* h) {
    return *h = w, ESP_OK;
}
esp_err_t temperature_sensor_get_celsius(temperature_sensor_handle_t, float* c) {
    if (!w->tempWorks) return ESP_FAIL;
    return *c = w->tempC, ESP_OK;
}
esp_err_t adc_oneshot_read(adc_oneshot_unit_handle_t, int, int* raw) {
    if (w->poeMv < 0) return ESP_FAIL;
    return *raw = (int)(w->poeMv / board::kVinDivider * 4095 / 3300), ESP_OK;
}

// ---- the charger ----

static uint8_t& reg(int r) { return w->charger.reg[r]; }
static bool batteryOff() { return reg(9) & 0x20; }
static bool input() { return w->cable && !(reg(0) & 0x80); }   // EN_HIZ
static bool chargesNow() { return input() && (reg(3) & 0x10) && !batteryOff() && w->batMv < 3840 + 16 * (reg(6) >> 2); }

static void powerOnReset() {
    static const uint8_t kReset[0x15] = {0x48, 0x06, 0x1D, 0x1A, 0x20, 0x13, 0x5E, 0x9D, 0x03, 0x44, 0x73,
                                         0, 0, 0x12, 0, 0, 0, 0, 0, 0, 0x39};
    memcpy(w->charger.reg, kReset, sizeof kReset);
}

// Its own second: the conversions, if they run, and the state.
static void chargerRuns() {
    reg(0x0B) = (uint8_t)((input() ? 6 << 5 : 0) | (chargesNow() ? 2 << 3 : 0) | (input() ? 4 : 0));
    if (reg(2) & 0x40) {
        const int mv = (int)w->batMv;
        reg(0x0E) = (uint8_t)(mv < 2304 ? 0 : (mv - 2304) / 20);
        reg(0x0F) = (uint8_t)((mv < 3500 ? 3500 - 2304 : mv - 2304) / 20);
        reg(0x10) = 0x40;
        reg(0x11) = (uint8_t)(input() ? 0x80 | 24 : 0);
        reg(0x12) = (uint8_t)(chargesNow() ? (reg(4) & 0x7F) * 64 / 50 : 0);
    }
}

esp_err_t i2c_new_master_bus(const i2c_master_bus_config_t*, i2c_master_bus_handle_t* bus) { return *bus = &w->charger, ESP_OK; }
esp_err_t i2c_master_bus_add_device(i2c_master_bus_handle_t, const i2c_device_config_t*, i2c_master_dev_handle_t* dev) {
    return *dev = &w->charger, ESP_OK;
}
esp_err_t i2c_master_transmit_receive(i2c_master_dev_handle_t, const uint8_t* out, size_t, uint8_t* in, size_t, int) {
    if (w->silentNow || chance(w->silent)) return ESP_FAIL;
    *in = reg(*out);
    if (*out == 0x0E && chance(w->jump)) *in = (uint8_t)dice();
    if (*out == w->wrongReg) {
        static uint8_t turn = 0;
        if (w->neverTwice) *in ^= (uint8_t)(1 + (turn++ & 1));   // two bits that neither guard uses
        if (chance(w->wrongHere)) *in = (uint8_t)dice();
    }
    if (chance(w->wrong)) *in = w->wrongByte ? w->wrongByte : (uint8_t)dice();
    if (w->oddIn && (!w->oddReg || *out == w->oddReg) && !--w->oddIn) *in = w->oddByte;
    return ESP_OK;
}
// What each writable register may hold besides what the timer sets.
static void looked() {
    const uint8_t kOurs[] = {0x3F, 0, 0x40, 0x10, 0x7F, 0, 0xFC, 0x30, 0, 0x28};
    static const uint8_t kReset[] = {0x48, 0x06, 0x1D, 0x1A, 0x20, 0x13, 0x5E, 0x9D, 0x03, 0x44};
    for (int r = 0; r < 10; ++r)
        if ((reg(r) ^ kReset[r]) & ~kOurs[r]) ++w->strayBits;
}
esp_err_t i2c_master_transmit(i2c_master_dev_handle_t, const uint8_t* d, size_t, int) {
    if (w->silentNow || chance(w->silent)) return ESP_FAIL;
    const bool was = batteryOff();
    if (d[0] < 0x0B) reg(d[0]) = d[1];
    if (!was && batteryOff()) w->offAtS = (int)(w->us / 1000000) + (reg(9) & 8 ? 12 : 0);
    looked();
    return ESP_OK;
}

// ---- the rest of the timer ----

static bool racing = false, netUp = false;


namespace leds {
LabStatus labStatus() { return {}; }
void setLights(Lights) {}
}  // namespace leds
namespace eth {
bool online() { return netUp; }
}
namespace lora {
bool heardWithin(uint32_t) { return true; }
}
namespace modelog {
void woke(modes::Why, uint8_t) { ++w->awakenings; }
void flat(int) {}
}  // namespace modelog
namespace radio {
void sleep() {}
void wake() {}
}  // namespace radio

static bool transmits = false;   // a drone, near

struct Air : scan::RadioPort {
    void hop(int, int) override {}
    bool measure(float* db, uint32_t* tUs) override {
        *db = -2.7f + (float)(dice() % 100) / 50 + (transmits ? 40 : 0);
        *tUs = (uint32_t)w->us;
        return true;
    }
    bool check() override { return true; }
    int gainMax() override { return 60; }
} quietAir;
struct Port : laprf::Port {
    bool write(const uint8_t*, size_t) override { return true; }
    void frequencies(const uint16_t*) override {}
    bool loadConfiguration(uint8_t*, size_t) override { return false; }
    bool saveConfiguration(const uint8_t*, size_t) override { return true; }
} port;

[[noreturn]] static void ends() {
    memcpy(w->rtc, __start_rtc_kept, (size_t)(__stop_rtc_kept - __start_rtc_kept));
    fflush(stdout);
    _exit(fails ? 1 : 0);
}

[[noreturn]] static void gone() {
    w->dead = true;
    ends();
}

// The clock moves only here; the peripheral task and the world run in it.
static void (*happens)(int second) = nullptr;
static bool begun = false;
static int onCableS = 0;
static void passMs(uint32_t ms) {
    for (; ms; ms = ms > 100 ? ms - 100 : 0) {
        w->us += (int64_t)(ms < 100 ? ms : 100) * 1000;
        static int64_t second = 0, poll = 0;
        if (w->us / 1000000 != second) {
            second = w->us / 1000000;
            if (happens) happens((int)second);
            const bool onBattery = !input();
            w->batMv += (onBattery ? -w->drainMvPerH : chargesNow() ? 400.0f : 0) / 3600;
            // Beyond where the guard stops, with a degree for the reading's own.
            const bool should = w->tempC < powerlogic::kColdStopC - 1 || w->tempC > powerlogic::kHotStopC + 1;
            w->coldRun = chargesNow() && should ? w->coldRun + 1 : 0;
            w->chargedCold += w->coldRun != 0;
            if (w->coldRun > w->longestCold) w->longestCold = w->coldRun;
            if (chargesNow() && ((reg(4) & 0x7F) > 16 || 3840 + 16 * (reg(6) >> 2) > 4208)) ++w->overLimit;
            onCableS = w->cable ? onCableS + 1 : 0;
            if (rest::active() && onCableS > 10) ++w->restedOnCable;
            chargerRuns();
            if (batteryOff() && !w->cable && second >= w->offAtS) gone();
            if (rest::active()) ++w->restS;
        }
        if (begun && w->us >= poll) {
            poll = w->us + 2000000;
            power::poll();
            saving::poll();
            if (batteryOff() && !w->cable && !(reg(9) & 8)) gone();   // at once
        }
    }
}
void vTaskDelay(TickType_t ms) { passMs(ms); }

// One start of the timer, for so many seconds or until the power goes.
static void start(int seconds, void (*what)(int second), int crashAtMs = 0) {
    fflush(stdout);
    chargerRuns();   // it goes on while the timer restarts
    const pid_t child = fork();
    if (!child) {
        happens = what;
        w->us = 0;
        fails = 0;
        memcpy(__start_rtc_kept, w->rtc, (size_t)(__stop_rtc_kept - __start_rtc_kept));
        static scan::Core core(quietAir, scan::kDefaultGain, true);
        static laprf::Core laprfCore(port);
        laprfCore.begin(0, true, 5800, 2300, true);
        uint16_t mhz[scan::kSlots] = {5800};
        core.setFrequencies(mhz);
        power::begin();
        saving::begin();
        begun = true;
        passMs(1);   // the peripheral task's first turn
        if (crashAtMs) passMs((uint32_t)crashAtMs), ends();
        while (w->us < (int64_t)seconds * 1000000) {
            if (rest::step(w->us, racing)) rest::look(core, laprfCore, nullptr);
            else passMs(100);
        }
        ends();
    }
    int status = 0;
    waitpid(child, &status, 0);
    if (!WIFEXITED(status) || WEXITSTATUS(status)) ++fails, printf("a start ended badly (%d)\n", status);
}

static void fresh(uint32_t seed) {
    memset(w, 0, sizeof *w);
    powerOnReset();
    w->random = seed * 2654435761u + 1;
    w->batMv = 3900;
    w->drainMvPerH = 60;
    w->tempC = 45;
    w->tempWorks = true;
    w->poeMv = 0;
    w->offAtS = -1;
    chargerRuns();
    for (uint8_t& b : w->rtc) b = (uint8_t)dice();   // as after a power loss
}
static void plug(bool poe) { w->cable = true, w->poeMv = poe ? 54000 : 0; }
static void unplug() { w->cable = false, w->poeMv = 0; }


static void ask(int maxMa) {
    hw::PowerSettings p;
    p.maxMa = (uint16_t)maxMa;
    CHECK(power::setSettings(p));
}

// An hour with nothing going on is spent at rest, also when the charger
// misses a question now and then.
static void rests() {
    for (int permille : {0, 1, 3})
        for (uint32_t seed = 0; seed < 4; ++seed) {
            fresh(seed);
            w->silent = permille;
            start(3600, nullptr);
            CHECK(w->restS > 2690 && !w->awakenings && !w->errors);
        }
}

// The cells are cut off near 3.3 V whatever the readings do, and once.
static void cutsOff() {
    for (int kind = 0; kind < 3; ++kind)
        for (int permille : {0, 10, 100, 200}) {
            float low = 9999;
            for (uint32_t seed = 0; seed < 8; ++seed) {
                fresh(seed);
                w->batMv = 3310, w->drainMvPerH = 300;
                (kind == 0 ? w->silent : kind == 1 ? w->jump : w->wrong) = permille;
                start(2400, nullptr);
                CHECK(w->dead);
                if (w->batMv < low) low = w->batMv;
            }
            printf("  cut-off with %s in %d of 1000: at %.0f mV or above\n", kind == 0 ? "no answer" : kind == 1 ? "a voltage that jumps" : "a wrong byte", permille, (double)low);
            CHECK(low > 3240);
        }
    // It restarts again and again, however soon.
    for (int ms : {1, 500, 1500, 3000, 5000}) {
        fresh(4);
        w->batMv = 3200;
        int starts = 0;
        for (; !w->dead && starts < 50; ++starts) start(0, nullptr, ms);
        CHECK(w->dead && starts <= 11);   // the first has no reading yet
    }
    // What a restart keeps can be anything: a full battery is not cut off for it.
    for (uint32_t seed = 0; seed < 50; ++seed) {
        fresh(seed);
        for (size_t i = 0; i + 4 <= sizeof w->rtc; i += 4) {   // the count's mark, and any count
            const uint32_t v = 0x10CB7E00 | (dice() & 0xFF);
            memcpy(w->rtc + i, &v, 4);
        }
        start(60, nullptr);
        CHECK(!w->dead);
    }
}

// The bytes that hold the two guards' own bits, read wrong: when the cells are
// disconnected, and for how long they are charged in the cold, in polls (2 s)
// more than without a fault.
static void guardsMisread() {
    static int since;   // the poll-aligned second the cold came
    const auto cutAt = [](int permille, bool neverTwice, uint32_t seed) {
        fresh(seed);
        w->batMv = 3290, w->wrongReg = 9, w->wrongHere = permille, w->neverTwice = neverTwice;
        start(300, nullptr);
        CHECK(w->dead);
        return w->dead ? w->offAtS : 9999;
    };
    const auto coldFor = [](int permille, bool neverTwice, uint32_t seed) {
        fresh(seed);
        plug(true);
        w->batMv = 3700, w->wrongReg = 3, w->wrongHere = permille, w->neverTwice = neverTwice;
        since = 100;
        start(400, [](int s) { if (s == since) CHECK(chargesNow()), w->tempC = 10; });
        CHECK(!chargesNow());
        return w->longestCold;
    };
    const int cut = cutAt(0, false, 1), cold = coldFor(0, false, 1);
    CHECK(cut <= 22 && cold <= 2);
    const int cutNever = (cutAt(0, true, 1) - cut) / 2, coldNever = (coldFor(0, true, 1) - cold + 1) / 2;
    printf("  no two reads the same: cut off %d polls later, charged in the cold %d polls longer\n", cutNever, coldNever);
    CHECK(cutNever == 0 && coldNever == 0);
    for (int permille : {1, 10, 100, 300}) {
        int cutMost = 0, coldMost = 0;
        for (uint32_t seed = 0; seed < 100; ++seed) {
            const int a = (cutAt(permille, false, seed) - cut) / 2, b = (coldFor(permille, false, seed) - cold + 1) / 2;
            if (a > cutMost) cutMost = a;
            if (b > coldMost) coldMost = b;
        }
        printf("  %d of 1000 reads wrong, 100 times: cut off at most %d polls later, charged in the cold at most %d longer\n", permille, cutMost, coldMost);
        CHECK(cutMost <= 5 && coldMost <= 5);
    }
}

// Bytes read wrong for an hour: nothing in the charger is left changed.
static void misread() {
    for (int byte : {0, 0xFF, 0x80})
        for (uint32_t seed = 0; seed < 8; ++seed) {
            fresh(seed);
            plug(true);
            w->batMv = 3700, w->wrong = 1, w->wrongByte = (uint8_t)byte;
            start(3600, nullptr);
            CHECK(!w->strayBits && input() && chargesNow() && !w->overLimit);
        }
    // The input switched off by whatever it was: on again at the next look.
    fresh(1);
    plug(true);
    start(60, [](int s) { if (s == 20) reg(0) |= 0x80; });
    CHECK(input());
}

// Told yes, it turns off, also when the charger misses that question. When it
// says nothing for long it does not, and never much later either.
static void turnsOff() {
    static int backAt;
    for (int silentS : {0, 1, 4, 30}) {
        fresh(7);
        backAt = 20 + silentS;
        start(100, [](int s) {
            if (s == 20) w->silentNow = true, CHECK(power::turnOff());
            if (s == backAt) w->silentNow = false;
        });
        CHECK(w->dead == (silentS < 30));
        CHECK((silentS < 30) == !w->errors);
    }
    // The cable comes in before it is off: it stays on, and charges.
    fresh(8);
    start(60, [](int s) {
        if (s == 20) CHECK(power::turnOff());
        if (s == 24) plug(false);
        if (s == 50) unplug();
    });
    CHECK(!w->dead && !batteryOff());
}

// One byte read wrong, once, at each place in turn: 0xFF of any register, and
// of the one that disconnects the battery its two bits in every way. Asked to,
// it turns off all the same. The cut-off comes a look later at most for that
// register; a voltage read wrong starts its count anew.
static void oneOddRead() {
    static int at, of;
    static uint8_t byte;
    int cutMost[2] = {0, 0};
    fresh(9);
    w->batMv = 3290;
    start(300, nullptr);
    const int cut = w->offAtS;
    for (int b : {0x1FF, 0xFF, 0xF7, 0xDF, 0xD7, 0x28, 0x20, 0x08, 0x00}) {
        of = b > 0xFF ? 0 : 9, byte = (uint8_t)b;
        for (at = 1;; ++at) {
            fresh(9);
            start(60, [](int s) {
                if (s == 20) CHECK(power::turnOff()), w->oddReg = of, w->oddByte = byte, w->oddIn = at;
            });
            CHECK(w->dead && w->offAtS <= 36);
            if (w->oddIn) break;   // it was off before that read
        }
        CHECK(at > 5);
        for (at = 1;; ++at) {
            fresh(9);
            w->batMv = 3290, w->oddReg = of, w->oddByte = byte, w->oddIn = at;
            start(300, nullptr);
            CHECK(w->dead);
            if (w->oddIn) break;
            const int polls = (w->offAtS - cut) / 2;
            if (polls > cutMost[of != 0]) cutMost[of != 0] = polls;
        }
        CHECK(at > 5);
    }
    printf("  one read wrong: cut off at most %d polls later, %d if it is REG09\n", cutMost[0], cutMost[1]);
    CHECK(cutMost[0] <= powerlogic::kCutoffReadings && cutMost[1] <= 1);
}

// Reads that came but did not agree are counted on /status, once for each
// setting looked at, wherever of the two the wrong one was.
static void differing() {
    static const auto says = [](const char* text) {
        char line[300];
        power::describe(line, sizeof line);
        return strstr(line, text) != nullptr;
    };
    fresh(10);
    start(60, [](int s) {
        if (s == 20) CHECK(says(", 0 differing\n")), w->oddReg = 4, w->oddByte = 0xFF, w->oddIn = 1;
        if (s == 30) CHECK(says(", 1 differing\n")), w->oddIn = 2;
        if (s == 40) CHECK(says(" readings missed, 2 differing\n"));
    });
}

// Settings that cannot be written are said once, those that cannot be read too.
static void storageFails() {
    fresh(5);
    w->nvsFull = true;
    start(600, [](int s) {
        if (s == 5) {
            ask(512);
            hw::SavingSettings v;
            v.restMin = 7;
            CHECK(saving::set(v));
        }
        if (s == 500) CHECK(w->errors == 2 && (reg(4) & 0x7F) == 512 / 64), w->nvsFull = false;
    });
    CHECK(w->errors == 2 && w->nvsWrites > 100);
    w->errors = 0;
    start(10, nullptr);
    CHECK(!w->errors && (reg(4) & 0x7F) == 512 / 64);
    for (auto& e : w->nvs) e.data[0] ^= 0x55;
    start(10, nullptr);
    CHECK(w->errors == 2 && (reg(4) & 0x7F) == hw::PowerSettings().maxMa / 64);
}

// Rounds, cables, the network, commands, transmitters and the settings in any
// order: it rests when nothing has gone on for the set time and at no other,
// a round and outside power are seen at once, and each of them wakes it.
static void sleepsAndWakes() {
    static int64_t idleS;      // since when nothing goes on
    static int minutes, slack;
    static bool restOn, onAir;
    int slept = 0;
    for (uint32_t seed = 0; seed < 20; ++seed) {
        fresh(seed + 500);
        w->batMv = 4000, w->drainMvPerH = 5;
        start(4 * 3600, [](int s) {
            static bool first = true;
            if (first) first = false, idleS = 0, minutes = hw::SavingSettings().restMin, restOn = true, slack = 0;
            if (w->cable || netUp || racing || !restOn) idleS = s;
            // Is it as it should be? The source is looked at every 2 s.
            const bool should = s - idleS >= minutes * 60;
            slack = should == rest::active() ? 0 : slack + 1;
            CHECK(slack <= 4 && !(racing && rest::active() && slack > 1));
            if (onAir) CHECK(!rest::active()), onAir = transmits = false, idleS = s;   // two seconds of it: it is awake
            static int next = 0;
            if (s < next) return;
            next = s + 1 + (int)(dice() % (dice() % 3 ? 20 : 2500));
            switch (dice() % 10) {
                case 0: plug(dice() % 2); break;
                case 1: case 2: unplug(); break;
                case 3: netUp = !netUp && dice() % 2; break;
                case 4: racing = !racing; break;
                case 5: racing = false; break;
                case 6: rest::activity(w->us), idleS = s; CHECK(!rest::active()); break;
                case 7: if (rest::active()) onAir = transmits = true, next = s + 3; break;
                case 8: case 9: {
                    hw::SavingSettings v = saving::get();
                    if (dice() % 2) v.restMin = (uint16_t)(1 + dice() % 30);
                    else v.rest = dice() % 3;
                    CHECK(saving::set(v));
                    minutes = v.restMin, restOn = v.rest;
                }
            }
        });
        slept += w->restS;
        CHECK(!w->dead && !w->errors && !w->restedOnCable);
    }
    printf("  rounds, cables, commands in any order: at rest %d of %d min\n", slept / 60, 20 * 240);
    CHECK(slept > 3600 * 5);
}

// Anything in any order for hours: cables, silence, wrong readings, the
// temperature, starts in the middle. Then a quiet moment, and all is as it
// should be. Neither the limits nor the guards are ever left.
static void anything() {
    static int most;
    int offs = 0, rested = 0;
    for (uint32_t seed = 0; seed < 60; ++seed) {
        fresh(seed + 100);
        w->batMv = 3300 + (float)(dice() % 400);
        w->drainMvPerH = 50 + (float)(dice() % 400);
        most = seed % 3 ? 400 : 3000;
        for (int turn = 0; turn < 4 && !w->dead; ++turn) {
            start(1200 + (int)(dice() % 2400), [](int s) {
                static int next = 0;
                if (s < next) return;
                next = s + 1 + (int)(dice() % (dice() % 4 ? 5 : most));   // in fast series, or a while
                switch (dice() % 12) {
                    case 0: case 1: plug(true); break;
                    case 2: plug(false); break;
                    case 3: case 4: case 5: unplug(); break;
                    case 6: w->silent = (int)(dice() % 3 * 60); break;
                    case 7: w->wrong = (int)(dice() % 2 * 4); break;
                    case 8: w->silentNow = !w->silentNow && dice() % 2; break;
                    case 9: w->tempC = (float)(dice() % 90) - 10; break;
                    case 10: racing = !racing; break;
                    case 11: w->silent = w->wrong = 0, w->silentNow = false; break;
                }
            }, dice() % 3 ? 0 : 1 + (int)(dice() % 5000));
        }
        rested += w->restS > 0;
        offs += w->dead;
        CHECK(!w->overLimit && !w->restedOnCable);
        if (w->dead) {
            CHECK(w->batMv < 3310);   // not for a reading that was wrong
            continue;
        }
        w->silent = w->wrong = 0, w->silentNow = false;
        w->tempC = 45;
        w->batMv = 3700, w->chargedCold = w->restS = w->strayBits = 0;
        unplug();
        start(1000, nullptr);
        CHECK(!w->dead && w->restS > 90);
        plug(true);
        start(30, nullptr);
        CHECK(chargesNow() && input());
        w->tempC = 0;
        start(30, nullptr);
        CHECK(!w->chargedCold);
    }
    printf("  hours of anything, 60 times: %d were cut off, %d rested\n", offs, rested);
    CHECK(offs > 5 && offs < 55 && rested > 5);
}

int main() {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    w = (World*)mmap(nullptr, sizeof(World), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    rests();
    cutsOff();
    guardsMisread();
    misread();
    turnsOff();
    oneOddRead();
    differing();
    storageFails();
    sleepsAndWakes();
    anything();
    printf("test_power_faults: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
