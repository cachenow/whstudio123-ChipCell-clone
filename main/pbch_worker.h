// SPDX-License-Identifier: GPL-3.0-or-later
// Included only by radio.c. CPU0 renders one SFN ahead in ordinary SRAM,
// CPU1 alone owns the bank pointers. Release/acquire publishes complete IQ.
static TaskHandle_t renderer;
static unsigned published;
static unsigned render_max;
static void render_task(void *unused)
{
    for (;;) {
        uint32_t request = 0;
        if (xTaskNotifyWait(0, UINT32_MAX, &request, portMAX_DELAY) != pdTRUE)
            continue;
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
