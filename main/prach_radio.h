// SPDX-License-Identifier: GPL-3.0-or-later
// Included only by radio.c. Bank B is disposable until the SF4 tail.
// Keep the ADC and its overrun guard strictly below the resident page cache.
#define RA_CTRL 0x20109004
#define RA_MODE 0x20109008
enum { RA_CAP = 13696, RA_GUARD = 4 };
_Static_assert(RA_WORDS + 512 < RA_CAP && RA_CAP + RA_GUARD <= TAIL * PAGE, "ADC bank B bounds");

static void select_rx(const chipcell_rf_profile_t *p, unsigned gain)
{
    // Same restore order as babyLTE S31 duplex (1965f79). Keep TX
    // gated off during PBUS updates and never release manual RX gain.
    uint32_t state = REG_READ(0x20100890) & ~0xf00u;
    REG_WRITE(0x20100890, state | 0xa00u);
    for (unsigned i = 0; i < p->count; i++) {
        uint32_t c = p->rx_commands[i];
        phy_pbus_force_test((c >> 2) & 15, (c >> 15) & 3, (c >> 6) & 511);
    }
    REG_WRITE(0x20109c04, p->rx_clock);
    REG_WRITE(0x2010702c, gain);
    REG_WRITE(0x20100890, state | (p->rx_request & 0xc00u) | 0x200u);
    REG_WRITE(0x20100890, state | p->rx_request);
}

static bool IRAM_ATTR adc_window(unsigned when, bool rf, unsigned words, unsigned cap, playback *si)
{
    unsigned timeout = S31_CPU_NATIVE(words) + S31_CPU_US(14);
    uint32_t ctrl = 0;
    if (rf) {
        // The radio only needs B for setup and capture. During the long
        // settling interval keep B accessible to CPU0 and the ROM.
        while ((int32_t)(esp_cpu_get_cycle_count() - (when - S31_CPU_US(16))) < 0) {
        }
        REG_WRITE(BANK, 0xff000000u);
        __asm__ volatile("fence" ::: "memory");
        REG_WRITE(RA_MODE, (REG_READ(RA_MODE) & ~0x01fe0000u) | (1u << 21) | (3u << 17));
        ctrl = (REG_READ(RA_CTRL) & ~0x803fffffu) | cap | BIT(17);
        REG_WRITE(RA_CTRL, ctrl | BIT(18));
        REG_WRITE(RA_CTRL, ctrl);
    }
    unsigned mask = trigger_enter(when);
    unsigned start = esp_cpu_get_cycle_count();
    unsigned lag = start - when;
    if (lag > S31_CPU_US(2)) {
        trigger_leave(mask);
        ra.lag_max = lag;
        if (rf)
            REG_WRITE(BANK, 0);
        return false;
    }
    unsigned count = 0;
    if (rf) {
        REG_WRITE(RA_CTRL, ctrl | BIT(31));
        REG_SET_BIT(RA_CTRL, BIT(19));
        REG_CLR_BIT(RA_CTRL, BIT(19));
        trigger_leave(mask);
        if (si) {
            finish_si(si);
#if defined(CONFIG_CHIPCELL_IP)
            if (CELL_VERBOSE) {
                unsigned spent = esp_cpu_get_cycle_count() - start;
                if (spent > ra.wrap_peak)
                    ra.wrap_peak = spent;
            }
#endif
        }
        do {
            count = REG_READ(RA_MODE) & 0x1ffffu;
        } while (count < words && esp_cpu_get_cycle_count() - start < timeout);
        REG_WRITE(RA_CTRL, ctrl);
        REG_WRITE(BANK, 0);
        __asm__ volatile("fence" ::: "memory");
    } else {
        trigger_leave(mask);
        if (si)
            finish_si(si);
        while (esp_cpu_get_cycle_count() - start < timeout) {
        }
        count = words;
    }
    unsigned elapsed = esp_cpu_get_cycle_count() - start;
    if (lag > ra.lag_max)
        ra.lag_max = lag;
    if (words == RA_WORDS)
        ra.count = count;
    ra.lag16 = (lag + S31_CPU_NATIVE(1) / 2) / S31_CPU_NATIVE(1);
    return count >= words && count < cap && elapsed + S31_CPU_US(6) >= S31_CPU_NATIVE(words) &&
           elapsed < timeout + S31_CPU_US(5);
}

#ifdef CONFIG_CHIPCELL_ECHO_PROBE
#include "ack_monitor.h"
#endif

static bool listen_sf3(playback *p, const chipcell_rf_profile_t *profile, unsigned h, unsigned at, bool rf,
                       const char **reason)
{
    unsigned target = at + S31_CPU_US(RA_START_US);
    // CPU0 can still own capture while finishing the previous UL job.
    // Give it the unused lead time, never the RF setup or tail budget.
    unsigned cutoff = target - S31_CPU_US(150);
    bool busy = __atomic_load_n(&ra.busy, __ATOMIC_ACQUIRE);
    if (busy) {
        unsigned start = esp_cpu_get_cycle_count();
        ra.prach_waits++;
        while ((int32_t)(cutoff - esp_cpu_get_cycle_count()) > 0 && busy)
            busy = __atomic_load_n(&ra.busy, __ATOMIC_ACQUIRE);
        unsigned waited = esp_cpu_get_cycle_count() - start;
        if (waited > ra.prach_wait_max)
            ra.prach_wait_max = waited;
    }
    if (busy || (int32_t)(cutoff - esp_cpu_get_cycle_count()) < 0) {
        ra.prach_busy += busy;
        ra.prach_late += !busy;
        ra.skipped++;
        stage_tail(p, h);
        return true;
    }
    // Prime the guard and both ends of the sample range. In rehearsal,
    // overwrite every page to exercise full recovery and the DSP path.
    const uint32_t sentinel = 0xa55aa55au;
    volatile uint32_t *b = p->b;
    if (rf) {
        select_rx(profile, profile->rx_gain);
        b[RA_SETTLE] = b[RA_WORDS - 1] = sentinel;
    } else {
        for (unsigned i = 0; i < RA_CAP; i++)
            b[i] = i * 2654435761u;
    }
    for (unsigned i = 0; i < RA_GUARD; i++)
        b[RA_CAP + i] = sentinel;
    *reason = "prach_adc";
    if (!adc_window(target, rf, RA_WORDS, RA_CAP, NULL))
        return false;
    unsigned begin = esp_cpu_get_cycle_count();
    if (rf)
        select_tx(profile);
    unsigned tx_ready = esp_cpu_get_cycle_count() + S31_CPU_US(40);
    *reason = "prach_bounds";
    if (b[RA_SETTLE] == sentinel || b[RA_WORDS - 1] == sentinel)
        return false;
    for (unsigned i = 0; i < RA_GUARD; i++)
        if (b[RA_CAP + i] != sentinel)
            return false;
    prach_collect(&capture.prach, b);
    restore_tail(p, h);
    unsigned elapsed = esp_cpu_get_cycle_count() - begin;
    if (elapsed > ra.restore_max)
        ra.restore_max = elapsed;
    *reason = "prach_restore_late";
    unsigned latest = at + S31_CPU_US(3968);
    if ((int32_t)(latest - tx_ready) < 0 || (int32_t)(latest - esp_cpu_get_cycle_count()) < 0)
        return false;
    ra.captures++;
    return true;
}

// Publish only after the tail has played, outside the RX -> TX transition.
static bool submit_ra(unsigned h)
{
    __atomic_store_n(&ra.busy, 1, __ATOMIC_RELEASE);
    if (xTaskNotify(renderer, job_word(RA_JOB, h), eSetValueWithoutOverwrite) == pdPASS)
        return true;
    __atomic_store_n(&ra.busy, 0, __ATOMIC_RELEASE);
    return false;
}

#ifdef CONFIG_CHIPCELL_RAR
// SF7 has a single owner. Suppress new random access
// until the SR window expires or the current transfer ends.
enum sf7_kind { SF7_NONE, SF7_MSG3, SF7_SR, SF7_UL, SF7_GRANT };
// Admit a new block only if both its first transmission and the first
// synchronous retry have an ADC window and a subsequent PHICH slot.
// A phase 11 grant requires a retry during SIB2 staging. Defer it.
static unsigned grant_half(unsigned h) { return (h + 4) % HALF_COUNT == 15 ? h + 8 : h; }
static enum sf7_kind sf7_plan(unsigned h, unsigned halves)
{
    if (ra.msg3_due && ra.msg3_due == h)
        return SF7_MSG3;
    if (ra.ul_due && ra.ul_due == h)
        return SF7_UL;
    if (ra.reject_due)
        return SF7_NONE;
#ifdef CONFIG_CHIPCELL_IP
    // SF7 Msg3 with a C-RNTI CE needs a fresh DCI0 within 48 ms.
    // Reserve a first attempt and a retry clear of the SI boundary.
    if (ra.resume_due) {
        if (h != ra.resume_due)
            return SF7_NONE;
        ra.resume_due = 0;
        ra.reacquire = false;
        if (ra.refresh)
            ra.session_blocks = 0;
        ra.resume_grants++;
        if (!ra.session_blocks)
            ra.direct++;
        return SF7_GRANT;
    }
    // Decide once per 80 ms period, after staging SIB2.
    // If one full period has passed without a valid data TB,
    // alternate normal grant periods with PRACH/RAR periods. Keep the
    // old context until a decoded replacement request. Never cancel HARQ.
    if (h % HALF_COUNT == 0) {
        ra.reacquire = ra.refresh && !ra.reacquire && h - ra.last_ul_ok >= HALF_COUNT;
        ra.reacquire_cycles += ra.reacquire;
    }
    if (ra.reacquire && ra.refresh)
        return SF7_NONE;
#endif
    if (ra.pending && rar_opportunity(h) && grant_half(h) == h) {
        if (before_end(h + 5, halves))
            return SF7_GRANT;
        ra.pending = false;
        ra.deadlines++;
    }
    if (ra.sr_until && h >= ra.sr_until) {
        ra.sr_expired++;
        ra.sr_until = 0;
    }
#ifdef CONFIG_CHIPCELL_IP
    // During an active session phase 15 may write an SF1 grant
    // AFTER the SIB2 and PBCH in SF0 are staged. Retries preempt
    // this grant. Reserve phase 1 for preparing TA when it is due.
    bool early = ra.refresh && h % HALF_COUNT == 15 && h - ra.last_ul_ok < HALF_COUNT &&
                 ra.refresh != h + 3 && before_end(h + 5, halves);
    if (early && !ra.msg3_due && !ra.sr_until && !ra.ul_due && !ra.setup_due &&
        !ra.dl_due && !ra.status_due) {
        ra.session_blocks = 0;
        ra.direct++;
        return SF7_GRANT;
    }
    // Base opportunities in phases 3 and 7. A scheduled retry or
    // continuation always takes precedence at the top of this function.
    if (ra.refresh && !ra.msg3_due && !ra.pending && !ra.ul_due &&
        rar_opportunity(h) && grant_half(h) == h && before_end(h + 5, halves)) {
        ra.session_blocks = 0;
        ra.direct++;
        return SF7_GRANT;
    }
#endif
    // Sample alternate SR occasions, never the SIB2 staging window.
    // SF1 in h+1 grants SF7 in h+2, PHICH follows in h+3.
    return ra.sr_until && rar_opportunity(h) && before_end(grant_half(h) + 5, halves) ? SF7_SR : SF7_NONE;
}

// Both SR and continuation use the same PID (SF7). Toggle NDI only
// for a new block. A synchronous non-adaptive retry needs no DCI.
static bool schedule_block(playback *p, unsigned h, unsigned at, const char **reason)
{
    unsigned begin = esp_cpu_get_cycle_count();
    *reason = "grant_late";
    unsigned deadline = at + S31_CPU_US(3900);
#ifdef CONFIG_CHIPCELL_IP
    if (ra.refresh ? !data_grant_stage(p, !ra.ndi, deadline) : !grant_stage(p, !ra.ndi, deadline))
#else
    if (!grant_stage(p, !ra.ndi, deadline))
#endif
        return false;
    unsigned cycles = esp_cpu_get_cycle_count() - begin;
    if (cycles > ra.grant_max)
        ra.grant_max = cycles;
    ra.ndi = !ra.ndi;
    ra.grant_pending = true;
    ra.grant_ready = h + 1;
    ra.sr_until = 0;
    ra.pending = false;
    ra.round = 0;
    return true;
}
static bool listen_sf7(playback *p, const chipcell_rf_profile_t *profile, unsigned h, unsigned at, bool rf,
                       const char **reason, enum sf7_kind kind)
{
    enum { CAP = 15616 };
    _Static_assert(CAP + RA_GUARD < RAR_POINTS && CAP > MSG3_WORDS + 512, "Msg3 RF bounds");
    unsigned target = at + S31_CPU_US(MSG3_START_US);
    if (__atomic_load_n(&ra.busy, __ATOMIC_ACQUIRE) ||
        (int32_t)(target - esp_cpu_get_cycle_count()) < (int)S31_CPU_US(150)) {
        if (p->lead_pending)
            finish_si(p);
        if (kind == SF7_SR)
            ra.sr_missed++;
        else if (kind == SF7_UL)
            ra.ul_missed++;
        else
            ra.msg3_missed++;
        return true;
    }
#if defined(CONFIG_CHIPCELL_IP) && defined(CONFIG_SPIRAM)
    // TDD1, same PID. A grant at phase 11 needs the split SI path
    // for a possible retry at 15. Keep 15 reserved for retries.
    unsigned last = p->can_overlap ? 11 : 9;
    if (kind == SF7_UL && ra.refresh && !ra.reacquire && h % HALF_COUNT <= last &&
        before_end(h + 5, ra.run_end) && (int32_t)(target - esp_cpu_get_cycle_count()) > (int)S31_CPU_US(480) &&
        prepare_continuation(!ra.ndi))
        ra.chain_at = h;
#endif
    const uint32_t sentinel = 0xa55aa55au;
    volatile uint32_t *b = p->b;
    if (rf) {
        // The UE power ramp on PRACH need not apply to PUCCH / PUSCH.
        // Limit the higher receive index to the scheduled SF7 window.
        unsigned gain = (profile->rx_gain & 0xffffffu) | (60u << 24);
        select_rx(profile, gain);
        b[256] = b[MSG3_WORDS - 1] = sentinel;
    } else {
        for (unsigned i = 0; i < CAP; i++)
            b[i] = i * 2654435761u;
    }
    for (unsigned i = 0; i < RA_GUARD; i++)
        b[CAP + i] = sentinel;
    *reason = "sf7_adc";
    if (!adc_window(target, rf, MSG3_WORDS, CAP, p->lead_pending ? p : NULL))
        return false;
    unsigned start = esp_cpu_get_cycle_count();
    if (rf)
        select_tx(profile);
    *reason = "sf7_bounds";
    if (b[256] == sentinel || b[MSG3_WORDS - 1] == sentinel)
        return false;
    for (unsigned i = 0; i < RA_GUARD; i++)
        if (b[CAP + i] != sentinel)
            return false;
    if (kind == SF7_SR) {
        sr_collect(&capture.sr, b, ra.lag16);
        restore_tail(p, h);
        unsigned score = sr_score(&capture.sr, tx_hz());
        unsigned elapsed = esp_cpu_get_cycle_count() - start;
        if (elapsed > ra.sr_max)
            ra.sr_max = elapsed;
        if (score > ra.sr_peak)
            ra.sr_peak = score;
        ra.sr_windows++;
        if (score >= SR_THRESHOLD)
            ra.sr_hits++;
        else if (ra.rehearse)
            ra.sr_forced++;
        else
            return true;
        if (!cell.active)
            ra.ndi = false;
        ra.session_blocks = 0;
        if (grant_half(h) != h) {
            ra.sr_until = 0;
            ra.pending = true;
            return true;
        }
        return schedule_block(p, h, at, reason);
    }
    trace_adc(b);
    ra.job_round = kind == SF7_MSG3 ? ra.msg3_round : ra.round;
    ra.job_number = ra.session_blocks;
#ifdef CONFIG_CHIPCELL_IP
    ra.job_data = ra.data_due;
#endif
#ifdef CONFIG_CHIPCELL_IQ_PIPE
    unsigned ticks = CELL_VERBOSE ? esp_cpu_get_cycle_count() : 0;
    bool piped = iq_pipe_collect(&capture.msg3, p->b, ra.lag16);
    if (!piped)
        msg3_collect(&capture.msg3, b, ra.lag16);
    if (CELL_VERBOSE) {
        ticks = esp_cpu_get_cycle_count() - ticks;
        ra.piped += piped;
        ra.scalar += !piped;
        ra.collect_ticks += ticks;
        if (ticks > ra.collect_peak)
            ra.collect_peak = ticks;
    }
#else
    msg3_collect(&capture.msg3, b, ra.lag16);
#endif
    // CPU0 only reads capture.msg3. CPU1 may restore bank B concurrently.
    ra.feedback_submit = esp_cpu_get_cycle_count();
    __atomic_store_n(&ra.busy, 1, __ATOMIC_RELEASE);
    *reason = "sf7_submit";
    if (xTaskNotify(renderer, job_word(kind == SF7_UL ? UL_JOB : MSG3_JOB, h), eSetValueWithoutOverwrite) !=
        pdPASS) {
        __atomic_store_n(&ra.busy, 0, __ATOMIC_RELEASE);
        return false;
    }
    restore_tail(p, h);
    unsigned elapsed = esp_cpu_get_cycle_count() - start;
    if (elapsed > ra.msg3_collect_max)
        ra.msg3_collect_max = elapsed;
    *reason = "sf7_restore_late";
    if ((int32_t)(at + S31_CPU_US(3928) - esp_cpu_get_cycle_count()) < 0)
        return false;
    if (kind == SF7_UL)
        ra.ul_captures++;
    else
        ra.msg3_captures++;
    return true;
}

// SF9 has finished playing. Both banks are CPU-accessible for 136 us.
// Commit one signed PHICH delta in the prepared SF1, then release A.
// Never wait for the PDSCH renderer here. A late decode defaults to NACK.
static void IRAM_ATTR feedback_after_sf9(playback *p, unsigned h, bool connected, unsigned halves)
{
    unsigned start = esp_cpu_get_cycle_count();
    unsigned budget = start - ra.feedback_submit;
    if (!ra.feedback_budget_min || budget < ra.feedback_budget_min)
        ra.feedback_budget_min = budget;
    // Bits 31..3 identify the capture. Bit 0 = CRC. For data,
    // bit 1 requests a grant and bit 2 a cumulative RLC ACK. For Msg3
    // the two bits instead select one mutually exclusive msg3_action.
    uint32_t check_us = CELL_VERBOSE ? (uint32_t)esp_timer_get_time() : 0;
    unsigned decision = __atomic_load_n(&ra.feedback, __ATOMIC_ACQUIRE);
    bool ready = (decision >> 3) == (h & (UINT32_MAX >> 3));
    if (CELL_VERBOSE && ready) {
        // Modulo subtraction spans a timer wrap. Count missing epochs
        // separately in phich_late, never reuse a stale timestamp.
        int margin = (int32_t)(check_us - ra.decision_us);
        if (!ra.margin_count || margin < ra.margin_min_us)
            ra.margin_min_us = margin;
        ra.margin_count++;
        ra.margin_under_100 += margin < 100;
    }
    bool ack = ready && (decision & 1);
#if defined(CONFIG_CHIPCELL_IP) && defined(CONFIG_SPIRAM)
    bool chain = connected && ack && (decision & 2) && ra.chain_at == h && ra.session_blocks < 512;
    if (chain) {
        commit_continuation(p);
        ra.ndi = !ra.ndi;
        ra.grant_pending = true;
        ra.grant_ready = h + 1;
        ra.round = 0;
        ra.chained++;
        unsigned cycles = esp_cpu_get_cycle_count() - start;
        if (cycles > ra.chain_max)
            ra.chain_max = cycles;
    } else
#endif
        phich_apply(p, ack);
    unsigned used = esp_cpu_get_cycle_count() - start;
    if (used > ra.phich_max)
        ra.phich_max = used;
    ra.phich_late += !ready;
    if (connected) {
        unsigned grant_limit = SETUP_GRANTS;
#ifdef CONFIG_CHIPCELL_IP
        // 376 grants for a 1500-byte SDU, plus room for MAC CEs.
        if (ra.refresh)
            grant_limit = 512;
        if (ra.refresh && ack) {
            if (CELL_VERBOSE && ra.last_data_ack) {
                unsigned gap = h - ra.last_data_ack;
                ra.long_gaps += gap >= 2 * HALF_COUNT;
                if (gap > ra.longest_gap)
                    ra.longest_gap = gap;
            }
            ra.last_data_ack = h;
            ra.last_ul_ok = h;
        }
        if (CELL_VERBOSE && ra.refresh && h % HALF_COUNT == HALF_COUNT - 1) {
            ra.wrap_windows++;
            ra.wrap_ack += ack;
        }
#endif
        ra.ul_ack += ack;
        ra.ul_nack += !ack;
        if (!ack) {
            // The same PID retries ten ms later. At wrap only a cached
            // data session may overlap SI with ADC. Protect the TA job.
            bool available = (h + 2) % HALF_COUNT != 15;
#ifdef CONFIG_CHIPCELL_IP
            available |= ra.refresh && p->can_overlap && !ra.reacquire;
            available &= !ra.refresh || ra.refresh != h + 3;
#endif
            if (ready && ra.round < 3 && available && before_end(h + 3, halves)) {
                ra.round++;
                ra.ul_due = h + 2;
                ra.retries++;
            } else
                ra.stopped++;
        }
#if defined(CONFIG_CHIPCELL_IP) && defined(CONFIG_SPIRAM)
        else if (chain)
            return;
#endif
        else if (decision & 4) {
#ifdef CONFIG_CHIPCELL_IP
            ra.setup_wait_until = 0;
#endif
            // SF4 only in odd frames. Even frames need their full lead.
            unsigned due = h + (h % 4 == 1 ? 1 : 3);
            if (before_end(due, halves))
                ra.status_due = due;
            else
                ra.deadlines++;
        } else if ((decision & 2) && ra.session_blocks < grant_limit)
            ra.pending = true;
        else
            ra.stopped++;
        return;
    }
    ra.phich_ack += ack;
    ra.phich_nack += !ack;
    unsigned action = decision & 6u;
    bool retry_msg3 = !ra.refresh;
#ifdef CONFIG_CHIPCELL_IP
    retry_msg3 |= ra.reacquire;
    // A C-RNTI CE also occurs after Setup but before SetupComplete.
    // Only resume a live transaction. Without a bearer schedule the
    // small SRB grant and keep the existing RLC reassembly.
    bool waiting = ra.setup_wait_until && before_end(h, ra.setup_wait_until);
    if (ack && action == MSG3_RESUME && (ra.refresh || waiting)) {
        unsigned due = h + 2;
        if (due % HALF_COUNT > 9)
            due += HALF_COUNT + 1 - due % HALF_COUNT;
        if (before_end(due + 5, halves))
            ra.resume_due = due;
        return;
    }
#endif
    if (ack && action == MSG3_REJECT) {
        // Reserve the same SF4 as Setup, without starting SetupComplete
        // grants or resetting the old context on an unverified request.
        ra.reject_due = ra.setup_due = h + (h % 4 == 1 ? 1 : 3);
    } else if (ack && action == MSG3_SETUP) {
        ra.refresh = 0;
#ifdef CONFIG_CHIPCELL_IP
        ra.reacquire = false;
        ra.setup_wait_until = 0;
        ra.pending = false;
#endif
        // A retry can move us into an odd frame. Use the next odd SF4
        // for Msg4, leaving the lead of every even frame undisturbed.
        ra.setup_due = h + (h % 4 == 1 ? 1 : 3);
    } else if (!ack && ready && ra.msg3_round < 3 && (h + 2) % HALF_COUNT != 15 &&
               before_end(h + 6, halves) && retry_msg3) {
        // SIB2 maxHARQ-Msg3Tx=4. TDD1 SF7 is repeated every 10 ms.
        ra.msg3_round++;
        ra.msg3_retries++;
        ra.msg3_due = h + 2;
    }
}

// SF4 takes the same bank as the SF3 preamble. Reserve this one
// opportunity and the corresponding SF9 response together.
static bool stage_setup(playback *p, unsigned h, unsigned at, bool status)
{
    ra.setup_due = 0;
    ra.status_due = 0;
    ra.setup_guard = h + 1;
    if (__atomic_load_n(&ra.busy, __ATOMIC_ACQUIRE) ||
        (status ? ra.status_ready != ra.ul_last : ra.setup_ready != h)) {
        ra.setup_late++;
        return false;
    }
    unsigned start = esp_cpu_get_cycle_count();
    unsigned deadline = at + S31_CPU_US(3968 - 180);
    bool ok =
        status ? dcch_stage(p, &capture.rar, !ra.dl_ndi, deadline) : setup_stage(p, &capture.rar, deadline);
    if (ok && status)
        ra.dl_ndi = !ra.dl_ndi;
    unsigned cycles = esp_cpu_get_cycle_count() - start;
    if (cycles > ra.setup_mix_max)
        ra.setup_mix_max = cycles;
    if (!ok) {
        ra.setup_aborted++;
        restore_tail(p, h);
    }
    return ok;
}

// Called only after the next lead has been prepared. The default SF9
// remains valid until CPU0 publishes a positive result for this very half.
static bool stage_response(playback *p, unsigned half, unsigned at)
{
    if (!response_slot(half) || ra.setup_guard == half || ra.response_due != half)
        return false;
    ra.planned++;
    // Leave 180 us for a full bank restore in case the mix runs long.
    unsigned deadline = at + S31_CPU_US(3968 - 180);
    while (__atomic_load_n(&ra.busy, __ATOMIC_ACQUIRE)) {
        if ((int32_t)(esp_cpu_get_cycle_count() - (at + S31_CPU_US(1700))) >= 0) {
            record_response(half, RAR_LATE);
            ra.late++;
            return false;
        }
    }
    if (ra.processed_half != half || ra.ready_half != half)
        return false;
    unsigned begin = esp_cpu_get_cycle_count();
    bool ok = rar_stage(p, &capture.rar, deadline);
    unsigned elapsed = esp_cpu_get_cycle_count() - begin;
    if (elapsed > ra.mix_max)
        ra.mix_max = elapsed;
    if (!ok) {
        record_response(half, RAR_ABORTED);
        ra.aborted++;
        restore_tail(p, half);
    }
    return ok;
}
#endif

static bool ra_finish(bool rf)
{
    for (unsigned i = 0; i < 20 && __atomic_load_n(&ra.busy, __ATOMIC_ACQUIRE); i++)
        vTaskDelay(1);
    if (__atomic_load_n(&ra.busy, __ATOMIC_ACQUIRE))
        return false;
    if (rf && !CELL_VERBOSE) {
#ifdef CONFIG_CHIPCELL_RAR
        printf("PRACH hits=%u skipped=%u RAR played=%u MSG3 requests=%u\n",
               ra.detections, ra.skipped, ra.played, ra.msg3_requests);
        printf("EPS begin=%u auth=%u registered=%u rejected=%u restored=%u\n",
               cell.attempts, cell.auth, cell.registered, cell.rejected, service_restored);
        if (cell.rejected)
            printf("EPS_REPORT failed_stage=%u auth_failure=%u cause=%u\n",
                   cell.failed_stage, cell.auth_failure, cell.failure_cause);
#else
        printf("PRACH hits=%u skipped=%u\n", ra.detections, ra.skipped);
#endif
    }
    if (ra.skipped || (CELL_VERBOSE && ra.prach_waits))
        printf("PRACH_TIMING rf=%u waits=%u max_cycles=%u busy=%u late=%u\n",
               rf, ra.prach_waits, ra.prach_wait_max, ra.prach_busy, ra.prach_late);
    CELL_DETAIL("PRACH rf=%u captures=%u skipped=%u analyzed=%u hits=%u peak_mean_max=%u clipped_max=%u "
           "adc_words=%u lag_max_cycles=%u restore_max_cycles=%u dsp_max_cycles=%u\n",
           rf, ra.captures, ra.skipped, ra.complete, ra.detections, ra.strongest, ra.clip_max, ra.count,
           ra.lag_max, ra.restore_max, ra.detect_max);
#ifdef CONFIG_CHIPCELL_RAR
    trace_dump();
#ifdef CONFIG_CHIPCELL_ECHO_PROBE
    for (unsigned i = 0; i < ack_count; i++)
        CELL_DETAIL("SF8_SAMPLE h=%u group=%u score=%d power=%u\n", ack_samples[i].h, ack_samples[i].type,
               ack_samples[i].score, ack_samples[i].power);
    for (unsigned i = 0; i < 3; i++)
        CELL_DETAIL("SF8 group=%u samples=%u ack=%u nack=%u peak=%u power=%u\n", i, monitor[i].n,
               monitor[i].yes, monitor[i].no, monitor[i].peak,
               monitor[i].n ? monitor[i].power / monitor[i].n : 0);
#endif
    CELL_DETAIL("EPS begin=%u auth=%u nas=%u as=%u reconfigured=%u registered=%u rejected=%u blocks=%u "
           "max_cycles=%u\n",
           cell.attempts, cell.auth, cell.nas_ok, cell.as_ok, cell.recfg, cell.registered, cell.rejected,
           cell.blocks, cell.cycles);
    CELL_DETAIL("EPS_AUTH envelope=%u header=%u type=%u\n", cell.protected_auth, cell.auth_header, cell.auth_type);
    CELL_DETAIL("EPS_CHECK site=%s unassigned=%u\n", eps_failure(), cell.zero_pti);
    CELL_DETAIL("EPS_REPORT failed_stage=%u bytes=%u auth_failure=%u cause=%u\n",
           cell.failed_stage, cell.failed_length, cell.auth_failure, cell.failure_cause);
    CELL_DETAIL("LINK direct=%u refresh=%u skipped=%u active=%u\n", ra.direct, ra.advances, ra.ta_skip,
           cell.ctx.stage == EPS_REGISTERED);
#ifdef CONFIG_CHIPCELL_IP
    CELL_DETAIL("REACQUIRE cycles=%u windows=%u last_ul_ok=%u crnti_grants=%u\n", ra.reacquire_cycles,
           ra.reacquire_windows, ra.last_ul_ok, ra.resume_grants);
    CELL_DETAIL("UL_GAP ge_160ms=%u max_halves=%u last_ack=%u\n",
                ra.long_gaps, ra.longest_gap, ra.last_data_ack);
    CELL_DETAIL("DATA_DL after_ul=%u render_max_cycles=%u render_mean_cycles=%u renders=%u "
                "busy=%u unready=%u stage_late=%u\n", ra.with_ul, ra.render_data_max,
                ra.render_count ? (unsigned)(ra.render_cycles / ra.render_count) : 0, ra.render_count,
                ra.data_busy, ra.data_unready, ra.data_deferred - ra.data_busy - ra.data_unready);
    CELL_DETAIL("SF4 even_played=%u even_fill_max_cycles=%u\n", ra.even_played, ra.even_fill_max);
    if (rf)
        printf("UE_UL valid_mac=%u drb=%u srb=%u invalid_mac=%u ip=%u invalid_drb=%u gaps=%u drops=%u\n",
               ra.valid_mac, ra.drb_mac, ra.srb_mac, ra.bad_mac, drb_stats.up,
               drb_stats.invalid, drb_stats.gaps, drb_stats.dropped);
    CELL_DETAIL("DATA_UL first_crc=%u first_seen=%u\n", ra.first_crc, ra.first_seen);
    CELL_DETAIL("UL_WRAP windows=%u ack=%u finish_max_cycles=%u followups=%u\n",
                ra.wrap_windows, ra.wrap_ack, ra.wrap_peak, ra.followups);
    CELL_DETAIL("UL_CHAIN grants=%u commit_max_cycles=%u\n", ra.chained, ra.chain_max);
    CELL_DETAIL("RX_TRACK peak_hz=%u final_hz=%d\n", ra.rx_peak, ra.rx_trim);
    CELL_DETAIL("RX_PHASE outside_1khz=%u crc=%u\n", ra.rx_turns, ra.rx_turn_crc);
    CELL_DETAIL("DRB up=%u down=%u tx_blocks=%u deferred=%u bytes_up=%u bytes_down=%u gaps=%u dup=%u invalid=%u drops=%u\n",
           drb_stats.up, drb_stats.down, ra.data_played, ra.data_deferred, drb_stats.bytes_up,
           drb_stats.bytes_down, drb_stats.gaps, drb_stats.duplicates, drb_stats.invalid, drb_stats.dropped);
#endif
    CELL_DETAIL("SERVICE attempts=%u valid=%u restored=%u\n", service_attempts, service_valid, service_restored);
    service_attempts = service_valid = service_restored = 0;
    eps_wipe(&registration, sizeof registration);
    reset_link();
    CELL_DETAIL("RRC_REEST config=%u handover=%u other=%u spare=%u reject_played=%u\n",
           ra.reest[0], ra.reest[1], ra.reest[2], ra.reest[3], ra.rejects_played);
#ifdef CONFIG_CHIPCELL_IQ_PIPE
    unsigned count = ra.piped + ra.scalar;
    CELL_DETAIL("IQ_RX piped=%u scalar=%u avg_cycles=%u max_cycles=%u\n", ra.piped, ra.scalar,
                count ? (unsigned)(ra.collect_ticks / count) : 0, ra.collect_peak);
#endif
    CELL_DETAIL("MSG3_HARQ retries=%u recovered=%u\n", ra.msg3_retries, ra.msg3_recovered);
    CELL_DETAIL("MSG3 rf=%u captures=%u missed=%u analyzed=%u dmrs=%u crc=%u requests=%u max_iter=%u "
           "collect_max_cycles=%u dsp_max_cycles=%u last_half=%u last_cause=%u\n",
           rf, ra.msg3_captures, ra.msg3_missed, ra.msg3_decoded, ra.msg3_dmrs, ra.msg3_crc, ra.msg3_requests,
           ra.msg3_iters, ra.msg3_collect_max, ra.msg3_max, ra.last_request_half, ra.last_cause);
    CELL_DETAIL("RAR rf=%u slots=%u late=%u aborted=%u played=%u render_max_cycles=%u mix_max_cycles=%u\n", rf,
           ra.planned, ra.late, ra.aborted, ra.played, ra.render_max, ra.mix_max);
    CELL_DETAIL("FEEDBACK rf=%u matched=%u min_us=%d under_100us=%u\n",
                rf, ra.margin_count, ra.margin_min_us, ra.margin_under_100);
    CELL_DETAIL("MSG4 rf=%u ack=%u nack=%u feedback_late=%u feedback_max_cycles=%u budget_min_cycles=%u played=%u "
           "late=%u "
           "aborted=%u render_max_cycles=%u mix_max_cycles=%u\n",
           rf, ra.phich_ack, ra.phich_nack, ra.phich_late, ra.phich_max, ra.feedback_budget_min,
           ra.setup_played, ra.setup_late, ra.setup_aborted, ra.setup_render_max, ra.setup_mix_max);
    CELL_DETAIL("SR rf=%u windows=%u hits=%u forced=%u missed=%u expired=%u peak=%u rx_max_cycles=%u grants=%u "
           "grant_max_cycles=%u\n",
           rf, ra.sr_windows, ra.sr_hits, ra.sr_forced, ra.sr_missed, ra.sr_expired, ra.sr_peak, ra.sr_max,
           ra.grants, ra.grant_max);
    CELL_DETAIL("UL rf=%u captures=%u missed=%u decoded=%u crc=%u ack=%u nack=%u forced=%u dsp_max_cycles=%u\n",
           rf, ra.ul_captures, ra.ul_missed, ra.ul_decoded, ra.ul_crc, ra.ul_ack, ra.ul_nack, ra.ul_forced,
           ra.ul_max);
    CELL_DETAIL("UL_MAC bsr=%u last_lcg=%u last_index=%u srb1=%u srb2=%u first_amd=%u other=%u\n", ra.ul_bsr,
           ra.ul_group, ra.ul_index, ra.ul_srb, ra.ul_srb2, ra.ul_first, ra.ul_other);
    // A short playback may end before the next eligible grant.
    ra.deadlines += ra.pending;
    connection_clear(&ra.rx);
    memset(ra.history, 0, sizeof ra.history);
    CELL_DETAIL("RLC repeats=%u retries=%u stopped=%u boundary=%u dup=%u gap=%u invalid=%u overflow=%u status=%u "
           "complete=%u attach=%u nas_bytes=%u\n",
           ra.repeat_grants, ra.retries, ra.stopped, ra.deadlines, ra.duplicates, ra.gaps, ra.invalid,
           ra.overflow, ra.status_played, ra.complete_count, ra.attach_count, ra.nas_size);
    if (ra.ul_captures != ra.ul_decoded ||
        (!rf && (!ra.grants || !ra.status_played || ra.sr_missed || ra.ul_missed ||
                 ra.grants != ra.sr_hits + ra.sr_forced + ra.repeat_grants + ra.direct ||
                 ra.ul_captures != ra.grants + ra.retries || ra.ul_ack + ra.ul_nack != ra.ul_captures ||
                 ra.ul_ack != ra.ul_crc + ra.ul_forced)))
        return false;
    if (!rf && (ra.msg3_iters != 6 || ra.phich_late || ra.setup_late || ra.setup_aborted || !ra.setup_played ||
                ra.setup_played != ra.phich_ack || ra.phich_ack + ra.phich_nack != ra.msg3_captures))
        return false;
    if (ra.msg3_captures != ra.msg3_decoded ||
        (!rf && (ra.msg3_missed || ra.played != ra.planned || ra.planned == 0)))
        return false;
#endif
    if (rf && CELL_VERBOSE) {
        unsigned first = ra.detections > 16 ? ra.detections - 16 : 0;
        for (unsigned i = first; i < ra.detections; i++) {
            unsigned j = i % 16;
            const uint8_t *msg = ra.hits[j].rar;
            CELL_DETAIL("PRACH_HIT half=%u sfn=%u sf=3 id=%d delay16=%d peak_mean=%u "
                   "rar_pdu=%02x%02x%02x%02x%02x%02x%02x ra_rnti=%u planned_sf=%u response=%s\n",
                   ra.hits[j].half, ra.hits[j].half / 2 % 1024, ra.hits[j].id, ra.hits[j].delay,
                   ra.hits[j].ratio, msg[0], msg[1], msg[2], msg[3], msg[4], msg[5], msg[6], RAR_RNTI, RAR_SF,
                   response_status(ra.hits[j].half));
        }
    }
    return ra.complete == ra.captures && !ra.skipped;
}
