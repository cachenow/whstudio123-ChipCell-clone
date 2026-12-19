// SPDX-License-Identifier: GPL-3.0-or-later
// Finite hardware playback. Both banks are CPU owned while staging.
#include <stdio.h>
#include "esp_attr.h"
#include "esp_cpu.h"
#include "esp_rom_sys.h"
#include "soc/hp_system_reg.h"
#include "soc/soc.h"
#include "rf_profile.h"
#include "cpu_cycles.h"
#include "replay.h"
#include "bank_digest.h"
#include "rf_channel.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define PLAY 0x2010900c
#define BANK HP_SYSTEM_TCM_DATA_DUMP_CTRL_REG
extern void phy_pbus_force_test(unsigned, unsigned, unsigned);

static bool IRAM_ATTR play(uint32_t when, unsigned mask, unsigned points, bool rf, unsigned *peak)
{
    // Gate the calibrated transmitter only for finite windows. The setup
    // lead comes from the older TDD probe. All targets use the original epoch.
    if (rf) {
        while ((int32_t)(esp_cpu_get_cycle_count() - (when - S31_CPU_US(32))) < 0) {
        }
        if ((int32_t)(esp_cpu_get_cycle_count() - (when - S31_CPU_US(20))) > 0)
            return false;
        REG_WRITE(0x20100890, (REG_READ(0x20100890) & ~0xf00u) | 0xe00u);
    }
    while ((int32_t)(esp_cpu_get_cycle_count() - when) < 0) {
    }
    unsigned lag = esp_cpu_get_cycle_count() - when;
    if (lag > S31_CPU_US(2)) {
        *peak = lag;
        return false;
    }
    if (rf) {
        REG_WRITE(BANK, mask);
        REG_WRITE(PLAY, points | BIT(31)); // one shot, loop disabled
    }
    lag = esp_cpu_get_cycle_count() - when;
    if (lag > *peak)
        *peak = lag;
    if (lag > S31_CPU_US(2))
        return false;
    unsigned elapsed;
    for (;;) {
        elapsed = esp_cpu_get_cycle_count() - when;
        if (rf ? (REG_READ(PLAY) & BIT(18)) != 0 : elapsed >= S31_CPU_NATIVE(points))
            break;
        if (elapsed > S31_CPU_NATIVE(points) + S31_CPU_US(20))
            return false;
    }
    if (rf) {
        REG_WRITE(PLAY, 0);
        REG_WRITE(BANK, 0);
        REG_WRITE(0x20100890, (REG_READ(0x20100890) & ~0xc00u) | 0x800u);
    }
    return elapsed + S31_CPU_US(3) >= S31_CPU_NATIVE(points) &&
           elapsed <= S31_CPU_NATIVE(points) + S31_CPU_US(20);
}

static void prepare_tx(const chipcell_rf_profile_t *profile)
{
    for (unsigned i = 0; i < profile->count; i++) {
        uint32_t c = profile->tx_commands[i];
        phy_pbus_force_test((c >> 2) & 15, (c >> 15) & 3, (c >> 6) & 511);
    }
    REG_WRITE(0x20100408, profile->tx_power_ctrl);
    REG_WRITE(0x20109c04, profile->tx_clock);
    REG_CLR_BIT(0x201070dc, BIT(16));
    REG_WRITE(0x20100890, (REG_READ(0x20100890) & ~0xf00u) | 0xa00u);
    esp_rom_delay_us(40);
}

#include "pbch_worker.h"

bool replay(bool rf, unsigned halves)
{
#ifndef CONFIG_CHIPCELL_SHIELDED_TX
    if (rf)
        return false;
#endif
    static bool used;
    static bool failed;
    if (failed || used || REG_READ(BANK) != 0 || !halves || halves > 12000 || !start_renderer()) {
        puts("PLAY reason=precondition ok=0");
        return false;
    }
    chipcell_rf_profile_t profile = {0};
    playback p;
#ifdef CONFIG_CHIPCELL_SHIELDED_TX
    if (rf) {
        used = true; // vendor calibration is a boot-time operation
        if (chipcell_rf_init(&profile) != ESP_OK) {
            puts("PLAY reason=rf_init ok=0");
            return false;
        }
    }
#endif
    const char *reason = "preload";
    bool ok = preload(&p, (void *)RF_BANK_A, (void *)RF_BANK_B);
    if (!rf) {
        for (int n = 0; n < HALF_COUNT && ok; n++) {
            stage(&p, n);
            reason = "readback";
            ok = verify(&p, n) && (tx_hz() != DIGEST_HZ || bank_digest(&p) == expected_digest[n]);
            if (!ok)
                printf("BANK half=%d readback=failed\n", n);
            vTaskDelay(1);
        }
    }
    unsigned peak = 0, copy_max = 0, tail_max = 0, done = 0, fill_max = 0;
    if (ok) {
        stage_lead(&p, 0);
        if (rf)
            prepare_tx(&profile);
        unsigned at = esp_cpu_get_cycle_count() + S31_CPU_US(100);
        for (unsigned h = 0; h < halves; h++, at += S31_CPU_US(5000)) {
            reason = "lead_play";
            if (!play(at, 0x00ff0000, LEAD * PAGE, rf, &peak)) {
                ok = false;
                break;
            }
            // Both banks are now released for 2776 us. Fill this half's tail
            // and the next lead here. No copy in the short sf4/9 -> sf0/5 gap.
            // Start the following frame's PBCH nearly 9 ms before its RF deadline.
            reason = "pbch_submit";
            if (!(h & 1) && h + 2 < halves &&
                xTaskNotify(renderer, h + 2, eSetValueWithoutOverwrite) != pdPASS) {
                ok = false;
                break;
            }
            unsigned begin = esp_cpu_get_cycle_count();
            unsigned released = begin;
            stage_tail(&p, h);
            unsigned spent = esp_cpu_get_cycle_count() - begin;
            if (spent > tail_max)
                tail_max = spent;
            begin = esp_cpu_get_cycle_count();
            if (h + 1 < halves) {
                stage_base(&p, h + 1);
                if (h & 1) {
                    reason = "pbch_late";
                    if (__atomic_load_n(&published, __ATOMIC_ACQUIRE) != h + 1) {
                        ok = false;
                        break;
                    }
                    overlay(&p);
                }
            }
            spent = esp_cpu_get_cycle_count() - begin;
            if (spent > copy_max)
                copy_max = spent;
            unsigned fill = esp_cpu_get_cycle_count() - released;
            if (fill > fill_max)
                fill_max = fill;
            reason = "fill_late";
            if (fill > S31_CPU_US(4000 - 32) - S31_CPU_NATIVE(LEAD * PAGE)) {
                ok = false;
                break;
            }
            // Idle task gets a tick only in a measured slack window once per second.
            if (h % 200 == 10 &&
                (int32_t)(at + S31_CPU_US(3968) - esp_cpu_get_cycle_count()) > (int)S31_CPU_US(1400))
                vTaskDelay(1);
            reason = "tail_play";
            if (!play(at + S31_CPU_US(4000), 0xff000000, TAIL * PAGE, rf, &peak)) {
                ok = false;
                break;
            }
            done++;
        }
    }
    if (rf) {
        REG_WRITE(PLAY, 0);
        REG_WRITE(BANK, 0);
        REG_WRITE(0x20100890, (REG_READ(0x20100890) & ~0xc00u) | 0x800u);
        chipcell_rf_off();
    }
    if (!ok)
        failed = true;
    printf(
        "PLAY rf=%u MHz=%u halves=%u/%u pbch_max_cycles=%u cached=%u lead_max_cycles=%u tail_max_cycles=%u "
        "fill_max_cycles=%u budget_cycles=%u start_late_max_cycles=%u reason=%s published=%u ok=%u\n",
        rf, RF_CARRIER_MHZ, done, halves, ok ? render_max : 0, p.cached, copy_max, tail_max, fill_max,
        (unsigned)(S31_CPU_US(4000 - 32) - S31_CPU_NATIVE(LEAD * PAGE)), peak, ok ? "complete" : reason,
        __atomic_load_n(&published, __ATOMIC_ACQUIRE), ok);
    return ok;
}
