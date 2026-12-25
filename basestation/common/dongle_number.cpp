#include "dongle_number.h"

#include "../../firmware/src/form.h"
#include "../../firmware/src/text_out.h"

namespace nr {

Names names(uint8_t number) {
    Names n;
    number = numberFrom(number);
    snprintf(n.address, sizeof n.address, "192.168.%u.1", net(number));
    if (number == 1) snprintf(n.host, sizeof n.host, "laptimer");
    else snprintf(n.host, sizeof n.host, "laptimer-%u", number % 10u);
    snprintf(n.usb, sizeof n.usb, "Lap timer - %s.local", n.host);
    return n;
}

uint8_t readNumber(const char* form) {
    long n;
    return form::integer(form, "number", &n) && n >= 1 && n <= kNumbers ? (uint8_t)n : 0;
}

namespace {
void addOne(TextOut& o, uint8_t number) {
    const Names n = names(number);
    o.add("\"number\":%u,\"address\":\"%s\",\"name\":\"%s.local\"", number, n.address, n.host);
}
}  // namespace

size_t describe(uint8_t number, bool restarting, const char* refused, char* out, size_t cap) {
    TextOut o{out, cap};
    o.add("{");
    addOne(o, number);
    o.add(",\"restarting\":%s,\"refused\":", restarting ? "true" : "false");
    if (refused) o.add("\"%s\"", refused);
    else o.add("null");
    o.add(",\"choices\":[");
    for (uint8_t i = 1; i <= kNumbers; ++i) {
        o.add(i > 1 ? ",{" : "{");
        addOne(o, i);
        o.add("}");
    }
    o.add("]}");
    return o.length();
}

size_t accepted(uint8_t number, bool restarting, char* out, size_t cap) {
    TextOut o{out, cap};
    o.add("{\"ok\":true,\"restarting\":%s,", restarting ? "true" : "false");
    addOne(o, number);
    o.add("}");
    return o.length();
}

}  // namespace nr
