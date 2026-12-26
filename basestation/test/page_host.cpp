// The base station's API behind a small web server on this computer: its own
// code, from the answers of station/src/main.cpp (page_host.py cuts them out)
// down to the link, over test_pairs.cpp's simulated air to three timers with
// the timer's own code, and a friend's base station if one is asked for. test_mock.py compares the page's mock server with it,
// and the page's random presses run against it (firmware/webui-dev/
// test_callouts.mjs, DONGLE=1).
//
//   page_host <port> [fly]   fly: one timer is near, and each is flown over
//
// GET /mock/do?... and POST /mock/... change what is around it.
#define main test_pairs_main
#include "test_pairs.cpp"
#undef main

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include <signal.h>

#include <sstream>

#include "../../firmware/src/origin.h"
#include "../../firmware/src/text_out.h"
#include "dongle_number.h"
#include "held_answers.h"
#include "kept.h"
#include "sim_mode.h"

// ---- a timer that does what it is told, with a race session of its own
struct Flyer : Timer {
    racelogic::Session session;
    std::vector<racelogic::Round> held;
    gate::Slot seats[gate::kSeats];
    hw::PowerSettings power;
    hw::SavingSettings saving;
    detect::Common how;
    FakeFlash lapFlash{8}, modeFlash{8};
    laps::Store lapStore, modeStore;
    bool finding = false, listening = false;
    uint32_t findFrom = 0;
    uint16_t passNo = 0;
    uint32_t restartAt = 0;
    bool there = true, flies = false;
    uint32_t nextLap[gate::kSeats] = {};
    explicit Flyer(uint32_t i) : Timer(i) {
        for (FakeFlash* f : {&lapFlash, &modeFlash}) {
            laps::Store& st = f == &lapFlash ? lapStore : modeStore;
            CHECK(st.begin(*f, rnd()));
            while (st.wantsErase(3) && st.eraseOne()) {}
        }
        Timer::laps = &lapStore, Timer::modes = &modeStore;
        batPct = 80;
        for (unsigned s = 0; s < 4; ++s) seats[s].on = true, seats[s].mhz = (uint16_t)(5658 + 37 * s), seats[s].threshold = 2300;
        for (unsigned s = 4; s < gate::kSeats; ++s) seats[s].mhz = (uint16_t)(5658 + 37 * s), seats[s].threshold = 2300;
        noteStart(0);
    }
    void noteStart(uint32_t at) {   // a mode record for this start
        modes::Now n;
        n.battery.mv = 3850, n.battery.pct = 64, n.battery.haveTemp = true, n.battery.tempC = 29;
        n.mode = modes::Mode::Awake, n.why = modes::Why::Start;
        modeStore.write(modes::record(laps::Kind::Mode, boot, at, n));
        modeStore.write(modes::record(laps::Kind::Battery, boot, at + 500, n));
    }
    void again(uint32_t at, uint16_t number = 0) {   // it starts anew
        if (number) boot = (uint16_t)(number - 1);
        start(at);
        session = racelogic::Session(), passNo = 0;
        noteStart(at);
    }
    bool execute(const gate::Poll& q, gate::Refusal& why) override {
        using gate::Refusal;
        switch (q.cmd) {
        case gate::kCmdRaceStart: {
            uint16_t delay;
            const uint8_t n = gate::raceStartFinalLaps(q);
            if (!gate::raceStartDelay(q, &delay)) why = Refusal::BadArgs;
            else if (!session.start(now, delay, n != 0, n)) why = session.busy() ? Refusal::RoundOn : Refusal::BadArgs;
            return true;
        }
        case gate::kCmdRaceFormat: {
            racelogic::Format f;
            if (!gate::raceFormatArgs(q, f)) why = Refusal::BadArgs;
            else if (!session.setFormat(f)) why = Refusal::RoundOn;
            return true;
        }
        case gate::kCmdRaceClear:
            if (!session.clear()) why = Refusal::RoundOn;
            return true;
        case gate::kCmdRaceStop: {
            uint32_t s;
            if (gate::raceStopStart(q, &s) && session.anotherRound(s)) why = Refusal::AnotherRound;
            else session.stop(now);
            return true;
        }
        case gate::kCmdSetSlot: {
            gate::SetSlot a;
            if (!gate::setSlotArgs(q, a)) why = Refusal::BadArgs;
            else seats[a.seat].on = a.on, seats[a.seat].mhz = a.mhz, seats[a.seat].threshold = a.threshold;
            return true;
        }
        case gate::kCmdDetect:
        case gate::kCmdCalibrate: {
            detect::Change c;
            if (!gate::detectChange(q, c)) why = Refusal::BadArgs;
            else if (c.notInRace() && session.busy()) why = Refusal::RoundOn;
            else if (c.calibrate && c.step != detect::Step::Cancel && how.mode != detect::Mode::Tuned) why = Refusal::NotTuned;
            else if (!c.calibrate) {
                if (c.has & c.kMode) how.mode = c.mode;
                if (c.has & c.kDrop) how.drop = c.drop;
                if (c.has & c.kLinked) how.linked = c.linked;
                if (c.has & c.kSens) how.set.sens = c.sens;
                if (c.has & c.kAdapt) how.set.adapt = c.adapt;
            }
            return true;
        }
        case gate::kCmdFind: finding = q.args[0] != 0, findFrom = now; return true;
        case gate::kCmdListen: listening = q.args[0] != 0; return true;
        case gate::kCmdPower: if (!gate::powerArgs(q, power)) why = Refusal::BadArgs; return true;
        case gate::kCmdSaving: if (!gate::savingArgs(q, saving)) why = Refusal::BadArgs; return true;
        case gate::kCmdTime: if (gate::timeArgs(q, &date)) ++told; return true;
        case gate::kCmdPowerOff: return true;
        case gate::kCmdRestart: if (session.busy()) why = Refusal::RoundOn; else restartAt = now + 1000; return true;
        default: return true;
        }
    }
    gate::State state() override {
        gate::State s = Timer::state();
        session.step(now, rnd(), false);
        held.clear();
        for (unsigned i = 0; i < session.roundCount(); ++i) held.push_back(session.round(i));
        s.session.state = session.state(), s.session.format = session.format(), s.session.nextMs = session.nextMs();
        s.session.count = (unsigned)held.size(), s.session.rounds = held.data(), s.session.changes = session.changes(), s.session.id = session.id();
        s.race = race(), s.raceStartMs = session.current() ? session.current()->startMs : 0;
        s.power.settings = power, s.power.batMv.set(3900);
        s.power.tempC.set(31), s.power.charge = hw::Charge::None, s.power.chargeMa.set(0), s.power.faults.set(0);
        s.saving = saving;
        s.receiverStopped.set(false);
        s.seatsOn = 0;
        for (unsigned i = 0; i < gate::kSeats; ++i) {
            s.slots[i] = seats[i];
            s.levels[i] = seats[i].on ? 700 : 0;
            if (seats[i].on) s.seatsOn |= (uint8_t)(1u << i);
        }
        detect::SeatView v[gate::kSeats] = {};
        for (unsigned i = 0; i < gate::kSeats; ++i) {
            v[i].set = how.set, v[i].state = seats[i].on ? detect::SeatState::Ok : detect::SeatState::Off;
            v[i].enter = seats[i].threshold, v[i].exit = v[i].enter - how.drop, v[i].atThreshold = true, v[i].floor = 650, v[i].peak = 3000;
        }
        s.detectCurrent = true, s.detect = gate::packDetect(how, v);
        if (finding && now - findFrom > 20000) finding = false;
        if (finding) s.find.state = find::State::Searching, s.find.left = (uint8_t)(20 - (now - findFrom) / 1000);
        s.heard.works = true, s.heard.on = listening;
        return s;
    }
    uint8_t race() const {
        return session.state() == racelogic::State::Staging ? gate::kRaceStaging : session.busy() ? gate::kRaceRunning : gate::kRaceStopped;
    }
    bool racing() override { return session.busy(); }
    void stopRound() override { session.stop(now); }
    uint8_t round() override { return race(); }
    void pass(unsigned seat, uint32_t at, uint16_t peak = 3000) {
        if (!seats[seat].on) return;
        session.step(at, rnd(), false);
        station->addPass((uint8_t)seat, at, peak, seats[seat].mhz);
        ++passNo;
        lapStore.write(laps::passRecord(boot, passNo, (uint8_t)seat, at, peak, seats[seat].mhz));
        session.pass(seat, at);
    }
    void live(uint32_t at) {
        if (restartAt && at >= restartAt) restartAt = 0, again(at);
        if (at % 10) return;
        session.step(at, rnd(), false);
        for (unsigned s = 0; flies && s < gate::kSeats; ++s)
            if (at >= nextLap[s]) {
                if (nextLap[s]) pass(s, at);
                nextLap[s] = at + 9000 + 700 * s + rnd() % 4000;
            }
    }
};

// ---- the dongle
struct Dongle {
    World w;
    std::vector<std::unique_ptr<Flyer>> all;
    Set* set = nullptr;
    Set* friends = nullptr;   // a second one, Alex's, from when it is first asked for
    FakeFlash keptFlash{8};
    std::unique_ptr<kept::Kept> kept;
    goggles::Goggles goggles;
    goggles::Settings gogglesStored;
    struct Keep : course::Board::Keep {
        Dongle& d;
        explicit Keep(Dongle& o) : d(o) {}
        void* take(size_t n) override { return malloc(n); }
        const char* save(const char* text) override { return d.kept->set("course", text, d.w.now); }
    } keep{*this};
    std::unique_ptr<course::Board> course;
    void begin() {   // as setup() has it
        kept.reset(new kept::Kept);
        CHECK(kept->begin(&keptFlash, rnd(), rnd()));
        course.reset(new course::Board(keep));
        static char text[kept::kValueLen + 1];
        const char* why;
        const int n = kept->get("course", text, &why);
        if (n >= 0) CHECK(course->restore(text, (size_t)n));
        set->link->setModem("c5-gate-modem 7 radio 0, 2482000 kHz, SF10 406 kHz wide, -8 dBm");
    }
    void restart() {
        course.reset();
        set->start(w.now);
        begin();
    }
    void run(uint32_t ms) {   // as radioStep() has it, after the link
        for (const uint32_t end = w.now + ms; w.now < end;) {
            for (auto& t : all) t->live(w.now);
            w.step();
            if (w.now % 1000 == 0) set->link->noise(-105, -98, w.now);
            goggles.follow(*set->link, w.now);
            course->follow(*set->link, set->pairs->inUse(), goggles.settings().minLapMs, goggles.settings().maxLapMs, w.now);
            for (unsigned i = 0; i < base::Crew::kOthers; ++i)
                if (const base::Link* other = set->crew->link(i)) course->followOther(*other, set->crew->id(i), w.now);
            if (w.now % 100 == 0) kept->tick(w.now, !set->link->raceHold(w.now) && !set->crew->raceHold(w.now));
        }
    }
    void here() {
        w.timers.clear();
        for (auto& t : all)
            if (t->there) w.timers.push_back(t.get());
    }
};
static Dongle* dongle;
static volatile sig_atomic_t ends = 0;

// ---- what main.cpp's functions have around them
struct String : std::string {
    String() {}
    String(const char* s) : std::string(s ? s : "") {}
    String(const std::string& s) : std::string(s) {}
    explicit String(uint32_t n) : std::string(std::to_string(n)) {}
};
struct Fd {
    int fd;
    explicit Fd(int f) : fd(f) {}
    ~Fd() { close(fd); }
};
struct NetworkClient {
    std::shared_ptr<Fd> fd;
    bool connected() const {
        char c;
        const ssize_t n = fd ? recv(fd->fd, &c, 1, MSG_PEEK | MSG_DONTWAIT) : 0;
        return n > 0 || (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK));
    }
};
enum { HTTP_GET, HTTP_POST };
#define PROGMEM
struct Web {
    NetworkClient now;
    int how = HTTP_GET;
    String path, extra;
    std::vector<std::pair<String, String>> fields, heads;
    int method() const { return how; }
    String uri() const { return path; }
    int args() const { return (int)fields.size(); }
    String argName(int i) const { return fields[i].first; }
    String arg(int i) const { return fields[i].second; }
    String arg(const char* name) const {
        for (auto& f : fields) if (f.first == name) return f.second;
        return String();
    }
    bool hasArg(const char* name) const {
        for (auto& f : fields) if (f.first == name) return true;
        return false;
    }
    String header(const char* name) const {
        for (auto& f : heads) if (!strcasecmp(f.first.c_str(), name)) return f.second;
        return String();
    }
    String hostHeader() const { return header("Host"); }
    NetworkClient& client() { return now; }
    void sendHeader(const char* k, const String& v) { extra += std::string(k) + ": " + v + "\r\n"; }
    void out(int status, const char* type, const char* p, size_t n) {
        std::string s = "HTTP/1.1 " + std::to_string(status) + " x\r\nContent-Type: " + type + "\r\nContent-Length: " + std::to_string(n) + "\r\n" + extra + "Connection: close\r\n\r\n";
        s.append(p, n);
        extra.clear();
        for (size_t at = 0; at < s.size();) {
            const ssize_t k = ::send(now.fd->fd, s.data() + at, s.size() - at, MSG_NOSIGNAL);
            if (k > 0) { at += (size_t)k; continue; }
            if (k < 0 && errno == EAGAIN) { pollfd p{now.fd->fd, POLLOUT, 0}; if (poll(&p, 1, 1000) == 1) continue; }
            break;
        }
        shutdown(now.fd->fd, SHUT_WR);
    }
    void send(int status, const char* type = "text/plain", const String& body = String()) { out(status, type, body.data(), body.size()); }
    void send_P(int status, const char* type, const char* p, size_t n) { out(status, type, p, n); }
    bool between() const { return true; }
    template <typename Answer>
    void answer(const NetworkClient& c, Answer f) { now = c, extra.clear(), f(), now = NetworkClient(); }
};
static Web web;
static base::HeldAnswers<NetworkClient> held;
static char answer[16384];
struct Shared { Shared() {} ~Shared() {} };
static bool simWanted = false, simOn = false;
static uint32_t simPressedUs = 0;
static sim::Choice simChoice;
static uint32_t modemKhz = 0;
static bool modemConfigured = true;
struct ModemRadio { int dbm; };
static ModemRadio kModemRadio{-8};
static uint32_t millis() { return dongle->w.now; }
static int64_t esp_timer_get_time() { return dongle->w.now * 1000ll; }
struct Restarts {};
[[noreturn]] static void esp_restart() { throw Restarts(); }
struct { void printf(const char*, ...) {} } Serial;
struct Prefs {
    size_t putBytes(const char*, const void* p, size_t n) { return memcpy(&dongle->gogglesStored, p, n), n; }
} prefs;
constexpr char kGogglesKey[] = "goggles";
static void md5(const uint8_t* d, size_t n, uint8_t* out) { uint64_t h = 1469598103934665603ull; for (size_t i = 0; i < n; ++i) h = (h ^ d[i]) * 1099511628211ull; memcpy(out, &h, 8), memcpy(out + 8, &h, 8); }
namespace goggleRadio { static goggles::Radio state() { goggles::Radio r; r.on = true; return r; } }
namespace simUsb {
static sim::Pad pad;
static bool has = true;
static bool controller() { return has; }
static bool on() { return simOn; }
static void forget() {}
static void keep(const sim::Choice&) {}
static bool keepController(bool k) { return has = k, true; }
static void resetNumbers() {}
static void follow(const sim::Choice&, const goggles::Uid&, uint32_t) {}
static const sim::Pad& look(sim::View* v) { v->usb = true; return pad; }
[[noreturn]] static void restartInto(const sim::Choice&) { esp_restart(); }
}
namespace ownNumber {
static uint8_t number = 1, stored = 1;
static uint8_t get() { return number; }
static bool keep(uint8_t n) { return stored = n, true; }
}
// These four are only as self_flash.cpp and the others write them.
namespace usbNet { static void describe(char* o, size_t n) { snprintf(o, n, "null"); } }
namespace usbGuard { static void describe(char* o, size_t n) { snprintf(o, n, "null"); } }
namespace laprfGate { static void describe(char* o, size_t n) { snprintf(o, n, "null"); } }
namespace lastStart { static size_t describe(uint32_t, char* o, size_t n) { return (size_t)snprintf(o, n, "null"); } }
namespace selfFlash { static void describe(bool waits, char* o, size_t n) { snprintf(o, n, "{\"version\":\"1.0.0\",\"id\":\"0011223344556677\",\"on_trial\":false,\"protocol\":%u,\"beside\":true,\"waits\":%s,\"refused\":null}", (unsigned)gate::kProtocol, waits ? "true" : "false"); } }
static struct { bool waits() const { return false; } } turn;
static bool haveStore = false;
static struct { size_t capacity() const { return 0; } } package;
static void taskStacks(TextOut&) {}
static bool ownUpdate() { return false; }

static int sharedLock;
#define pdMS_TO_TICKS(x) (x)
#define pdTRUE 1
static int xSemaphoreTake(int, int) { return 1; }
static void xSemaphoreGive(int) {}
static base::Gate gateNow() { return dongle->set->gate(); }
#define gate gateNow()
#define station (*dongle->set->link)
#define updater (*dongle->set->updater)
#define pairs (*dongle->set->pairs)
#define crew (*dongle->set->crew)
#define goggleLaps dongle->goggles
#define keptItems (*dongle->kept)
#define courseBoard (*dongle->course)
namespace {
#include "main_part.inc"   // station/src/main.cpp's
}
#undef gate
#undef station
#undef updater
#undef pairs
#undef crew
#undef goggleLaps
#undef keptItems
#undef courseBoard

// ---- the server
static std::string decoded(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); ++i)
        if (s[i] == '%' && i + 2 < s.size()) o += (char)strtol(s.substr(i + 1, 2).c_str(), nullptr, 16), i += 2;
        else o += s[i] == '+' ? ' ' : s[i];
    return o;
}
static void fields(const std::string& q) {
    std::stringstream in(q);
    for (std::string part; std::getline(in, part, '&');) {
        const size_t eq = part.find('=');
        web.fields.push_back({decoded(part.substr(0, eq)), eq == std::string::npos ? String() : String(decoded(part.substr(eq + 1)))});
    }
}
static double wall() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static double aheadMs = 0;   // simulated beside real time
static void quick(uint32_t ms) { dongle->run(ms), aheadMs += ms; }

// What a friend's base station does, called Alex: adds timer n as its owner, uses it as a guest,
// takes its own back, gives another's back, runs a round or stops it, is switched off or on.
static std::string friendDoes(const std::string& what, Flyer& t) {
    Dongle& d = *dongle;
    if (!d.friends) d.friends = &d.w.add(), d.w.post(*d.friends, "do=owner&name=Alex");
    Set& s = *d.friends;
    const auto asks = [&](const char* path, const char* form) {
        static char out[16384];
        size_t len = 0;
        s.gate().api("POST", path, form, s.trial, s.sim, d.w.now, out, sizeof out, &len);
        return std::string(out, len).find("\"ok\":true") != std::string::npos;
    };
    const uint32_t was = d.w.now;
    bool ok = true;
    if (what == "own") ok = d.w.pair(s, t), d.w.post(s, "do=cancel");
    else if (what == "use") ok = d.w.visit(s, t);
    else if (what == "take") ok = asks("/api/pair", "do=take");
    else if (what == "leave") ok = asks("/api/pair", "do=forget");
    else if (what == "start") ok = asks("/api/cmd", "cmd=start&delay=0");
    else if (what == "stop") ok = asks("/api/cmd", "cmd=stop");
    else if (what == "off") d.w.leaves(s);
    else if (what == "on") s.sim = false;
    else return "own, use, take, leave, start, stop, off or on";
    aheadMs += d.w.now - was;
    return ok ? "ok" : "refused";
}
// ?run=ms, pair=<n>, use=<n>, pass=<seat>&timer=<n>[&ago=ms][&doubt=1], boot=<number>&timer=<n>, there=0|1&timer=<n>, flies=0|1, restart=1, sim=0|1, friend=<what>[&timer=<n>]
static void restartNow() {   // as esp_restart() does
    saveKept();
    ownNumber::number = ownNumber::stored;
    dongle->restart();
}
static void simFollows() {   // as simHasBoard() has it
    Set& s = *dongle->set;
    if (simWanted && !s.sim) {
        if (s.sending) return;
        s.link->radioLeaves(), s.crew->radioLeaves(dongle->w.now), s.sim = true, simOn = true;
    }
    if (!simWanted && s.sim) s.sim = false, simOn = false;
    try { simStep(dongle->w.now); }
    catch (Restarts&) { restartNow(), simDue = false, s.sim = simOn = simWanted = simInto; }
    try { numberStep(dongle->w.now); }
    catch (Restarts&) { restartNow(), numberDue = false, s.sim = simOn = simWanted = false; }
}
// What the page's random test does to its mock, as far as it can happen here.
static void asMock() {
    const auto is = [](const char* k, const char* v) { return web.arg(k) == v; };
    const std::string what = web.path.substr(6);
    Dongle& d = *dongle;
    Set& s = *d.set;
    Flyer* use = d.all[0].get();
    for (auto& t : d.all) if (t->id == s.link->timerId()) use = t.get();
    if (what == "station" && is("restart", "1")) restartNow(), s.sim = simOn = simWanted = false;
    if (what == "link") { for (auto& t : d.all) t->there = is("up", "0") ? t.get() != use && t->there : t.get() == use || s.link->timerId(); d.here(); }
    if (what == "rest") use->resting = is("on", "1");
    if (what == "kept" && is("wipe", "1")) d.keptFlash = FakeFlash(8), d.course.reset(), d.begin();
    if (what == "kept" && is("restart", "1")) restartNow(), s.sim = simOn = simWanted = false;
    if (what == "sim" && web.hasArg("on")) simWanted = is("on", "1");
    if (what == "flood" || what == "pass") {
        std::stringstream in(web.arg("seat"));
        for (std::string x; std::getline(in, x, ',');) use->pass((unsigned)atoi(x.c_str()), d.w.now - (uint32_t)atoi(web.arg("ago").c_str()));
    }
    if (what == "pair" && is("scene", "many")) {
        for (auto& t : d.all) t->there = true;
        d.here();
        const uint32_t was = d.w.now;
        for (auto& t : d.all) if (!d.w.pair(s, *t)) fprintf(stderr, "not paired\n");
        d.w.post(s, "do=use&id=A1B2C3D4");
        d.run(5000);
        aheadMs += d.w.now - was;
    }
    web.send(200, "text/plain", "ok");
}
static void control() {
    const auto num = [](const char* k) { return strtoul(web.arg(k).c_str(), nullptr, 0); };
    Dongle& d = *dongle;
    Set& s = *d.set;
    Flyer& t = *d.all[web.hasArg("timer") ? num("timer") : 0];
    std::string say = "ok";
    if (web.hasArg("pair")) {
        Flyer& p = *d.all[num("pair")];
        const uint32_t was = d.w.now;
        const bool in = d.w.pair(s, p);
        aheadMs += d.w.now - was;
        say = in ? "paired" : "not paired";
    }
    if (web.hasArg("friend")) say = friendDoes(web.arg("friend"), t);
    if (web.hasArg("boot")) t.again(d.w.now, (uint16_t)num("boot"));
    if (web.hasArg("there")) t.there = num("there"), d.here();
    if (web.hasArg("flies")) for (auto& f : d.all) f->flies = num("flies");
    if (web.hasArg("pass")) t.pass((unsigned)num("pass"), d.w.now - (uint32_t)num("ago"), web.hasArg("doubt") ? 3000 | laprf::kDoubt : 3000);
    if (web.hasArg("sim")) simWanted = num("sim"), simFollows();
    if (web.hasArg("trial")) s.trial = num("trial");
    if (web.hasArg("lights")) t.noLights = num("lights");
    if (web.hasArg("restart")) restartNow();
    if (web.hasArg("run")) quick((uint32_t)num("run"));
    if (web.hasArg("truth")) {   // what each timer has
        std::string o = "[";
        char b[240];
        for (auto& f : d.all) {
            snprintf(b, sizeof b, "%s{\"id\":\"%08lX\",\"boot\":%u,\"now\":%lu,\"passes\":%u,\"rounds\":%u,\"race\":%u,\"saved\":%u,\"there\":%s}", o.size() > 1 ? "," : "", (unsigned long)f->id, f->boot, (unsigned long)d.w.now, f->passNo, f->session.roundCount(), f->race(), f->lapStore.passes(), f->there ? "true" : "false");
            o += b;
        }
        say = o + "]";
    }
    web.send(200, "application/json", say[0] == '[' ? say : "\"" + say + "\"");
}

static void serve(const std::string& head, const std::string& body) {
    std::stringstream in(head);
    std::string how, url, line;
    in >> how >> url;
    std::getline(in, line);
    web.fields.clear(), web.heads.clear(), web.extra.clear();
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t c = line.find(':');
        if (c != std::string::npos) web.heads.push_back({line.substr(0, c), line.substr(line.find_first_not_of(' ', c + 1) == std::string::npos ? line.size() : line.find_first_not_of(' ', c + 1))});
    }
    const size_t q = url.find('?');
    web.path = decoded(url.substr(0, q));
    web.how = how == "POST" ? HTTP_POST : HTTP_GET;
    if (q != std::string::npos) fields(url.substr(q + 1));
    if (how == "POST") {
        // As the library's: a form's fields are taken apart, all else is "plain".
        if (!strncasecmp(web.header("Content-Type").c_str(), "application/x-www-form-urlencoded", 33)) fields(body);
        else if (!body.empty()) web.fields.push_back({"plain", body});
    }
    if (web.path == "/mock/do") return control();
    if (!web.path.compare(0, 6, "/mock/")) return asMock();
    if (web.path == "/api/state" && web.how == HTTP_GET) return serveState();
    if (web.path == "/api/kept") return serveKept();
    // POST alone has a handler for /api/cmd, GET alone for the state: onNotFound is the same function.
    serveApi();
}

int main(int argc, char** argv) {
    signal(SIGPIPE, SIG_IGN);
    signal(SIGTERM, [](int) { ends = 1; });
    const int port = argc > 1 ? atoi(argv[1]) : 8099;
    static Dongle d;
    dongle = &d;
    for (uint32_t id : {0xA1B2C3D4u, 0x00E5F607u, 0x5C5C5C5Cu}) d.all.emplace_back(new Flyer(id));
    if (argc > 2) for (auto& f : d.all) f->flies = true, f->there = f == d.all[0];   // for the page: one timer near, and they are flown over
    d.here();
    d.set = &d.w.add();
    d.begin();
    const int l = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(l, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    sockaddr_in a{};
    a.sin_family = AF_INET, a.sin_port = htons((uint16_t)port), a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(l, (sockaddr*)&a, sizeof a) || listen(l, 64)) return perror("listen"), 1;
    struct In { NetworkClient c; std::string got; };
    std::vector<In> waits;
    const double from = wall() - d.w.now;
    for (;;) {
        std::vector<pollfd> p{{l, POLLIN, 0}};
        for (In& i : waits) p.push_back({i.c.fd->fd, POLLIN, 0});
        poll(p.data(), p.size(), 2);
        if (ends) {
            return fails != 0;
        }
        const double due = wall() - from + aheadMs;
        if (due > d.w.now) d.run((uint32_t)(due - d.w.now));
        if (p[0].revents) {
            const int fd = accept4(l, nullptr, nullptr, SOCK_NONBLOCK);
            if (fd >= 0) setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one), waits.push_back({NetworkClient{std::make_shared<Fd>(fd)}, ""});
        }
        for (size_t i = 0; i < waits.size();) {
            In& in = waits[i];
            char b[65536];
            const ssize_t n = recv(in.c.fd->fd, b, sizeof b, 0);
            if (n > 0) in.got.append(b, (size_t)n);
            const bool gone = n == 0 || (n < 0 && errno != EAGAIN);
            const size_t end = in.got.find("\r\n\r\n");
            bool whole = false;
            if (end != std::string::npos) {
                size_t len = 0;
                std::string low = in.got.substr(0, end);
                for (char& c : low) c = (char)tolower(c);
                const size_t at = low.find("content-length:");
                if (at != std::string::npos) len = strtoul(low.c_str() + at + 15, nullptr, 10);
                if (in.got.size() >= end + 4 + len) {
                    whole = true;
                    const In now = in;
                    web.now = now.c;
                    serve(now.got.substr(0, end + 2), now.got.substr(end + 4, len));
                    web.now = NetworkClient();
                }
            }
            if (whole || gone) waits.erase(waits.begin() + (long)i);
            else ++i;
        }
        simFollows();
        answerHeld();
    }
}
