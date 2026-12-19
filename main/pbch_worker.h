// SPDX-License-Identifier: GPL-3.0-or-later
// Included only by radio.c. CPU0 renders one SFN ahead in ordinary SRAM,
// CPU1 alone owns the bank pointers. Release/acquire publishes complete IQ.
#ifdef CONFIG_CHIPCELL_PRACH
#include "prach.h"
#include "rar.h"
#define RA_JOB (1u << 31)
typedef struct {
    unsigned captures, skipped, restore_max, count, lag_max;
    unsigned busy;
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
        // Preview only. The chain group delay is still uncalibrated.
        // One TA step (16 Ts) is 25/3 samples at the native rate.
        unsigned ta = r.delay16 > 0 ? (3 * r.delay16 + 12) / 25 : 0;
        rar_prepare(ra.hits[i].rar, r.id, ta, RAR_LAB_CRNTI);
        ra.hits[i].half = half;
        ra.hits[i].id = r.id;
        ra.hits[i].delay = r.delay16;
        ra.hits[i].ratio = (unsigned)r.ratio;
    }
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
