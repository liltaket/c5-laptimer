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

int Gate::api(const char* method, const char* path, const char* form, bool usb, bool trial, bool sim, uint32_t nowMs, char* out, size_t cap, size_t* len) {
    const auto is = [&](const char* p) { return !strcmp(path, p); };
    const bool post = !strcmp(method, "POST");
    // Without the link: neither a broken one nor a race to start, and no
    // flash written, which would hold the sticks up.
    if (sim && (is("/api/state") || is("/api/cmd") || is("/api/timers") || (post && (is("/api/ota") || is("/api/pair") || is("/api/laps"))))) {
        *len = (size_t)snprintf(out, cap, "{\"ok\":false,\"sim\":true,\"error\":\"the base station is a simulator's game controller now and has no "
                                          "link to the timer: turn that off first\"}");
        return 503;
    }
    if (is("/api/pair")) {
        const char* hold = nullptr;
        if (updater.active()) hold = "an update is running";
        else if (updater.away(nowMs)) hold = "the timer is still in update mode";   // it refuses to forget the pair there
        else if (trial) hold = "the base station has just been updated: in half a minute";
        return pairs.api(method, form, usb, hold, nowMs, out, cap, len);
    }
    if (is("/api/timers") && !post) return crew.api(out, cap, len, nowMs);
    // Pairing has the radio: a round would start long after it was asked for.
    // Or on another timer, the one being forgotten.
    if ((pairs.active() || pairs.forgetting()) && post && (is("/api/ota") || is("/api/cmd") || is("/api/laps"))) {
        *len = (size_t)snprintf(out, cap, "{\"ok\":false,\"error\":\"a timer is being %s\"}", pairs.active() ? "paired" : "forgotten");
        return 400;
    }
    if (is("/api/ota")) return updater.api(method, form, nowMs, out, cap, len);
    char id[9] = "";
    if ((is("/api/state") || is("/api/cmd")) && (!strncmp(form, "timer=", 6) || strstr(form, "&timer="))) {
        Link* other = formText(form, "timer", id, sizeof id) && strlen(id) == 8 ? crew.of((uint32_t)strtoul(id, nullptr, 16)) : nullptr;
        const char* why = !other ? "no such timer is followed now" : post && other != &link && updater.active() ? "an update is running" : nullptr;
        if (!why) return other->api(method, path, form, nowMs, out, cap, len);
        *len = (size_t)snprintf(out, cap, "{\"ok\":false,\"error\":\"%s\"}", why);
        return 400;
    }
    return link.api(method, path, form, nowMs, out, cap, len);
}

const char* Gate::simAgainst(bool ownUpdate, uint32_t nowMs) const {
    if (const char* race = link.raceHold(nowMs)) return race;
    if (link.linkUp(nowMs) && link.roundOn()) return "a round is staged or runs: stop it first";
    if (updater.active()) return "the timer's update is running";
    if (pairs.active()) return "a timer is being paired: finish or cancel that first";
    if (pairs.forgetting()) return "a timer is being forgotten: try again in a moment";
    if (pairs.taking()) return "a timer is being taken back: wait for that or cancel it first";
    return ownUpdate ? "the base station is changing its own firmware: try again in a minute" : nullptr;
}

}  // namespace base
