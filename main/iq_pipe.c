// SPDX-License-Identifier: GPL-3.0-or-later
// Fixed ESP32-S31 SF7 capture. The pinned IDF exposes asynchronous GDMA
// but only a synchronous public BitScrambler loopback. Keep all private
// interfaces here. This module owns both channels for the whole boot.
#include "iq_pipe.h"
#include "cpu_cycles.h"
#include "rx_scratch.h"
#include "driver/bitscrambler.h"
#include "bitscrambler_private.h"
#include "bitscrambler_soc_specific.h"
#include "esp_cpu.h"
#include "esp_heap_caps.h"
#include "hal/dma_types.h"
#include <string.h>

BITSCRAMBLER_PROGRAM(lanes, "iq_lanes");
enum { GROUP = 3, WORDS = 536, PARTS = MSG3_SYMBOLS * 2, MAX_LAG = 32 };
_Static_assert(WORDS * 4 <= DMA_DESCRIPTOR_BUFFER_MAX_SIZE_16B_ALIGNED, "one descriptor per half symbol");
_Static_assert(63 * 25 / 3 + 6 <= WORDS, "last six ADC points");
_Static_assert(MSG3_SYMBOLS == 13 && MSG3_START_US == 1976, "fixed SF7 origin");

typedef dma_descriptor_align8_t descriptor;
static descriptor input[PARTS], output[PARTS];
static bitscrambler_t *unit;
static gdma_channel_handle_t tx, rx;
static unsigned offset[PARTS], phase[PARTS];
static bool enabled, attempted;

static bool IRAM_ATTR launch(uint32_t *b, unsigned lag, unsigned i, unsigned end)
{
    for (unsigned j = i; j < end; j++) {
        input[j].buffer = b + offset[j] - lag;
        input[j].dw0.owner = 1;
        output[j].dw0 = (typeof(output[j].dw0)){.owner = 1, .size = WORDS * 4};
    }
    __asm__ volatile("fence rw,rw" ::: "memory");
    return gdma_reset(rx) == ESP_OK && gdma_reset(tx) == ESP_OK &&
           bitscrambler_reset(unit) == ESP_OK &&
           gdma_start(rx, (intptr_t)&output[i]) == ESP_OK &&
           gdma_start(tx, (intptr_t)&input[i]) == ESP_OK && bitscrambler_start(unit) == ESP_OK;
}

// The two ten-bit fields now have independent 16-bit lanes. Flipping
// each sign bit lets one unsigned add accumulate both components.
static inline void decimate(msg3_window *dst, unsigned i)
{
    unsigned p = phase[i], j = 0;
    const uint32_t *src = output[i].buffer;
    uint32_t *out = dst->iq[i / 2] + (i % 2) * 64;
    for (unsigned k = 0; k < 64; k++) {
        unsigned xy = 0;
#pragma GCC unroll 6
        for (unsigned m = 0; m < 6; m++)
            xy += src[j + m] ^ 0x02000200u;
        int re = (((int)(xy & 65535) - 3072) * 21845 + 32768) >> 16;
        int im = ((3072 - (int)(xy >> 16)) * 21845 + 32768) >> 16;
        out[k] = (uint16_t)re | ((uint32_t)im << 16);
        j += 8;
        if (++p == 3) {
            p = 0;
            j++;
        }
    }
}

bool IRAM_ATTR iq_pipe_collect(msg3_window *dst, uint32_t *b, unsigned lag)
{
    if (!enabled || lag > MAX_LAG)
        return false;
    if (!launch(b, lag, 0, GROUP))
        goto fault;
    for (unsigned i = 0; i < PARTS;) {
        unsigned end = i + GROUP < PARTS ? i + GROUP : PARTS;
        const volatile descriptor *last = &output[end - 1];
        unsigned start = esp_cpu_get_cycle_count();
        while (last->dw0.owner)
            if (esp_cpu_get_cycle_count() - start > S31_CPU_US(50))
                goto fault;
        __asm__ volatile("fence rw,rw" ::: "memory");
        if (!last->dw0.suc_eof)
            goto fault;
        for (unsigned j = i; j < end; j++)
            if (output[j].dw0.owner || output[j].dw0.err_eof || output[j].dw0.length != WORDS * 4)
                goto fault;
        // Start filling the opposite three slots before touching this set.
        if (end < PARTS && !launch(b, lag, end, end + GROUP < PARTS ? end + GROUP : PARTS))
            goto fault;
        while (i < end)
            decimate(dst, i++);
    }
    return true;
fault:
    gdma_stop(tx);
    gdma_stop(rx);
    gdma_reset(tx);
    gdma_reset(rx);
    enabled = false;
    return false;
}

bool iq_pipe_init(msg3_window *reference, uint32_t *a, uint32_t *b)
{
    // A second rehearsal in the same boot must reuse the original channels.
    if (attempted)
        return enabled;
    attempted = true;
    // Ping borrows the idle decoder's SRAM. Pong is the only additional
    // payload allocation. Leave the original ADC samples intact for retry.
    _Static_assert(GROUP * WORDS * 4 <= sizeof scratch.dma_words, "decoder scratch capacity");
    uint32_t *slots = heap_caps_aligned_alloc(64, GROUP * WORDS * sizeof(uint32_t),
                                               MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    if (!slots)
        return false;
    for (unsigned i = 0; i < PARTS; i++) {
        unsigned l = i / 2, t = 960 * (l / 7) + 137 * (l % 7) + 8 + 64 * (i % 2);
        offset[i] = (2000 - MSG3_START_US) * 16 - 325 + (25 * t + 1) / 3 - 3;
        phase[i] = (t + 1) % 3;
        if (offset[i] < MAX_LAG || offset[i] + WORDS > MSG3_WORDS)
            goto unavailable;
        bool end = (i + 1) % GROUP == 0 || i + 1 == PARTS;
        input[i].dw0.size = input[i].dw0.length = WORDS * 4;
        input[i].dw0.suc_eof = end;
        input[i].next = end ? NULL : &input[i + 1];
        output[i].next = end ? NULL : &output[i + 1];
        output[i].buffer = ((i / GROUP) % 2 ? slots : scratch.dma_words) + (i % GROUP) * WORDS;
    }
    bitscrambler_config_t cfg = {.dir = BITSCRAMBLER_DIR_TX, .attach_to = SOC_BITSCRAMBLER_ATTACH_GPSPI2};
    gdma_channel_alloc_config_t request = {0};
    gdma_strategy_config_t strategy = {.auto_update_desc = true, .eof_till_data_popped = true};
    gdma_trigger_t trigger = g_bitscrambler_periph_desc[cfg.attach_to].dma_trigger;
    if (gdma_new_axi_channel(&request, &tx, &rx) != ESP_OK)
        goto unavailable;
    unit = heap_caps_calloc(1, sizeof *unit, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!unit || gdma_connect(tx, trigger) != ESP_OK || gdma_connect(rx, trigger) != ESP_OK ||
        gdma_apply_strategy(tx, &strategy) != ESP_OK || gdma_apply_strategy(rx, &strategy) != ESP_OK ||
        bitscrambler_init_loopback(unit, &cfg) != ESP_OK)
        goto unavailable;
    if (bitscrambler_enable(unit) != ESP_OK ||
        bitscrambler_load_program(unit, lanes) != ESP_OK)
        goto unavailable;
    enabled = true;
    for (unsigned j = 0; j < MSG3_WORDS; j++)
        b[j] = j * 2654435761u;
    for (unsigned lag = 0; lag <= MAX_LAG; lag++) {
        msg3_collect(reference, b, lag);
        if (!iq_pipe_collect((msg3_window *)a, b, lag) || memcmp(reference, a, sizeof *reference)) {
            enabled = false;
            goto unavailable;
        }
    }
    return true;
unavailable:
    if (tx) {
        gdma_disconnect(tx);
        gdma_del_channel(tx);
    }
    if (rx) {
        gdma_disconnect(rx);
        gdma_del_channel(rx);
    }
    if (unit && unit->loopback) {
        bitscrambler_disable(unit);
        bitscrambler_free(unit);
    } else {
        heap_caps_free(unit);
    }
    heap_caps_free(slots);
    return false;
}
