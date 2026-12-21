// SPDX-License-Identifier: GPL-3.0-or-later
// Included only by radio.c. CPU0 renders one SFN ahead in ordinary SRAM,
// CPU1 alone owns the bank pointers. Release/acquire publishes complete IQ.
#ifdef CONFIG_CHIPCELL_PRACH
#include "prach.h"
#include "rar.h"
#ifdef CONFIG_CHIPCELL_RAR
#include "rar_tx.h"
#include "esp_timer.h"
#include "msg3.h"
#ifdef CONFIG_CHIPCELL_IQ_PIPE
#include "iq_pipe.h"
#endif
#include "sr.h"
#include "connection.h"
#include "eps.h"
#define UL_JOB (1u << 29)
#define MSG3_JOB (1u << 30)
// CPU1 writes two bits per possible reception. CPU0 may still be working
// when a deadline expires, so never write into CPU0's hit ring from CPU1.
enum rar_status { RAR_NONE, RAR_LATE, RAR_ABORTED, RAR_PLAYED };
static struct {
    unsigned epoch;
    uint16_t bits;
} rar_statuses[64];
static inline void record_response(unsigned half, enum rar_status status)
{
    unsigned i = half / 16 % 64;
    if (rar_statuses[i].epoch != half / 16) {
        rar_statuses[i].epoch = half / 16;
        rar_statuses[i].bits = 0;
    }
    rar_statuses[i].bits |= status << (2 * ((half / 2) % 8));
}
// An SF9 response in phase 13 would require Msg3 in the SI window.
// Phase 15 is occupied by staging SI. Keep grant scheduling separate.
static bool wide_access;
static inline bool response_slot(unsigned half)
{
    return wide_access ? (half & 1) && half % HALF_COUNT < 13 : rar_opportunity(half);
}
#endif
static const char *response_status(unsigned half)
{
#ifdef CONFIG_CHIPCELL_RAR
    static const char *const names[] = {"unplayed", "late", "aborted", "played"};
    if (!response_slot(half + 1))
        return "reserved";
    unsigned i = half / 16 % 64;
    if (rar_statuses[i].epoch != half / 16)
        return "expired";
    return names[(rar_statuses[i].bits >> (2 * ((half / 2) % 8))) & 3];
#else
    (void)half;
    return "monitor";
#endif
}
#define RA_JOB (1u << 31)
typedef struct {
    unsigned captures, skipped, restore_max, count, lag_max;
    unsigned prach_waits, prach_busy, prach_late, prach_wait_max;
    unsigned busy;
#ifdef CONFIG_CHIPCELL_RAR
    bool rehearse;
#ifdef CONFIG_CHIPCELL_IQ_PIPE
    unsigned piped, scalar, collect_peak;
    uint64_t collect_ticks;
#endif
    unsigned sr_until, sr_windows, sr_hits, sr_forced, sr_missed, sr_expired, sr_peak, sr_max;
    bool grant_pending;
    unsigned grant_ready, grants, grant_max, ul_due, ul_captures, ul_missed, ul_decoded, ul_crc, ul_max,
        ul_ack, ul_nack, ul_forced;
    unsigned ul_srb2, ul_other, ul_bsr, ul_group, ul_index, ul_srb, ul_first;
    // CPU1 owns the grant clock. CPU0 owns the decoder and reassembly.
    bool pending, ndi;
    unsigned round, job_round, job_number, session_blocks, retries, repeat_grants, stopped, deadlines;
    unsigned status_due, status_ready, status_played, ul_last, complete_count, attach_count, nas_size;
    bool dl_ndi;
    unsigned ta_ready, ta_skip;
#ifdef CONFIG_CHIPCELL_IP
    unsigned run_end, chain_at, chained, chain_max;
    unsigned wrap_windows, wrap_ack, wrap_peak;
    unsigned followups;
    unsigned first_crc, first_seen, with_ul, render_data_max;
    unsigned render_count, data_busy, data_unready;
    uint64_t render_cycles;
    unsigned valid_mac, drb_mac, srb_mac, bad_mac, heard_half;
    unsigned job_data, data_due, data_ready, data_played, data_deferred;
    unsigned even_played, even_fill_max;
    unsigned last_ul_ok, reacquire_windows, reacquire_cycles;
    unsigned last_data_ack, longest_gap, long_gaps;
    unsigned resume_due, resume_grants;
    unsigned setup_wait_until;
    bool reacquire;
    int rx_trim, rx_applied;
    int rx_candidate;
    unsigned rx_candidate_half;
    unsigned rx_last, rx_peak, rx_turns, rx_turn_crc;
#endif
    unsigned dl_due, refresh, advances, direct;
    unsigned gaps, duplicates, invalid, overflow;
    connection_rx rx;
    int8_t history[708];
    unsigned msg3_round, msg3_retries, msg3_recovered;
    unsigned msg3_due, msg3_captures, msg3_missed, msg3_collect_max;
    unsigned msg3_decoded, msg3_dmrs, msg3_crc, msg3_requests, msg3_max, msg3_iters;
    unsigned reest[4], reject_due, rejects_played;
    unsigned last_request_half, last_cause;
    // CPU0 publishes the CRC decision before synthesizing SF4. CPU1
    // consumes only an exact half-frame match, then checks busy for IQ.
    unsigned decision_us, margin_count, margin_under_100;
    int margin_min_us;
    unsigned feedback, setup_ready, setup_render_max;
    unsigned setup_due, setup_guard, setup_played, setup_late, setup_aborted, setup_mix_max;
    unsigned phich_ack, phich_nack, phich_late, phich_max, feedback_submit, feedback_budget_min;
    unsigned response_due, ready_half, processed_half, render_max;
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
#include "access.h"
#include "ul_trace.h"
// Only CPU0 touches the soft history. A new SR starts a fresh RLC window.
// The release store publishes both the decision and the exact capture epoch.
static inline void publish_feedback(unsigned decision)
{
    // A shared clock is required across cores. The stamp is protected
    // by the same release/acquire as the decision, one outstanding job.
    if (CELL_VERBOSE)
        ra.decision_us = (uint32_t)esp_timer_get_time();
    __atomic_store_n(&ra.feedback, decision, __ATOMIC_RELEASE);
}

static const uint8_t rv[] = {0, 2, 3, 1};
#ifdef CONFIG_CHIPCELL_IP
static void render_data(unsigned due)
{
    unsigned start = esp_cpu_get_cycle_count();
    uint8_t mac[DRB_TB];
    if (drb_fragment(mac) && drb_render(&capture.rar, mac))
        ra.data_ready = due;
    unsigned elapsed = esp_cpu_get_cycle_count() - start;
    if (CELL_VERBOSE) {
        ra.render_cycles += elapsed;
        ra.render_count++;
    }
    if (elapsed > ra.render_data_max)
        ra.render_data_max = elapsed;
}
#endif
static void process_ul(unsigned half)
{
    unsigned start = esp_cpu_get_cycle_count();
    const unsigned number = ra.job_number, round = ra.job_round;
    if (number == 1 && !round) {
        connection_clear(&ra.rx);
        ra.rx.raw = cell.active;
        ra.rx.lcid = 0;
    }
    msg3_result r;
#ifdef CONFIG_CHIPCELL_IP
    if (cell.ctx.stage == EPS_REGISTERED || (ra.rehearse && number == 2)) {
        // CPU0, one UE. Reuse the existing pre-FFT mixer. Only the
        // registered data channel follows the UE, never TX or PRACH.
        if (half - ra.rx_last >= 80) {
            ra.rx_trim = 0;
            ra.rx_candidate_half = 0;
        }
        ra.rx_applied = ra.rx_trim;
        r = data_receive(&capture.msg3, tx_hz() + ra.rx_trim, rv[round], ra.history);
    } else
#endif
        r = pusch_receive(&capture.msg3, tx_hz(), rv[round], ra.history);
    ra.ul_decoded++;
    ra.ul_crc += r.crc_ok;
#ifdef CONFIG_CHIPCELL_IP
    if (cell.ctx.stage == EPS_REGISTERED) {
        if (!round) {
            ra.first_seen++;
            ra.first_crc += r.crc_ok;
        }
        first_ul m;
        bool parsed = r.crc_ok && parse_block(r.mac, 26, &m);
        bool more = parsed && drb_receive(&m, r.mac, 26);
        // A full uplink IP packet often triggers another TCP segment.
        // Give it one chance, never extend on padding or a zero BSR alone.
        if (!more && parsed && m.lcid == DRB_LCID && m.sdu_bytes >= 3) {
            more = true;
            if (CELL_VERBOSE)
                ra.followups++;
        }
        if (parsed)
            ra.heard_half = half;
        publish_feedback((half << 3) | (more ? 2u : 0u) | r.crc_ok);
        if (parsed) {
            ra.valid_mac++;
            ra.drb_mac += m.lcid == DRB_LCID;
            ra.srb_mac += m.lcid == 1 || m.lcid == 2;
        } else if (r.crc_ok)
            ra.bad_mac++;
        if (abs(r.residual_hz) > 1000) {
            ra.rx_turns++;
            ra.rx_turn_crc += r.crc_ok;
        }
        if (r.crc_ok && r.pilot_score >= 500) {
            int error = r.residual_hz;
            // Keep the original reference for diagnostics. Bound the
            // update against pilot outliers and 2 kHz phase wrapping.
            r.residual_hz += ra.rx_trim;
            int target = r.residual_hz;
            bool jump = error < -250 || error > 250;
            bool confirmed = ra.rx_candidate_half && half - ra.rx_candidate_half <= 16 &&
                             abs(target - ra.rx_candidate) <= 60;
            ra.rx_candidate_half = 0;
            if (jump && abs(error) < 800 && abs(target) <= 600 && !confirmed) {
                ra.rx_candidate = target;
                ra.rx_candidate_half = half;
            } else if (!jump || (confirmed && abs(error) < 800 && abs(target) <= 600)) {
                int next = jump ? (target + ra.rx_candidate) / 2 :
                    ra.rx_trim + (error + (error < 0 ? -4 : 4)) / 8;
                ra.rx_trim = next < -500 ? -500 : next > 500 ? 500 : next;
                ra.rx_last = half;
                unsigned mag = ra.rx_trim < 0 ? -ra.rx_trim : ra.rx_trim;
                if (mag > ra.rx_peak)
                    ra.rx_peak = mag;
            }
        }
        unsigned cycles = esp_cpu_get_cycle_count() - start;
        if (cycles > ra.ul_max)
            ra.ul_max = cycles;
        trace_pusch(half, &r, round, more);
        drb_deliver();
        // CPU1 has the PHICH decision and no longer needs this capture.
        // The trace has consumed both pilot symbols. Reuse the same RAM
        // for the next SF4 rather than skipping it on a busy uplink.
        if (ra.job_data == half + 1) {
            render_data(half + 1);
            ra.with_ul++;
        }
        __atomic_store_n(&ra.busy, 0, __ATOMIC_RELEASE);
        return;
    }
#endif
    enum segment_result result = SEG_INVALID;
    if (r.crc_ok) {
        first_ul m;
        if (first_ul_parse(r.mac, &m)) {
            if (m.bsr) {
                ra.ul_bsr++;
                ra.ul_group = m.group;
                ra.ul_index = m.index;
            }
            ra.ul_srb += m.lcid == 1;
            ra.ul_srb2 += m.lcid == 2;
            ra.ul_first += m.first_amd && m.lcid == 1;
            setup_complete c;
            if (ra.rx.raw && !ra.rx.lcid && m.lcid && m.lcid <= 2)
                ra.rx.sn = cell.ack[m.lcid - 1];
            result = connection_push(&ra.rx, &m, r.mac, &c);
            ra.gaps += result == SEG_GAP;
            ra.duplicates += result == SEG_DUPLICATE;
            ra.invalid += result == SEG_INVALID;
            ra.overflow += result == SEG_LIMIT;
            if (result == SEG_COMPLETE && !ra.rx.raw) {
                ra.complete_count++;
                ra.attach_count += c.attach;
                ra.nas_size = c.length;
                cell.length = c.length;
            } else if (result == SEG_COMPLETE) {
                cell.length = ra.rx.bytes;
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
    publish_feedback(decision);
    unsigned cycles = esp_cpu_get_cycle_count() - start;
    if (cycles > ra.ul_max)
        ra.ul_max = cycles;
    trace_pusch(half, &r, round, result);
    if (done) {
        if (force) {
            if (status_render(&capture.rar, number))
                ra.status_ready = half;
        } else {
            cell.last_lcid = ra.rx.lcid;
            cell.ack[cell.last_lcid - 1] = ra.rx.sn;
            cell.new_input = true;
            if (render_ack(ra.rx.sn, cell.last_lcid))
                ra.status_ready = half;
        }
    }
    if (force || (r.crc_ok && !more && !done))
        connection_clear(&ra.rx);
    __atomic_store_n(&ra.busy, 0, __ATOMIC_RELEASE);
}

// UL-CCCH r8. A matching old identity is only a routing hint. It must
// never authorize a bearer or replace the stored registration.
static bool local_reestablishment(const uint8_t mac[7])
{
    const uint8_t *p = mac + 1;
    unsigned crnti = ((p[0] & 31u) << 11) | (p[1] << 3) | (p[2] >> 5);
    unsigned pci = ((p[2] & 31u) << 4) | (p[3] >> 4);
    return mac[0] == 0 && !(p[0] & 0xe0) && !(p[5] & 3) && (p[5] & 12) != 12 &&
           crnti == RAR_LAB_CRNTI && pci == 42;
}

#ifdef CONFIG_CHIPCELL_IP
// Connected random access can carry a C-RNTI CE instead of UL-CCCH.
// Accept only a complete seven-byte CE-only PDU. Skip leading padding
// subheaders, then account for CE payloads in subheader order.
static bool local_crnti(const uint8_t mac[7])
{
    unsigned pos = 0, bytes = 0, at = 7;
    bool phr = false, bsr = false;
    for (;;) {
        if (pos + bytes >= 7)
            return false;
        unsigned h = mac[pos++], id = h & 31;
        if (h & 0xc0)
            return false;
        if (id == 31) {
            if ((h & 32) && (bytes || pos > 2))
                return false;
        } else if (id == 27 && at == 7) {
            at = bytes;
            bytes += 2;
        } else if (id == 26 && !phr) {
            phr = true;
            bytes++;
        } else if (id >= 28 && id <= 30 && !bsr) {
            bsr = true;
            bytes += id == 30 ? 3 : 1;
        } else
            return false;
        if (!(h & 32))
            return pos + bytes <= 7 && (id == 31 || pos + bytes == 7) && at < 7 &&
                   (mac[pos + at] * 256u + mac[pos + at + 1]) == RAR_LAB_CRNTI;
    }
}
#endif

// Msg3 feedback bits 2:1 share the epoch and CRC word with PUSCH.
enum msg3_action { MSG3_NO_REPLY = 0, MSG3_SETUP = 2, MSG3_REJECT = 4, MSG3_RESUME = 6 };

static void process_msg3(unsigned half)
{
    unsigned start = esp_cpu_get_cycle_count();
    // The entire SF7 process, including its 252 soft bits, is exclusive
    // to one grant. RV0 clears history even when pilot detection fails.
    unsigned round = ra.job_round;
    msg3_result r = msg3_receive(&capture.msg3, tx_hz(), rv[round], ra.history);
    // In rehearsal force both ACK and NACK paths independently of the
    // artificial ADC pattern. A real grant always uses the actual CRC.
    // Count attempts: continuous grants may always return at the same phase.
    bool synthetic = ra.rehearse && !r.request && (ra.msg3_decoded % 4 != 3);
    bool ack = synthetic || r.crc_ok;
    bool reject = !ra.rehearse && r.crc_ok && cell.ctx.stage == EPS_REGISTERED &&
                  local_reestablishment(r.mac);
    enum msg3_action action = MSG3_NO_REPLY;
    if (r.request || synthetic)
        action = MSG3_SETUP;
    else if (reject)
        action = MSG3_REJECT;
#ifdef CONFIG_CHIPCELL_IP
    else if (!ra.rehearse && r.crc_ok && local_crnti(r.mac))
        action = MSG3_RESUME;
#endif
    publish_feedback((half << 3) | action | ack);
    unsigned elapsed = esp_cpu_get_cycle_count() - start;
    if (elapsed > ra.msg3_max)
        ra.msg3_max = elapsed;
    trace_pusch(half, &r, 4 + round, r.request);
    ra.msg3_recovered += round && r.crc_ok;
    ra.msg3_decoded++;
    ra.msg3_dmrs += r.pilot_score >= PUSCH_MIN_COHERENCE;
    ra.msg3_crc += r.crc_ok;
    // UL-CCCH r8, 3 selector bits, 41 identity bits, cause and spare.
    if (r.crc_ok && !r.mac[0] && !(r.mac[1] & 0xe0) && !(r.mac[6] & 3))
        ra.reest[(r.mac[6] >> 2) & 3]++;
    if (r.iterations > ra.msg3_iters)
        ra.msg3_iters = r.iterations;
    if (r.request) {
        ra.msg3_requests++;
        if (!ra.rehearse)
            reached(CELL_REQUEST);
        ra.last_cause = (r.mac[6] >> 1) & 7;
        ra.last_request_half = half;
    }
    if (reject) {
        // Same 144-bit transport block and TC-RNTI as Msg4. Contention
        // identity, one-byte DL-CCCH ReestablishmentReject-r8, padding.
        uint8_t mac[18] = {0x3c, 0x20, 1, 0x1f, [10] = 0x20};
        memcpy(mac + 4, r.mac + 1, 6);
        if (dcch_render(&capture.rar, mac))
            ra.setup_ready = half + (half % 4 == 1 ? 1 : 3);
    } else if (r.request || synthetic) {
#ifdef CONFIG_CHIPCELL_IP
        ra.rx_trim = 0;
        ra.rx_candidate_half = 0;
#endif
        reset_link();
        uint8_t id[6] = {0x50, half >> 8, half, ~half, half >> 1, 0x08};
        if (r.request)
            memcpy(id, r.mac + 1, sizeof id);
        memcpy(initial_request, id, sizeof id);
        unsigned begin = esp_cpu_get_cycle_count();
        if (setup_render(&capture.rar, id))
            ra.setup_ready = half + (half % 4 == 1 ? 1 : 3);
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
    if (response_slot(half + 1) && (ra.rehearse || r.id >= 0)) {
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
static uint32_t worker_half;
static void render_task(void *unused)
{
    for (;;) {
        uint32_t request = 0;
        if (xTaskNotifyWait(0, UINT32_MAX, &request, portMAX_DELAY) != pdTRUE)
            continue;
        // EPS carries no timestamp. It must not reset the epoch.
#ifdef CONFIG_CHIPCELL_RAR
        if (request == EPS_JOB) {
            advance_link();
            continue;
        }
#endif
        worker_half = job_half(worker_half, request);
#ifdef CONFIG_CHIPCELL_PRACH
#ifdef CONFIG_CHIPCELL_RAR
#ifdef CONFIG_CHIPCELL_IP
        if (request & DRB_JOB) {
            render_data(worker_half);
            __atomic_store_n(&ra.busy, 0, __ATOMIC_RELEASE);
            continue;
        }
#endif
        if (request & (1u << 27)) {
            const uint8_t ta[18] = {0x3d, 31, 31};
            if (dcch_render(&capture.rar, ta))
                ra.ta_ready = worker_half;
            __atomic_store_n(&ra.busy, 0, __ATOMIC_RELEASE);
            continue;
        }
        if (request & UL_JOB) {
            if (__atomic_load_n(&ra.busy, __ATOMIC_ACQUIRE))
                process_ul(worker_half);
            continue;
        }
        if (request & MSG3_JOB) {
            if (__atomic_load_n(&ra.busy, __ATOMIC_ACQUIRE))
                process_msg3(worker_half);
            continue;
        }
#endif
        if (request & RA_JOB) {
            if (__atomic_load_n(&ra.busy, __ATOMIC_ACQUIRE))
                process_ra(worker_half);
            continue;
        }
#endif
        unsigned start = esp_cpu_get_cycle_count();
        render_pbch((worker_half / 2) % 1024);
        unsigned elapsed = esp_cpu_get_cycle_count() - start;
        if (elapsed > render_max)
            render_max = elapsed;
        __atomic_store_n(&published, worker_half, __ATOMIC_RELEASE);
    }
}

static bool start_renderer(void)
{
    static StaticTask_t task;
    static StackType_t stack[4096] __attribute__((aligned(16)));
    if (!renderer)
        renderer = xTaskCreateStaticPinnedToCore(render_task, "pbch", sizeof stack, NULL, 7, stack, &task, 0);
    if (!renderer)
        return false;
    worker_half = 0;
    render_max = 0;
    __atomic_store_n(&published, 0, __ATOMIC_RELEASE);
    return true;
}
