// SPDX-License-Identifier: GPL-3.0-or-later
// Finite hardware playback. Both banks are CPU owned while staging.
#include <stdio.h>
#include <string.h>
#include "esp_attr.h"
#include "esp_cpu.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_rom_sys.h"
#include "soc/hp_system_reg.h"
#include "soc/soc.h"
#include "rf_profile.h"
#include "cpu_cycles.h"
#include "replay.h"
#include "bank_digest.h"
#include "rf_channel.h"
#include "diagnostics.h"
#include "progress.h"
#include "airtime.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define PLAY 0x2010900c
#define BANK HP_SYSTEM_TCM_DATA_DUMP_CTRL_REG
extern void phy_pbus_force_test(unsigned, unsigned, unsigned);

// Protect only the final few microseconds and trigger writes. Never
// mask interrupts during playback, capture, decoding or channel changes.
static inline unsigned IRAM_ATTR trigger_enter(unsigned when)
{
    while ((int32_t)(esp_cpu_get_cycle_count() - (when - S31_CPU_US(6))) < 0) {
    }
    unsigned mask = portSET_INTERRUPT_MASK_FROM_ISR();
    while ((int32_t)(esp_cpu_get_cycle_count() - when) < 0) {
    }
    return mask;
}
static inline void IRAM_ATTR trigger_leave(unsigned mask)
{
    portCLEAR_INTERRUPT_MASK_FROM_ISR(mask);
}

// For an extended SF4/SF9 the 8 us between banks belongs exclusively
// to the radio. Launch A here before returning to the protocol code.
// No flash access or bookkeeping on this path. The next call drains A.
static int gate_error, play_error;
static unsigned sample_gap, stale_clock, late_clock;
enum gate_mode { GATE_NORMAL, GATE_HOLD, GATE_RESUME };
static inline bool IRAM_ATTR fire(unsigned when, unsigned mask, unsigned points, bool rf, unsigned *peak)
{
    while ((int32_t)(esp_cpu_get_cycle_count() - when) < 0) {}
    unsigned lag = esp_cpu_get_cycle_count() - when;
    if (lag <= S31_CPU_US(2) && rf) {
        REG_WRITE(BANK, mask);
        REG_WRITE(PLAY, points | BIT(31));
        lag = esp_cpu_get_cycle_count() - when;
    }
    if (lag > *peak)
        *peak = lag;
    return lag <= S31_CPU_US(2);
}
static bool IRAM_ATTR play(uint32_t when, unsigned mask, unsigned points, bool rf, unsigned *peak,
                           enum gate_mode gate, unsigned next)
{
    // Gate the calibrated transmitter only for finite windows. The setup
    // lead comes from the older TDD probe. All targets use the original epoch.
    if (rf && gate != GATE_RESUME) {
        unsigned gate_mask = trigger_enter(when - S31_CPU_US(32));
        int late = (int32_t)(esp_cpu_get_cycle_count() - (when - S31_CPU_US(20)));
        if (late > 0) {
            gate_error = late;
            trigger_leave(gate_mask);
            return false;
        }
        REG_WRITE(0x20100890, (REG_READ(0x20100890) & ~0xf00u) | 0xe00u);
        trigger_leave(gate_mask);
    }
    if (gate != GATE_RESUME) {
        unsigned level = trigger_enter(when);
        bool ok = fire(when, mask, points, rf, peak);
        trigger_leave(level);
        if (!ok)
            return false;
    }
    unsigned saved = 0;
    bool paired = false;
    // The status bit is sticky. An interrupt between mcycle and PLAY
    // can make the old timestamp look like an early hardware completion.
    // Bound each observation and use the post-read time for validation.
    unsigned elapsed, before;
    for (;;) {
        before = esp_cpu_get_cycle_count() - when;
        if (gate == GATE_HOLD && !paired && before >= S31_CPU_NATIVE(points) - S31_CPU_US(6)) {
            saved = portSET_INTERRUPT_MASK_FROM_ISR();
            paired = true;
            continue;
        }
        bool finished = rf ? (REG_READ(PLAY) & BIT(18)) != 0 : before >= S31_CPU_NATIVE(points);
        elapsed = esp_cpu_get_cycle_count() - when;
        if (finished)
            break;
        if (elapsed > S31_CPU_NATIVE(points) + S31_CPU_US(20)) {
            if (paired)
                trigger_leave(saved);
            play_error = elapsed - S31_CPU_NATIVE(points);
            return false;
        }
    }
    if (rf) {
        REG_WRITE(PLAY, 0);
        REG_WRITE(BANK, 0);
        if (gate != GATE_HOLD)
            REG_WRITE(0x20100890, (REG_READ(0x20100890) & ~0xc00u) | 0x800u);
    }
    if (paired) {
        bool ok = elapsed <= S31_CPU_NATIVE(points) + S31_CPU_US(20) &&
                  fire(next, 0x00ff0000, LEAD * PAGE, rf, peak);
        trigger_leave(saved);
        if (!ok)
            return false;
    } else if (gate == GATE_HOLD) {
        play_error = elapsed - S31_CPU_NATIVE(points);
        return false;
    }
    unsigned gap = elapsed - before;
    if (gap > sample_gap)
        sample_gap = gap;
    int error = (int32_t)(elapsed - S31_CPU_NATIVE(points));
    if (before < S31_CPU_NATIVE(points) - S31_CPU_US(3) && error >= -(int)S31_CPU_US(3))
        stale_clock++;
    if (error > 0 && (unsigned)error > late_clock)
        late_clock = error;
    if (error < -(int)S31_CPU_US(3) || error > (int)S31_CPU_US(20)) {
        play_error = error;
        return false;
    }
    return true;
}

static void select_tx(const chipcell_rf_profile_t *profile)
{
    for (unsigned i = 0; i < profile->count; i++) {
        uint32_t c = profile->tx_commands[i];
        phy_pbus_force_test((c >> 2) & 15, (c >> 15) & 3, (c >> 6) & 511);
    }
    REG_WRITE(0x20100408, profile->tx_power_ctrl);
    REG_WRITE(0x20109c04, profile->tx_clock);
    REG_CLR_BIT(0x201070dc, BIT(16));
    REG_WRITE(0x20100890, (REG_READ(0x20100890) & ~0xf00u) | 0xa00u);
}

#include "pbch_worker.h"
#ifdef CONFIG_CHIPCELL_PRACH
#include "prach_radio.h"
#endif

bool replay(bool rf, unsigned halves)
{
#ifndef CONFIG_CHIPCELL_SHIELDED_TX
    if (rf)
        return false;
#endif
    gate_error = play_error = 0;
    sample_gap = stale_clock = late_clock = 0;
    static bool used;
    static bool failed;
    // USB reset can leave the last RF bank selected even after the
    // engines stop. Only reclaim a known owner on the initial dry run.
    static bool first = true;
    if (first && !rf && esp_reset_reason() == ESP_RST_USB) {
        uint32_t owner = REG_READ(BANK);
        if ((owner == 0x00ff0000u || owner == 0xff000000u) &&
            !(REG_READ(PLAY) & BIT(31)) && !(REG_READ(0x20109004) & BIT(31))) {
            REG_WRITE(BANK, 0);
            __asm__ volatile("fence" ::: "memory");
            if (!REG_READ(BANK))
                puts("ChipCell event=idle_bank_reclaimed");
        }
    }
    first = false;
    if (failed || used || REG_READ(BANK) != 0 || !halves || halves > 720000 || !start_renderer()) {
        puts("PLAY reason=precondition ok=0");
        return false;
    }
#ifdef CONFIG_CHIPCELL_PRACH
    enum { IDLE_HALF = 1 };
    unsigned submitted = 0;
    prach_init();
    ra = (ra_state){0};
#ifdef CONFIG_CHIPCELL_RAR
    memset(rar_statuses, 0, sizeof rar_statuses);
    cell = (exchange){0};
#ifdef CONFIG_CHIPCELL_IP
    drb_stats = (bearer_stats){0};
    ra.run_end = halves;
#endif
#ifdef CONFIG_CHIPCELL_IQ_PIPE
    bool piped = iq_pipe_init(&capture.msg3, (void *)RF_BANK_A, (void *)RF_BANK_B);
    CELL_DETAIL("IQ_PIPE enabled=%u\n", piped);
#endif
    rar_tx_init();
    ra.rehearse = !rf;
    pusch_rehearsal(ra.rehearse);
#endif
#else
    enum { IDLE_HALF = 10 };
#endif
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
#ifdef CONFIG_CHIPCELL_RAR
    // The complete pre-rotated cache bounds even-frame SF5 staging.
    wide_access = ok && playback_cached(&p);
#endif
    if (!rf) {
        for (int n = 0; n < HALF_COUNT && ok; n++) {
            stage(&p, n);
            if (!n && p.can_overlap) {
                begin_si(&p);
                finish_si(&p);
            }
#ifdef CONFIG_CHIPCELL_PRACH
            if (n % 4 == 2) {
                for (unsigned j = 0; j < TAIL * PAGE; j++)
                    p.b[j] = ~p.b[j];
                restore_tail(&p, n);
            }
#endif
            reason = "readback";
            ok = verify(&p, n) && (tx_hz() != DIGEST_HZ || bank_digest(&p) == expected_digest[n]);
            if (!ok)
                printf("BANK half=%d readback=failed\n", n);
            vTaskDelay(1);
        }
    }
    unsigned next_idle = IDLE_HALF;
#ifdef CONFIG_CHIPCELL_EXTEND_ON_UE
    const unsigned window = halves;
    const bool renewable = rf;
#else
    const bool renewable = false;
#endif
    unsigned peak = 0, copy_max = 0, tail_max = 0, done = 0, fill_max = 0;
    if (ok) {
        stage_lead(&p, 0);
        if (rf) {
            select_tx(&profile);
            esp_rom_delay_us(40);
        }
        unsigned at = esp_cpu_get_cycle_count() + S31_CPU_US(100);
        bool resume = false;
        // A positive correction means the shared crystal is slow.
        // Correct the 5 ms frame epoch as well as the RF carrier. Keep
        // fractions in Hz * cycles, without accumulating rounding error.
        const int step = tx_hz() * (int)(S31_CPU_US(5000) / 1000);
        int residual = 0;
        unsigned next = at;
        for (unsigned h = 0; before_end(h, halves); h++) {
            at = next;
            residual += step;
            int cycles = residual / (int)(RF_CENTER_HZ / 1000);
            next = at + S31_CPU_US(5000) - cycles;
            residual -= cycles * (int)(RF_CENTER_HZ / 1000);
            reason = "lead_play";
            if (!play(at, 0x00ff0000, LEAD * PAGE, rf, &peak, resume ? GATE_RESUME : GATE_NORMAL, 0)) {
                ok = false;
                break;
            }
            // The next 2776 us include any capture into B. Prepare the
            // tail and the next lead before the short SF4/9 -> SF0/5 gap.
            // Start the following frame's PBCH nearly 9 ms before its RF deadline.
            reason = "pbch_submit";
            // A registration in the final frame can renew the deadline
            // after this submission slot. Prepare its PBCH speculatively.
            if (!(h & 1) && (renewable || before_end(h + 2, halves)) &&
                xTaskNotify(renderer, job_word(0, h + 2), eSetValueWithoutOverwrite) != pdPASS) {
                ok = false;
                break;
            }
            unsigned begin = esp_cpu_get_cycle_count();
            unsigned released = begin;
#ifdef CONFIG_CHIPCELL_PRACH
            bool listen = h % 4 == 2;
#ifdef CONFIG_CHIPCELL_RAR
            if (wide_access)
                listen = !(h & 1) && response_slot(h + 1);
            enum sf7_kind kind = sf7_plan(h, halves);
            if (ra.grant_pending && ra.grant_ready == h) {
                // The SF1 containing the grant has actually finished.
                ra.grant_pending = false;
                ra.grants++;
                if (ra.session_blocks++)
                    ra.repeat_grants++;
                ra.ul_due = h + 1;
            }
            bool status = ra.status_due && ra.status_due == h;
            bool dcch = ra.dl_due && ra.dl_due == h;
            // A decoded replacement Msg3 cancels the old session in
            // feedback_after_sf9. An empty receive window must not do so.
#ifdef CONFIG_CHIPCELL_IP
            // Reclaim phase 10 only while this single UE is actively
            // returning good uplink blocks. A silent UE still has the
            // normal PRACH opportunity and full recovery periods.
            bool active = h - ra.last_ul_ok < HALF_COUNT;
            if (ra.resume_due || (ra.refresh && !ra.reacquire && h % HALF_COUNT != 10))
                listen = false;
            // SF4 has the same CRS and DCI in every frame. Even SFNs
            // must also stage 126 cold pages for SF5. Only use them
            // with the pre-rotated page cache and a responsive UE.
            bool extra = h % 4 == 3 && active && playback_cached(&p);
            if (ra.refresh && !ra.reacquire && (h % 4 == 1 || extra) && (h % HALF_COUNT != 9 || active) &&
                before_end(h + 1, halves) &&
                ra.refresh != h + 1 && (kind == SF7_NONE || kind == SF7_UL || kind == SF7_GRANT) &&
                !ra.msg3_due && !ra.setup_due && !ra.status_due && !ra.dl_due &&
                !__atomic_load_n(&ra.busy, __ATOMIC_ACQUIRE) && drb_pending()) {
                if (kind == SF7_UL) {
                    ra.data_due = h + 1;
                } else {
                    __atomic_store_n(&ra.busy, 1, __ATOMIC_RELEASE);
                    if (xTaskNotify(renderer, job_word(DRB_JOB, h + 1), eSetValueWithoutOverwrite) == pdPASS)
                        ra.data_due = h + 1;
                    else
                        __atomic_store_n(&ra.busy, 0, __ATOMIC_RELEASE);
                }
            }
            bool data = ra.data_due && ra.data_due == h;
            if (data)
                ra.data_due = 0;
#else
            const bool data = false;
#endif
            // Prepare the TA on the worker one half-frame early. The last
            // PRACH job has retired and the next SF3 is reserved for TA.
            if (ra.refresh == h + 1 && kind == SF7_NONE && !ra.msg3_due && !ra.dl_due &&
#ifdef CONFIG_CHIPCELL_IP
                !ra.reacquire &&
#endif
                !ra.setup_due && !ra.sr_until &&
                !__atomic_load_n(&ra.busy, __ATOMIC_ACQUIRE)) {
                __atomic_store_n(&ra.busy, 1, __ATOMIC_RELEASE);
                if (xTaskNotify(renderer, job_word(1u << 27, ra.refresh), eSetValueWithoutOverwrite) != pdPASS)
                    __atomic_store_n(&ra.busy, 0, __ATOMIC_RELEASE);
            }
            bool refresh = ra.refresh && h == ra.refresh;
            if (refresh) {
                ra.refresh = h + 160;
                if (ra.msg3_due || ra.setup_due || ra.dl_due || ra.status_due ||
                    __atomic_load_n(&ra.busy, __ATOMIC_ACQUIRE) || ra.ta_ready != h) {
                    refresh = false;
                    ra.ta_skip++;
                }
            }
            bool pending = ra.pending;
#ifdef CONFIG_CHIPCELL_IP
            if (ra.reacquire) {
                pending = false;
                if (!response_slot(h + 1))
                    listen = false;
            }
#endif
            bool occupied = data || refresh || ra.msg3_due || ra.setup_due || ra.dl_due || ra.sr_until || ra.ul_due || pending ||
                            ra.status_due || kind == SF7_SR || kind == SF7_UL;
            bool setup = ra.setup_due && ra.setup_due == h;
            bool reject = setup && ra.reject_due == h;
            if (reject)
                ra.reject_due = 0;
            bool feedback = false;
            if (setup || occupied)
                listen = false;
#endif
            if (!listen)
#endif
                stage_tail(&p, h);
            unsigned spent = esp_cpu_get_cycle_count() - begin;
            if (spent > tail_max)
                tail_max = spent;
            begin = esp_cpu_get_cycle_count();
            if (before_end(h + 1, halves)) {
#if defined(CONFIG_CHIPCELL_IP) && defined(CONFIG_SPIRAM)
                if (kind == SF7_UL && p.can_overlap && h % HALF_COUNT == HALF_COUNT - 1)
                    begin_si(&p);
                else
#endif
                    stage_base(&p, h + 1);
                if (h & 1) {
                    reason = "pbch_late";
                    if (__atomic_load_n(&published, __ATOMIC_ACQUIRE) != h + 1) {
                        ok = false;
                        break;
                    }
                    if (!p.lead_pending)
                        overlay(&p);
                }
            }
            spent = esp_cpu_get_cycle_count() - begin;
            if (spent > copy_max)
                copy_max = spent;
            unsigned tail_points = TAIL * PAGE;
            resume = false;
#ifdef CONFIG_CHIPCELL_RAR
            if (kind == SF7_GRANT) {
                if (!schedule_block(&p, h, at, &reason)) {
                    ok = false;
                    break;
                }
            } else if (kind != SF7_NONE) {
                if (kind == SF7_MSG3)
                    ra.msg3_due = 0;
                if (kind == SF7_UL) {
                    ra.ul_due = 0;
                    ra.ul_last = h;
                }
                unsigned captures = ra.msg3_captures + ra.ul_captures;
                if (!listen_sf7(&p, &profile, h, at, rf, &reason, kind)) {
                    ok = false;
                    break;
                }
                feedback = ra.msg3_captures + ra.ul_captures != captures && before_end(h + 1, halves);
            }
#ifdef CONFIG_CHIPCELL_ECHO_PROBE
            if (rf && h == ack_due && h && (kind == SF7_NONE || kind == SF7_GRANT)) {
                reason = "sf8_adc";
                if (!measure_sf8(&p, &profile, at)) {
                    ok = false;
                    break;
                }
            }
#endif
#ifdef CONFIG_CHIPCELL_IP
            // Only the mixer reads capture.rar. Until now CPU1 was
            // filling independent bank pages, so let CPU0 finish in
            // parallel. Do not wait, and never consume an older render.
            if (data) {
                bool busy = __atomic_load_n(&ra.busy, __ATOMIC_ACQUIRE);
                if (busy || ra.data_ready != h) {
                    if (CELL_VERBOSE) {
                        ra.data_busy += busy;
                        ra.data_unready += !busy;
                    }
                    ra.data_deferred++;
                    data = false;
                }
            }
#endif
            if (refresh || data) {
                ra.setup_guard = h + 1;
                unsigned deadline = at + S31_CPU_US(3788);
                bool ready =
#ifdef CONFIG_CHIPCELL_IP
                    data ? drb_stage(&p, &capture.rar, !ra.dl_ndi, deadline) :
#endif
                    dcch_stage(&p, &capture.rar, !ra.dl_ndi, deadline);
                if (ready) {
                    ra.dl_ndi = !ra.dl_ndi;
                    tail_points = RAR_POINTS;
                    resume = before_end(h + 1, halves);
                } else {
                    restore_tail(&p, h);
#ifdef CONFIG_CHIPCELL_IP
                    if (data)
                        ra.data_deferred++;
                    else
#endif
                        ra.ta_skip++;
                }
            } else if (dcch) {
                ra.dl_due = 0;
                if (__atomic_load_n(&ra.busy, __ATOMIC_ACQUIRE)) {
                    ra.dl_due = h + 4;
                } else if (cell.ready) {
                    if (!dcch_stage(&p, &capture.rar, !ra.dl_ndi, at + S31_CPU_US(3788))) {
                        reason = "dcch_late";
                        ok = false;
                        break;
                    }
                    ra.dl_ndi = !ra.dl_ndi;
                    tail_points = RAR_POINTS;
                    resume = before_end(h + 1, halves);
                    if (cell.waiting) {
                        // The final DL segment solicits an uplink response.
                        // Allow time for SIM processing with further small
                        // grants when the first PDU carries only a STATUS.
                        ra.session_blocks = 0;
                        ra.pending = true;
                        ra.direct++;
                    }
                } else if (cell.waiting) {
                    // Reconfiguration complete precedes a separate Attach Complete.
                    ra.session_blocks = 0;
                    ra.pending = true;
                    ra.direct++;
                } else if (cell.ctx.stage == EPS_REGISTERED) {
#ifdef CONFIG_CHIPCELL_IP
                    // Phase 2 follows a grant-free SF7, even at saturation.
                    ra.last_ul_ok = h;
                    ra.refresh = h + 160 - ((h - 2) % HALF_COUNT);
#else
                    ra.refresh = h + 160;
#endif
                }
            } else if ((setup || status) ? stage_setup(&p, h, at, status)
                                         : (!occupied && stage_response(&p, h, at))) {
                tail_points = RAR_POINTS;
                resume = before_end(h + 1, halves);
            }
#endif
#ifdef CONFIG_CHIPCELL_RAR
            // The rendered SF4 now lives in bank B. Reuse its scratch
            // on CPU0, leaving four half frames for the next DL segment.
            if (tail_points == RAR_POINTS && ((status && cell.new_input) || (dcch && !cell.waiting))) {
                ra.dl_due = h + 4;
                __atomic_store_n(&ra.busy, 1, __ATOMIC_RELEASE);
                if (xTaskNotify(renderer, EPS_JOB, eSetValueWithoutOverwrite) != pdPASS) {
                    __atomic_store_n(&ra.busy, 0, __ATOMIC_RELEASE);
                    reason = "eps_submit";
                    ok = false;
                    break;
                }
            }
#endif
            unsigned fill = esp_cpu_get_cycle_count() - released;
#if defined(CONFIG_CHIPCELL_RAR) && defined(CONFIG_CHIPCELL_IP)
            if (data && h % 4 == 0 && fill > ra.even_fill_max)
                ra.even_fill_max = fill;
#endif
            if (fill > fill_max)
                fill_max = fill;
            reason = "fill_late";
            if (fill > S31_CPU_US(4000 - 32) - S31_CPU_NATIVE(LEAD * PAGE)) {
                ok = false;
                break;
            }
#ifdef CONFIG_CHIPCELL_PRACH
            if (listen && !listen_sf3(&p, &profile, h, at, rf, &reason)) {
                ok = false;
                break;
            }
#endif
            // Idle task gets a tick only in a measured slack window once per second.
            // Continuous grants can occupy the same phase for a whole SDU.
            if (!before_end(h, next_idle) &&
                (int32_t)(at + S31_CPU_US(3968) - esp_cpu_get_cycle_count()) > (int)S31_CPU_US(1400)) {
                vTaskDelay(1);
                next_idle = h + 192;
            }
            reason = "tail_play";
            if (!play(at + S31_CPU_US(4000), 0xff000000, tail_points, rf, &peak,
                      resume ? GATE_HOLD : GATE_NORMAL, next)) {
                ok = false;
                break;
            }
#ifdef CONFIG_CHIPCELL_PRACH
#ifdef CONFIG_CHIPCELL_RAR
#ifdef CONFIG_CHIPCELL_ECHO_PROBE
            if (rf && h % 4 == 2 && tail_points == RAR_POINTS) {
                ack_due = h + 1;
                ack_class = data ? 2 : refresh ? 1 : 0;
            }
#endif
            if (feedback)
                feedback_after_sf9(&p, h, kind == SF7_UL, halves);
#ifdef CONFIG_CHIPCELL_IP
            if (data && tail_points == RAR_POINTS) {
                drb_commit();
                ra.data_played++;
                ra.even_played += h % 4 == 0;
            }
#endif
            if (refresh && tail_points == RAR_POINTS)
                ra.advances++;
            else if ((status || dcch) && tail_points == RAR_POINTS)
                ra.status_played++;
            else if (reject && tail_points == RAR_POINTS) {
                ra.rejects_played++;
            } else if (setup && tail_points == RAR_POINTS) {
                ra.setup_played++;
#ifdef CONFIG_CHIPCELL_IP
                // A matching CE can request an SRB grant for this
                // Setup only. No extra grants while the phone is silent.
                ra.setup_wait_until = h + 600;
#endif
                ra.dl_ndi = false;
                // SetupComplete is mandatory. Grant SF7 directly on the first legal
                // opportunity instead of relying on reception of a one-bit SR.
                ra.ndi = false;
                ra.session_blocks = 0;
                ra.pending = true;
                ra.direct++;
            } else if (!data && tail_points == RAR_POINTS) {
                record_response(h, RAR_PLAYED);
                ra.played++;
                ra.msg3_round = 0;
                ra.msg3_due = h + 2;
            }
#endif
            if (listen && ra.captures > submitted) {
#ifdef CONFIG_CHIPCELL_IP
                ra.reacquire_windows += ra.reacquire;
#endif
                reason = "prach_submit";
                if (!submit_ra(h)) {
                    ok = false;
                    break;
                }
#ifdef CONFIG_CHIPCELL_RAR
                ra.response_due = h + 1;
#endif
                submitted++;
            }
#endif
            if (rf && h == 0)
                reached(CELL_AIR);
#ifdef CONFIG_CHIPCELL_EXTEND_ON_UE
            // CPU1 sets last_ul_ok on entry to the registered state or
            // matching positive CRC feedback. Only read the worker's
            // parsed-MAC timestamp after acquiring that exact feedback.
            if (rf && ra.refresh && ra.last_ul_ok == h) {
                bool joined = dcch && cell.ctx.stage == EPS_REGISTERED;
                if (joined || (kind == SF7_UL && ra.heard_half == h)) {
                    halves = air_deadline(h, window);
                    ra.run_end = halves;
                    reached(joined ? CELL_TIMER_ARMED : CELL_UE_REPLY);
                }
            }
#endif
            done++;
        }
    }
    if (rf) {
        REG_WRITE(PLAY, 0);
        REG_WRITE(BANK, 0);
        REG_WRITE(0x20100890, (REG_READ(0x20100890) & ~0xc00u) | 0x800u);
        chipcell_rf_off();
    }
#ifdef CONFIG_CHIPCELL_PRACH
    if (!ra_finish(rf) && ok) {
        reason = ra.skipped ? "prach_skipped" : "prach_drain";
#ifdef CONFIG_CHIPCELL_RAR
        if (!rf && ra.played != ra.planned)
            reason = "rar_rehearsal";
        else if (ra.msg3_missed || ra.msg3_captures != ra.msg3_decoded)
            reason = "msg3_incomplete";
        else if (ra.phich_late || ra.setup_late || ra.setup_aborted || ra.setup_played != ra.phich_ack)
            reason = "msg4_incomplete";
        else if (ra.sr_missed || ra.ul_missed || ra.grants + ra.retries != ra.ul_decoded)
            reason = "grant_incomplete";
#endif
        ok = false;
    }
#endif
    if (!ok)
        printf("PLAY_FAIL gate_late_cycles=%d length_error_cycles=%d\n", gate_error, play_error);
    CELL_DETAIL("PLAY_TIME poll_span_max=%u stale_before=%u end_late_max=%u internal_min=%u\n",
           sample_gap, stale_clock, late_clock,
           (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    CELL_DETAIL("MEM worker_stack_min=%u scheduler_stack_min=%u heap_free=%u heap_min=%u\n",
           (unsigned)uxTaskGetStackHighWaterMark(renderer), (unsigned)uxTaskGetStackHighWaterMark(NULL),
           (unsigned)esp_get_free_heap_size(), (unsigned)esp_get_minimum_free_heap_size());
    if (!ok)
        failed = true;
    if (!CELL_VERBOSE && (rf || !ok))
        printf("PLAY rf=%u halves=%u/%u reason=%s ok=%u\n", rf, done, halves, ok ? "complete" : reason, ok);
    CELL_DETAIL(
        "PLAY rf=%u MHz=%u halves=%u/%u pbch_max_cycles=%u cached=%u lead_max_cycles=%u tail_max_cycles=%u "
        "fill_max_cycles=%u budget_cycles=%u start_late_max_cycles=%u reason=%s published=%u ok=%u\n",
        rf, RF_CARRIER_MHZ, done, halves, ok ? render_max : 0, p.cached, copy_max, tail_max, fill_max,
        (unsigned)(S31_CPU_US(4000 - 32) - S31_CPU_NATIVE(LEAD * PAGE)), peak, ok ? "complete" : reason,
        __atomic_load_n(&published, __ATOMIC_ACQUIRE), ok);
    return ok;
}
