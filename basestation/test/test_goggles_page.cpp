// The base station's side of test_goggles_page.mjs: carries out what it is told,
// a line each on stdin, with the timer's own passes over the simulated link.
//
//   api <form>            POST /api/goggles, and it must be taken
//   no <form>             the same, and it must be refused with 409
//   run <ms>
//   pass <seat> <doubt>   a pass now
//   round <laps> <mins> <0 by laps | 1 by time> <holeshot> <min lap, tenths>   and its start now
//   stop                  the round
//   seen <k> <text>       what stands in the goggles of the pilot with the UID 2,0,0,0,0,k
//   line <i> <text>       "lines" of the i-th pilot: this text, and it was sent
#include <stdio.h>
#include <string.h>

#include "goggles_base.h"

int main() {
    Base b;
    b.run(500);   // the timer's clock is then at 51500
    char line[400];
    unsigned at = 0;
    while (!fails && fgets(line, sizeof line, stdin)) {
        ++at;
        line[strcspn(line, "\n")] = 0;
        char* rest = strchr(line, ' ');
        rest = rest ? (*rest = 0, rest + 1) : line + strlen(line);
        unsigned p[5] = {};
        const std::string what = line;
        if (what == "api") b.api("POST", rest);
        else if (what == "no") b.api("POST", rest, 409);
        else if (what == "run") b.run((uint32_t)atol(rest));
        else if (what == "stop") b.t.session.stop(b.timerNow());
        else if (what == "pass" && sscanf(rest, "%u %u", p, p + 1) == 2) b.pass(p[0], p[1]);
        else if (what == "round" && sscanf(rest, "%u %u %u %u %u", p, p + 1, p + 2, p + 3, p + 4) == 5) {
            racelogic::Format f;
            f.laps = (uint8_t)p[0], f.mins = (uint8_t)p[1], f.endBy = p[2] ? racelogic::EndBy::Time : racelogic::EndBy::Laps;
            f.holeshot = p[3], f.minLapDs = (uint16_t)p[4];
            CHECK(b.t.session.setFormat(f) && b.t.session.start(b.timerNow(), 0));
        } else if (what == "seen" && sscanf(rest, "%u", p) == 1) {
            const char* text = strchr(rest, ' ') + 1;
            SAME(b.seen((uint8_t)p[0]), *text ? std::string("4:") + text : "");
        } else if (what == "line" && sscanf(rest, "%u", p) == 1) {
            std::string all = b.api("GET", "");
            size_t from = all.find("\"lines\":[");
            for (unsigned i = 0; i < p[0] && from != std::string::npos; ++i) from = all.find("],[", from + 1);
            size_t open = from == std::string::npos ? from : all.find("[\"", from), shut = open == std::string::npos ? open : all.find('"', open + 2);
            CHECK(shut != std::string::npos);
            if (shut == std::string::npos) break;
            SAME(all.substr(open + 2, shut - open - 2), strchr(rest, ' ') + 1);
            CHECK(all.compare(shut, 6, "\",null"));
        } else {
            ++fails;
            printf("FAIL not known: %s %s\n", line, rest);
        }
    }
    if (fails) printf("at line %u\n", at);
    printf("test_goggles_page: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
