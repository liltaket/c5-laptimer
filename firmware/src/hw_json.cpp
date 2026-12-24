#include "hw_json.h"

#include <string.h>

#include "text_out.h"

namespace hw {
namespace {

// JSON objects: the names, and the commas between them.
struct Writer : TextOut {
    bool first = true;
    Writer(char* out, size_t cap) : TextOut{out, cap} {}
    void key(const char* k) { add("%s\"%s\":", first ? "" : ",", k), first = false; }
    void open(const char* k) {
        if (k) key(k);
        add("{");
        first = true;
    }
    void close() {
        add("}");
        first = false;
    }
    void boolean(const char* k, bool v) { key(k), add("%s", v ? "true" : "false"); }
    void num(const char* k, long long v) { key(k), add("%lld", v); }
    void num(const char* k, const Opt<int>& v) {
        if (v.known) num(k, v.value);
        else key(k), add("null");
    }
    void num(const char* k, const Opt<uint32_t>& v) {
        if (v.known) num(k, (long long)v.value);
        else key(k), add("null");
    }
    void boolean(const char* k, const Opt<bool>& v) {
        if (v.known) boolean(k, v.value);
        else key(k), add("null");
    }
    void real(const char* k, const Opt<float>& v, int decimals) {
        key(k);
        if (v.known) add("%.*f", decimals, (double)v.value);
        else add("null");
    }
    // Empty or null: JSON null.
    void str(const char* k, const char* v) {
        key(k);
        if (!v || !*v) return add("null");
        add("\"");
        for (const char* p = v; *p && !full; ++p) {
            unsigned char c = (unsigned char)*p;
            if (c == '"' || c == '\\') add("\\%c", c);
            else if (c < 0x20) add("\\u%04x", c);
            else add("%c", c);
        }
        add("\"");
    }
};

float cleanCoord(float v) { return v > -0.00005f && v < 0.00005f ? 0.0f : v; }

const char* chargeName(Charge c) {
    switch (c) {
        case Charge::None: return "none";
        case Charge::Pre: return "pre";
        case Charge::Fast: return "fast";
        case Charge::Done: return "done";
        default: return nullptr;
    }
}

const char* sourceName(Source s) {
    switch (s) {
        case Source::Poe: return "poe";
        case Source::Usb: return "usb";
        case Source::Battery: return "battery";
        default: return nullptr;
    }
}

}  // namespace

const char* const kGnssNames[kGnssCount] = {"gps", "gal", "bds", "qzss", "glo"};

const char* setupName(GpsSetup s) {
    switch (s) {
        case GpsSetup::Pending: return "pending";
        case GpsSetup::Ok: return "ok";
        case GpsSetup::Rejected: return "rejected";
        case GpsSetup::NoAnswer: return "no_answer";
        case GpsSetup::NoData: return "no_data";
        case GpsSetup::Asleep: return "asleep";
        default: return nullptr;
    }
}

GpsBrief brief(const Gps& g) {
    GpsBrief b;
    if (g.setup == GpsSetup::Unknown || g.setup == GpsSetup::Asleep) return b;
    b.fix = g.fix;
    b.sats.set(g.sats);
    b.inView = g.inView;
    bool heard = g.nmeaAgeMs.known && g.nmeaAgeMs.value <= kGpsSilentMs;
    if (heard) b.receiver = g.setup == GpsSetup::Pending ? GpsReceiver::Setup : GpsReceiver::Ok;
    else if (g.setup == GpsSetup::NoData || g.nmeaAgeMs.known) b.receiver = GpsReceiver::Silent;
    else b.receiver = GpsReceiver::Setup;
    if (g.fix && g.latDeg.known && g.lonDeg.known) {
        b.latDeg = g.latDeg;
        b.lonDeg = g.lonDeg;
    }
    return b;
}

size_t formatGps(const GpsBrief& g, char* out, size_t cap) {
    static const char* const kReceiver[] = {nullptr, "ok", "setup", "silent"};
    Writer w(out, cap);
    w.open(nullptr);
    w.boolean("fix", g.fix);
    w.num("sats", g.sats);
    w.num("in_view", g.inView);
    w.str("receiver", kReceiver[(int)g.receiver]);
    if (g.fix && g.latDeg.known && g.lonDeg.known) {
        Opt<float> lat, lon;
        lat.set(cleanCoord(g.latDeg.value));
        lon.set(cleanCoord(g.lonDeg.value));
        w.real("lat", lat, 4);
        w.real("lon", lon, 4);
    }
    w.close();
    return w.length();
}

size_t formatSaving(const SavingSettings& v, char* out, size_t cap) {
    Writer w(out, cap);
    w.open(nullptr);
    w.boolean("rest", v.rest);
    w.num("rest_min", (long long)v.restMin);
    w.num("looks_per_s", (long long)v.looksPerS);
    w.boolean("eth_off", v.ethOff);
    w.boolean("gps_sleep", v.gpsSleep);
    w.close();
    return w.length();
}

size_t formatPower(const Power& p, char* out, size_t cap) {
    Writer w(out, cap);
    w.open(nullptr);
    w.num("poe_mv", p.poeMv);
    w.num("vbus_mv", p.vbusMv);
    w.num("sys_mv", p.sysMv);
    w.boolean("battery", p.battery);
    w.num("bat_mv", p.batMv);
    w.num("bat_pct", p.batPct);
    w.str("charge", chargeName(p.charge));
    w.num("charge_ma", p.chargeMa);
    w.str("source", sourceName(p.source));
    w.num("faults", p.faults);
    w.boolean("low", p.low);
    w.boolean("turning_off", p.turningOff);
    w.real("temp_c", p.tempC, 1);
    w.boolean("cold", p.cold);
    w.boolean("hot", p.hot);
    w.boolean("throttled", p.throttled);
    w.real("ts_pct", p.tsPct, 1);
    w.open("settings");
    w.boolean("charge", p.settings.charge);
    w.num("max_ma", p.settings.maxMa);
    w.num("full_mv", p.settings.fullMv);
    w.close();
    w.close();
    return w.length();
}

size_t formatBattery(const Power* p, char* out, size_t cap) {
    Writer w(out, cap);
    const auto told = [&](bool v) {
        Opt<bool> o;
        if (p) o.set(v);
        return o;
    };
    w.boolean("battery", p ? p->battery : Opt<bool>());
    w.num("bat_pct", p ? p->batPct : Opt<int>());
    w.str("charge", p ? chargeName(p->charge) : nullptr);
    w.str("source", p ? sourceName(p->source) : nullptr);
    w.boolean("low", told(p && p->low));
    w.boolean("turning_off", told(p && p->turningOff));
    return w.length();
}

size_t formatPart(const Snapshot& s, int part, char* out, size_t cap) {
    Writer w(out, cap);
    w.first = part == 0;   // the parts are one object
    switch (part) {
        case 0: {
            w.open(nullptr);
            w.key("power");
            w.wrote(formatPower(s.power, w.at(), w.room()));
            break;
        }
        case 1: {
            const Gps& g = s.gps;
            w.open("gps");
            w.boolean("fix", g.fix);
            w.num("sats", g.sats);
            w.num("in_view", g.inView);
            w.open("in_view_by");
            for (int i = 0; i < kGnssCount; ++i) w.num(kGnssNames[i], g.inViewBy[i]);
            w.close();
            w.str("utc", g.utc);
            w.num("pps", (long long)g.pps);
            w.num("pps_age_ms", g.ppsAgeMs);
            w.real("ppm", g.ppm, 2);
            w.num("nmea_age_ms", g.nmeaAgeMs);
            w.num("bad_sentences", (long long)g.badSentences);
            w.num("baud", (long long)g.baud);
            w.str("setup", setupName(g.setup));
            if (g.fix && g.latDeg.known && g.lonDeg.known) {
                Opt<float> lat, lon;
                lat.set(cleanCoord(g.latDeg.value));
                lon.set(cleanCoord(g.lonDeg.value));
                w.real("lat", lat, 4);
                w.real("lon", lon, 4);
            }
            w.close();
            break;
        }
        case 2: {
            const Lora& l = s.lora;
            w.open("lora");
            w.boolean("present", l.present);
            w.str("state", l.state);
            w.num("freq_mhz", l.freqMhz);
            w.real("noise_dbm", l.noiseDbm, 1);
            w.num("rx_packets", (long long)l.rxPackets);
            w.num("bad_packets", (long long)l.badPackets);
            w.real("last_rssi_dbm", l.lastRssiDbm, 1);
            w.real("last_snr_db", l.lastSnrDb, 1);
            w.num("gate_polls", (long long)l.gatePolls);
            w.boolean("tx_enabled", true);   // the page offers the transmit test by it
            w.str("error", l.error);
            w.close();
            break;
        }
        case 3: {
            const Eth& e = s.eth;
            w.open("eth");
            w.num("speed", e.speed);
            w.str("ip", e.ip);
            w.str("name", e.name);
            w.boolean("direct", e.direct);
            w.num("link_drops", e.linkDrops);
            w.close();
            break;
        }
        case 4: {
            const Sys& y = s.sys;
            w.open("sys");
            w.num("up_s", (long long)y.upS);
            w.num("heap", (long long)y.heap);
            w.num("heap_min", (long long)y.heapMin);
            w.num("heap_dma_largest", (long long)y.heapDmaLargest);
            w.str("fw", y.fw);
            w.str("built", y.built);
            w.str("image", y.image);
            w.str("slot", y.slot);
            w.str("reset", y.reset);
            w.num("scan_per_s", y.scanPerS);
            w.close();
            break;
        }
        case 5: {
            w.key("saving");
            w.wrote(formatSaving(s.saving, w.at(), w.room()));
            w.close();
            break;
        }
        default:
            return 0;
    }
    return w.length();
}

Test parseTest(const char* body, size_t size) {
    // Exactly one member, "what", with a string value; spaces allowed.
    char buf[64];
    if (!body || size >= sizeof buf || memchr(body, 0, size)) return Test::Invalid;
    memcpy(buf, body, size);
    buf[size] = 0;
    const char* p = buf;
    auto space = [&] {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
    };
    auto take = [&](const char* s) {
        size_t n = strlen(s);
        if (strncmp(p, s, n)) return false;
        p += n;
        return true;
    };
    space();
    if (!take("{")) return Test::Invalid;
    space();
    if (!take("\"what\"")) return Test::Invalid;
    space();
    if (!take(":")) return Test::Invalid;
    space();
    Test t;
    if (take("\"buzzer\"")) t = Test::Buzzer;
    else if (take("\"leds\"")) t = Test::Leds;
    else if (take("\"lora_tx\"")) t = Test::LoraTx;
    else return Test::Invalid;
    space();
    if (!take("}")) return Test::Invalid;
    space();
    return *p ? Test::Invalid : t;
}

}  // namespace hw
