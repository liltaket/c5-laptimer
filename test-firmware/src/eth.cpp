// W5500 Ethernet: link, DHCP and ping. Also serves the result table as a web
// page, so the board can be checked on PoE with USB unplugged, and takes new
// firmware at /update (ota.cpp).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "board.h"
#include "driver/spi_master.h"
#include "esp_eth.h"
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "ping/ping_sock.h"

namespace eth {
namespace {

esp_eth_handle_t driver;
esp_netif_t* netif;
volatile bool linkUp, haveIp, serverUp;
esp_netif_ip_info_t ip;
volatile int pingReplies;
volatile bool pingDone;
const char* initError = "not started";

void onEthEvent(void*, esp_event_base_t, int32_t id, void*) {
    if (id == ETHERNET_EVENT_CONNECTED) linkUp = true;
    if (id == ETHERNET_EVENT_DISCONNECTED) linkUp = haveIp = false;
}

void onGotIp(void*, esp_event_base_t, int32_t, void* data) {
    ip = ((ip_event_got_ip_t*)data)->ip_info;
    haveIp = true;
    printf("\nStatus page: http://" IPSTR "/   firmware upload: http://" IPSTR "/update\n", IP2STR(&ip.ip),
           IP2STR(&ip.ip));
}

// Keeps a newly uploaded image once it is reachable again. Not in the event
// handler: that task's stack is small and this writes flash.
void confirmWhenOnline(void*) {
    while (!(haveIp && serverUp)) app::sleepMs(500);
    ota::confirm();
    vTaskDelete(nullptr);
}

esp_err_t statusPage(httpd_req_t* req) {
    char* text = (char*)malloc(app::kReportSize);
    if (!text) return httpd_resp_send_500(req);
    size_t n = app::reportText(text, app::kReportSize);
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    httpd_resp_set_hdr(req, "Refresh", "2");
    esp_err_t sent = httpd_resp_send(req, text, n);
    free(text);
    return sent;
}

bool init() {
    esp_netif_init();
    esp_event_loop_create_default();
    esp_netif_config_t ncfg = ESP_NETIF_DEFAULT_ETH();
    netif = esp_netif_new(&ncfg);

    static spi_device_interface_config_t dev = {};
    dev.mode = 0;
    dev.clock_speed_hz = 20 * 1000 * 1000;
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
    if (!mac || !phy || esp_eth_driver_install(&cfg, &driver) != ESP_OK) {
        initError = "W5500 does not answer on SPI";
        driver = nullptr;
        return false;
    }
    uint8_t address[6];
    esp_read_mac(address, ESP_MAC_ETH);
    esp_eth_ioctl(driver, ETH_CMD_S_MAC_ADDR, address);
    esp_netif_attach(netif, esp_eth_new_netif_glue(driver));
    esp_event_handler_register(ETH_EVENT, ESP_EVENT_ANY_ID, onEthEvent, nullptr);
    esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_GOT_IP, onGotIp, nullptr);
    if (esp_eth_start(driver) != ESP_OK) {
        initError = "Ethernet start failed";
        driver = nullptr;
        return false;
    }
    httpd_handle_t server = nullptr;
    httpd_config_t http = HTTPD_DEFAULT_CONFIG();
    http.stack_size = 6144;
    http.recv_wait_timeout = 10;
    if (httpd_start(&server, &http) == ESP_OK) {
        httpd_uri_t root = {};
        root.uri = "/";
        root.method = HTTP_GET;
        root.handler = statusPage;
        httpd_register_uri_handler(server, &root);
        ota::addHandlers(server);
        serverUp = true;
        xTaskCreate(confirmWhenOnline, "ota_confirm", 4096, nullptr, 2, nullptr);
    }
    return true;
}

int pingGateway() {
    esp_ping_config_t cfg = ESP_PING_DEFAULT_CONFIG();
    ip_addr_t target = {};
    target.type = IPADDR_TYPE_V4;
    target.u_addr.ip4.addr = ip.gw.addr;
    cfg.target_addr = target;
    cfg.count = 5;
    cfg.interval_ms = 200;
    cfg.timeout_ms = 500;
    esp_ping_callbacks_t cb = {};
    cb.on_ping_success = [](esp_ping_handle_t, void*) { pingReplies = pingReplies + 1; };
    cb.on_ping_end = [](esp_ping_handle_t, void*) { pingDone = true; };
    pingReplies = 0;
    pingDone = false;
    esp_ping_handle_t handle;
    if (esp_ping_new_session(&cfg, &cb, &handle) != ESP_OK) return -1;
    esp_ping_start(handle);
    for (int i = 0; i < 80 && !pingDone; ++i) app::sleepMs(100);
    esp_ping_delete_session(handle);
    return pingReplies;
}

}  // namespace

void begin() { init(); }

void test() {
    app::report(app::kEth, app::Status::Running);
    if (!driver) {
        app::report(app::kEth, app::Status::Fail, "%s", initError);
        return;
    }
    for (int i = 0; i < 40 && !linkUp; ++i) app::sleepMs(100);
    if (!linkUp) {
        app::report(app::kEth, app::Status::Warn, "W5500 found, no link (plug in a network cable)");
        return;
    }
    for (int i = 0; i < 100 && !haveIp; ++i) app::sleepMs(100);
    if (!haveIp) {
        app::report(app::kEth, app::Status::Fail, "link up but no DHCP address");
        return;
    }
    eth_speed_t speed = ETH_SPEED_10M;
    esp_eth_ioctl(driver, ETH_CMD_G_SPEED, &speed);
    int replies = pingGateway();
    app::report(app::kEth, replies >= 4 ? app::Status::Pass : app::Status::Warn,
                "%s Mbit, address " IPSTR ", gateway answered %d of 5 pings",
                speed == ETH_SPEED_100M ? "100" : "10", IP2STR(&ip.ip), replies);
}

}  // namespace eth
