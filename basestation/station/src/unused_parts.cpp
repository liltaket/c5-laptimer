// Parts of the ready-made libraries that the base station never uses, left
// out of its image: over 170 kB. The Arduino core's libraries are built with
// everything switched on, and a call to a part, even one that is never made,
// brings in all of it. The linker takes a function from here before it looks
// in a library, so the part stays out.
//
// What the libraries do call does here what ESP-IDF's own code does with the
// part switched off. The rest should never be called: it returns an error its
// caller handles, and its name goes to the log and /api/station
// (unused_parts.h).
//
// The build checks the result (tools/image_check.py): that no part is back,
// and that the libraries are the ones this file was read against. A new
// function that the libraries need of a part brings the part back, and the
// link fails on what is then there twice.
//
// Left out: WPA3 and "enhanced open" Wi-Fi (the base station has no network
// and joins none), being an access point with a password, measuring distance
// over Wi-Fi (FTM), the ciphers ARIA and Camellia, which no Wi-Fi uses,
// passing packets on between networks under another address (NAPT), dial-up
// networking (PPP), USB as a host, the USB classes other than serial port,
// network and HID, the names of ESP-IDF's errors, the Arduino core's report
// about the chip, and a second copy of printf.
#include "unused_parts.h"

#include <Arduino.h>
#include <esp_netif.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#include <atomic>

#include "tusb.h"
#include "device/usbd_pvt.h"
#include "class/dfu/dfu_device.h"
#include "class/dfu/dfu_rt_device.h"
#include "class/midi/midi_device.h"
#include "class/msc/msc_device.h"
#include "class/vendor/vendor_device.h"
#include "class/video/video_device.h"

namespace {
std::atomic<const char*> refused[4];   // different names, in order

// Any task or an interrupt: only keeps the name (a literal).
void refuse(const char* name) {
    for (auto& slot : refused) {
        const char* there = nullptr;
        if (slot.compare_exchange_strong(there, name) || there == name) return;
    }
}
}  // namespace

const char* unusedParts::called(size_t i) { return i < std::size(refused) ? refused[i].load() : nullptr; }

extern "C" {

// ---------- WPA3 (components/wpa_supplicant, CONFIG_ESP_WIFI_ENABLE_WPA3_SAE and _OWE_STA) ----------
// The Wi-Fi library asks whether these handlers are there before it calls them.
void esp_wifi_register_wpa3_cb(void*) {}
void esp_wifi_register_wpa3_ap_cb(void*) {}
void esp_wifi_register_owe_cb(void*) {}
void esp_wpa3_free_sae_data(void) {}
void owe_deinit(void) {}
bool wpa3_hostap_auth_deinit(void) { return true; }
void* g_wpa3_hostap_auth_api_lock = nullptr;
void sae_clear_data(void*) {}
void sae_deinit_pt(void*) {}
bool sae_pk_valid_password(const char*) { return false; }
int wpa3_hostap_auth_init(void*) { refuse(__func__); return ESP_FAIL; }
int wpa3_hostap_post_evt(uint32_t, uint32_t) { refuse(__func__); return ESP_FAIL; }
int esp_send_sae_auth_reply(void) { refuse(__func__); return ESP_FAIL; }
void* auth_build_token_req(void) { refuse(__func__); return nullptr; }
int check_comeback_token(void) { refuse(__func__); return -1; }
void crypto_ecdh_deinit(void*) { refuse(__func__); }
void* crypto_ecdh_get_pubkey(void) { refuse(__func__); return nullptr; }
void* crypto_ecdh_init(int) { refuse(__func__); return nullptr; }
void* crypto_ecdh_set_peerkey(void) { refuse(__func__); return nullptr; }
int sae_check_confirm(void) { refuse(__func__); return -1; }
void sae_clear_temp_data(void*) { refuse(__func__); }
void* sae_derive_pt(void) { refuse(__func__); return nullptr; }
uint16_t sae_group_allowed(void) { refuse(__func__); return 77; }   // "group not supported"
uint16_t sae_parse_commit(void) { refuse(__func__); return 1; }     // "unspecified failure"
int sae_prepare_commit(void) { refuse(__func__); return -1; }
int sae_prepare_commit_pt(void) { refuse(__func__); return -1; }
int sae_process_commit(void) { refuse(__func__); return -1; }
int sae_write_commit(void) { refuse(__func__); return -1; }
int sae_write_confirm(void) { refuse(__func__); return -1; }

// ---------- access point with a password (components/wpa_supplicant, CONFIG_ESP_WIFI_SOFTAP_SUPPORT) ----------
// The Wi-Fi library has these as handlers, and calls them once it is an access point. goggle_radio.cpp never makes it one.
void* hostapd_get_hapd_data(void) { return nullptr; }   // as before hostap_init()
bool hostap_deinit(void* ap) { return ap ? (refuse(__func__), false) : true; }
void* hostap_init(void) { refuse(__func__); return nullptr; }
bool hostap_new_assoc_sta(void) { refuse(__func__); return false; }
bool wpa_ap_remove(uint8_t*) { refuse(__func__); return false; }
int esp_send_assoc_resp(void) { refuse(__func__); return 1; }   // "unspecified failure"
void wpa_receive(void) { refuse(__func__); }
void wpa_auth_sta_deinit(void*) { refuse(__func__); }

// ---------- distance over Wi-Fi (net80211, CONFIG_ESP_WIFI_FTM_ENABLE) ----------
bool ftm_is_initiator_supported(void) { return false; }   // what the frames say that this end can do
bool ftm_is_responder_supported(void) { return false; }
void ftm_responder_cleanup(void) {}
int ieee80211_ftm_detach(void) { return 0; }   // each time Wi-Fi is turned off, and all the library's own does
int ftm_start_initiator_local(void) { refuse(__func__); return ESP_FAIL; }
int ftm_initiator_get_report_local(void) { refuse(__func__); return ESP_FAIL; }
int ftm_initiator_end_session_local(void) { refuse(__func__); return ESP_FAIL; }
int ftm_responder_set_offset(void) { refuse(__func__); return ESP_FAIL; }
int ftm_validate_initiator_config(void) { refuse(__func__); return ESP_FAIL; }
void ieee80211_send_ftmr_process(void) { refuse(__func__); }
void ieee80211_ftm_req_timeout_process(void) { refuse(__func__); }
void ieee80211_tx_ftm_msmt_process(void) { refuse(__func__); }
void ieee80211_ftm_sess_timeout_process(void) { refuse(__func__); }

// ---------- ciphers (mbedtls, CONFIG_MBEDTLS_ARIA_C and _CAMELLIA_C) ----------
// Its table of ciphers names them. init and free have nothing to do then.
#define NO_CIPHER(name)                                                                      \
    void mbedtls_##name##_init(void*) {}                                                     \
    void mbedtls_##name##_free(void*) {}                                                     \
    int mbedtls_##name##_setkey_enc(void) { return refuse(__func__), kNoCipher; }            \
    int mbedtls_##name##_setkey_dec(void) { return refuse(__func__), kNoCipher; }            \
    int mbedtls_##name##_crypt_ecb(void) { return refuse(__func__), kNoCipher; }             \
    int mbedtls_##name##_crypt_cbc(void) { return refuse(__func__), kNoCipher; }             \
    int mbedtls_##name##_crypt_cfb128(void) { return refuse(__func__), kNoCipher; }          \
    int mbedtls_##name##_crypt_ctr(void) { return refuse(__func__), kNoCipher; }
constexpr int kNoCipher = -0x6080;   // MBEDTLS_ERR_CIPHER_FEATURE_UNAVAILABLE
NO_CIPHER(aria)
NO_CIPHER(camellia)

// ---------- NAPT (lwip, CONFIG_LWIP_IPV4_NAPT) ----------
// lwIP asks these about each packet, and they leave it as it is while NAPT is on for no network.
void ip_napt_recv(void*, void*) {}
int8_t ip_napt_forward(void*, void*, void*, void*) { return 0; }   // ERR_OK
uint8_t ip_napt_enable_netif(void*, int) { refuse(__func__); return 0; }

// ---------- PPP (components/esp_netif and lwip, CONFIG_LWIP_PPP_SUPPORT) ----------
int ppp_init(void) { return 0; }   // lwip_init() calls it
void* esp_netif_new_ppp(void*, const void*) { refuse(__func__); return nullptr; }
esp_err_t esp_netif_lwip_ppp_input(void*, void*, size_t, void*) { refuse(__func__); return ESP_ERR_NOT_SUPPORTED; }
void esp_netif_destroy_ppp(void*) { refuse(__func__); }
esp_err_t esp_netif_start_ppp(void*) { refuse(__func__); return ESP_ERR_NOT_SUPPORTED; }
esp_err_t esp_netif_stop_ppp(void*) { refuse(__func__); return ESP_ERR_NOT_SUPPORTED; }
void esp_netif_ppp_set_default_netif(void*) { refuse(__func__); }
esp_err_t esp_netif_ppp_set_auth_internal(void*, int, const char*, const char*) { refuse(__func__); return ESP_ERR_NOT_SUPPORTED; }

// ---------- USB as a host ----------
bool tuh_inited(void) { return false; }
bool tuh_rhport_init(uint8_t, const tusb_rhport_init_t*) { refuse(__func__); return false; }
bool tuh_deinit(uint8_t) { refuse(__func__); return false; }
void hcd_int_handler(uint8_t, bool) { refuse(__func__); }
bool usbh_edpt_claim(uint8_t, uint8_t) { refuse(__func__); return false; }
bool usbh_edpt_release(uint8_t, uint8_t) { refuse(__func__); return false; }
bool usbh_edpt_xfer_with_callback(uint8_t, uint8_t, uint8_t*, uint16_t, tuh_xfer_cb_t, uintptr_t) { refuse(__func__); return false; }

// ---------- USB classes: the device stack starts each, then asks each whose an interface is ----------
#define NO_USB_CLASS(name)                                                                                           \
    void name##_init(void) {}                                                                                        \
    bool name##_deinit(void) { return true; }                                                                        \
    void name##_reset(uint8_t) {}                                                                                    \
    uint16_t name##_open(uint8_t, tusb_desc_interface_t const*, uint16_t) { return 0; }                              \
    bool name##_control_xfer_cb(uint8_t, uint8_t, tusb_control_request_t const*) { return refuse(__func__), false; } \
    bool name##_xfer_cb(uint8_t, uint8_t, xfer_result_t, uint32_t) { return refuse(__func__), false; }
NO_USB_CLASS(mscd)
NO_USB_CLASS(midid)
NO_USB_CLASS(videod)
NO_USB_CLASS(vendord)
NO_USB_CLASS(dfu_moded)
NO_USB_CLASS(dfu_rtd)

// ---------- texts and printf ----------
const char* esp_err_to_name(esp_err_t) { return "ESP-IDF error"; }   // its number stands next to it

// printf to a FILE through the one to a buffer.
int _vfprintf_r(struct _reent*, FILE* f, const char* format, va_list args) {
    char line[160];
    va_list again;
    va_copy(again, args);
    const int n = vsnprintf(line, sizeof line, format, args);
    if (n > 0 && (size_t)n < sizeof line) {
        fwrite(line, 1, n, f);
    } else if (n > 0) {
        if (char* all = static_cast<char*>(malloc(n + 1))) {
            vsnprintf(all, n + 1, format, again);
            fwrite(all, 1, n, f);
            free(all);
        } else {
            fwrite(line, 1, sizeof line - 1, f);
        }
    }
    va_end(again);
    return n;
}

}  // extern "C"

// The Arduino core prints it only if a sketch asks for it.
void printBeforeSetupInfo(void) {}
void printAfterSetupInfo(void) {}
