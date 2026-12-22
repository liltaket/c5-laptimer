// Line-oriented host harness for the production LapRF endpoint. Each input
// line is one control operation; emitted LapRF frames and tuning changes are
// returned as TX/F lines, followed by END. No USB or radio is opened.
#include "laprf_usb.h"
#include "threshold_finder.h"

#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {
struct TestPort : laprf::Port {
    std::vector<std::string> events;

    bool write(const uint8_t* data, size_t size) override {
        std::ostringstream line;
        line << "TX";
        for (size_t i = 0; i < size; ++i)
            line << ' ' << std::hex << std::setw(2) << std::setfill('0')
                 << static_cast<unsigned>(data[i]);
        events.push_back(line.str());
        return true;
    }

    void frequencies(const uint16_t* mhz) override {
        std::ostringstream line;
        line << "F";
        for (unsigned i = 0; i < 8; ++i) line << ' ' << mhz[i];
        events.push_back(line.str());
    }
};

bool hexByte(const std::string& token, uint8_t& value) {
    if (token.empty() || token.size() > 2) return false;
    char* end = nullptr;
    const unsigned long parsed = std::strtoul(token.c_str(), &end, 16);
    if (!end || *end || parsed > 255) return false;
    value = static_cast<uint8_t>(parsed);
    return true;
}

void printEvents(const TestPort& port) {
    for (const auto& event : port.events) std::cout << event << '\n';
    std::cout << "END\n" << std::flush;
}
}  // namespace

int main(int argc, char** argv) {
    bool liveTimeMode = false;
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--livetime") liveTimeMode = true;
        else {
            std::cerr << "Usage: laprf_client_harness [--livetime]\n";
            return 2;
        }
    }

    TestPort port;
    TestCore core(port);
    if (liveTimeMode) core.begin(0, true, 5800, 2300, true);
    else core.begin(0);
    port.events.clear();  // Keep startup setup out of the command/reply stream.

    std::string line;
    while (std::getline(std::cin, line)) {
        port.events.clear();
        std::istringstream input(line);
        std::string operation;
        input >> operation;
        bool valid = true;

        if (operation == "feed") {
            uint64_t nowUs = 0;
            input >> nowUs;
            std::string token;
            bool any = false;
            while (input >> token) {
                uint8_t byte = 0;
                if (!hexByte(token, byte)) { valid = false; break; }
                core.feed(byte, nowUs);
                any = true;
            }
            valid = valid && any;
        } else if (operation == "sample") {
            unsigned slot = 0;
            unsigned rssi = 0;
            uint64_t sampleUs = 0;
            valid = static_cast<bool>(input >> slot >> rssi >> sampleUs) &&
                    slot <= 255 && rssi <= 1023;
            if (valid) core.sample(static_cast<uint8_t>(slot),
                                   static_cast<uint16_t>(rssi), sampleUs);
        } else if (operation == "tick") {
            uint64_t nowUs = 0;
            valid = static_cast<bool>(input >> nowUs);
            if (valid) core.tick(nowUs);
        } else if (operation == "decoder_mac") {
            uint8_t mac[6] = {};
            for (auto& byte : mac) {
                std::string token;
                if (!(input >> token) || !hexByte(token, byte)) { valid = false; break; }
            }
            std::string extra;
            if (input >> extra) valid = false;
            if (valid) core.setDecoderId(laprf::decoderIdFromMac(mac));
        } else if (operation == "decoder") {
            unsigned long long id = 0;
            valid = static_cast<bool>(input >> id) && id <= 0xffffffffULL;
            if (valid) core.setDecoderId(static_cast<uint32_t>(id));
        } else {
            valid = false;
        }

        if (!valid) std::cout << "ERR\n";
        printEvents(port);
    }
}
