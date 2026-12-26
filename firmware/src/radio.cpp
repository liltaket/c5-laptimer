// Function names and arguments from our own disassembly of Espressif's
// Apache-2.0 libphy.a / librftest.a (esp32c5); see docs/PROVENANCE.md of
// liltaket/esp32-c5-laprf-timer (commit a42d261), and its docs/RF_RESEARCH.md for
// the measurements below.
#include "radio.h"

#include <string.h>

#include "esp_event.h"
#include "esp_phy_init.h"
#include "esp_private/startup_internal.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "hal/modem_lpcon_ll.h"
#include "hal/modem_syscon_ll.h"
#include "hal/regi2c_ctrl_ll.h"
#include "soc/pcr_reg.h"
#include "soc/soc.h"

extern "C" {
// libphy
extern uint8_t phy_param[];
int phy_set_chanfreq(uint32_t mhz, uint8_t bwMode);
void phy_set_rf_freq_offset(uint8_t xtalSel, uint32_t mhz, int16_t trim);
void phy_pbus_workmode(void);
void phy_pbus_xpd_tx_off(void);
void phy_pbus_xpd_rx_on(int on);
void phy_set_rxclk_en(int on);
// The steps inside phy_set_rf_freq_offset (phy_set_rfpll_freq, then the 5G
// clock and frequency-memory updates). phy_set_rfpll_freq ends with
// ets_delay_us(300).
void phy_rfpll_set_freq(uint32_t mhz, uint8_t xtalSel, int16_t trim, void* sdm);
void phy_write_rfpll_sdm(void* sdm);
void phy_set_freq_i2c_new(uint32_t mhz);
void phy_restart_cal(void);
void phy_i2c_sdm_en(uint8_t is5g);
void phy_ckgen_5g_cal(uint32_t mhz);
void phy_freq_mem_change_5g_(void* sdm);
// librftest
void force_rx_gain(int enable, int index, int bt);

// librftest.a's wifi.o refers to cmd_parse, which only Espressif's RF test
// console defines. Nothing here uses that console.
int cmd_parse(void* arg) {
    (void)arg;
    return -1;
}
}

namespace radio {
namespace {
constexpr uint32_t kRegGain = 0x600A702C;   // forced index 24-31, force bit 23, max 8-14
constexpr int kParamXtalSel = 49;           // the byte phy_chip_set_chan forwards to the PLL setter
constexpr int kParamTrim = 30;              // the int16 it forwards as the third argument
constexpr int kBandSetupMhz = 5180;
constexpr int kParamMhz = 714;              // uint16 phy_set_rfpll_freq stores the MHz in
constexpr int kParam5g = 42;                // the 5G-band flag

int bandMode = 1;
bool txForcedOff = false, rxForcedOn = false;
bool asleep = false;
}  // namespace

// After a reset that is not an esp_restart(), such as the brownout detector's
// or the USB port's, the Wi-Fi receiver still has the list of its buffers from
// before and can write what it hears there. So this runs before the heap
// (init_heap, 100) hands that memory out. The same resets as ESP-IDF does
// before a restart (esp_system_reset_modules_on_exit()). ESP-IDF has its own
// since espressif/esp-idf ba78c33b6 (issue 19223): this can go with that version.
ESP_SYSTEM_INIT_FN(reset_modem, CORE, BIT(0), 2) {
    modem_syscon_ll_reset_all(&MODEM_SYSCON);
    modem_lpcon_ll_reset_all(&MODEM_LPCON);
    SET_PERI_REG_MASK(PCR_MODEM_CONF_REG, PCR_MODEM_RST_EN);
    CLEAR_PERI_REG_MASK(PCR_MODEM_CONF_REG, PCR_MODEM_RST_EN);
    // The clock of the bus to the analog parts, which only the bootloader sets
    // and the last of the three clears: the PHY is calibrated over that bus.
    regi2c_ctrl_ll_master_configure_clock();
    return ESP_OK;
}

bool begin(int bwMode, void (*step)(const char*)) {
    esp_event_loop_create_default();
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    if (esp_wifi_init(&cfg) != ESP_OK) return false;
    esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if (esp_wifi_set_mode(WIFI_MODE_NULL) != ESP_OK) return false;
    step("driver set up");
    if (esp_wifi_start() != ESP_OK) return false;   // calibrates the PHY
    step("PHY on");
    esp_wifi_set_ps(WIFI_PS_NONE);
    esp_wifi_set_promiscuous(true);
    esp_wifi_set_channel(1, WIFI_SECOND_CHAN_NONE);
    bandMode = bwMode;
    bandSetup(bwMode);
    step("on 5 GHz");
    return true;
}

void bandSetup(int bwMode) { phy_set_chanfreq(kBandSetupMhz, (uint8_t)(bwMode ? 1 : 0)); }

void txOff() {
    txForcedOff = true;
    phy_pbus_workmode();
    phy_pbus_xpd_tx_off();
}

void rxOn() {
    rxForcedOn = true;
    phy_pbus_xpd_rx_on(1);
    phy_set_rxclk_en(1);
}

// Wi-Fi holds the PHY from esp_wifi_start(); this drops and takes back that
// hold, so the PHY is really off in between.
void sleep() {
    if (asleep) return;
    esp_phy_disable(PHY_MODEM_WIFI);
    asleep = true;
}

void wake() {
    if (!asleep) return;
    esp_phy_enable(PHY_MODEM_WIFI);
    asleep = false;
    bandSetup(bandMode);
    if (txForcedOff) txOff();
    if (rxForcedOn) rxOn();
}

uint8_t xtalSel() { return phy_param[kParamXtalSel]; }

int16_t freqTrim() {
    int16_t t;
    memcpy(&t, phy_param + kParamTrim, sizeof t);
    return t;
}

void hop(int mhz) { phy_set_rf_freq_offset(xtalSel(), (uint32_t)mhz, freqTrim()); }

void hopNoWait(int mhz, uint32_t* stageUs, int skip) {
    uint32_t sdm[4] = {};   // phy_set_rf_freq_offset passes a 12-byte stack area
    uint32_t t = (uint32_t)esp_timer_get_time();
    auto mark = [&](int i) {
        uint32_t n = (uint32_t)esp_timer_get_time();
        if (stageUs) stageUs[i] = n - t;
        t = n;
    };
    uint16_t m16 = (uint16_t)mhz;
    memcpy(phy_param + kParamMhz, &m16, sizeof m16);
    phy_rfpll_set_freq((uint32_t)mhz, xtalSel(), freqTrim(), sdm);
    phy_write_rfpll_sdm(sdm);
    phy_set_freq_i2c_new((uint32_t)mhz);
    mark(0);
    phy_restart_cal();
    mark(1);
    bool is5g = phy_param[kParam5g] != 0;
    phy_i2c_sdm_en(is5g);
    mark(2);
    if (is5g && !(skip & 1)) phy_ckgen_5g_cal((uint32_t)mhz);
    mark(3);
    if ((is5g || mhz > 2482) && !(skip & 2)) phy_freq_mem_change_5g_(sdm);
    mark(4);
}

// Third argument 0: the direct register write, no Bluetooth path, no delay.
// Rewriting the force while it already holds disturbs the receiver (spikes
// after hops, the level wandering on a steady carrier; RF_RESEARCH.md),
// so the write happens only when the register says the lock is off or on
// another index.
void forceGain(int index) {
    uint32_t r = gainReg();
    if (((r >> 23) & 1u) && (r >> 24) == (uint32_t)index) return;
    force_rx_gain(1, index, 0);
}

uint32_t gainReg() { return *(volatile uint32_t*)kRegGain; }
int gainMax() { return (int)((gainReg() >> 8) & 0x7F); }

}  // namespace radio
