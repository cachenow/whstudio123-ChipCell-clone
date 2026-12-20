// SPDX-License-Identifier: GPL-3.0-or-later
#include "sr.h"
#include "sr_sf7.h"
#include "complete_sf.h"
#include "msg3.h"
#include "rar_tx.h"
#include <math.h>
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#define HOT IRAM_ATTR
#else
#define HOT
#endif

// Use a sparse matched filter directly on native ADC samples. Aliasing
// the outer PRB to baseband is intentional for this isolated single UE.
// Skip both edges of each symbol. The UE transmits 624 Ts early.
enum { FIRST = (2000 - MSG3_START_US) * 16 - 325, OFFSET = 32, STRIDE = 16 };
_Static_assert(FIRST >= 32 &&
                   FIRST + ((960 + 137 * 5 + 10) * 25 + 1) / 3 + OFFSET + STRIDE * (SR_SAMPLES - 1) <
                       MSG3_WORDS &&
                   SR_SYMBOLS == 13,
               "PUCCH bounds");
_Static_assert(sizeof sr_template == 2 * SR_SYMBOLS * SR_SAMPLES, "PUCCH reference");
static inline unsigned first(unsigned l)
{
    return ((960 * (l / 7) + 137 * (l % 7) + 10) * 25 + 1) / 3 + OFFSET;
}
void HOT sr_collect(sr_window *out, const volatile uint32_t *raw, int lag16)
{
    for (unsigned l = 0; l < SR_SYMBOLS; l++) {
        const volatile uint32_t *v = raw + FIRST - lag16 + first(l);
        for (unsigned k = 0; k < SR_SAMPLES; k++)
            out->raw[l][k] = v[STRIDE * k];
    }
}

unsigned HOT sr_score(const sr_window *in, int hz)
{
    // Normalized squared correlation, in thousandths. Phase is reset
    // per slot. Recurrence over CP gaps avoids per-sample trig.
    const float omega = -6.28318530718f * hz / 16000000.f;
    float dr = cosf(omega * STRIDE), di = sinf(omega * STRIDE);
    int si = 0, sq = 0;
    for (unsigned l = 0; l < SR_SYMBOLS; l++)
        for (unsigned k = 0; k < SR_SAMPLES; k++) {
            uint32_t a = in->raw[l][k];
            si += (int)((a ^ 512) & 1023) - 512;
            sq += 512 - (int)(((a >> 10) ^ 512) & 1023);
        }
    const int dc_i = si / (SR_SYMBOLS * SR_SAMPLES), dc_q = sq / (SR_SYMBOLS * SR_SAMPLES);
    float total = 0;
    for (unsigned slot = 0; slot < 2; slot++) {
        float cr = 0, ci = 0;
        unsigned rx = 0, ref = 0;
        for (unsigned l = slot * 7; l < (slot ? SR_SYMBOLS : 7); l++) {
            float r = cosf(omega * first(l)), i = sinf(omega * first(l));
            const int8_t *w = sr_template + 2 * l * SR_SAMPLES;
            for (unsigned k = 0; k < SR_SAMPLES; k++) {
                uint32_t a = in->raw[l][k];
                int x = (int)((a ^ 512) & 1023) - 512 - dc_i;
                int y = 512 - (int)(((a >> 10) ^ 512) & 1023) - dc_q;
                int u = w[2 * k], v = w[2 * k + 1];
                rx += x * x + y * y;
                ref += u * u + v * v;
                float re = x * u + y * v, im = y * u - x * v;
                cr += re * r - im * i;
                ci += im * r + re * i;
                float next = r * dr - i * di;
                i = i * dr + r * di;
                r = next;
            }
        }
        if (rx)
            total += (cr * cr + ci * ci) / ((float)rx * ref);
    }
    return (unsigned)(500.f * total + 0.5f);
}

bool grant_stage(playback *p, bool ndi, unsigned deadline)
{
    _Static_assert(sizeof grant_control == 2 * CONTROL_SAMPLES, "DCI size");
    _Static_assert(sizeof grant_zero == sizeof grant_control, "NDI grant size");
    return grant_write(p, ndi ? grant_control : grant_zero, deadline);
}

#include "data_sf7.h"
bool data_grant_stage(playback *p, bool ndi, unsigned deadline)
{
    return grant_write(p, ndi ? data_grant1 : data_grant0, deadline);
}

#ifdef CONFIG_SPIRAM
void cache_grants(void)
{
    cache_control(4, grant_zero, PHICH_START);
    cache_control(5, grant_control, PHICH_START);
#ifdef CONFIG_CHIPCELL_IP
    cache_control(6, data_grant0, PHICH_START);
    cache_control(7, data_grant1, PHICH_START);
#endif
}
#endif
