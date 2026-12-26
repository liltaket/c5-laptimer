// A timer whose W5500 does not start (src/eth.cpp, webui.cpp, ntp.cpp), against a chip
// that never answers: settings still come in as the base station sends them,
// and each later try gives its memory back. The idle task never runs here, as
// on a timer that scans: a task that deletes itself keeps its stack.
// And safe mode, which ends by itself whatever the cable does.
#include "ethernet_stub.h"

#pragma GCC diagnostic ignored "-Wformat-security"   // statusPage()'s lines without a number
#include "eth.cpp"
#include "form.h"
#include "ntp.cpp"
#include "webui.cpp"

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static int64_t nowUs = 1000000;
int64_t esp_timer_get_time() { return nowUs; }
static void (*meanwhile)() = nullptr;   // what happens while the watch task sleeps
void vTaskDelay(TickType_t ms) {
    nowUs += (int64_t)ms * 1000;
    if (meanwhile) meanwhile();
}
// The watchdog over the watch task: when it was fed.
static bool watched = false;
static int64_t fedUs = 0;
int esp_task_wdt_add(TaskHandle_t) { return watched = true, fedUs = nowUs, ESP_OK; }
int esp_task_wdt_reset() { return fedUs = nowUs, ESP_OK; }
struct Restarted {};
struct TooLong {};
void esp_restart() { throw Restarted(); }

// The memory in use, and what holds it.
static long used = 0;
static bool noMemory = false, chipAnswers = false, driverStarts = true;
constexpr long kTcb = 350, kMac = 6500, kPhy = 100, kDriver = 200, kServer = 9000;
struct Task { void (*run)(void*); long bytes; bool done; };
static std::vector<Task*>& tasks = *new std::vector<Task*>;   // there to the end: what is left in it is no leak of the test
struct Stops {};   // thrown where a task ends or waits for ever
int xTaskCreate(void (*run)(void*), const char* name, int stack, void*, int, TaskHandle_t* out) {
    if (noMemory) return pdFALSE;
    Task* t = new Task{run, stack + kTcb, !strcmp(name, "eth_watch")};   // the watch task is the test
    tasks.push_back(t);
    used += t->bytes;
    if (out) *out = t;
    return pdPASS;
}
void vTaskDelete(TaskHandle_t h) {
    if (!h) throw Stops();   // its stack waits for the idle task
    for (size_t i = 0; i < tasks.size(); ++i)
        if (tasks[i] == h) {
            CHECK(tasks[i]->done);
            used -= tasks[i]->bytes;
            delete tasks[i];
            tasks.erase(tasks.begin() + (long)i);
            return;
        }
    CHECK(!"a task that is there");
}
void vTaskSuspend(TaskHandle_t) { throw Stops(); }
static int runTasks() {
    int ran = 0;
    for (size_t i = 0; i < tasks.size(); ++i) {
        if (tasks[i]->done) continue;
        tasks[i]->done = true;
        ++ran;
        try { tasks[i]->run(nullptr); CHECK(!"a task never returns"); } catch (Stops) {}
    }
    return ran;
}

static bool quiet = false;   // ESP-IDF's own lines
void esp_log_level_set(const char*, esp_log_level_t level) { quiet = level == ESP_LOG_NONE; }
struct Driver {};
static esp_eth_mac_t mac = {[](esp_eth_mac_t*) { used -= kMac; return ESP_OK; }};
static esp_eth_phy_t phy = {[](esp_eth_phy_t*) { used -= kPhy; return ESP_OK; }};
esp_eth_mac_t* esp_eth_mac_new_w5500(const eth_w5500_config_t*, const eth_mac_config_t*) { return used += kMac, &mac; }
esp_eth_phy_t* esp_eth_phy_new_w5500(const eth_phy_config_t*) { return used += kPhy, &phy; }
esp_err_t esp_eth_driver_install(const esp_eth_config_t*, esp_eth_handle_t* out) {
    static Driver d;
    if (!chipAnswers) {
        if (!quiet) ESP_LOGE("w5500.mac", "W5500 version mismatched");
        return ESP_ERR_INVALID_VERSION;
    }
    used += kDriver;
    *out = &d;
    return ESP_OK;
}
esp_err_t esp_eth_start(esp_eth_handle_t) { return driverStarts ? ESP_OK : ESP_FAIL; }
static int servers = 0;
esp_err_t httpd_start(httpd_handle_t* out, const httpd_config_t*) { return *out = &servers, ++servers, used += kServer, ESP_OK; }
esp_err_t httpd_query_key_value(const char* q, const char* key, char* out, size_t n) { return form::text(q, key, out, n) ? ESP_OK : ESP_ERR_NOT_FOUND; }

// The rest of the timer.
static bool racing = false, safe = false;
static int good = 0;
namespace c5lt {
uint16_t bootId() { return 7; }
bool safeMode() { return safe; }
void markGood() { ++good; }
const char* resetReason() { return "power on"; }
size_t logRead(size_t, char*, size_t) { return 0; }
const char* restartSoon() { return nullptr; }
bool restartNow() { return true; }
}
namespace netname {
void get(char* out) { strcpy(out, "c5laptimer"); }
bool set(const char*) { return true; }
void setAddress(uint32_t) {}
}
namespace power {
void snapshot(hw::Power&) {}
hw::PowerSettings getSettings() { return {}; }
bool setSettings(const hw::PowerSettings&) { return true; }
bool turnOff() { return false; }
size_t describe(char*, size_t) { return 0; }
}
namespace gps {
void snapshot(hw::Gps&) {}
bool toUtcUs(int64_t, int64_t*, uint32_t*) { return false; }
size_t describe(char*, size_t) { return 0; }
}
namespace saving {
hw::SavingSettings get() { return {}; }
bool set(const hw::SavingSettings&) { return true; }
plan::Parts parts() { return {}; }
}
namespace leds {
void pass(uint8_t) {}
void test() {}
Settings get() { return {}; }
bool set(const Settings&, bool) { return true; }
void setUpdating(bool) {}
}
namespace laprftcp {
bool clientConnected() { return false; }
size_t describe(char*, size_t) { return 0; }
}
namespace lora { bool guest() { return false; } }
namespace otaesp { bool linkConfirmed() { return false; } }
namespace laplog {
laps::Saved saved() { return {}; }
int before(laps::Place*, laps::Record*) { return 0; }
void clear(laps::Place) {}
void told(const laps::Record&) {}
}
namespace modelog { bool answer(long, modejson::Out&) { return true; } }
namespace timing {
bool raceRunning() { return racing; }
uint32_t sampleCount() { return 0; }
bool scanning() { return true; }
const char* scanStateName() { return "on"; }
void findChannel(bool) {}
find::View channelFound() { return {}; }
void listen(bool) {}
who::View whoFlies() { return {}; }
size_t describe(char*, size_t) { return 0; }
}
namespace race {
const char* start(int32_t, bool, uint8_t) { return nullptr; }
bool stop(const uint32_t*) { return true; }
bool clear() { return true; }
bool setFormat(const racelogic::Format&) { return true; }
racelogic::Format format() { return {}; }
uint8_t lapRFRace() { return 0; }
const char* underWay() { return nullptr; }
void snapshot(uint8_t* state, uint32_t* startMs) { *state = 0, *startMs = 0; }
void view(View& v) { v = {}; }
}
namespace hwapi { void registerHandlers(httpd_handle_t) {} }
namespace ledlab { void registerHandlers(httpd_handle_t) {} }
namespace pairapi { void registerHandlers(httpd_handle_t) {} }

static size_t lines(const char* part) {
    size_t n = 0;
    for (const std::string& l : logged()) n += l.find(part) != std::string::npos;
    return n;
}

// What the LoRa task does with a base station's commands (src/lora.cpp).
static void settings() {
    struct : laprf::Port {
        bool write(const uint8_t*, size_t) override { return true; }
        void frequencies(const uint16_t*) override {}
    } port;
    laprf::Core core(port);
    detect::Detector detector;
    CHECK(webui::queueSlot(2, true, 5800, 1700, -1));
    detect::Change c = {};
    c.seat = -1;
    c.has = detect::Change::kDrop;
    c.drop = 300;
    CHECK(webui::queueChange(c));
    CHECK(webui::drain(core, detector, (uint64_t)nowUs));
    CHECK(core.seatInfo(2).enabled && core.seatInfo(2).frequency == 5800);
    webui::publish(core, detector, (uint64_t)nowUs);
    laprf::SeatInfo seats[laprf::kSeats];
    detect::Common common;
    detect::SeatView views[laprf::kSeats];
    bool current = false;
    CHECK(webui::seatSnapshot(seats, &current) && current && seats[2].frequency == 5800);
    CHECK(webui::detectSnapshot(&common, views, &current) && current && common.drop == 300);
}

// A guest's turn in between, all in the queue at once: what was asked before it
// is the owner's, and the guest's last change is not.
static void guest() {
    struct : laprf::Port {
        uint8_t kept[laprf::kStoredConfigurationSize] = {};
        bool write(const uint8_t*, size_t) override { return true; }
        void frequencies(const uint16_t*) override {}
        bool loadConfiguration(uint8_t* data, size_t size) override { return memcpy(data, kept, size), true; }
        bool saveConfiguration(const uint8_t* data, size_t size) override { return memcpy(kept, data, size), true; }
    } port;
    laprf::Core core(port), again(port);
    detect::Detector detector;
    laprf::SeatInfo seats[laprf::kSeats];
    bool current = false;
    detect::Change c = {};
    c.seat = -1;
    c.has = detect::Change::kDrop;
    c.drop = 300;
    CHECK(webui::queueChange(c) && webui::queueSlot(2, true, 5800, 1700, -1) && webui::queueGuest(true));
    CHECK(webui::drain(core, detector, (uint64_t)nowUs));
    c.drop = 500;
    CHECK(webui::queueSlot(2, true, 5880, 1000, -1) && webui::queueChange(c));
    CHECK(webui::seatSnapshot(seats, &current) && !current);
    CHECK(webui::drain(core, detector, (uint64_t)nowUs));
    CHECK(core.seatInfo(2).frequency == 5880 && detector.common().drop == 500);
    c.drop = 600;
    CHECK(webui::queueSlot(2, true, 5917, 1000, -1) && webui::queueChange(c) && webui::queueGuest(false));
    CHECK(webui::queueGuest(false) && !webui::queueGuest(false));   // the queue is full
    CHECK(webui::drain(core, detector, (uint64_t)nowUs));
    webui::publish(core, detector, (uint64_t)nowUs);
    CHECK(webui::seatSnapshot(seats, &current) && current && seats[2].frequency == 5800 && seats[2].threshold == 1700);
    CHECK(detector.common().drop == 300);
    again.begin((uint64_t)nowUs, true, 5658);
    CHECK(again.seatInfo(2).enabled && again.seatInfo(2).frequency == 5800 && again.seatInfo(2).threshold == 1700);
}

// The watch task's step, until `tries` more tries have been made.
static void retry(int tries) {
    for (int made = 0, steps = 0; made < tries && steps < 2000000; ++steps) {
        eth::retryStep(nowUs);
        nowUs += 500000;
        made += runTasks();
    }
    eth::retryStep(nowUs);   // what the last one leaves
}

static void deadChip() {
    eth::begin();
    CHECK(eth::failed() && !servers);
    CHECK(lines("W5500 does not answer on SPI") == 1);
    settings();
    guest();
    retry(2);
    const long after = used;
    const size_t said = logged().size();
    const int64_t from = nowUs;
    retry(98);
    CHECK(used == after);
    CHECK(tasks.size() == 1);   // the watch task
    CHECK(logged().size() == said);
    CHECK(lines("W5500 does not answer on SPI") == 1 && lines("w5500.mac") == 1);
    CHECK(nowUs - from > 90 * ethpower::Retry::kLastGapUs);   // seldom, in the end
    settings();
}

static void otherFaults() {
    // Not in a race.
    racing = true;
    for (int i = 0; i < 5000; ++i, nowUs += 500000) eth::retryStep(nowUs);
    CHECK(tasks.size() == 1);
    racing = false;
    // Another reason is told, and that once.
    noMemory = true;
    for (int i = 0; i < 5000; ++i, nowUs += 500000) eth::retryStep(nowUs);
    CHECK(lines("no memory to start Ethernet again") == 1);
    noMemory = false;
    // The chip answers, but its driver does not start; then all is well.
    chipAnswers = true, driverStarts = false;
    retry(3);
    CHECK(lines("driver did not start") == 1 && eth::failed());
    const long driver = used;
    driverStarts = true;
    retry(1);
    CHECK(!eth::failed() && servers == 1 && lines("up after all") == 1 && !quiet);
    CHECK(used == driver + kServer && tasks.size() == 1);
    for (int i = 0; i < 5000; ++i, nowUs += 500000) eth::retryStep(nowUs);
    CHECK(servers == 1 && tasks.size() == 1);
}

// The time server is asked in a task of its own too, now and then for ever.
static void timeServer() {
    const long before = used;
    int asked = 0;
    for (int steps = 0; asked < 100 && steps < 2000000; ++steps, nowUs += 500000) {
        ntp::step(nowUs, 0x0100A8C0);
        asked += runTasks();
    }
    ntp::step(nowUs, 0x0100A8C0);
    CHECK(asked == 100 && used == before && tasks.size() == 1);
}

// The timer in safe mode from its start, for a day at most: the minutes until
// it restarts by itself, into a normal start. step: what the cable and whoever
// uses the page do, every half second.
static double safeFor(void (*step)()) {
    safe = true;
    nowUs = 0, good = 0, watched = false;
    eth::linkUp = eth::haveIp = eth::uploading = eth::direct = false;
    eth::driverUp = eth::serverUp = true;
    eth::startFailed = false;
    eth::ip = {};
    eth::dhcpMode = {};
    meanwhile = step;
    double minutes = -1;
    try {
        eth::watchTask(nullptr);
    } catch (Restarted) {
        minutes = (double)nowUs / 60e6;
        CHECK(good == 1);   // the next start is a normal one
        CHECK(watched && nowUs - fedUs < 1000000);
    } catch (TooLong) {}
    meanwhile = nullptr;
    safe = false;
    return minutes;
}
static int64_t second() {
    if (nowUs > 86400 * 1000000LL) throw TooLong();
    return nowUs / 1000000;
}
static void plug(bool in) {
    if (in != eth::linkUp) eth::onEthEvent(nullptr, ETH_EVENT, in ? ETHERNET_EVENT_CONNECTED : ETHERNET_EVENT_DISCONNECTED, nullptr);
}
static void address() {
    ip_event_got_ip_t e = {};
    e.ip_info.ip.addr = 0x0500A8C0;
    if (!eth::haveIp) eth::onGotIp(nullptr, IP_EVENT, IP_EVENT_ETH_GOT_IP, &e);
}
static void open(esp_err_t (*page)(httpd_req_t*)) {
    httpd_req_t r = {};
    page(&r);
}

static void safeModeEnds() {
    const auto about = [](double got, double want) {
        if (got < want - 0.1 || got > want + 0.1) printf("safe mode ended after %.1f min, not %.1f\n", got, want);
        return got >= want - 0.1 && got <= want + 0.1;
    };
    // No cable: nobody can reach it.
    CHECK(about(safeFor([] { second(); }), 10));
    // On a network from its first minute.
    CHECK(about(safeFor([] { if (second() >= 60) plug(true), address(); }), 11));
    // A link, but no address: the network's server is known, and gives none.
    CHECK(about(safeFor([] { second(), plug(true), eth::dhcpMode.otherServer(); }), 10));
    // The web server did not start.
    CHECK(about(safeFor([] { second(), plug(true), address(), eth::serverUp = false; }), 10));
    // A cable that lets go now and then.
    CHECK(about(safeFor([] { second() % 300 < 5 ? plug(false) : (plug(true), address()); }), 10));
    // Somebody reads the log at 9 min: ten more from then. And at every
    // minute: there is an end to that too.
    CHECK(about(safeFor([] { plug(true), address(); if (second() == 540) open(eth::logPage); }), 19));
    CHECK(about(safeFor([] { plug(true), address(); if (second() % 60 == 0) open(eth::statusPage); }), 30));
    // An upload is not cut off, unless it never comes to an end.
    CHECK(about(safeFor([] { plug(true), address(); eth::uploading = second() >= 1790 && second() < 1900; if (second() < 1790 && second() % 60 == 0) open(eth::updatePage); }), 1900 / 60.0));
    CHECK(about(safeFor([] { second(), plug(true), address(), eth::uploading = true; }), 40));
}

int main() {
    deadChip();
    otherFaults();
    timeServer();
    safeModeEnds();
    printf("test_no_ethernet: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
