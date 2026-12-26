#include "gate_api.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace base {

UsbRequest::UsbRequest(char* line) : method(line), path(nullptr), form("") {
    char* to = strchr(line, ' ');
    if (!to) return;
    *to++ = 0;
    path = to;
    char* body = strchr(to, ' ');
    char* query = strchr(to, '?');
    if (query && (!body || query < body)) {
        *query = 0;
        form = query + 1;
        if (body) *body = '&';
    } else if (body) {
        *body = 0;
        form = body + 1;
    }
}

UsbLines::Got UsbLines::add(char c) {
    if (c == '\r') return Got::More;
    if (c != '\n') {
        if (n_ < kMost) text_[n_++] = c;
        else tooLong_ = true;
        return Got::More;
    }
    const Got got = tooLong_ ? Got::TooLong : Got::Line;
    text_[n_] = 0;
    n_ = 0;
    tooLong_ = false;
    return got;
}

namespace {

// The id in timer=, 0 when it is none. False: there is no such field.
bool named(const char* form, uint32_t* id) {
    char text[10];   // one more than an id: a longer one is not cut to one
    if (strncmp(form, "timer=", 6) && !strstr(form, "&timer=")) return false;
    *id = formText(form, "timer", text, sizeof text) && strlen(text) == 8 && strspn(text, "0123456789ABCDEFabcdef") == 8 ? (uint32_t)strtoul(text, nullptr, 16) : 0;
    return true;
}

}  // namespace

int Gate::refuse(const char* why, char* out, size_t cap, size_t* len) const {
    char id[11] = "null";
    if (link.timerId()) snprintf(id, sizeof id, "\"%08lX\"", (unsigned long)link.timerId());
    *len = (size_t)snprintf(out, cap, "{\"ok\":false,\"error\":\"%s\",\"other_timer\":true,\"timer_id\":%s}", why, id);
    return 400;
}

bool Gate::otherTimer(const char* form, char* out, size_t cap, size_t* len) const {
    uint32_t id;
    if (!named(form, &id) || (id && id == link.timerId())) return false;
    refuse("another timer is in use now", out, cap, len);
    return true;
}

int Gate::api(const char* method, const char* path, const char* form, bool trial, bool sim, uint32_t nowMs, char* out, size_t cap, size_t* len) {
    const auto is = [&](const char* p) { return !strcmp(path, p); };
    const bool post = !strcmp(method, "POST");
    // Without the link: neither a broken one nor a race to start, and no
    // flash written, which would hold the sticks up.
    if (sim && (is("/api/state") || is("/api/cmd") || is("/api/timers") || (post && (is("/api/ota") || is("/api/pair") || is("/api/laps"))))) {
        return reply(503, "{\"ok\":false,\"sim\":true,\"error\":\"the base station is a simulator's game controller now and has no "
                                          "link to the timer: turn that off first\"}", out, cap, len);
    }
    if (is("/api/pair")) {
        const char* hold = nullptr;
        if (updater.active()) hold = "an update is running";
        else if (updater.away(nowMs)) hold = "the timer is still in update mode";   // it refuses to forget the pair there
        else if (trial) hold = "the base station has just been updated: in half a minute";
        return pairs.api(method, form, hold, nowMs, out, cap, len);
    }
    if (is("/api/timers") && !post) return crew.api(out, cap, len, nowMs);
    // Pairing has the radio: a round would start long after it was asked for.
    // Or on another timer, the one being forgotten.
    if ((pairs.busy() || pairs.forgetting()) && post && (is("/api/ota") || is("/api/cmd") || is("/api/laps"))) {
        return error(pairs.busy() ? "a timer is being paired" : "a timer is being forgotten", out, cap, len);
    }
    uint32_t id;
    const bool one = named(form, &id);
    if (is("/api/state") || is("/api/cmd")) {
        Link* const to = !one ? &link : id ? crew.of(id) : nullptr;
        if (!to) return refuse("no such timer is followed now", out, cap, len);
        if (post && to != &link && updater.active()) {
            *len = (size_t)snprintf(out, cap, "{\"ok\":false,\"error\":\"an update is running\"}");
            return 400;
        }
        return to->api(method, path, form, nowMs, out, cap, len);
    }
    if (otherTimer(form, out, cap, len)) return 400;
    // What cannot be taken back: a page that does not say for which timer it
    // is may mean one that was in use a moment ago.
    char action[12];
    const bool starts = post && is("/api/ota") && formText(form, "action", action, sizeof action) && !strcmp(action, "start");
    if (post && !one && link.timerId() && (is("/api/laps") || starts))
        return refuse("need timer=<id>: the one meant", out, cap, len);
    if (starts)
        if (const char* race = crew.raceHold(nowMs)) {   // the pieces take the radio for minutes
            *len = (size_t)snprintf(out, cap, "{\"ok\":false,\"error\":\"%s\"}", race);
            return 400;
        }
    if (is("/api/ota")) return updater.api(method, form, nowMs, out, cap, len);
    return link.api(method, path, form, nowMs, out, cap, len);
}

const char* Gate::simAgainst(bool ownUpdate, uint32_t nowMs) const {
    if (const char* race = link.raceHold(nowMs)) return race;
    if (link.linkUp(nowMs) && link.roundOn()) return "a round is staged or runs: stop it first";
    if (const char* race = crew.raceHold(nowMs)) return race;
    if (updater.active()) return "the timer's update is running";
    if (pairs.busy()) return "a timer is being paired: finish or cancel that first";
    if (pairs.forgetting()) return "a timer is being forgotten: try again in a moment";
    if (pairs.stopping()) return "a friend's round is being stopped: wait for that or cancel it first";
    return ownUpdate ? "the base station is changing its own firmware: try again in a minute" : nullptr;
}

}  // namespace base
