/* Adapted from firmware/s31_rf_probe/main/test_slot_tr.c and the pinned
 * ESPARGOS/esp-sdr receiver setup, e74f2a470972ec163c247f1fe88d32e08579242a.
 * SPDX-License-Identifier: GPL-3.0-or-later
 * All vendor calls run once before the timed slot engine starts. */

#include "diagnostics.h"
#include "esp_phy_cert_test.h"
#include "nvs_flash.h"
#include "soc/soc.h"
#include "soc/hp_system_reg.h"
#include "heap_memory_layout.h"
#include "rf_profile.h"
#include "rf_channel.h"
#include "rf_power_defaults.h"
#include "esp_rom_sys.h"

SOC_RESERVE_MEMORY_REGION(RF_BANK_A, 0x2f07f170, s31_chipcell_rf_banks);
extern void phy_force_txon(unsigned), phy_pbus_xpd_tx_off(void), phy_pbus_xpd_rx_off(void);
extern void phy_set_rxclk_en(int), phy_set_txclk_en(int);

#ifdef CONFIG_CHIPCELL_SHIELDED_TX
#include "rx_pll_cal.h"
extern uint32_t phy_pbus_rd(unsigned, unsigned);
extern void phy_pbus_workmode(void);
extern void phy_pbus_xpd_rx_on(int);
extern void phy_dac_rate_set(unsigned), force_rx_gain(unsigned, unsigned, unsigned);
extern void phy_set_freq(unsigned, int);
extern void phy_force_dig_gain(unsigned, unsigned, unsigned);
extern uint8_t phy_chip_i2c_readReg(unsigned, unsigned, unsigned);
extern void phy_chip_i2c_writeReg(unsigned, unsigned, unsigned, unsigned);
static esp_err_t tune_lte_carrier(const char *direction)
{
    /* The second argument is frequency offset, not the RX/TX direction.
     * Use the same direct PLL interface as the qualified wideband receiver. */
    phy_set_freq(RF_CARRIER_MHZ, 0);
    bool recovered = rx_pll_recover(RF_CARRIER_MHZ);
    unsigned status = rx_pll_status();
    CELL_DETAIL("RF_CARRIER direction=%s requested_hz=%u pll_window=%u recovered=%u\n", direction, RF_CENTER_HZ,
           status, recovered);
    return recovered && status == 0 ? ESP_OK : ESP_FAIL;
}
static void apply_tx_operating_point(chipcell_rf_profile_t *p)
{
    /* Same narrow/HT20 triplet and two analog codes as upstream TX13 tests.
     * Apply after vendor RX setup, before freezing the timed TX control word. */
    REG_WRITE(0x20100874, REG_READ(0x20100874) & ~0x003f0000u);
    REG_WRITE(0x20109c18, REG_READ(0x20109c18) & ~0xcu);
    REG_WRITE(0x20107ce4, REG_READ(0x20107ce4) & ~0x1fu);
    for (unsigned reg = 12; reg <= 13; reg++) {
        unsigned old = phy_chip_i2c_readReg(0x67, 1, reg);
        phy_chip_i2c_writeReg(0x67, 1, reg, (old & ~63u) | RF_TX_FILTER_CODE);
    }
    phy_force_dig_gain(1, RF_TX_DIGITAL_GAIN_RAW, RF_TX_DIGITAL_GAIN_RAW);
    uint32_t power = REG_READ(0x20100408);
    power = (power & ~0x007e0000u) | BIT(23) | (RF_TX_ANALOG_INDEX << 17);
    REG_WRITE(0x20100408, power);
    p->tx_power_ctrl = power;
}
extern void phy_loopback_mode_en(unsigned), phy_bb_bss_cbw40_dig(unsigned), phy_bb_cbw_chan_cfg(unsigned),
    phy_wifi_fbw_sel(unsigned);
esp_err_t chipcell_rf_init(chipcell_rf_profile_t *p)
{
    const uint32_t backoff_qdb = 60;
    if (!p)
        return ESP_ERR_INVALID_ARG;
    esp_err_t e = nvs_flash_init();
    if (e != ESP_OK)
        return e;
    esp_wifi_power_domain_on();
    esp_phy_rftest_config(1);
    esp_phy_rftest_init();
    esp_phy_test_start_stop(0);
    REG_WRITE(HP_SYSTEM_TCM_DATA_DUMP_CTRL_REG, 0x00ff0000);
    REG_CLR_BIT(0x201008cc, 0x00780000);
    REG_WRITE(0x201070b8, (REG_READ(0x201070b8) & ~7u) | 1);
    REG_SET_BIT(0x20100800, BIT(2));
    REG_WRITE(0x20109c04, UINT32_MAX);
    REG_SET_BIT(HP_SYSTEM_TCM_RAM_PWR_CTRL0_REG, BIT(0));
    REG_SET_BIT(0x20109c08, BIT(31));
    REG_SET_BIT(0x20109c14, 0xe400);
    REG_WRITE(0x20109c0c, (REG_READ(0x20109c0c) & ~0xff00f000u) | 0x44004000);
    REG_SET_BIT(0x20109c10, BIT(31));
    REG_CLR_BIT(0x20109c10, BIT(31));
    uint32_t rx_ctrl = (REG_READ(0x20109004) & ~0x803fffffu) | RF_WRITER_POINTS | BIT(17);
    REG_WRITE(0x20109004, rx_ctrl | BIT(18));
    REG_WRITE(0x20109004, rx_ctrl);
    REG_WRITE(HP_SYSTEM_TCM_DATA_DUMP_CTRL_REG, 0);
    esp_phy_wifi_tx_tone(1, RF_CHANNEL, backoff_qdb);
    REG_CLR_BIT(0x2010041c, BIT(18));
    REG_CLR_BIT(0x20100420, BIT(18));
    if (tune_lte_carrier("TX") != ESP_OK) {
        esp_phy_wifi_tx_tone(0, RF_CHANNEL, backoff_qdb);
        chipcell_rf_off();
        return ESP_FAIL;
    }
    phy_dac_rate_set(0);
    phy_set_txclk_en(1);
    REG_CLR_BIT(0x20109c04, BIT(21));
    p->tx_clock = REG_READ(0x20109c04);
    /* phy_force_pwr_index: bit23 enables a forced calibrated table index,
     * bits22:17 select it. Preserve the observed control before RX setup;
     * this CW API was measured with force disabled and does not imply a
     * calibrated SRAM power setting. 0x2010702c is RX gain. */
    uint32_t tx[6][2], rx[6][2];
    for (unsigned b = 0; b < 6; b++)
        for (unsigned m = 0; m < 2; m++)
            tx[b][m] = phy_pbus_rd(b, m + 1);
    esp_phy_wifi_tx_tone(0, RF_CHANNEL, backoff_qdb);
    phy_loopback_mode_en(0);
    phy_bb_bss_cbw40_dig(0);
    phy_bb_cbw_chan_cfg(0);
    phy_wifi_fbw_sel(0);
    phy_pbus_workmode();
    phy_pbus_xpd_tx_off();
    phy_pbus_xpd_rx_on(1);
    phy_set_rxclk_en(1);
    phy_set_txclk_en(0);
#ifdef CONFIG_CHIPCELL_PRACH
    force_rx_gain(1, 45, 0);
#else
    force_rx_gain(1, 10, 0);
#endif
    if (tune_lte_carrier("RX") != ESP_OK) {
        chipcell_rf_off();
        return ESP_FAIL;
    }
    /* Confirmed 32 MHz family / source divider1 gives native16 Msps RX. */
    REG_CLR_BIT(0x20109c04, BIT(21));
    for (unsigned b = 0; b < 6; b++)
        for (unsigned m = 0; m < 2; m++)
            rx[b][m] = phy_pbus_rd(b, m + 1);
    p->count = 0;
    for (unsigned b = 0; b < 6; b++)
        for (unsigned m = 0; m < 2; m++) {
            if ((b == 5 && m == 1) || tx[b][m] == rx[b][m])
                continue;
            p->tx_commands[p->count] = (((tx[b][m] << 6) | (b << 2) | ((m + 1) << 15)) & 0x1fffcu) | 2;
            p->count++;
        }
    phy_set_txclk_en(1);
    phy_set_rxclk_en(1);
    uint32_t rx_source = (REG_READ(0x20109008) & ~0x01fe0000u) | (1u << 21) | (3u << 17);
    REG_WRITE(0x20109008, rx_source);
    REG_WRITE(0x20109018,
              (REG_READ(0x20109018) & ~0xffffffu) | 24 | (25 << 6) | (26 << 12) | (27 << 18) | BIT(24));
    REG_WRITE(0x2010900c, 0);
    REG_WRITE(HP_SYSTEM_TCM_DATA_DUMP_CTRL_REG, 0);
#ifdef CONFIG_CHIPCELL_PRACH
    // Disable automatic gain changes only for timed duplex operation.
    unsigned agc_was_off = !!(REG_READ(0x20107030) & BIT(29));
    REG_SET_BIT(0x20107030, BIT(29));
    __asm__ volatile("fence rw,rw" ::: "memory");
    // RX and TX use separate filter registers. Set the nominal 13 MHz
    // RX bandwidth before taking the receive snapshot.
    for (unsigned reg = 4; reg <= 5; reg++) {
        unsigned old = phy_chip_i2c_readReg(0x67, 1, reg);
        phy_chip_i2c_writeReg(0x67, 1, reg, (old & ~63u) | 60u);
    }
    esp_rom_delay_us(10);
    unsigned i = phy_chip_i2c_readReg(0x67, 1, 4) & 63u;
    unsigned q = phy_chip_i2c_readReg(0x67, 1, 5) & 63u;
    CELL_DETAIL("RF_RX_FILTER nominal_mhz=13 codes=%u/%u\n", i, q);
    if (i != 60 || q != 60) {
        chipcell_rf_off();
        return ESP_FAIL;
    }
    p->rx_clock = REG_READ(0x20109c04);
    p->rx_gain = REG_READ(0x2010702c);
    CELL_DETAIL("RF_RX_GAIN index=%u agc_was_off=%u agc_off=%u\n", (unsigned)(p->rx_gain >> 24),
           agc_was_off, !!(REG_READ(0x20107030) & BIT(29)));
    p->rx_request = REG_READ(0x20100890) & 0xf00;
    for (unsigned i = 0; i < p->count; i++) {
        uint32_t c = p->tx_commands[i];
        uint32_t v = phy_pbus_rd((c >> 2) & 15, (c >> 15) & 3);
        p->rx_commands[i] = (c & ~0x7fc0u) | ((v << 6) & 0x7fc0u);
    }
#endif
    apply_tx_operating_point(p);
    CELL_DETAIL("RF_TX_GAIN analog=%u digital_signed=%d filter=narrow codes=%u/%u tx_prepare_ctrl=0x%08lx "
           "actual_dbm=uncalibrated\n",
           RF_TX_ANALOG_INDEX, RF_TX_DIGITAL_GAIN_SIGNED, RF_TX_FILTER_CODE, RF_TX_FILTER_CODE,
           (unsigned long)p->tx_power_ctrl);
    CELL_DETAIL("RF_CHANNEL channel=%u center_hz=%u rx_native_msps=16 tx_native_msps=16\n", RF_CHANNEL,
           RF_CENTER_HZ);
    return ESP_OK;
}
#endif

void chipcell_rf_off(void)
{
    REG_WRITE(0x2010900c, 0);
    REG_CLR_BIT(0x20109004, BIT(31));
    REG_WRITE(HP_SYSTEM_TCM_DATA_DUMP_CTRL_REG, 0);
    phy_force_txon(0);
    phy_pbus_xpd_tx_off();
    phy_pbus_xpd_rx_off();
    phy_set_txclk_en(0);
    phy_set_rxclk_en(0);
}
