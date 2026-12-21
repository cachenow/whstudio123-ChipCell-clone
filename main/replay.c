// SPDX-License-Identifier: GPL-3.0-or-later
#include "replay.h"
#include "rf_copy.h"
#include "dl.h"

#include <math.h>
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#include "esp_cpu.h"
#include "sdkconfig.h"
#include "esp_heap_caps.h"
#define HOT IRAM_ATTR
#else
#define HOT
#endif

#ifdef CONFIG_CHIPCELL_RAR
#include "rar_tx.h"
enum { B_START = RAR_POINTS / PAGE };
// Six hot pages no longer fit above the longer SF9. Keep them in SRAM.
_Static_assert(RAR_POINTS % PAGE == 0 && RAR_POINTS >= TAIL * PAGE, "RAR page alignment");
#else
enum { B_START = TAIL };
#endif

enum {
    RESIDENT = sizeof(pages) / sizeof(*pages) / PAGE - 1,
    COUNT = RESIDENT + 1 + sizeof(cold) / (2 * PAGE),
    A_CACHE = A_WORDS / PAGE - LEAD,
    B_CACHE = B_WORDS / PAGE - B_START,
    SI_PREFIX = 84,
    FIRST = 8000,
    END = FIRST + 4575
};
static const uint32_t *lookup[RESIDENT + 1];
_Static_assert(sizeof(schedule) / sizeof(*schedule) == HALF_COUNT * HALF, "bad index");
#ifdef CONFIG_CHIPCELL_RAR
static uint32_t spill[RESIDENT - A_CACHE - B_CACHE][PAGE] __attribute__((aligned(64)));
#else
_Static_assert(RESIDENT <= A_CACHE + B_CACHE, "bad cache size");
#endif
_Static_assert(sizeof(mib_samples) == 1024 * 1124, "incomplete SFN cycle");
_Static_assert(END <= LEAD * PAGE, "PBCH outside lead");

// Correction relative to the build-time waveform. Whole cycles per half-frame
// allow pre-rotation of hot pages once, before timed playback starts.
#ifdef CONFIG_SPIRAM
static int16_t *pbch;
#else
static int16_t pbch[2 * (END - FIRST)] __attribute__((aligned(64)));
#endif
static int correction;
static uint32_t increment;
static int16_t lut[1024][2];
#ifndef CONFIG_SPIRAM
static int32_t cold_lut[1024][2];
#endif
int tx_hz(void) { return correction; }

bool set_tx_hz(int hz)
{
    if (hz < -20000 || hz > 20000 || hz % 200)
        return false;
    increment = (uint32_t)llround(hz * (4294967296. / 16000000));
    for (int i = 0; i < 1024; i++) {
        float a = 6.28318530718f * i / 1024;
        lut[i][0] = lroundf(16384 * cosf(a));
        lut[i][1] = lroundf(16384 * sinf(a));
#ifndef CONFIG_SPIRAM
        // Merge the cold-page 3x expansion with the complex rotation.
        cold_lut[i][0] = 3 * lut[i][0];
        cold_lut[i][1] = 3 * lut[i][1];
#endif
    }
    correction = hz;
    return true;
}

static inline uint32_t pack(int i, int q) { return ((uint32_t)i & 1023u) | (((uint32_t)q & 1023u) << 10); }

static inline uint32_t rotate(uint32_t x, uint32_t phase)
{
    int i = (int)((x ^ 512) & 1023) - 512, q = (int)(((x >> 10) ^ 512) & 1023) - 512;
    const int16_t *v = lut[phase >> 22];
    return pack((i * v[0] - q * v[1] + 8192) >> 14, (i * v[1] + q * v[0] + 8192) >> 14);
}

#ifdef CONFIG_SPIRAM
// Keep RF SRAM, workspaces and the 200 hottest pages on chip. The less
// frequent pages have one fixed location within a half-frame per ID.
// Expand and rotate once, never allocate or rotate on the timed path.
static uint32_t *cached_iq;
static void cache_pages(void)
{
    if (!cached_iq)
        cached_iq = heap_caps_aligned_alloc(64, sizeof(cold) * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!cached_iq)
        return;
    for (unsigned j = 0; j < HALF_COUNT * HALF; j++) {
        unsigned id = schedule[j];
        if (id <= RESIDENT)
            continue;
        unsigned idx = (id - RESIDENT - 1) * PAGE;
        const int8_t *src = cold + idx * 2;
        uint32_t phase = (j % HALF) * PAGE * increment;
        for (int k = 0; k < PAGE; k++, phase += increment) {
            uint32_t v = pack(3 * src[2 * k], 3 * src[2 * k + 1]);
            cached_iq[idx + k] = increment ? rotate(v, phase) : v;
        }
    }
}
#endif

bool playback_cached(const playback *p)
{
    return p->cached == COUNT - 1;
}

bool preload(playback *p, uint32_t *a, uint32_t *b)
{
    *p = (playback){.a = a, .b = b};
    unsigned short pos[COUNT] = {0};
    for (unsigned i = 0; i < HALF_COUNT * HALF; i++) {
        int id = schedule[i];
        if (id >= COUNT)
            return false;
        if (id) {
            if (pos[id] && pos[id] != 1 + i % HALF)
                return false;
            pos[id] = 1 + i % HALF;
        }
    }
#ifdef CONFIG_SPIRAM
    if (!pbch)
        pbch = heap_caps_aligned_alloc(64, 2 * (END - FIRST) * sizeof(*pbch),
                                      MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!pbch)
        return false;
    cache_pages();
    if (cached_iq)
        p->cached += COUNT - RESIDENT - 1;
#endif
    for (unsigned id = 1; id <= RESIDENT; id++) {
        unsigned j = id - 1;
        uint32_t *dst;
        if (j < A_CACHE)
            dst = a + (LEAD + j) * PAGE;
#ifdef CONFIG_CHIPCELL_RAR
        else if (j >= A_CACHE + B_CACHE)
            dst = spill[j - A_CACHE - B_CACHE];
#endif
        else
            dst = b + (B_START + j - A_CACHE) * PAGE;
        s31_rf_copy_words(dst, pages + id * PAGE, PAGE);
        if (increment)
            for (unsigned k = 0; k < PAGE; k++)
                dst[k] = rotate(dst[k], ((pos[id] - 1) * PAGE + k) * increment);
        lookup[id] = dst;
        p->cached++;
    }
#if defined(CONFIG_SPIRAM) && defined(CONFIG_CHIPCELL_IP)
    // Bank B belongs to the ADC during the deferred copy. Reject a
    // waveform with any resident-page reference in that prefix.
    p->can_overlap = playback_cached(p);
    for (unsigned j = 0; j < SI_PREFIX; j++)
        if (schedule[j] && schedule[j] <= RESIDENT)
            p->can_overlap = false;
#endif
    return true;
}

static inline uint32_t expand(const int8_t *in) { return pack(3 * in[0], 3 * in[1]); }

// Keep repeated pages in native format. Infrequent pages need half as many
// flash reads. Restage all pages touched by the previous dynamic PBCH.
static void HOT fill(uint32_t *dst, const uint16_t *ids, unsigned count, const uint16_t *prev, bool dirty)
{
    for (unsigned i = 0; i < count; i++, dst += PAGE) {
        if (prev && ids[i] == prev[i] && !(dirty && i >= FIRST / PAGE && i <= (END - 1) / PAGE))
            continue;
        unsigned id = ids[i];
        if (!id)
            s31_rf_zero_words(dst, PAGE);
        else if (id <= RESIDENT)
            s31_rf_copy_words(dst, lookup[id], PAGE);
#ifdef CONFIG_SPIRAM
        else if (cached_iq)
            s31_rf_copy_words(dst, cached_iq + (id - RESIDENT - 1) * PAGE, PAGE);
#endif
        else {
            const int8_t *in = cold + (id - RESIDENT - 1) * 2 * PAGE;
            if (!increment)
                for (int k = 0; k < PAGE; k++)
                    dst[k] = expand(in + 2 * k);
            else {
                uint32_t phase = (((ids - schedule + i) % HALF) * PAGE) * increment;
#ifdef CONFIG_SPIRAM
                for (int k = 0; k < PAGE; k++, phase += increment)
                    dst[k] = rotate(expand(in + 2 * k), phase);
#else
#pragma GCC unroll 4
                for (int k = 0; k < PAGE; k++, phase += increment) {
                    const int32_t *v = cold_lut[phase >> 22];
                    int re = in[2 * k], im = in[2 * k + 1];
                    dst[k] = pack((re * v[0] - im * v[1] + 8192) >> 14, (re * v[1] + im * v[0] + 8192) >> 14);
                }
#endif
            }
        }
    }
}

// 1.92 -> 16 Msps. The four PBCH symbols have 549 low-rate samples.
// Add only the centre six RBs to the already prepared CRS/SI waveform.
void HOT render_pbch(unsigned sfn)
{
    int16_t *v = pbch;
    const int8_t *x = mib_samples + sfn * 1124 + 2;
    int phase = 0;
    for (int j = FIRST; j < END; j++) {
        const int16_t *c = mib_filter + phase * 12;
        int i = 2048, q = 2048;
#pragma GCC unroll 12
        for (int k = 0; k < 12; k++) {
            i += c[k] * x[2 * k];
            q += c[k] * x[2 * k + 1];
        }
        i >>= 12;
        q >>= 12;
        if (increment) {
            const int16_t *r = lut[(j * increment) >> 22];
            *v++ = (i * r[0] - q * r[1] + 8192) >> 14;
            *v++ = (i * r[1] + q * r[0] + 8192) >> 14;
        } else {
            *v++ = i;
            *v++ = q;
        }
        phase += 3;
        if (phase >= 25) {
            phase -= 25;
            x += 2;
        }
    }
}

void HOT overlay(playback *p)
{
    const int16_t *v = pbch;
    unsigned j = FIRST;
#ifdef CONFIG_IDF_TARGET_ESP32S31
    enum { GROUPS = (END - FIRST) / 4 };
    _Static_assert(!(FIRST % 4) && GROUPS > 0, "PIE overlay alignment");
    s31_overlay_pie(p->a + FIRST, v, GROUPS);
    j += 4 * GROUPS;
    v += 8 * GROUPS;
#endif
    for (; j < END; j++) {
        uint32_t base = p->a[j];
        int i = (*v++) + (int)((base ^ 512) & 1023) - 512;
        int q = (*v++) + (int)(((base >> 10) ^ 512) & 1023) - 512;
#ifndef ESP_PLATFORM
        if (i > 511 || i < -512 || q > 511 || q < -512)
            __builtin_trap();
#endif
        p->a[j] = pack(i, q);
    }
}

// At the 80 ms wrap there is no delta reuse. Restore the trailing
// pages (including all control changes) while both banks are free.
void begin_si(playback *p)
{
    fill(p->a + SI_PREFIX * PAGE, schedule + SI_PREFIX, LEAD - SI_PREFIX, NULL, false);
    p->dirty_grant = p->dirty_phich = false;
    p->lead_pending = true;
}

// Only PSRAM -> A while the radio captures into B. PBCH straddles
// the split, so add it exactly once after both ranges are complete.
void HOT finish_si(playback *p)
{
    fill(p->a, schedule, SI_PREFIX, NULL, false);
    overlay(p);
    p->lead_pending = false;
}

void stage_base(playback *p, unsigned half)
{
    const uint16_t *ids = schedule + (half % HALF_COUNT) * HALF;
    fill(p->a, ids, LEAD, half % HALF_COUNT ? ids - HALF : 0, half & 1);
#ifdef CONFIG_CHIPCELL_RAR
    if (p->dirty_grant || p->dirty_phich) {
        // Delta staging must not retain the previous UE feedback.
        unsigned pages = p->dirty_grant ? (CONTROL_SAMPLES + PAGE - 1) / PAGE : PHICH_SAMPLES / PAGE;
        fill(p->a + PHICH_START, ids + PHICH_START / PAGE, pages, NULL, false);
        p->dirty_grant = false;
        p->dirty_phich = false;
    }
#endif
}

void stage_lead(playback *p, unsigned half)
{
    stage_base(p, half);
    if (!(half & 1)) {
        render_pbch((half / 2) % 1024);
        overlay(p);
    }
}

// The ADC overwrote bank B. Delta updates would leave stale uplink
// samples in the downlink, including pages that should contain zeros.
void HOT restore_tail(playback *p, unsigned half)
{
    p->dirty_tail = false;
    fill(p->b, schedule + (half % HALF_COUNT) * HALF + 500, TAIL, NULL, false);
}

void stage_tail(playback *p, unsigned half)
{
    if (p->dirty_tail) {
        restore_tail(p, half);
        return;
    }
    const uint16_t *ids = schedule + (half % HALF_COUNT) * HALF;
    fill(p->b, ids + 500, TAIL, half % HALF_COUNT ? ids + 500 - HALF : 0, false);
}

bool verify(const playback *p, unsigned half)
{
    for (unsigned j = 0; j < LEAD + TAIL; j++) {
        const uint32_t *in = j < LEAD ? p->a + j * PAGE : p->b + (j - LEAD) * PAGE;
        unsigned pos = j < LEAD ? j : 500 + j - LEAD;
        unsigned id = schedule[half % HALF_COUNT * HALF + pos];
        for (unsigned i = 0; i < PAGE; i++) {
            unsigned n = pos * PAGE + i;
            uint32_t want =
                id <= RESIDENT ? pages[id * PAGE + i] : expand(cold + 2 * ((id - RESIDENT - 1) * PAGE + i));
            if (increment)
                want = rotate(want, n * increment);
            // Independent scalar check of every PIE lane and the three
            // scalar tail samples in the dry rehearsal, before RF enable.
            if (!(half & 1) && n >= FIRST && n < END) {
                const int16_t *v = pbch + 2 * (n - FIRST);
                want = pack((int)(want & 1023) + v[0], (int)(want >> 10) + v[1]);
            }
            if (in[i] != want)
                return false;
        }
    }
    return true;
}

#ifdef CONFIG_CHIPCELL_RAR
// TDD configuration 1: SF7 PUSCH -> SF1 PHICH, four subframes later.
// Only the first DwPTS symbol is affected. Pre-rotate once so the CRC
// decision can be taken after playing SF9, without fetching flash.
_Static_assert(PHICH_START % PAGE == 0 && PHICH_SAMPLES % PAGE == 0 &&
                   PHICH_START + PHICH_SAMPLES <= LEAD * PAGE,
               "PHICH bank A");
static int8_t feedback[PHICH_SAMPLES][2] __attribute__((aligned(16)));
void phich_prepare(const int8_t *delta)
{
    uint32_t phase = PHICH_START * increment;
    for (unsigned j = 0; j < PHICH_SAMPLES; j++, phase += increment) {
        int i = delta[2 * j], q = delta[2 * j + 1];
        if (increment) {
            const int16_t *v = lut[phase >> 22];
            feedback[j][0] = (i * v[0] - q * v[1] + 8192) >> 14;
            feedback[j][1] = (i * v[1] + q * v[0] + 8192) >> 14;
        } else {
            feedback[j][0] = i;
            feedback[j][1] = q;
        }
    }
}
void HOT phich_apply(playback *p, bool ack)
{
    p->dirty_phich = true;
    int sign = ack ? 1 : -1;
    uint32_t *dst = p->a + PHICH_START;
#pragma GCC unroll 4
    for (unsigned j = 0; j < PHICH_SAMPLES; j++) {
        uint32_t v = dst[j];
        int i = (int)((v ^ 512) & 1023) - 512 + sign * feedback[j][0];
        int q = (int)(((v >> 10) ^ 512) & 1023) - 512 + sign * feedback[j][1];
#ifndef ESP_PLATFORM
        if (i > 511 || i < -512 || q > 511 || q < -512)
            __builtin_trap();
#endif
        dst[j] = pack(i, q);
    }
}

// Q4 input retains precision through rotation at 1.92 Msps.
void HOT rar_rotate(int16_t *out, int i, int q, uint32_t phase)
{
    if (increment) {
        const int16_t *v = lut[phase >> 22];
        out[0] = (i * v[0] - q * v[1] + 8192) >> 14;
        out[1] = (i * v[1] + q * v[0] + 8192) >> 14;
    } else {
        out[0] = i;
        out[1] = q;
    }
}

static inline bool mix_expired(uint32_t deadline)
{
#ifdef ESP_PLATFORM
    return (int32_t)(esp_cpu_get_cycle_count() - deadline) >= 0;
#else
    (void)deadline;
    return false;
#endif
}

#ifdef CONFIG_SPIRAM
// Only the control symbols are fixed. Never cache subscriber payloads.
// Rebuild between rehearsals because the reference correction can change.
static struct {
    const int8_t *key;
    uint32_t *iq;
    unsigned start;
} controls[10];
void cache_control(unsigned slot, const int8_t *control, unsigned start)
{
    if (slot >= sizeof controls / sizeof *controls)
        return;
    uint32_t *v = controls[slot].iq;
    if (!v)
        v = heap_caps_aligned_alloc(64, CONTROL_SAMPLES * sizeof *v, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!v)
        return;
    uint32_t phase = start * increment;
    for (unsigned j = 0; j < CONTROL_SAMPLES; j++, phase += increment) {
        uint32_t word = expand(control + 2 * j);
        v[j] = increment ? rotate(word, phase) : word;
    }
    controls[slot].iq = v;
    controls[slot].key = control;
    controls[slot].start = start;
}
#endif

#if defined(CONFIG_CHIPCELL_IP) && defined(CONFIG_SPIRAM)
// The 136 us after SF9 cannot accommodate a PSRAM read. Stage a possible
// DCI0 + positive PHICH into fast SRAM before the PUSCH capture. On NACK
// the template is ignored and the original SF1 remains available.
static uint32_t continuation[CONTROL_SAMPLES] __attribute__((aligned(64)));
bool HOT prepare_continuation(bool ndi)
{
    const uint32_t *src = controls[6 + ndi].iq;
    if (!src)
        return false;
    s31_rf_copy_words(continuation, src, CONTROL_SAMPLES);
    for (unsigned j = 0; j < PHICH_SAMPLES; j++) {
        uint32_t v = continuation[j];
        continuation[j] = pack((v & 1023) + feedback[j][0], ((v >> 10) & 1023) + feedback[j][1]);
    }
    return true;
}
void HOT commit_continuation(playback *p)
{
    s31_rf_copy_words(p->a + PHICH_START, continuation, CONTROL_SAMPLES);
    p->dirty_grant = true;
}
#endif

static bool HOT write_control(uint32_t *dst, const int8_t *control, unsigned start, unsigned deadline)
{
#ifdef CONFIG_SPIRAM
    for (unsigned i = 0; i < sizeof controls / sizeof *controls; i++) {
        if (controls[i].key == control && controls[i].start == start) {
            if (mix_expired(deadline))
                return false;
            s31_rf_copy_words(dst, controls[i].iq, CONTROL_SAMPLES);
            return !mix_expired(deadline);
        }
    }
#endif
    uint32_t phase = start * increment;
    for (unsigned j = 0; j < CONTROL_SAMPLES; j++, phase += increment) {
        if (!(j % PAGE) && mix_expired(deadline))
            return false;
        uint32_t v = expand(control + 2 * j);
        dst[j] = increment ? rotate(v, phase) : v;
    }
    return true;
}

// The SF1 grant replaces only PCFICH, CRS and PDCCH symbols.
// Keep PSS in the third DwPTS symbol intact. A timeout cancels playback.
bool HOT grant_write(playback *p, const int8_t *control, unsigned deadline)
{
    _Static_assert(PHICH_START + CONTROL_SAMPLES <= LEAD * PAGE, "grant bounds");
    if (!write_control(p->a + PHICH_START, control, PHICH_START, deadline))
        return false;
    p->dirty_grant = true;
    return true;
}

// 275 low-rate samples encompass CFI=2. Start at ceil(275*25/3).
// SF9 was staged before this call. Its CRS is already in bank B.
bool HOT rar_mix(uint32_t *dst, const int8_t *base, const int16_t (*symbols)[2], uint32_t deadline)
{
    if (!write_control(dst, base, 64000, deadline))
        return false;
    // The 25:3 interpolator repeats after exactly 25 output samples.
    // Hold each input pair in registers. Advance the weighted sum by
    // three times the slope per output, rounding only at the final Q20
    // conversion. The cell uses 36 or 96 active bins at 1.92 Msps.
    unsigned j = CONTROL_SAMPLES;
    int frac = 1;
    unsigned check = j;
    while (j < RAR_POINTS) {
        if (j >= check) {
            if (mix_expired(deadline))
                return false;
            check += PAGE - 8;
        }
        int i0 = symbols[0][0], q0 = symbols[0][1];
        int di = symbols[1][0] - i0, dq = symbols[1][1] - q0;
        int wi = 25 * i0 + frac * di, wq = 25 * q0 + frac * dq;
        unsigned n = frac ? 8 : 9;
        if (n > RAR_POINTS - j)
            n = RAR_POINTS - j;
        frac = frac ? frac - 1 : 2;
        symbols++;
        for (; n; n--, j++, wi += 3 * di, wq += 3 * dq) {
            int i = (wi * 2621 + 524288) >> 20;
            int q = (wq * 2621 + 524288) >> 20;
            if (j < TAIL * PAGE) {
                uint32_t v = dst[j];
                i += (int)((v ^ 512) & 1023) - 512;
                q += (int)(((v >> 10) ^ 512) & 1023) - 512;
            }
#ifndef ESP_PLATFORM
            if (i > 511 || i < -512 || q > 511 || q < -512)
                __builtin_trap();
#endif
            dst[j] = pack(i, q);
        }
    }
    return true;
}
#endif
