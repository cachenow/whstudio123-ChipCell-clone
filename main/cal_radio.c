// SPDX-License-Identifier: GPL-3.0-or-later
// RX-only short capture. Register sequence adapted from the S31 RF engine
// and ESPARGOS/esp-sdr burst receiver e74f2a470972ec163c247f1fe88d32e08579242a.
// Never initialize the TX profile here (it starts a calibration tone).
#include "sdkconfig.h"
#include "startup.h"
#ifdef CONFIG_CHIPCELL_SHIELDED_TX
#define SHIELDED_TX 1
#else
#define SHIELDED_TX 0
#endif
#include "diagnostics.h"
#include <math.h>
#include "esp_cpu.h"
#include "esp_attr.h"
#include "esp_system.h"
#include "esp_ipc_isr.h"
#include "esp_phy_cert_test.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "nvs_flash.h"
#ifdef CONFIG_CHIPCELL_HOLDOVER
#include "holdover.h"
#include "nvs.h"
static hold_hint hint;
#endif
#include "soc/soc.h"
#include "soc/hp_system_reg.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "rf_profile.h"
#include "rf_channel.h"
#include "cpu_cycles.h"
#include "rx_pll_cal.h"

#define BANK HP_SYSTEM_TCM_DATA_DUMP_CTRL_REG
#define CTRL 0x20109004
#define MODE 0x20109008
enum { CAPACITY = 26624, SETTLE = 256, MAX_TRIES = 512 };
_Static_assert(RX_WORDS + SETTLE + 2048 < CAPACITY, "ADC stop margin");
_Static_assert(RF_BANK_B + 4 * (CAPACITY + 4) < 0x2f07af00u, "ROM guard");

extern void phy_set_freq(unsigned, int), phy_chip_set_chan(unsigned, unsigned);
extern void phy_pbus_workmode(void), phy_pbus_xpd_tx_off(void), phy_pbus_xpd_rx_on(int);
extern void phy_force_txon(unsigned), phy_set_rxclk_en(int), phy_set_txclk_en(int);
extern void force_rx_gain(unsigned, unsigned, unsigned), phy_loopback_mode_en(unsigned);
extern void phy_bb_bss_cbw40_dig(unsigned), phy_bb_cbw_chan_cfg(unsigned), phy_wifi_fbw_sel(unsigned);

static bool tune(unsigned mhz)
{
    phy_force_txon(0);
    phy_pbus_xpd_tx_off();
    phy_set_txclk_en(0);
    phy_chip_set_chan(2412, 0);
    phy_set_freq(mhz, 0);
    bool locked = rx_pll_recover(mhz);
    phy_loopback_mode_en(0);
    phy_bb_bss_cbw40_dig(0);
    phy_bb_cbw_chan_cfg(0);
    phy_wifi_fbw_sel(0);
    phy_pbus_workmode();
    phy_pbus_xpd_tx_off();
    phy_pbus_xpd_rx_on(1);
    phy_force_txon(0);
    phy_set_rxclk_en(1);
    phy_set_txclk_en(0);
    REG_CLR_BIT(0x2010041c, BIT(18));
    REG_CLR_BIT(0x20100420, BIT(18));
    REG_CLR_BIT(0x201008cc, 0x00780000);
    REG_WRITE(0x201070b8, (REG_READ(0x201070b8) & ~7u) | 1u);
    REG_SET_BIT(0x20100800, BIT(2));
    REG_SET_BIT(HP_SYSTEM_TCM_RAM_PWR_CTRL0_REG, BIT(0));
    REG_SET_BIT(0x20109c04, BIT(31));
    REG_CLR_BIT(0x20109c04, BIT(21));
    REG_SET_BIT(0x20109c08, BIT(31));
    REG_SET_BIT(0x20109c14, 0xe400);
    REG_WRITE(0x20109c0c, (REG_READ(0x20109c0c) & ~0xff00f000u) | 0x44004000);
    REG_SET_BIT(0x20109c10, BIT(31));
    REG_CLR_BIT(0x20109c10, BIT(31));
    REG_WRITE(0x20109018,
              (REG_READ(0x20109018) & ~0xffffffu) | 24 | (25 << 6) | (26 << 12) | (27 << 18) | BIT(24));
    force_rx_gain(1, 71, 0);
    vTaskDelay(pdMS_TO_TICKS(30));
    return locked && !rx_pll_status();
}

static unsigned last_count, last_cycles, misses, ipc_busy, ipc_recovered;
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static bool IRAM_ATTR snapshot(uint32_t *trigger)
{
    // Repeating every 10 ms can hit the same 1 ms RTOS tick indefinitely.
    // Retry only the safe IPC acquisition, never a started capture. Use the
    // actual trigger clock below for prediction and SFN checks.
    if (esp_ipc_isr_stall_other_cpu_safe() != ESP_OK) {
        ipc_busy++;
        esp_rom_delay_us(24);
        if (esp_ipc_isr_stall_other_cpu_safe() != ESP_OK)
            return false;
        ipc_recovered++;
    }
    taskENTER_CRITICAL(&mux);
    REG_WRITE(BANK, 0xff000000u);
    __asm__ volatile("fence" ::: "memory");
    REG_WRITE(MODE, (REG_READ(MODE) & ~0x01fe0000u) | (1u << 21) | (3u << 17));
    unsigned ctrl = (REG_READ(CTRL) & ~0x803fffffu) | CAPACITY | BIT(17);
    REG_WRITE(CTRL, ctrl | BIT(18));
    REG_WRITE(CTRL, ctrl);
    unsigned start = esp_cpu_get_cycle_count();
    REG_WRITE(CTRL, ctrl | BIT(31));
    REG_SET_BIT(CTRL, BIT(19));
    REG_CLR_BIT(CTRL, BIT(19));
    unsigned count;
    do {
        count = REG_READ(MODE) & 0x1ffffu;
    } while (count < RX_WORDS + SETTLE && esp_cpu_get_cycle_count() - start < S31_CPU_US(1570));
    REG_WRITE(CTRL, ctrl);
    unsigned cycles = esp_cpu_get_cycle_count() - start;
    REG_WRITE(BANK, 0);
    __asm__ volatile("fence" ::: "memory");
    taskEXIT_CRITICAL(&mux);
    esp_ipc_isr_release_other_cpu();
    *trigger = start;
    last_count = count;
    last_cycles = cycles;
    return count >= RX_WORDS + SETTLE && count < CAPACITY && cycles > S31_CPU_US(1430) &&
           cycles < S31_CPU_US(1490);
}

// Both reference channels share a deadline. If two full phase sweeps
// find no usable timing hint, give the next channel the remaining time.
static bool survey(int khz, boot_record *out, int64_t deadline, bool *clean)
{
    bool prior = *clean;
    *clean = false;
    printf("ChipCell phase=scan khz=%d\n", khz);
    int lo = (khz + 500) / 1000;
    if (!tune(lo)) {
        printf("ChipCell scan_failed khz=%d reason=pll\n", khz);
        return false;
    }
    volatile uint32_t *buf = (void *)RF_BANK_B;
    const uint32_t sentinel = 0xa55aa55a;
    cal_window window = {0};
    int good = 0;
    estimate result = {0};
    bool stable = false;
    float best = 0, sss = 0;
    int pci = -1;
    ipc_busy = ipc_recovered = misses = last_count = last_cycles = 0;
    bool tracked = false;
    int probes = 0, root = -1, hints = 0;
    int locked_pci = -1, failures = 0, searches = 0;
    uint32_t epoch = 0;
    uint32_t prev = esp_cpu_get_cycle_count(), scan = prev;
    int tracking = 0, decoded = 0, pss = 0, pbch = 0, rejected = 0;
    uint64_t ticks = 0;
    unsigned peak = 0;
    int64_t started = esp_timer_get_time(), end = started + 6000000;
    if (end > deadline)
        end = deadline;
    int blind = 0;
    bool alternate_gain = false;
    int first_ms = -1;
    for (int j = 0; j < MAX_TRIES && esp_timer_get_time() < end; j++) {
        vTaskDelay(1);
        for (int i = 0; i < CAPACITY + 4; i++)
            buf[i] = sentinel;
        // PBCH + SSS + PSS fit for ~718 us of each 10 ms frame.
        // Sweep 16 overlapping phases independent of DSP duration. Once
        // locked, keep the predicted frame epoch across cycle counter wrap.
        if (!tracked && !probes) {
            if (blind >= 32 && !hints && !decoded)
                break;
            // A complete unsuccessful sweep can be a gain problem.
            // Retry the same timing grid once with greater RX gain.
            // Never change gain while following a CRC-verified cell.
            if (blind == 16 && !decoded && !alternate_gain) {
                force_rx_gain(1, 78, 0);
                alternate_gain = true;
                vTaskDelay(pdMS_TO_TICKS(2));
            }
            scan += S31_CPU_US(625);
            blind++;
        }
        uint32_t target = tracked || probes ? epoch : scan;
        unsigned now = esp_cpu_get_cycle_count();
        while ((int32_t)(target - now) < (int)S31_CPU_US(50))
            target += S31_CPU_US(10000);
        if (tracked || probes)
            epoch = target;
        else
            scan = target;
        while ((int32_t)(esp_cpu_get_cycle_count() - target) < 0) {
        }
        uint32_t start;
        if (!snapshot(&start)) {
            misses++;
            continue;
        }
        ticks += (uint32_t)(start - prev);
        prev = start;
        for (int i = 0; i < 4; i++)
            if (buf[CAPACITY + i] != sentinel) {
                printf("ChipCell scan_failed khz=%d reason=adc_overrun\n", khz);
                return false;
            }
        for (int i = SETTLE; i < SETTLE + RX_WORDS; i++)
            if (buf[i] == sentinel) {
                printf("ChipCell scan_failed khz=%d reason=adc_gap\n", khz);
                return false;
            }
        good++;
        reading hit;
        unsigned begin = esp_cpu_get_cycle_count();
        const observation *last = tracked ? &window.samples[window.count - 1] : NULL;
        bool ok = cal_decode((const uint32_t *)buf + SETTLE, (khz - lo * 1000) * 1000,
                             tracked ? locked_pci : -1, (tracked || probes) ? root : -1,
                             last, ticks, &hit);
        unsigned cycles = esp_cpu_get_cycle_count() - begin;
        if (cycles > peak)
            peak = cycles;
        if (hit.pss > best)
            best = hit.pss;
        if (hit.sss > sss) {
            sss = hit.sss;
            pci = hit.pci;
        }
        tracking += tracked;
        pss += hit.pss_found;
        pbch += hit.pbch_attempted;
        if (!ok || !cal_add(&window, &(observation){ticks, hit})) {
            if (ok)
                prior = false; // CRC-valid but inconsistent identity or frame timing
            // PSS repeats every 5 ms. A strong peak gives timing and root
            // even when SSS is ambiguous. Alternate the two half-frames
            // before resuming the sweep. Only a CRC-valid MIB can lock.
            if (probes) {
                probes--;
                epoch += S31_CPU_US(5000);
            } else if (!tracked && hit.pss >= CAL_PSS_HINT && hit.pci >= 0) {
                root = hit.pci % 3;
                probes = 12;
                hints++;
                epoch = start + (int32_t)lroundf((hit.peak - 1920) * (S31_CPU_MHZ / 1.92f)) +
                        S31_CPU_US(5000);
            } else if (tracked && ++failures == 32) {
                tracked = false;
                scan = start;
                searches++;
                window.count = 0;
                result = (estimate){0};
            }
            continue;
        }
        if (decoded == 0)
            first_ms = (int)((esp_timer_get_time() - started) / 1000);
        decoded++;
#ifdef CONFIG_CHIPCELL_HOLDOVER
        hold_observe(&hint, khz, hit.hz);
#endif
        failures = 0;
        probes = 0;
        root = hit.pci % 3;
        locked_pci = hit.pci;
        CELL_DETAIL("CAL_MIB khz=%d pci=%d rb=%d ports=%d sfn=%d cfo=%.1f pss=%.2f sss=%.2f crs=%.2f\n", khz,
               hit.pci, hit.rb, hit.ports, hit.sfn, hit.hz, hit.pss, hit.sss, hit.crs);
        tracked = true;
        // Spend the remaining shared budget on a nearly complete window
        // instead of abandoning this PCI to start a second blind search.
        if (window.count >= CAL_MIN / 2)
            end = deadline;
        epoch = start + (int32_t)lroundf((hit.peak - 1920) * (S31_CPU_MHZ / 1.92f));
        if (window.count < CAL_MIN)
            continue;
        if (!cal_estimate(&window, khz, &result)) {
            rejected++;
            continue;
        }
        // Transfer the reference error to the carrier in 200 Hz steps.
        // The reference frequency is in kHz and the carrier is in whole MHz.
        const unsigned scale = RF_CENTER_HZ / 1000u / 200u;
        *out = (boot_record){.khz = khz,
                             .pci = hit.pci,
                             .rb = hit.rb,
                             .ports = hit.ports,
                             .hz10 = lroundf(result.hz * 10),
                             .spread10 = lroundf(result.span * 10),
                             .tx = 200 * (int)roundf(result.hz * scale / khz)};
        stable = true;
        break;
    }
    if (!stable)
        printf("ChipCell scan_failed khz=%d reason=%s decoded=%d misses=%u\n", khz,
               !good ? "capture" : !decoded ? "no_mib" : rejected ? "unstable" : "short_window",
               decoded, misses);
    CELL_DETAIL("CAL_GAIN final=%d blind=%d\n", alternate_gain ? 78 : 71, blind);
    CELL_DETAIL("CAL_WINDOW n=%d used=%d mad=%.1f drift=%.1f span=%.1f first_ms=%d\n",
           window.count, result.used, result.mad, result.drift, result.span, first_ms);
    CELL_DETAIL("CAL_IPC busy=%u recovered=%u\n", ipc_busy, ipc_recovered);
    CELL_DETAIL("CAL_DIAG misses=%u words=%u us=%u peak=%.3f sss=%.3f pci=%d\n", misses, last_count,
           last_cycles / S31_CPU_MHZ, best, sss, pci);
    CELL_DETAIL("CAL_RX khz=%d captures=%d tracked=%d hints=%d pss=%d pbch_attempts=%d decoded=%d used=%d "
           "rejected_windows=%d max_dsp_us=%u reacquire=%d ms=%u\n",
           khz, good, tracking, hints, pss, pbch, decoded, result.used, rejected, peak / S31_CPU_MHZ,
           searches, (unsigned)((esp_timer_get_time() - started) / 1000));
    // A full window that failed stability checks must not fall back.
    *clean = prior && good >= 4 && !misses && !rejected && decoded < CAL_MIN && !rx_pll_status();
    return stable;
}

// One-shot software restart separates the RX-only PHY session from the
// original TX initialization. The one-shot arm flag lives only in RTC RAM.
static RTC_NOINIT_ATTR boot_record pending;
enum boot_path cal_resume(boot_record *out)
{
    esp_reset_reason_t reason = esp_reset_reason();
    *out = pending;
    pending.magic = 0;
    bool cold = reason == ESP_RST_POWERON || reason == ESP_RST_EXT || reason == ESP_RST_USB;
    enum boot_path path = boot_take(out, cold, reason == ESP_RST_SW, SHIELDED_TX);
    CELL_DETAIL("BOOT reset=%d path=%d auto_lab=%d\n", reason, path, SHIELDED_TX);
    return path;
}

#ifdef CONFIG_CHIPCELL_HOLDOVER
// Run only after RF shutdown. Never touch the subscriber namespace.
// NVS checks its blob CRC. Validate the full profile and read back
// the committed use count before allowing a cached restart.
static bool saved_reference(boot_record *r, bool fresh)
{
    nvs_handle_t n;
    if (nvs_open("cell_rf", NVS_READWRITE, &n) != ESP_OK)
        return false;
    holdover h = {0};
    size_t size = sizeof h;
    bool found = nvs_get_blob(n, "ref_v1", &h, &size) == ESP_OK && size == sizeof h && hold_valid(&h);
    bool ok = false;
    if (fresh) {
        if (found && !h.used && h.ref.tx == r->tx && h.ref.khz == r->khz && h.ref.pci == r->pci) {
            ok = true; // unchanged correction, avoid an unnecessary flash write
            goto done;
        }
        h = (holdover){HOLD_VERSION, RF_CENTER_HZ, 0, *r};
        if (!hold_valid(&h))
            goto done;
    } else {
        if (!found)
            goto done;
        if (!hold_agrees(&hint, h.ref.tx)) {
            printf("CAL_CONFLICT n=%u lo=%.1f hi=%.1f cached=%d\n", hint.n, hint.lo, hint.hi, h.ref.tx);
            goto done;
        }
        h.used++;
    }
    if (nvs_set_blob(n, "ref_v1", &h, sizeof h) != ESP_OK || nvs_commit(n) != ESP_OK)
        goto done;
    holdover check;
    size = sizeof check;
    ok = nvs_get_blob(n, "ref_v1", &check, &size) == ESP_OK && size == sizeof check &&
         check.version == h.version && check.center == h.center && check.used == h.used &&
         check.ref.magic == BOOT_MAGIC && check.ref.check == h.ref.check &&
         boot_check(&check.ref) == h.ref.check;
    if (ok && !fresh) {
        *r = h.ref;
        printf("CAL_HOLDOVER source=cached use=%u limit=%u tx_hz=%d age=unknown hints=%u\n",
               (unsigned)h.used, HOLD_LIMIT, r->tx, hint.n);
    }
done:
    nvs_close(n);
    return ok;
}
#endif

bool calibrate(void)
{
    pending.magic = 0;
    if (REG_READ(BANK)) {
        puts("CAL bank busy");
        return false;
    }
    esp_err_t err = nvs_flash_init();
    if (err != ESP_OK) {
        printf("CAL nvs=%s\n", esp_err_to_name(err));
        return false;
    }
    esp_wifi_power_domain_on();
    esp_phy_rftest_config(1);
    esp_phy_rftest_init();
    esp_phy_test_start_stop(0);
    cal_init();
    boot_record record = {0};
#ifdef CONFIG_CHIPCELL_HOLDOVER
    hint = (hold_hint){0};
#endif
    int64_t started = esp_timer_get_time(), deadline = started + 8000000;
    bool clean = true;
    bool ok = survey(2330000, &record, deadline, &clean) ||
              (esp_timer_get_time() < deadline && survey(2624600, &record, deadline, &clean));
    CELL_DETAIL("CAL_TIME ms=%u\n", (unsigned)((esp_timer_get_time() - started) / 1000));
    chipcell_rf_off();
    if (ok) {
        printf("CAL_RESULT source=fresh khz=%d pci=%d rb=%d hz=%.1f span=%.1f tx_hz=%d\n",
               record.khz, record.pci, record.rb, record.hz10 / 10., record.spread10 / 10., record.tx);
        record.check = boot_check(&record);
        record.magic = BOOT_MAGIC;
#ifdef CONFIG_CHIPCELL_HOLDOVER
        printf("CAL_CACHE verified=%d\n", saved_reference(&record, true));
    } else if (clean && saved_reference(&record, false)) {
        // The same one-shot handoff, playback rehearsal and timeout apply.
#endif
    } else {
        return false;
    }
    record.magic = 0;
    pending = record;
    pending.magic = BOOT_MAGIC;
    return true;
}
