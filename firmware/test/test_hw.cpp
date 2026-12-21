// GET /api/hw's JSON and POST /api/hw/test's body (src/hw_json.cpp).
#include <stdio.h>
#include <string.h>

#include <string>

#include "hw_json.h"

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static std::string json(const hw::Snapshot& s, size_t cap = hw::kPartCap) {
    std::string all;
    char buf[hw::kPartCap];
    for (int part = 0; part < hw::kParts; ++part) {
        size_t n = hw::formatPart(s, part, buf, cap);
        if (!n) return "(part " + std::to_string(part) + " did not fit)";
        all.append(buf, n);
    }
    return all;
}

static void allKnown() {
    hw::Snapshot s;
    s.power.poeMv.set(46100);
    s.power.vbusMv.set(5200);
    s.power.sysMv.set(2304);
    s.power.charge = hw::Charge::None;
    s.power.source = hw::Source::Poe;
    s.power.faults.set(0);
    s.gps.nmeaAgeMs.set(100);
    s.gps.baud = 38400;
    s.gps.setup = hw::GpsSetup::Pending;
    s.lora.present = true;
    s.lora.state = "rx";
    s.lora.freqMhz = 2479;
    s.lora.noiseDbm.set(-105.5f);
    s.lora.txEnabled = true;
    s.eth.speed.set(100);
    strcpy(s.eth.ip, "192.168.1.244");
    strcpy(s.eth.name, "001");
    s.sys.upS = 227;
    s.sys.heap = 28340;
    s.sys.heapMin = 19664;
    s.sys.heapDmaLargest = 21504;
    strcpy(s.sys.fw, "1.2.3-laprf.eth.2");
    strcpy(s.sys.built, "Dec 19 2026 20:11:55");
    strcpy(s.sys.image, "9f3a61c0");
    strcpy(s.sys.slot, "ota_1");
    s.sys.reset = "restart";
    s.sys.scanPerS.set(1000);
    s.saving.rest = false;
    s.saving.restMin = 30;
    s.saving.looksPerS = 2;
    s.saving.gpsSleep = false;
    const char* expected =
        "{\"power\":{\"poe_mv\":46100,\"vbus_mv\":5200,\"sys_mv\":2304,\"battery\":null,\"bat_mv\":null,\"bat_pct\":null,"
        "\"charge\":\"none\",\"charge_ma\":null,\"source\":\"poe\",\"faults\":0,\"low\":false,\"turning_off\":false,"
        "\"temp_c\":null,\"cold\":false,\"hot\":false,\"throttled\":false,\"ts_pct\":null,\"settings\":{\"charge\":true,\"max_ma\":1024,\"full_mv\":4208}},"
        "\"gps\":{\"fix\":false,\"sats\":0,\"in_view\":null,"
        "\"in_view_by\":{\"gps\":null,\"gal\":null,\"bds\":null,\"qzss\":null,\"glo\":null},"
        "\"utc\":null,\"pps\":0,\"pps_age_ms\":null,\"ppm\":null,\"nmea_age_ms\":100,\"bad_sentences\":0,"
        "\"baud\":38400,\"setup\":\"pending\"},"
        "\"lora\":{\"present\":true,\"state\":\"rx\",\"freq_mhz\":2479,\"noise_dbm\":-105.5,\"rx_packets\":0,"
        "\"bad_packets\":0,\"last_rssi_dbm\":null,\"last_snr_db\":null,\"gate_polls\":0,\"tx_enabled\":true,\"error\":null},"
        "\"eth\":{\"speed\":100,\"ip\":\"192.168.1.244\",\"name\":\"001\",\"direct\":false,\"link_drops\":0},"
        "\"sys\":{\"up_s\":227,\"heap\":28340,\"heap_min\":19664,\"heap_dma_largest\":21504,"
        "\"fw\":\"1.2.3-laprf.eth.2\",\"built\":\"Dec 19 2026 20:11:55\",\"image\":\"9f3a61c0\",\"slot\":\"ota_1\",\"reset\":\"restart\","
        "\"scan_per_s\":1000},"
        "\"saving\":{\"rest\":false,\"rest_min\":30,\"looks_per_s\":2,\"eth_off\":true,\"gps_sleep\":false}}";
    std::string got = json(s);
    CHECK(got == expected);
    if (got != expected) printf("got      %s\nexpected %s\n", got.c_str(), expected);

    // With a fix and a battery.
    s.gps.fix = true;
    s.gps.sats = 9;
    s.gps.inView.set(21);
    s.gps.inViewBy[hw::kGps].set(9);
    s.gps.inViewBy[hw::kGlonass].set(12);
    s.gps.badSentences = 3;
    s.gps.setup = hw::GpsSetup::NoAnswer;
    strcpy(s.gps.utc, "2026-12-19T20:11:55Z");
    s.gps.pps = 300;
    s.gps.ppsAgeMs.set(250);
    s.gps.ppm.set(-4.987f);
    s.gps.latDeg.set(59.91386f);
    s.gps.lonDeg.set(10.75224f);
    s.power.batMv.set(3844);
    s.power.batPct.set(50);
    s.power.charge = hw::Charge::Fast;
    s.power.low = true;
    s.power.chargeMa.set(950);
    s.power.turningOff = true;
    s.power.settings = {false, 512, 4096};
    s.power.battery.set(true);
    s.power.tempC.set(4.25f);
    s.power.cold = true;
    s.power.tsPct.set(48.9f);
    s.lora.lastRssiDbm.set(-90.25f);
    s.lora.error = "BUSY stuck high";
    got = json(s);
    CHECK(got.find("\"gps\":{\"fix\":true,\"sats\":9,\"in_view\":21,"
                   "\"in_view_by\":{\"gps\":9,\"gal\":null,\"bds\":null,\"qzss\":null,\"glo\":12},"
                   "\"utc\":\"2026-12-19T20:11:55Z\",\"pps\":300,\"pps_age_ms\":250,\"ppm\":-4.99,") != std::string::npos);
    CHECK(got.find("\"bad_sentences\":3,\"baud\":38400,\"setup\":\"no_answer\",\"lat\":59.9139,\"lon\":10.7522}") !=
          std::string::npos);
    CHECK(got.find("\"bat_mv\":3844,\"bat_pct\":50,\"charge\":\"fast\"") != std::string::npos);
    CHECK(got.find("\"charge_ma\":950,") != std::string::npos);
    CHECK(got.find("\"battery\":true,\"bat_mv\":3844,") != std::string::npos);
    CHECK(got.find("\"low\":true,\"turning_off\":true,\"temp_c\":4.2,\"cold\":true,\"hot\":false,\"throttled\":false,\"ts_pct\":48.9,\"settings\":{\"charge\":false,\"max_ma\":512,\"full_mv\":4096}}") !=
          std::string::npos);
    CHECK(got.find("\"last_rssi_dbm\":-90.2,") != std::string::npos ||
          got.find("\"last_rssi_dbm\":-90.3,") != std::string::npos);
    CHECK(got.find("\"error\":\"BUSY stuck high\"") != std::string::npos);
}

static void nothingKnown() {
    hw::Snapshot s;   // as at boot, safe mode, or with parts missing
    std::string got = json(s);
    CHECK(got.find("\"power\":{\"poe_mv\":null,\"vbus_mv\":null,\"sys_mv\":null,\"battery\":null,\"bat_mv\":null,\"bat_pct\":null,"
                   "\"charge\":null,\"charge_ma\":null,\"source\":null,\"faults\":null,\"low\":false,"
                   "\"turning_off\":false,\"temp_c\":null,\"cold\":false,\"hot\":false,\"throttled\":false,\"ts_pct\":null,\"settings\":{\"charge\":true,\"max_ma\":1024,\"full_mv\":4208}}") !=
          std::string::npos);
    CHECK(got.find("\"lora\":{\"present\":false,\"state\":\"off\",\"freq_mhz\":0,\"noise_dbm\":null") !=
          std::string::npos);
    CHECK(got.find("\"eth\":{\"speed\":null,\"ip\":null,\"name\":null,") != std::string::npos);
    CHECK(got.find("\"in_view\":null,") != std::string::npos);
    CHECK(got.find("\"bad_sentences\":0,\"baud\":0,\"setup\":null}") != std::string::npos);
    CHECK(got.find("\"reset\":null,\"scan_per_s\":null},") != std::string::npos);
    CHECK(got.find("\"saving\":{\"rest\":true,\"rest_min\":15,\"looks_per_s\":4,\"eth_off\":true,\"gps_sleep\":true}}") !=
          std::string::npos);   // the defaults
}

static std::string gpsJson(const hw::Gps& g) {
    char out[128];
    size_t n = hw::formatGps(hw::brief(g), out, sizeof out);
    return std::string(out, n);
}

static void gpsBrief() {
    hw::Gps g;   // not running
    CHECK(gpsJson(g) == "{\"fix\":false,\"sats\":null,\"in_view\":null,\"receiver\":null}");
    g.setup = hw::GpsSetup::Pending;   // just started: nothing heard yet
    CHECK(gpsJson(g) == "{\"fix\":false,\"sats\":0,\"in_view\":null,\"receiver\":\"setup\"}");
    g.nmeaAgeMs.set(200);
    CHECK(gpsJson(g) == "{\"fix\":false,\"sats\":0,\"in_view\":null,\"receiver\":\"setup\"}");
    g.setup = hw::GpsSetup::Ok;
    g.inView.set(12);
    CHECK(gpsJson(g) == "{\"fix\":false,\"sats\":0,\"in_view\":12,\"receiver\":\"ok\"}");
    g.fix = true;
    g.sats = 9;
    CHECK(gpsJson(g) == "{\"fix\":true,\"sats\":9,\"in_view\":12,\"receiver\":\"ok\"}");
    g.latDeg.set(59.91386f);
    g.lonDeg.set(10.75224f);
    CHECK(gpsJson(g) == "{\"fix\":true,\"sats\":9,\"in_view\":12,\"receiver\":\"ok\",\"lat\":59.9139,\"lon\":10.7522}");
    // Coordinates near zero do not emit -0.0000.
    g.latDeg.set(-0.00001f);
    g.lonDeg.set(-0.00001f);
    CHECK(gpsJson(g) == "{\"fix\":true,\"sats\":9,\"in_view\":12,\"receiver\":\"ok\",\"lat\":0.0000,\"lon\":0.0000}");
    // Coordinates are omitted when fix is lost.
    g.fix = false;
    CHECK(gpsJson(g) == "{\"fix\":false,\"sats\":9,\"in_view\":12,\"receiver\":\"ok\"}");
    g.fix = true;
    g.setup = hw::GpsSetup::Rejected;   // still sends: works
    CHECK(hw::brief(g).receiver == hw::GpsReceiver::Ok);
    g.nmeaAgeMs.set(hw::kGpsSilentMs + 1);
    CHECK(hw::brief(g).receiver == hw::GpsReceiver::Silent);
    g.setup = hw::GpsSetup::Pending;   // went quiet and is set up again: still silent
    CHECK(hw::brief(g).receiver == hw::GpsReceiver::Silent);
    g.nmeaAgeMs = hw::Opt<uint32_t>();
    g.setup = hw::GpsSetup::NoData;    // never heard at either baud rate
    CHECK(hw::brief(g).receiver == hw::GpsReceiver::Silent);
    g.setup = hw::GpsSetup::Asleep;    // the timer rests: not running, not silent
    g.fix = true;
    CHECK(hw::brief(g).receiver == hw::GpsReceiver::Unknown && !hw::brief(g).fix && !hw::brief(g).sats.known);
    CHECK(!strcmp(hw::setupName(hw::GpsSetup::Asleep), "asleep"));
}

static void escapingAndLimits() {
    hw::Snapshot s;
    strcpy(s.sys.fw, "a\"b\\c\x01");
    std::string got = json(s);
    CHECK(got.find("\"fw\":\"a\\\"b\\\\c\\u0001\"") != std::string::npos);

    // Every field at its longest still fits each part in kPartCap.
    hw::Snapshot big;
    big.power.poeMv.set(-2147483647), big.power.vbusMv.set(-2147483647), big.power.sysMv.set(-2147483647);
    big.power.batMv.set(-2147483647), big.power.batPct.set(-2147483647), big.power.faults.set(-2147483647);
    big.power.chargeMa.set(-2147483647);
    big.power.battery.set(false);
    big.power.tempC.set(-99999.9f), big.power.tsPct.set(-99999.9f);
    big.power.cold = big.power.turningOff = big.power.low = true;
    big.power.settings = {false, 65535, 65535};
    big.power.charge = hw::Charge::Done;
    big.power.source = hw::Source::Battery;
    big.gps.sats = -2147483647;
    big.gps.inView.set(-2147483647);
    for (auto& v : big.gps.inViewBy) v.set(-2147483647);
    big.gps.badSentences = big.gps.baud = 4294967295u;
    big.gps.setup = hw::GpsSetup::NoAnswer;
    memset(big.gps.utc, '"', sizeof big.gps.utc - 1);
    big.gps.pps = 4294967295u;
    big.gps.ppsAgeMs.set(4294967295u), big.gps.nmeaAgeMs.set(4294967295u);
    big.gps.ppm.set(-99999.99f);
    big.gps.fix = true;
    big.gps.latDeg.set(-90.0f), big.gps.lonDeg.set(-180.0f);
    big.lora.state = "error";
    big.lora.freqMhz = -2147483647;
    big.lora.noiseDbm.set(-999.9f), big.lora.lastRssiDbm.set(-999.9f);
    big.lora.rxPackets = 4294967295u;
    big.lora.error = "transmit power outside the limits";
    big.eth.speed.set(-2147483647);
    memset(big.eth.ip, '"', sizeof big.eth.ip - 1);
    memset(big.eth.name, '"', sizeof big.eth.name - 1);
    big.eth.linkDrops = -2147483647;
    big.sys.upS = big.sys.heap = big.sys.heapMin = big.sys.heapDmaLargest = 4294967295u;
    memset(big.sys.fw, '"', sizeof big.sys.fw - 1);
    memset(big.sys.built, '"', sizeof big.sys.built - 1);
    memset(big.sys.image, '"', sizeof big.sys.image - 1);
    memset(big.sys.slot, '"', sizeof big.sys.slot - 1);
    big.sys.reset = "deep sleep wake-up";
    big.sys.scanPerS.set(4294967295u);
    got = json(big);
    CHECK(got.find("did not fit") == std::string::npos);
    if (got.find("did not fit") != std::string::npos) printf("%s\n", got.c_str());
    char buf[1024];
    for (int part = 0; part < hw::kParts; ++part) printf("  part %d: longest %u bytes of %u\n", part,
        (unsigned)hw::formatPart(big, part, buf, sizeof buf), (unsigned)hw::kPartCap);
    CHECK(got.front() == '{' && got.back() == '}');

    // A part that does not fit is refused whole, never cut short.
    char small[40];
    CHECK(hw::formatPart(s, 0, small, sizeof small) == 0);
    CHECK(hw::formatPart(s, 5, small, sizeof small) == 0);
    CHECK(hw::formatPart(s, -1, small, sizeof small) == 0);
    CHECK(hw::formatPart(s, 0, small, 0) == 0);
}

static void testRequests() {
    auto parse = [](const char* b) { return hw::parseTest(b, strlen(b)); };
    CHECK(parse("{\"what\":\"buzzer\"}") == hw::Test::Buzzer);
    CHECK(parse("{\"what\":\"leds\"}") == hw::Test::Leds);
    CHECK(parse(" { \"what\" : \"lora_tx\" } \n") == hw::Test::LoraTx);
    CHECK(parse("") == hw::Test::Invalid);
    CHECK(parse("{}") == hw::Test::Invalid);
    CHECK(parse("{\"what\":\"Buzzer\"}") == hw::Test::Invalid);
    CHECK(parse("{\"what\":\"buzzer\",\"x\":1}") == hw::Test::Invalid);
    CHECK(parse("{\"what\":\"buzzer\"}x") == hw::Test::Invalid);
    CHECK(parse("{\"what\":\"lora_tx_cw\"}") == hw::Test::Invalid);
    CHECK(parse("{\"what\":buzzer}") == hw::Test::Invalid);
    CHECK(hw::parseTest(nullptr, 0) == hw::Test::Invalid);
    std::string longBody = "{\"what\":\"leds\"}" + std::string(100, ' ');
    CHECK(parse(longBody.c_str()) == hw::Test::Invalid);   // over 63 bytes
    const char nul[] = "{\"what\":\"leds\"}\0junk";
    CHECK(hw::parseTest(nul, sizeof nul - 1) == hw::Test::Invalid);
}

int main() {
    allKnown();
    nothingKnown();
    gpsBrief();
    escapingAndLimits();
    testRequests();
    printf("test_hw: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
