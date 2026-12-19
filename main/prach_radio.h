// SPDX-License-Identifier: GPL-3.0-or-later
// Included only by radio.c. Bank B is disposable until the SF4 tail.
// Keep the ADC and its overrun guard strictly below the resident page cache.
#define RA_CTRL 0x20109004
#define RA_MODE 0x20109008
enum { RA_CAP = 13696, RA_GUARD = 4 };
_Static_assert(RA_WORDS + 512 < RA_CAP && RA_CAP + RA_GUARD <= TAIL * PAGE, "ADC bank B bounds");

static void select_rx(const chipcell_rf_profile_t *p)
{
    REG_WRITE(0x20100890, (REG_READ(0x20100890) & ~0xf00u) | p->rx_request);
    REG_CLR_BIT(0x2010702c, BIT(23));
    for (unsigned i = 0; i < p->count; i++) {
        uint32_t c = p->rx_commands[i];
        phy_pbus_force_test((c >> 2) & 15, (c >> 15) & 3, (c >> 6) & 511);
    }
    REG_WRITE(0x20109c04, p->rx_clock);
    REG_WRITE(0x2010702c, p->rx_gain);
}

static bool IRAM_ATTR adc_window(unsigned when, bool rf)
{
    uint32_t ctrl = 0;
    if (rf) {
        // The radio only needs B for setup and capture. During the long
        // settling interval keep B accessible to CPU0 and the ROM.
        while ((int32_t)(esp_cpu_get_cycle_count() - (when - S31_CPU_US(16))) < 0) {
        }
        REG_WRITE(BANK, 0xff000000u);
        __asm__ volatile("fence" ::: "memory");
        REG_WRITE(RA_MODE, (REG_READ(RA_MODE) & ~0x01fe0000u) | (1u << 21) | (3u << 17));
        ctrl = (REG_READ(RA_CTRL) & ~0x803fffffu) | RA_CAP | BIT(17);
        REG_WRITE(RA_CTRL, ctrl | BIT(18));
        REG_WRITE(RA_CTRL, ctrl);
    }
    while ((int32_t)(esp_cpu_get_cycle_count() - when) < 0) {
    }
    unsigned start = esp_cpu_get_cycle_count();
    unsigned lag = start - when;
    if (lag > S31_CPU_US(2)) {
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
        do {
            count = REG_READ(RA_MODE) & 0x1ffffu;
        } while (count < RA_WORDS && esp_cpu_get_cycle_count() - start < S31_CPU_US(830));
        REG_WRITE(RA_CTRL, ctrl);
        REG_WRITE(BANK, 0);
        __asm__ volatile("fence" ::: "memory");
    } else {
        while (esp_cpu_get_cycle_count() - start < S31_CPU_US(830)) {
        }
        count = RA_WORDS;
    }
    unsigned elapsed = esp_cpu_get_cycle_count() - start;
    if (lag > ra.lag_max)
        ra.lag_max = lag;
    ra.count = count;
    ra.lag16 = (lag + S31_CPU_NATIVE(1) / 2) / S31_CPU_NATIVE(1);
    return count >= RA_WORDS && count < RA_CAP && elapsed >= S31_CPU_US(810) && elapsed < S31_CPU_US(835);
}

static bool listen_sf3(playback *p, const chipcell_rf_profile_t *profile, unsigned h, unsigned at, bool rf,
                       const char **reason)
{
    unsigned target = at + S31_CPU_US(RA_START_US);
    if (__atomic_load_n(&ra.busy, __ATOMIC_ACQUIRE) ||
        (int32_t)(target - esp_cpu_get_cycle_count()) < (int)S31_CPU_US(150)) {
        ra.skipped++;
        stage_tail(p, h);
        return true;
    }
    // Prime the guard and both ends of the sample range. In rehearsal,
    // overwrite every page to exercise full recovery and the DSP path.
    const uint32_t sentinel = 0xa55aa55au;
    volatile uint32_t *b = p->b;
    if (rf) {
        select_rx(profile);
        b[RA_SETTLE] = b[RA_WORDS - 1] = sentinel;
    } else {
        for (unsigned i = 0; i < RA_CAP; i++)
            b[i] = i * 2654435761u;
    }
    for (unsigned i = 0; i < RA_GUARD; i++)
        b[RA_CAP + i] = sentinel;
    *reason = "prach_adc";
    if (!adc_window(target, rf))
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
    prach_collect(&window, b);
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
    if (xTaskNotify(renderer, RA_JOB | h, eSetValueWithoutOverwrite) == pdPASS)
        return true;
    __atomic_store_n(&ra.busy, 0, __ATOMIC_RELEASE);
    return false;
}

#ifdef CONFIG_CHIPCELL_RAR
// Called only after the next lead has been prepared. The default SF9
// remains valid until CPU0 publishes a positive result for this very half.
static bool stage_response(playback *p, unsigned half, unsigned at)
{
    if (!rar_opportunity(half))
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
    bool ok = rar_stage(p, deadline);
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
    printf("PRACH rf=%u captures=%u skipped=%u analyzed=%u hits=%u peak_mean_max=%u clipped_max=%u "
           "adc_words=%u lag_max_cycles=%u restore_max_cycles=%u dsp_max_cycles=%u\n",
           rf, ra.captures, ra.skipped, ra.complete, ra.detections, ra.strongest, ra.clip_max, ra.count,
           ra.lag_max, ra.restore_max, ra.detect_max);
#ifdef CONFIG_CHIPCELL_RAR
    printf("RAR rf=%u slots=%u late=%u aborted=%u played=%u render_max_cycles=%u mix_max_cycles=%u\n", rf,
           ra.planned, ra.late, ra.aborted, ra.played, ra.render_max, ra.mix_max);
    if (!rf && (ra.played != ra.planned || ra.planned == 0))
        return false;
#endif
    if (rf) {
        unsigned first = ra.detections > 16 ? ra.detections - 16 : 0;
        for (unsigned i = first; i < ra.detections; i++) {
            unsigned j = i % 16;
            const uint8_t *msg = ra.hits[j].rar;
            printf("PRACH_HIT half=%u sfn=%u sf=3 id=%d delay16=%d peak_mean=%u "
                   "rar_pdu=%02x%02x%02x%02x%02x%02x%02x ra_rnti=%u planned_sf=%u response=%s\n",
                   ra.hits[j].half, ra.hits[j].half / 2 % 1024, ra.hits[j].id, ra.hits[j].delay,
                   ra.hits[j].ratio, msg[0], msg[1], msg[2], msg[3], msg[4], msg[5], msg[6], RAR_RNTI, RAR_SF,
                   response_status(ra.hits[j].half));
        }
    }
    return ra.complete == ra.captures && !ra.skipped;
}
