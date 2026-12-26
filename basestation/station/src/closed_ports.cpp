#include "closed_ports.h"

#include "lwip/priv/tcp_priv.h"
#include "lwip/tcpip.h"

namespace {

// In lwIP's task. One that still has a socket (callback_arg) is left alone.
void releaseOld(void*) {
    constexpr u32_t kTicks = 1000 / TCP_SLOW_INTERVAL;
    for (tcp_pcb *p = tcp_tw_pcbs, *next; p; p = next) {
        next = p->next;
        if (!p->callback_arg && tcp_ticks - p->tmr > kTicks) tcp_abort(p);   // sends nothing for one that has ended
    }
}

}  // namespace

void closedPorts::release() {
    tcpip_try_callback(releaseOld, nullptr);   // no room in its queue: at the next call
}
