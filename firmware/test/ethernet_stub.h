// What src/eth.cpp, webui.cpp and ntp.cpp use of ESP-IDF beside http_stub.h's,
// for test_no_ethernet.cpp: run.sh makes the headers they include this one.
// The test has the tasks, the W5500 and the count of the memory in use.
#pragma once

#define TEST_HAS_TASKS
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>

#include <deque>
#include <vector>

#include "http_stub.h"

// The log: the test counts the lines.
inline std::vector<std::string>& logged() { static std::vector<std::string> lines; return lines; }
#undef ESP_LOGE
#undef ESP_LOGW
#define ESP_LOGE(tag, ...) do { char l_[400]; snprintf(l_, sizeof l_, __VA_ARGS__); logged().push_back(std::string(tag) + ": " + l_); } while (0)
#define ESP_LOGW ESP_LOGE
enum esp_log_level_t { ESP_LOG_NONE, ESP_LOG_ERROR, ESP_LOG_WARN };
#define CONFIG_LOG_DEFAULT_LEVEL 2
void esp_log_level_set(const char* tag, esp_log_level_t level);

#define ESP_ERR_NO_MEM 0x101
#define ESP_ERR_INVALID_VERSION 0x10A
inline const char* esp_err_to_name(esp_err_t e) { return e == ESP_ERR_NO_MEM ? "ESP_ERR_NO_MEM" : "ESP_ERR"; }

// Tasks and the queue.
void vTaskDelete(TaskHandle_t);
void vTaskSuspend(TaskHandle_t);
struct Queue { std::deque<std::vector<uint8_t>> items; size_t max, size; };
typedef Queue* QueueHandle_t;
struct StaticQueue_t { void* a; };
inline QueueHandle_t xQueueCreateStatic(size_t max, size_t size, uint8_t*, StaticQueue_t*) { static std::deque<Queue> all; all.push_back({{}, max, size}); return &all.back(); }
inline int xQueueSend(QueueHandle_t q, const void* item, TickType_t) {
    if (q->items.size() >= q->max) return pdFALSE;
    q->items.emplace_back((const uint8_t*)item, (const uint8_t*)item + q->size);
    return pdTRUE;
}
inline int xQueueReceive(QueueHandle_t q, void* item, TickType_t) {
    if (q->items.empty()) return pdFALSE;
    memcpy(item, q->items.front().data(), q->size);
    q->items.pop_front();
    return pdTRUE;
}

#define MALLOC_CAP_8BIT 4
#define MALLOC_CAP_RTCRAM 8
inline void* heap_caps_calloc_prefer(size_t n, size_t size, int, ...) { return calloc(n, size); }
inline size_t heap_caps_get_free_size(int) { return 60000; }
inline size_t heap_caps_get_minimum_free_size(int) { return 50000; }
inline size_t heap_caps_get_largest_free_block(int) { return 30000; }
inline uint32_t esp_random() { return 4; }
inline int gpio_isr_handler_remove(gpio_num_t) { return ESP_OK; }

// Ethernet.
typedef struct Driver* esp_eth_handle_t;
typedef int esp_event_base_t;
struct esp_ip4_addr_t { uint32_t addr; };
struct esp_netif_ip_info_t { esp_ip4_addr_t ip, netmask, gw; };
struct ip_event_got_ip_t { esp_netif_ip_info_t ip_info; };
struct esp_netif_t {};
typedef void* esp_eth_netif_glue_handle_t;
enum esp_netif_flags_t { ESP_NETIF_DHCP_SERVER = 1, ESP_NETIF_FLAG_AUTOUP = 2 };
struct esp_netif_inherent_config_t { esp_netif_flags_t flags; const esp_netif_ip_info_t* ip_info; uint32_t get_ip_event, lost_ip_event; };
struct esp_netif_config_t { const esp_netif_inherent_config_t* base; const void* driver; const void* stack; };
#define ESP_NETIF_INHERENT_DEFAULT_ETH() {}
#define ESP_NETIF_NETSTACK_DEFAULT_ETH nullptr
#define ESP_IP4TOADDR(a, b, c, d) ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)
#define IPSTR "%u.%u.%u.%u"
#define IP2STR(x) (unsigned)((x)->addr & 255), (unsigned)((x)->addr >> 8 & 255), (unsigned)((x)->addr >> 16 & 255), (unsigned)((x)->addr >> 24)
enum { ETHERNET_EVENT_CONNECTED, ETHERNET_EVENT_DISCONNECTED, ESP_NETIF_OP_SET, ESP_NETIF_ROUTER_SOLICITATION_ADDRESS, ESP_NETIF_IP_ADDRESS_LEASE_TIME };
enum { ETH_EVENT, IP_EVENT, ESP_EVENT_ANY_ID = -1, IP_EVENT_ETH_GOT_IP = 0 };
enum { ETH_CMD_WRITE_PHY_REG, ETH_CMD_READ_PHY_REG, ETH_CMD_S_MAC_ADDR, ETH_CMD_G_SPEED };
enum eth_speed_t { ETH_SPEED_10M, ETH_SPEED_100M };
inline int esp_netif_init() { return ESP_OK; }
inline esp_netif_t* esp_netif_new(const esp_netif_config_t*) { static esp_netif_t n; return &n; }
inline void esp_netif_destroy(esp_netif_t*) {}
inline int esp_netif_attach(esp_netif_t*, void*) { return ESP_OK; }
inline int esp_netif_set_hostname(esp_netif_t*, const char*) { return ESP_OK; }
inline int esp_netif_receive(esp_netif_t*, void*, size_t, void*) { return ESP_OK; }
inline int esp_netif_dhcps_option(esp_netif_t*, int, int, void*, uint32_t) { return ESP_OK; }
inline int esp_event_loop_create_default() { return ESP_OK; }
inline int esp_event_handler_register(esp_event_base_t, int32_t, void (*)(void*, esp_event_base_t, int32_t, void*), void*) { return ESP_OK; }

struct eth_mac_config_t {};
struct eth_phy_config_t { int reset_gpio_num; };
struct eth_w5500_config_t { int int_gpio_num; };
#define ETH_MAC_DEFAULT_CONFIG() {}
#define ETH_PHY_DEFAULT_CONFIG() {}
#define ETH_W5500_DEFAULT_CONFIG(host, dev) {((void)(host), (void)(dev), 0)}
struct esp_eth_mac_t { esp_err_t (*del)(esp_eth_mac_t*); };
struct esp_eth_phy_t { esp_err_t (*del)(esp_eth_phy_t*); };
struct esp_eth_config_t { esp_eth_mac_t* mac; esp_eth_phy_t* phy; };
#define ETH_DEFAULT_CONFIG(m, p) {m, p}
struct esp_eth_phy_reg_rw_data_t { uint32_t reg_addr; uint32_t* reg_value_p; };
esp_eth_mac_t* esp_eth_mac_new_w5500(const eth_w5500_config_t*, const eth_mac_config_t*);
esp_eth_phy_t* esp_eth_phy_new_w5500(const eth_phy_config_t*);
esp_err_t esp_eth_driver_install(const esp_eth_config_t*, esp_eth_handle_t*);
esp_err_t esp_eth_start(esp_eth_handle_t);
inline esp_err_t esp_eth_stop(esp_eth_handle_t) { return ESP_OK; }
inline esp_err_t esp_eth_ioctl(esp_eth_handle_t, int, void*) { return ESP_OK; }
inline esp_eth_netif_glue_handle_t esp_eth_new_netif_glue(esp_eth_handle_t) { return nullptr; }
inline void esp_eth_del_netif_glue(esp_eth_netif_glue_handle_t) {}
inline esp_err_t esp_eth_update_input_path(esp_eth_handle_t, esp_err_t (*)(esp_eth_handle_t, uint8_t*, uint32_t, void*), void*) { return ESP_OK; }
#define ESP_MAC_ETH 0
inline int esp_read_mac(uint8_t* m, int) { memset(m, 2, 6); return ESP_OK; }

// The time server's address from DHCP.
struct ip_addr_t { uint32_t addr; };
#define ip_addr_get_ip4_u32(a) ((a)->addr)
inline const ip_addr_t* esp_sntp_getserver(int) { return nullptr; }
inline void esp_sntp_servermode_dhcp(bool) {}
inline int noLookup(const char*, const char*, const addrinfo*, addrinfo**) { return EAI_FAIL; }   // no question leaves the computer
#define getaddrinfo noLookup

// The image and its update.
struct esp_app_desc_t { char version[32], project_name[32], time[16], date[16]; uint8_t app_elf_sha256[32]; };
struct esp_partition_t { size_t size; char label[17]; };
typedef uint32_t esp_ota_handle_t;
enum esp_ota_img_states_t { ESP_OTA_IMG_PENDING_VERIFY, ESP_OTA_IMG_VALID };
#define OTA_WITH_SEQUENTIAL_WRITES 0
inline const esp_app_desc_t* esp_app_get_description() { static esp_app_desc_t d = {}; return &d; }
inline int esp_app_get_elf_sha256(char* out, size_t) { return *out = 0; }
inline const esp_partition_t* esp_ota_get_running_partition() { return nullptr; }
inline const esp_partition_t* esp_ota_get_next_update_partition(const esp_partition_t*) { return nullptr; }
inline int esp_ota_get_state_partition(const esp_partition_t*, esp_ota_img_states_t* s) { *s = ESP_OTA_IMG_VALID; return ESP_OK; }
inline int esp_ota_mark_app_valid_cancel_rollback() { return ESP_OK; }
inline int esp_ota_mark_app_invalid_rollback_and_reboot() { return ESP_OK; }
inline int esp_ota_begin(const esp_partition_t*, size_t, esp_ota_handle_t*) { return ESP_FAIL; }
inline int esp_ota_write(esp_ota_handle_t, const void*, size_t) { return ESP_FAIL; }
inline int esp_ota_abort(esp_ota_handle_t) { return ESP_OK; }
inline int esp_ota_end(esp_ota_handle_t) { return ESP_FAIL; }
inline int esp_ota_set_boot_partition(const esp_partition_t*) { return ESP_FAIL; }
inline int esp_ota_get_partition_description(const esp_partition_t*, esp_app_desc_t*) { return ESP_FAIL; }

// The web server.
#define HTTPD_SOCK_ERR_TIMEOUT -3
struct httpd_config_t { int stack_size, max_open_sockets, backlog_conn; bool lru_purge_enable; int recv_wait_timeout, task_priority, max_uri_handlers; };
#define HTTPD_DEFAULT_CONFIG() {}
esp_err_t httpd_start(httpd_handle_t*, const httpd_config_t*);
inline esp_err_t httpd_resp_send_chunk(httpd_req_t* r, const char* s, int n) { if (s) r->answer.append(s, n < 0 ? strlen(s) : (size_t)n); return ESP_OK; }
inline esp_err_t httpd_resp_sendstr_chunk(httpd_req_t* r, const char* s) { return httpd_resp_send_chunk(r, s, -1); }
inline esp_err_t httpd_resp_sendstr(httpd_req_t* r, const char* s) { return httpd_resp_send(r, s, -1); }
inline esp_err_t httpd_resp_send_500(httpd_req_t* r) { return r->status = "500", ESP_FAIL; }
inline esp_err_t httpd_req_get_url_query_str(httpd_req_t*, char*, size_t) { return ESP_ERR_NOT_FOUND; }
esp_err_t httpd_query_key_value(const char* q, const char* key, char* out, size_t n);
