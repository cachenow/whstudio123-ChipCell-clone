// SPDX-License-Identifier: GPL-3.0-or-later
// Included only by radio.c. CPU0 renders one SFN ahead in ordinary SRAM,
// CPU1 alone owns the bank pointers. Release/acquire publishes complete IQ.
#ifdef CONFIG_CHIPCELL_PRACH
#include "prach.h"
#include "rar.h"
#ifdef CONFIG_CHIPCELL_RAR
#include "rar_tx.h"
#include "msg3.h"
#include "sr.h"
#include "first_ul.h"
#define UL_JOB (1u << 29)
#define MSG3_JOB (1u << 30)
// CPU1 writes two bits per possible reception. CPU0 may still be working
// when a deadline expires, so never write into CPU0's hit ring from CPU1.
enum rar_status { RAR_NONE, RAR_LATE, RAR_ABORTED, RAR_PLAYED };
static uint8_t rar_statuses[12000 / 16];
static inline void record_response(unsigned half, enum rar_status status)
{
    rar_statuses[half / 16] |= status << (2 * ((half / 4) % 4));
}
#endif
static const char *response_status(unsigned half)
{
#ifdef CONFIG_CHIPCELL_RAR
    static const char *const names[] = {"unplayed", "late", "aborted", "played"};
    if (!rar_opportunity(half + 1))
        return "reserved";
    return names[(rar_statuses[half / 16] >> (2 * ((half / 4) % 4))) & 3];
#else
    (void)half;
    return "monitor";
#endif
}
#define RA_JOB (1u << 31)
typedef struct {
    unsigned captures, skipped, restore_max, count, lag_max;
    unsigned busy;
#ifdef CONFIG_CHIPCELL_RAR
    bool rehearse;
    unsigned sr_until, sr_windows, sr_hits, sr_forced, sr_missed, sr_expired, sr_peak, sr_max;
    unsigned grant_ready, grants, grant_max, ul_due, ul_captures, ul_missed, ul_decoded, ul_crc, ul_max,
        ul_ack, ul_nack;
    unsigned ul_other, ul_bsr, ul_group, ul_index, ul_srb, ul_first;
    unsigned msg3_due, msg3_captures, msg3_missed, msg3_collect_max;
    unsigned msg3_decoded, msg3_dmrs, msg3_crc, msg3_requests, msg3_max, msg3_iters;
    unsigned last_request_half, last_cause;
    // CPU0 publishes the CRC decision before synthesizing SF4. CPU1
    // consumes only an exact half-frame match, then checks busy for IQ.
    unsigned feedback, setup_ready, setup_render_max;
    unsigned setup_due, setup_guard, setup_played, setup_late, setup_aborted, setup_mix_max;
    unsigned phich_ack, phich_nack, phich_late, phich_max, feedback_submit, feedback_budget_min;
    unsigned ready_half, processed_half, render_max;
    unsigned planned, late, aborted, played, mix_max;
#endif
    int lag16;
    // Only CPU0 writes these. CPU1 reads after completion and RF shutdown.
    unsigned complete, detections, detect_max, strongest, clip_max;
    struct {
        unsigned half, ratio;
        int id, delay;
        uint8_t rar[RAR_BYTES];
    } hits[16];
} ra_state;
static ra_state ra;
static union {
    prach_window prach;
#ifdef CONFIG_CHIPCELL_RAR
    // PRACH -> CPU0 renders RAR in place -> CPU1 mixes it -> later Msg3.
    rar_window rar;
    msg3_window msg3;
    sr_window sr;
#endif
} capture __attribute__((aligned(64)));
_Static_assert(sizeof capture == sizeof(prach_window), "extra RX buffer");
#ifdef CONFIG_CHIPCELL_RAR
// The first connected-mode UL grant deliberately reuses the Msg3 PHY
// profile. Its payload belongs to a different channel, never to UL-CCCH.
static void process_ul(unsigned half)
{
    unsigned start = esp_cpu_get_cycle_count();
    msg3_result r = pusch_decode(&capture.msg3, tx_hz());
    __atomic_store_n(&ra.feedback, (half << 2) | r.crc_ok, __ATOMIC_RELEASE);
    unsigned cycles = esp_cpu_get_cycle_count() - start;
    if (cycles > ra.ul_max)
        ra.ul_max = cycles;
    ra.ul_decoded++;
    ra.ul_crc += r.crc_ok;
    if (r.crc_ok) {
        first_ul m;
        if (first_ul_parse(r.mac, &m)) {
            if (m.bsr) {
                ra.ul_bsr++;
                ra.ul_group = m.group;
                ra.ul_index = m.index;
            }
            ra.ul_srb += m.srb_bytes > 0;
            ra.ul_first += m.first_amd;
        } else
            ra.ul_other++;
    }
    __atomic_store_n(&ra.busy, 0, __ATOMIC_RELEASE);
}

static void process_msg3(unsigned half)
{
    unsigned start = esp_cpu_get_cycle_count();
    msg3_result r = msg3_decode(&capture.msg3, tx_hz());
    // In rehearsal force both ACK and NACK paths independently of the
    // artificial ADC pattern. A real grant always uses the actual CRC.
    bool synthetic = ra.rehearse && !r.request && (half % 32 != 13);
    bool ack = synthetic || r.crc_ok;
    unsigned outcome = (half << 2) | ((r.request || synthetic) ? 2u : 0u) | ack;
    __atomic_store_n(&ra.feedback, outcome, __ATOMIC_RELEASE);
    unsigned elapsed = esp_cpu_get_cycle_count() - start;
    if (elapsed > ra.msg3_max)
        ra.msg3_max = elapsed;
    ra.msg3_decoded++;
    ra.msg3_dmrs += r.pilot_score >= 300;
    ra.msg3_crc += r.crc_ok;
    if (r.iterations > ra.msg3_iters)
        ra.msg3_iters = r.iterations;
    if (r.request) {
        ra.msg3_requests++;
        ra.last_cause = (r.mac[6] >> 1) & 7;
        ra.last_request_half = half;
    }
    if (r.request || synthetic) {
        uint8_t id[6] = {0x50, half >> 8, half, ~half, half >> 1, 0x08};
        if (r.request)
            memcpy(id, r.mac + 1, sizeof id);
        unsigned begin = esp_cpu_get_cycle_count();
        if (setup_render(&capture.rar, id))
            ra.setup_ready = half + 1;
        unsigned cycles = esp_cpu_get_cycle_count() - begin;
        if (cycles > ra.setup_render_max)
            ra.setup_render_max = cycles;
    }
    __atomic_store_n(&ra.busy, 0, __ATOMIC_RELEASE);
}
#endif

static void process_ra(unsigned half)
{
    unsigned start = esp_cpu_get_cycle_count();
    prach_result r = prach_detect(&capture.prach, tx_hz(), ra.lag16);
    unsigned elapsed = esp_cpu_get_cycle_count() - start;
    if (elapsed > ra.detect_max)
        ra.detect_max = elapsed;
    if (r.ratio > ra.strongest)
        ra.strongest = (unsigned)r.ratio;
    if (r.clipped > ra.clip_max)
        ra.clip_max = r.clipped;
    if (r.id >= 0) {
        unsigned i = ra.detections++ % 16;
        // The chain group delay is still uncalibrated.
        // One TA step (16 Ts) is 25/3 samples at the native rate.
        unsigned ta = r.delay16 > 0 ? (3 * r.delay16 + 12) / 25 : 0;
        rar_prepare(ra.hits[i].rar, r.id, ta, RAR_LAB_CRNTI);
        ra.hits[i].half = half;
        ra.hits[i].id = r.id;
        ra.hits[i].delay = r.delay16;
        ra.hits[i].ratio = (unsigned)r.ratio;
    }
#ifdef CONFIG_CHIPCELL_RAR
    if (rar_opportunity(half + 1) && (ra.rehearse || r.id >= 0)) {
        unsigned begin = esp_cpu_get_cycle_count();
        uint8_t test[RAR_BYTES];
        const uint8_t *msg;
        if (ra.rehearse) {
            rar_prepare(test, (half / 4) % 64, (half / 4) % 18, RAR_LAB_CRNTI);
            msg = test;
        } else {
            msg = ra.hits[(ra.detections - 1) % 16].rar;
        }
        if (rar_render(&capture.rar, msg))
            ra.ready_half = half + 1;
        unsigned cycles = esp_cpu_get_cycle_count() - begin;
        if (cycles > ra.render_max)
            ra.render_max = cycles;
    }
    // A miss is also a completed job. Publish after the last IQ write.
    ra.processed_half = half + 1;
#endif
    ra.complete++;
    __atomic_store_n(&ra.busy, 0, __ATOMIC_RELEASE);
}
#endif

static TaskHandle_t renderer;
static unsigned published;
static unsigned render_max;
static void render_task(void *unused)
{
    for (;;) {
        uint32_t request = 0;
        if (xTaskNotifyWait(0, UINT32_MAX, &request, portMAX_DELAY) != pdTRUE)
            continue;
#ifdef CONFIG_CHIPCELL_PRACH
#ifdef CONFIG_CHIPCELL_RAR
        if (request & UL_JOB) {
            if (__atomic_load_n(&ra.busy, __ATOMIC_ACQUIRE))
                process_ul(request & ~UL_JOB);
            continue;
        }
        if (request & MSG3_JOB) {
            if (__atomic_load_n(&ra.busy, __ATOMIC_ACQUIRE))
                process_msg3(request & ~MSG3_JOB);
            continue;
        }
#endif
        if (request & RA_JOB) {
            if (__atomic_load_n(&ra.busy, __ATOMIC_ACQUIRE))
                process_ra(request & ~RA_JOB);
            continue;
        }
#endif
        unsigned start = esp_cpu_get_cycle_count();
        render_pbch((request / 2) % 1024);
        unsigned elapsed = esp_cpu_get_cycle_count() - start;
        if (elapsed > render_max)
            render_max = elapsed;
        __atomic_store_n(&published, request, __ATOMIC_RELEASE);
    }
}

static bool start_renderer(void)
{
    if (!renderer && xTaskCreatePinnedToCore(render_task, "pbch", 3072, NULL, 7, &renderer, 0) != pdPASS)
        return false;
    render_max = 0;
    __atomic_store_n(&published, 0, __ATOMIC_RELEASE);
    return true;
}
