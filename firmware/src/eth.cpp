// W5500 Ethernet, the status page, the log and firmware update over HTTP.
// From the board test firmware (test-firmware/src/eth.cpp and ota.cpp at commit 2b05d58).
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <atomic>

#include "board.h"
#include "boot_policy.h"
#include "ota_esp.h"
#include "c5lt.h"
#include "laprf_tcp.h"
#include "direct_dhcp.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_app_desc.h"
#include "esp_eth.h"
#include "esp_heap_caps.h"
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "esp_netif.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "eth_power.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hwapi.h"
#include "leds.h"
#include "lora.h"
#include "lwip/sockets.h"
#include "ntp.h"
#include "power.h"
#include "restart.h"
#include "saving.h"
#include "timing.h"
#include "web_handler.h"

namespace eth {
namespace {

const char* kTag = "eth";
constexpr int kSpiMhz = 40;

esp_eth_handle_t driver;
esp_netif_t* netif;
esp_eth_netif_glue_handle_t glue;
volatile bool linkUp, haveIp;
volatile bool driverUp, serverUp;     // Ethernet and the web server started
volatile bool startFailed;   // one of them did not
const char* toldWhy;         // the reason in the log, so that each is told once
TaskHandle_t retrier;        // trying again
volatile bool retried;       // it is done and waits to be deleted
volatile bool switching;   // netif being swapped: the link drop is ours
bool direct;               // cable straight to a computer: we are the DHCP server
directdhcp::Mode dhcpMode;   // when to be that (direct_dhcp.h)
directdhcp::Listener heard;   // the frames since the cable was plugged in, under heardLock
portMUX_TYPE heardLock = portMUX_INITIALIZER_UNLOCKED;
uint8_t ourMac[6];
int probeSock = -1;          // while direct: asks for an address itself (direct_dhcp.h)
uint8_t* probeBuf;
volatile int linkDrops;
volatile bool uploading;   // an upload is being received
std::atomic<uint32_t> usedMs{0};   // when somebody last opened one of the pages below, from boot
// Milliseconds from boot to the last link up and the last address (32 bit:
// written in the event task, read in the watch task).
volatile uint32_t linkUpMs, gotIpMs;
esp_netif_ip_info_t ip;

uint32_t sinceBootMs() { return (uint32_t)(esp_timer_get_time() / 1000); }

void onEthEvent(void*, esp_event_base_t, int32_t id, void*) {
    if (id == ETHERNET_EVENT_CONNECTED) {
        linkUpMs = sinceBootMs();
        linkUp = true;
    }
    if (id == ETHERNET_EVENT_DISCONNECTED) {
        linkUp = false;
        haveIp = false;
        if (!switching) linkDrops = linkDrops + 1;
    }
}

// Runs in the sys_evt task, whose stack is small: only store the address.
void onGotIp(void*, esp_event_base_t, int32_t, void* data) {
    ip = ((ip_event_got_ip_t*)data)->ip_info;
    gotIpMs = sinceBootMs();
    haveIp = true;
}

// Every received frame, in the driver's task, on its way to the network stack.
esp_err_t onFrame(esp_eth_handle_t, uint8_t* frame, uint32_t length, void* to) {
    if (!haveIp || direct) {   // with an address from a network there is nothing to find out
        portENTER_CRITICAL(&heardLock);
        heard.frame(frame, length, ourMac, esp_timer_get_time());
        portEXIT_CRITICAL(&heardLock);
    }
    return esp_netif_receive((esp_netif_t*)to, frame, length, nullptr);
}

// Direct cable to a computer (no router, so no DHCP answer): the timer takes
// 192.168.4.1 and gives the computer an address. It offers no gateway and no
// DNS, so the computer keeps using Wi-Fi for the internet, and short leases.
// It stops as soon as another DHCP server is heard (direct_dhcp.h).
void makeNetif(bool server) {
    esp_netif_inherent_config_t base = ESP_NETIF_INHERENT_DEFAULT_ETH();
    static esp_netif_ip_info_t directIp;
    if (server) {
        directIp.ip.addr = ESP_IP4TOADDR(192, 168, 4, 1);
        directIp.gw.addr = ESP_IP4TOADDR(192, 168, 4, 1);
        directIp.netmask.addr = ESP_IP4TOADDR(255, 255, 255, 0);
        base.flags = (esp_netif_flags_t)(ESP_NETIF_DHCP_SERVER | ESP_NETIF_FLAG_AUTOUP);
        base.ip_info = &directIp;
        base.get_ip_event = 0;
        base.lost_ip_event = 0;
    }
    esp_netif_config_t cfg = {};
    cfg.base = &base;
    cfg.stack = ESP_NETIF_NETSTACK_DEFAULT_ETH;
    netif = esp_netif_new(&cfg);
    static char host[netname::kMaxName + 1];
    netname::get(host);
    esp_netif_set_hostname(netif, host);   // shown by the router's DHCP list
    glue = esp_eth_new_netif_glue(driver);
    esp_netif_attach(netif, glue);
    esp_eth_update_input_path(driver, onFrame, netif);
    if (server) {
        uint8_t noRouter = 0;   // dhcps_offer_t: no router option
        esp_netif_dhcps_option(netif, ESP_NETIF_OP_SET, ESP_NETIF_ROUTER_SOLICITATION_ADDRESS, &noRouter,
                               sizeof noRouter);
        uint32_t leaseMinutes = 2;
        esp_netif_dhcps_option(netif, ESP_NETIF_OP_SET, ESP_NETIF_IP_ADDRESS_LEASE_TIME, &leaseMinutes,
                               sizeof leaseMinutes);
    }
}

void setDirect(bool on) {
    switching = true;
    esp_eth_stop(driver);
    esp_eth_del_netif_glue(glue);
    esp_netif_destroy(netif);
    makeNetif(on);
    direct = on;
    if (on) {
        ip.ip.addr = ESP_IP4TOADDR(192, 168, 4, 1);
        ip.netmask.addr = ESP_IP4TOADDR(255, 255, 255, 0);
        ip.gw.addr = 0;
    }
    esp_eth_start(driver);
    switching = false;
}

// The probe of direct_dhcp.h: port 68 is free while the timer serves (its
// DHCP client is off then). Its buffer comes from the heap only then.
void probeOpen() {
    probeBuf = (uint8_t*)malloc(directdhcp::kDiscoverSize);
    probeSock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    sockaddr_in at = {};
    at.sin_family = AF_INET;
    at.sin_port = htons(68);
    at.sin_addr.s_addr = htonl(INADDR_ANY);
    if (!probeBuf || probeSock < 0 || bind(probeSock, (sockaddr*)&at, sizeof at) != 0) {
        // Without the probe the timer could serve on a real network: stop.
        ESP_LOGE(kTag, "DHCP probe failed (errno %d): not serving addresses", errno);
        dhcpMode.otherServer();
    }
}

void probeClose() {
    if (probeSock >= 0) close(probeSock);
    probeSock = -1;
    free(probeBuf);
    probeBuf = nullptr;
}

void probeSend() {
    if (probeSock < 0 || !probeBuf) return;
    size_t n = directdhcp::buildDiscover(probeBuf, directdhcp::kDiscoverSize, ourMac, esp_random());
    sockaddr_in to = {};
    to.sin_family = AF_INET;
    to.sin_port = htons(67);
    to.sin_addr.s_addr = htonl(INADDR_BROADCAST);
    sendto(probeSock, probeBuf, n, 0, (sockaddr*)&to, sizeof to);
}

// Any reply from another DHCP server since the last call.
bool probeHeardOther() {
    if (probeSock < 0 || !probeBuf) return false;
    int n;
    while ((n = recv(probeSock, probeBuf, directdhcp::kDiscoverSize, MSG_DONTWAIT)) > 0)
        if (directdhcp::fromOtherServer(probeBuf, (size_t)n, directdhcp::kOurAddress)) return true;
    return false;
}

void dhcpStep(int64_t now) {
    if (direct && probeHeardOther()) dhcpMode.otherServer();
    portENTER_CRITICAL(&heardLock);
    const directdhcp::Listener cable = heard;
    portEXIT_CRITICAL(&heardLock);
    const bool plugged = linkUp;
    const directdhcp::Action action = dhcpMode.step(now, plugged, haveIp && !direct, cable);
    if (dhcpMode.forgetHeard()) {
        portENTER_CRITICAL(&heardLock);
        heard = directdhcp::Listener();
        portEXIT_CRITICAL(&heardLock);
    }
    switch (action) {
        case directdhcp::Action::EnterDirect:
            setDirect(true);
            probeOpen();
            ESP_LOGW(kTag, "no DHCP answer: direct cable mode, timer at 192.168.4.1, computer gets 192.168.4.2");
            break;
        case directdhcp::Action::LeaveDirect:
            probeClose();
            setDirect(false);
            ESP_LOGW(kTag, "%s", dhcpMode.otherServerSeen() ? "another DHCP server answered: leaving direct cable mode"
                           : plugged                    ? "a second device on the cable: leaving direct cable mode"
                                                        : "link lost: back to DHCP");
            break;
        case directdhcp::Action::Probe:
            probeSend();
            break;
        case directdhcp::Action::None:
            break;
    }
    if (direct && linkUp) haveIp = true;   // static address, no IP event
}

// ---- the PHY's power (eth_power.h) ----

// PHYCFGR, the W5500's one PHY register (datasheet 3.1, as the ESP-IDF
// driver addresses it): bit 7 low resets the PHY, bit 6 takes the mode from
// bits 5-3: 111 all speeds with auto-negotiation (the driver's), 110 power
// down. Bit 0 is the link.
constexpr uint32_t kPhyCfgr = 0x002Eu << 16;
constexpr uint32_t kModeMask = 0x78, kModeAuto = 0x78, kModePowerDown = 0x70;

bool phyWrite(uint32_t v) {
    esp_eth_phy_reg_rw_data_t rw = {kPhyCfgr, &v};
    return esp_eth_ioctl(driver, ETH_CMD_WRITE_PHY_REG, &rw) == ESP_OK;
}

// The mode, then a PHY reset to take it (the driver's own sequence).
bool setPhyPowered(bool on) {
    uint32_t v = 0;
    esp_eth_phy_reg_rw_data_t rw = {kPhyCfgr, &v};
    if (esp_eth_ioctl(driver, ETH_CMD_READ_PHY_REG, &rw) != ESP_OK) return false;
    v = (v & 0xFF & ~kModeMask & ~0x80u) | (on ? kModeAuto : kModePowerDown);
    if (!phyWrite(v)) return false;
    vTaskDelay(pdMS_TO_TICKS(10));
    return phyWrite(v | 0x80);
}

ethpower::Policy phyPolicy;
bool phyOn = true;   // the PHY starts powered (the driver's start)

void phyStep(int64_t now) {
    const bool wasProbe = phyPolicy.probing();
    const plan::Cable look = saving::parts().cable;
    const int64_t asleepUs = look == plan::Cable::Seldom ? ethpower::kSeldomUs : ethpower::kAsleepUs;
    const bool want = phyPolicy.step(now, look != plan::Cable::Always, linkUp, asleepUs);
    if (want == phyOn) return;
    if (!setPhyPowered(want)) {
        static int64_t loggedUs = -60000000;   // a failure at most once a minute; tried again every step
        if (now - loggedUs >= 60000000) {
            loggedUs = now;
            ESP_LOGE(kTag, "PHY power %s failed", want ? "up" : "down");
        }
        return;
    }
    phyOn = want;
    // Into the log: powering down after a link or outside power, and up for
    // outside power. The looks for a cable only by count; a cable found shows
    // as the link coming up.
    if (!want && !wasProbe)
        ESP_LOGW(kTag, "on battery with no cable: Ethernet powered down, looks for a cable every %lld s (%lu looks so far)",
                 (long long)((asleepUs + ethpower::kProbeUs) / 1000000), (unsigned long)phyPolicy.probes());
    else if (want && !phyPolicy.probing())
        ESP_LOGW(kTag, "outside power or the setting off: Ethernet powered up (%lu looks for a cable)", (unsigned long)phyPolicy.probes());
}

bool imageOnTrial() {
    esp_ota_img_states_t state;
    return esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK &&
           state == ESP_OTA_IMG_PENDING_VERIFY;
}

// Carries out the boot policy (boot_policy.h): keeps a new image, marks the
// start good, or restarts.
void bootStep(const bootpolicy::Inputs& in, bool& good) {
    const bootpolicy::Decision d = bootpolicy::decide(in);
    const long long s = (long long)(in.nowUs / 1000000);
    if (d.confirm) {
        esp_ota_mark_app_valid_cancel_rollback();
        ESP_LOGW(kTag, "new firmware %s %lld s after boot: kept",
                 in.online ? "online" : "kept by the base station", s);
    }
    if (d.markGood && !good) {
        good = true;
        c5lt::markGood();
        ESP_LOGW(kTag, "running fine for %lld s, free memory %u (lowest %u)", s,
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
                 (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT));
    }
    if (d.restart == bootpolicy::Restart::Rollback) {
        ESP_LOGE(kTag, "new firmware not online %lld s after boot: back to the previous one", s);
        c5lt::markGood();   // that one last ran normally: start it normally
        esp_ota_mark_app_invalid_rollback_and_reboot();
        esp_restart();      // there is no previous one: try this one again
    } else if (d.restart == bootpolicy::Restart::Normal) {
        ESP_LOGW(kTag, "safe mode: %lld min, %s, restarting into normal mode", s / 60,
                 in.online ? "online" : in.firstOnlineUs ? "online before" : "never online");
        c5lt::markGood();
        esp_restart();
    }
}

void retryStep(int64_t now);

// Logs link and address changes (with the time from boot, to see where a
// slow start goes) and runs the boot policy.
void watchTask(void*) {
    uint32_t shown = 0;
    int drops = 0;
    bool good = false, wasLinked = false;
    bool onTrial = imageOnTrial();
    int64_t firstLink = 0, firstOnline = 0;
    uint32_t scans = timing::sampleCount();
    // Safe mode ends in this task: if it hangs, the watchdog ends it instead.
    const bool watched = c5lt::safeMode() && esp_task_wdt_add(nullptr) == ESP_OK;
    if (c5lt::safeMode() && !watched) ESP_LOGE(kTag, "safe mode: no watchdog over its end");
    for (;;) {
        if (watched) esp_task_wdt_reset();
        int64_t now = esp_timer_get_time();
        if (linkUp && !wasLinked) ESP_LOGW(kTag, "link up %lu ms after boot", (unsigned long)linkUpMs);
        wasLinked = linkUp;
        if (linkUp && !firstLink) firstLink = now;
        if (driverUp) {
            phyStep(now);
            dhcpStep(now);
        }
        ntp::step(now, haveIp && !direct && ip.gw.addr ? ip.ip.addr : 0);   // a cable straight to a computer has no internet
        retryStep(now);
        const bool online = haveIp && serverUp;
        if (online && ip.ip.addr != shown) {
            shown = ip.ip.addr;
            netname::setAddress(ip.ip.addr);
            uint32_t at = direct ? sinceBootMs() : gotIpMs;
            ESP_LOGW(kTag, "address " IPSTR " %lu ms after boot (%ld ms after link up), LapRF on TCP %d",
                     IP2STR(&ip.ip), (unsigned long)at, (long)(at - linkUpMs), laprftcp::kPort);
        }
        if (!haveIp) shown = 0;
        if (online && !firstOnline) firstOnline = now;
        if (onTrial) onTrial = imageOnTrial();
        bootpolicy::Inputs in;
        in.nowUs = now;
        in.safeMode = c5lt::safeMode();
        in.onTrial = onTrial;
        in.updating = uploading;
        in.firstLinkUs = firstLink;
        in.online = online;
        in.firstOnlineUs = firstOnline;
        in.lastUseUs = usedMs.load() * 1000LL;
        in.linkConfirmed = otaesp::linkConfirmed();
        const uint32_t nowScans = timing::sampleCount();
        in.timing = nowScans != scans;
        scans = nowScans;
        bootStep(in, good);
        if (linkDrops != drops) {
            drops = linkDrops;
            ESP_LOGW(kTag, "link lost (%d times since boot)", drops);
        }
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}

// ---- HTTP ----

esp_err_t sendText(httpd_req_t* req, const char* text, size_t n, bool refresh) {
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    if (refresh) httpd_resp_set_hdr(req, "Refresh", "2");
    return httpd_resp_send(req, text, n);
}

esp_err_t statusPage(httpd_req_t* req) {
    usedMs = sinceBootMs();
    constexpr size_t kCap = 3072;
    char* text = (char*)malloc(kCap);
    if (!text) return httpd_resp_send_500(req);
    size_t n = 0;
    auto add = [&](const char* fmt, auto... args) {
        if (n < kCap) {
            int w = snprintf(text + n, kCap - n, fmt, args...);
            if (w > 0) n += (size_t)w < kCap - n ? (size_t)w : kCap - n - 1;
        }
    };
    const esp_app_desc_t* d = esp_app_get_description();
    const esp_partition_t* running = esp_ota_get_running_partition();
    char image[9];
    esp_app_get_elf_sha256(image, sizeof image);
    add("C5 lap timer\n\nfirmware: %s %s, built %s %s, image %s, running from %s%s\n", d->project_name, d->version,
        d->date, d->time, image, running ? running->label : "?", imageOnTrial() ? " (on trial)" : "");
    add("up %lld s (last reset: %s), free memory %u bytes (lowest %u, largest block %u)\n\n",
        (long long)(esp_timer_get_time() / 1000000), c5lt::resetReason(),
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT), (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT),
        (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
    n += describe(text + n, kCap - n);
    if (c5lt::safeMode()) {
        n += power::describe(text + n, kCap - n);
        add("\nSAFE MODE: the starts before this one failed, so only Ethernet, the battery guard and this web server run.\n"
            "See /log for what happened; upload firmware at /update.\n");
        esp_err_t sent = sendText(req, text, n, false);
        free(text);
        return sent;
    }
    n += laprftcp::describe(text + n, kCap - n);
    n += power::describe(text + n, kCap - n);
    n += gps::describe(text + n, kCap - n);
    add("\n");
    n += timing::describe(text + n, kCap - n);
    add("\nweb GUI: /   log: /log   firmware update: /update\n");
    esp_err_t sent = sendText(req, text, n, true);
    free(text);
    return sent;
}

esp_err_t logPage(httpd_req_t* req) {
    usedMs = sinceBootMs();
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    char chunk[512];
    size_t from = 0, n;
    while ((n = c5lt::logRead(from, chunk, sizeof chunk)) > 0) {
        if (httpd_resp_send_chunk(req, chunk, n) != ESP_OK) return ESP_FAIL;
        from += n;
    }
    return httpd_resp_send_chunk(req, nullptr, 0);
}

// Firmware update: POST the firmware.bin to /update (as in the test firmware).
constexpr size_t kChunk = 4096;
constexpr int kMaxTimeouts = 5;

const char kUpdatePage[] =
    "<!doctype html><meta charset=utf-8><title>C5 lap timer update</title>"
    "<h1>Firmware update</h1>"
    "<p>Pick <code>firmware.bin</code> (not the .elf). The board restarts when done."
    "<p><input type=file id=f accept=.bin> <button onclick=go()>Upload</button>"
    "<pre id=o></pre><script>"
    "async function go(){const f=document.getElementById('f').files[0],o=document.getElementById('o');"
    "if(!f)return;o.textContent='uploading '+f.size+' bytes...';"
    "try{const r=await fetch('/update',{method:'POST',body:f});o.textContent=await r.text();}"
    "catch(e){o.textContent='failed: '+e;}}"
    "</script>";

esp_err_t reply(httpd_req_t* req, const char* status, const char* text) {
    ESP_LOGW(kTag, "update: %s", text);
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    return httpd_resp_sendstr(req, text);
}

esp_err_t updatePage(httpd_req_t* req) {
    usedMs = sinceBootMs();
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    return httpd_resp_send(req, kUpdatePage, sizeof kUpdatePage - 1);
}

esp_err_t upload(httpd_req_t* req) {
    struct Busy {   // no automatic restart while an upload comes in
        bool keepLed = false;
        Busy() { uploading = true; leds::setUpdating(true); }
        ~Busy() { usedMs = sinceBootMs(); uploading = false; if (!keepLed) leds::setUpdating(false); }
    } busy;
    const esp_partition_t* slot = esp_ota_get_next_update_partition(nullptr);
    if (!slot) return reply(req, "500 Internal Server Error", "no second app slot\n");
    size_t total = req->content_len;
    if (total == 0) return reply(req, "400 Bad Request", "empty upload\n");
    if (total > slot->size) return reply(req, "413 Payload Too Large", "image larger than the app slot\n");
    ESP_LOGW(kTag, "update: receiving %u bytes into %s", (unsigned)total, slot->label);
    char* buf = (char*)malloc(kChunk);
    if (!buf) return reply(req, "500 Internal Server Error", "out of memory\n");
    esp_ota_handle_t ota = 0;
    if (esp_ota_begin(slot, OTA_WITH_SEQUENTIAL_WRITES, &ota) != ESP_OK) {
        free(buf);
        return reply(req, "500 Internal Server Error", "could not start the update\n");
    }
    size_t left = total;
    int timeouts = 0;
    const char* problem = nullptr;
    while (left && !problem) {
        int n = httpd_req_recv(req, buf, left < kChunk ? left : kChunk);
        if (n == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts <= kMaxTimeouts) continue;
        if (n <= 0) {
            problem = "upload interrupted\n";
        } else if (esp_ota_write(ota, buf, n) != ESP_OK) {
            problem = left == total ? "not an ESP32 app image (send firmware.bin)\n" : "flash write failed\n";
        } else {
            left -= n;
        }
    }
    free(buf);
    if (problem) {
        esp_ota_abort(ota);
        return reply(req, "400 Bad Request", problem);
    }
    if (esp_ota_end(ota) != ESP_OK)
        return reply(req, "400 Bad Request", "image check failed (wrong chip or damaged file)\n");
    if (esp_ota_set_boot_partition(slot) != ESP_OK)
        return reply(req, "500 Internal Server Error", "could not select the new image\n");
    esp_app_desc_t desc = {};
    esp_ota_get_partition_description(slot, &desc);
    char text[176];
    snprintf(text, sizeof text,
             "OK: %s %s (%s %s, image %02x%02x%02x%02x) written to %s, restarting. It is kept only if it gets back on "
             "the network.\n",
             desc.project_name, desc.version, desc.date, desc.time, desc.app_elf_sha256[0], desc.app_elf_sha256[1],
             desc.app_elf_sha256[2], desc.app_elf_sha256[3], slot->label);
    busy.keepLed = true;
    esp_err_t sent = reply(req, "200 OK", text);
    if (!c5lt::restartNow()) ESP_LOGE(kTag, "update: written, but no memory for the restart: restart the timer");
    return sent;
}

// Why it did not start: once in the log until it does, or fails another way.
// ESP-IDF's own lines about it are left out of the tries after the first.
bool notStarted(const char* why, esp_err_t e) {
    if (!toldWhy || strcmp(toldWhy, why))
        ESP_LOGE(kTag, "%s (%s): tried again ever less often, at the least every %d min", why, esp_err_to_name(e),
                 (int)(ethpower::Retry::kLastGapUs / 60000000));
    toldWhy = why;
    return false;
}

void driverLogs(esp_log_level_t level) {
    static const char* const kTags[] = {"esp_eth", "w5500.mac", "w5500.phy"};
    for (const char* tag : kTags) esp_log_level_set(tag, level);
}

// The W5500 and its driver, up to esp_eth_start. After a failure everything
// made here is gone again, or (only esp_eth_start failed) kept for the next try.
bool startDriver() {
    if (!driver) {
        static spi_device_interface_config_t dev = {};
        dev.mode = 0;
        dev.clock_speed_hz = kSpiMhz * 1000 * 1000;
        dev.spics_io_num = board::kEthCs;
        dev.queue_size = 20;
        eth_w5500_config_t w5500 = ETH_W5500_DEFAULT_CONFIG(SPI2_HOST, &dev);
        w5500.int_gpio_num = board::kEthInt;
        eth_mac_config_t macCfg = ETH_MAC_DEFAULT_CONFIG();
        eth_phy_config_t phyCfg = ETH_PHY_DEFAULT_CONFIG();
        phyCfg.reset_gpio_num = board::kEthRst;
        esp_eth_mac_t* mac = esp_eth_mac_new_w5500(&w5500, &macCfg);
        esp_eth_phy_t* phy = esp_eth_phy_new_w5500(&phyCfg);
        esp_eth_config_t cfg = ETH_DEFAULT_CONFIG(mac, phy);
        const esp_err_t e = mac && phy ? esp_eth_driver_install(&cfg, &driver) : ESP_ERR_NO_MEM;
        if (e != ESP_OK) {
            driver = nullptr;
            gpio_isr_handler_remove((gpio_num_t)board::kEthInt);   // the driver leaves it when only the PHY's part failed
            if (phy) phy->del(phy);
            if (mac) mac->del(mac);
            return notStarted(e == ESP_ERR_NO_MEM ? "no memory for the W5500 driver" : "no Ethernet: the W5500 does not answer on SPI", e);
        }
        esp_read_mac(ourMac, ESP_MAC_ETH);
        esp_eth_ioctl(driver, ETH_CMD_S_MAC_ADDR, ourMac);
        makeNetif(false);
    }
    const esp_err_t e = esp_eth_start(driver);
    if (e != ESP_OK) {
        esp_eth_stop(driver);   // back to stopped, so the next try can start it
        return notStarted("the W5500's driver did not start", e);
    }
    return true;
}

bool startServer() {
    httpd_handle_t server = nullptr;
    httpd_config_t http = HTTPD_DEFAULT_CONFIG();
    http.stack_size = 5120;
    http.max_open_sockets = 3;
    http.backlog_conn = 2;
    http.lru_purge_enable = true;
    http.recv_wait_timeout = 10;
    http.task_priority = c5lt::kWebPriority;
    // Four here, and the web GUI's and /api/hw's (webui.cpp, hwapi.cpp),
    // with room to spare: a handler that does not fit is missing (logged).
    http.max_uri_handlers = 26;
    const esp_err_t e = httpd_start(&server, &http);
    if (e != ESP_OK) return notStarted("the web server did not start", e);
    webhandler::add(server, "/status", HTTP_GET, statusPage);
    webhandler::add(server, "/log", HTTP_GET, logPage);
    webhandler::add(server, "/update", HTTP_GET, updatePage);
    webhandler::add(server, "/update", HTTP_POST, upload);
    webui::addHandlers(server);
    return true;
}

// What is not up yet of the two; startFailed tells the LEDs and the watch task.
void start() {
    if (!driverUp) driverUp = startDriver();
    if (driverUp && !serverUp) serverUp = startServer();
    startFailed = !serverUp;
}

// A later try, in a task of its own: the watch task's stack is too small.
// The watch task deletes it. A task that deletes itself keeps its stack until
// the idle task runs, and that does not run while the timer scans (c5lt.h).
void retryTask(void*) {
    start();
    if (!startFailed) {
        ESP_LOGW(kTag, "Ethernet and the web server are up after all");
        toldWhy = nullptr;
        driverLogs((esp_log_level_t)CONFIG_LOG_DEFAULT_LEVEL);
    }
    retried = true;
    vTaskSuspend(nullptr);
}

// Not during a race: the W5500 shares its SPI bus with the LoRa radio.
void retryStep(int64_t now) {
    static ethpower::Retry retry;
    static bool counted = false;   // the last failure, in retry
    if (retried) {
        vTaskDelete(retrier);   // it does not run now, so its stack is given back here
        retrier = nullptr;
        retried = false;
    }
    if (!startFailed || retrier) return;
    if (!counted) {
        counted = true;
        retry.failed(now);
    }
    if (!retry.due(now) || timing::raceRunning()) return;
    counted = false;
    driverLogs(ESP_LOG_NONE);
    if (xTaskCreate(retryTask, "eth_start", 6144, nullptr, c5lt::kTaskPriority, &retrier) != pdPASS) {
        retrier = nullptr;
        notStarted("no memory to start Ethernet again", ESP_ERR_NO_MEM);
    }
}

}  // namespace

void begin() {
    webui::begin();
    esp_netif_init();
    ntp::begin();
    esp_event_loop_create_default();
    esp_event_handler_register(ETH_EVENT, ESP_EVENT_ANY_ID, onEthEvent, nullptr);
    esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_GOT_IP, onGotIp, nullptr);
    // Before Ethernet, and without it too: the boot policy (a new image's
    // trial, the end of safe mode) and the next try to start it run there.
    // Its stack: going back to the previous image checks that one first.
    if (xTaskCreate(watchTask, "eth_watch", 4096, nullptr, c5lt::kTaskPriority, nullptr) != pdPASS) {
        ESP_LOGE(kTag, "no memory for the watch task: a new firmware is not kept, nor safe mode ended");
        if (c5lt::safeMode()) esp_restart();
    }
    start();
}

bool online() { return haveIp; }

bool failed() { return startFailed; }

bool updating() { return uploading; }

bool linkInfo(int* speedMbit, uint32_t* ipv4NetworkOrder, bool* directCable, int* drops) {
    *directCable = direct;
    *drops = linkDrops;
    *ipv4NetworkOrder = haveIp ? ip.ip.addr : 0;
    *speedMbit = 0;
    if (!driverUp || !linkUp) return false;
    eth_speed_t speed = ETH_SPEED_10M;
    esp_eth_ioctl(driver, ETH_CMD_G_SPEED, &speed);
    *speedMbit = speed == ETH_SPEED_100M ? 100 : 10;
    return true;
}

size_t describe(char* out, size_t cap) {
    if (!cap) return 0;
    int n;
    if (!driverUp) {
        n = snprintf(out, cap, "Ethernet: not running (see /log)\n");
    } else if (!linkUp) {
        n = snprintf(out, cap, "Ethernet: no link\n");
    } else {
        eth_speed_t speed = ETH_SPEED_10M;
        esp_eth_ioctl(driver, ETH_CMD_G_SPEED, &speed);
        char host[netname::kMaxName + 1];
        netname::get(host);
        n = snprintf(out, cap, "Ethernet: %s Mbit, address " IPSTR " (%s.local)%s, link lost %d times\n",
                     speed == ETH_SPEED_100M ? "100" : "10", IP2STR(&ip.ip), host,
                     direct ? " (direct cable: this timer gives the computer an address)" : "", linkDrops);
    }
    return n < 0 ? 0 : ((size_t)n < cap ? (size_t)n : cap - 1);
}

}  // namespace eth
