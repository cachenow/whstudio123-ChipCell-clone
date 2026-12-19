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
#include "connection.h"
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
        ul_ack, ul_nack, ul_forced;
    unsigned ul_other, ul_bsr, ul_group, ul_index, ul_srb, ul_first;
    // CPU1 owns the grant clock. CPU0 owns the decoder and reassembly.
    bool pending, ndi;
    unsigned round, job_round, job_number, session_blocks, retries, repeat_grants, stopped, deadlines;
    unsigned status_due, status_ready, status_played, ul_last, complete_count, attach_count, nas_size;
    unsigned gaps, duplicates, invalid, overflow;
    connection_rx rx;
    int8_t history[252];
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
// Only CPU0 touches the soft history. A new SR starts a fresh RLC window.
// The release store publishes both the decision and the exact capture epoch.
static void process_ul(unsigned half)
{
    unsigned start = esp_cpu_get_cycle_count();
    const unsigned number = ra.job_number, round = ra.job_round;
    if (number == 1 && !round)
        connection_clear(&ra.rx);
    static const uint8_t rv[] = {0, 2, 3, 1};
    msg3_result r = pusch_receive(&capture.msg3, tx_hz(), rv[round], ra.history);
    ra.ul_decoded++;
    ra.ul_crc += r.crc_ok;
    enum segment_result result = SEG_INVALID;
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
            setup_complete c;
            result = connection_push(&ra.rx, &m, r.mac, &c);
            ra.gaps += result == SEG_GAP;
            ra.duplicates += result == SEG_DUPLICATE;
            ra.invalid += result == SEG_INVALID;
            ra.overflow += result == SEG_LIMIT;
            if (result == SEG_COMPLETE) {
                ra.complete_count++;
                ra.attach_count += c.attach;
                ra.nas_size = c.length;
            }
        } else
            ra.ul_other++;
    }
    // No-RF rehearsal covers a failed first decode, a retry and subsequent
    // grants. The real CRC and NAS counters above never include forced data.
    bool force = ra.rehearse && !r.crc_ok && (number > 1 || round);
    ra.ul_forced += force;
    bool done = result == SEG_COMPLETE || (force && number == 3);
    bool more = result == SEG_MORE || result == SEG_DUPLICATE || (force && !done);
    unsigned decision = (half << 3) | (done ? 4u : 0u) | (more ? 2u : 0u) | (r.crc_ok || force);
    __atomic_store_n(&ra.feedback, decision, __ATOMIC_RELEASE);
    unsigned cycles = esp_cpu_get_cycle_count() - start;
    if (cycles > ra.ul_max)
        ra.ul_max = cycles;
    if (done && status_render(&capture.rar, force ? number : ra.rx.sn))
        ra.status_ready = half;
    if (done || (r.crc_ok && !more))
        connection_clear(&ra.rx);
    __atomic_store_n(&ra.busy, 0, __ATOMIC_RELEASE);
}

static void process_msg3(unsigned half)
{
    unsigned start = esp_cpu_get_cycle_count();
    msg3_result r = msg3_decode(&capture.msg3, tx_hz());
    // In rehearsal force both ACK and NACK paths independently of the
    // artificial ADC pattern. A real grant always uses the actual CRC.
    // Count attempts: continuous grants may always return at the same phase.
    bool synthetic = ra.rehearse && !r.request && (ra.msg3_decoded % 4 != 3);
    bool ack = synthetic || r.crc_ok;
    unsigned outcome = (half << 3) | ((r.request || synthetic) ? 2u : 0u) | ack;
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
