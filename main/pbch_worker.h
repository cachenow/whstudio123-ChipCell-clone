// SPDX-License-Identifier: GPL-3.0-or-later
// Included only by radio.c. CPU0 renders one SFN ahead in ordinary SRAM,
// CPU1 alone owns the bank pointers. Release/acquire publishes complete IQ.
#ifdef CONFIG_CHIPCELL_PRACH
#include "prach.h"
#include "rar.h"
#ifdef CONFIG_CHIPCELL_RAR
#include "rar_tx.h"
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
static prach_window window __attribute__((aligned(64)));

static void process_ra(unsigned half)
{
    unsigned start = esp_cpu_get_cycle_count();
    prach_result r = prach_detect(&window, tx_hz(), ra.lag16);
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
        if (rar_render(msg))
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
