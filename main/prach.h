// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>

// Fixed SIB2 profile. Capture starts inside the cyclic prefix of SF3.
enum {
    RA_START_US = 2992,
    RA_SETTLE = 256,
    RA_USEFUL = 12800,
    RA_WORDS = RA_SETTLE + RA_USEFUL,
    RA_N = 1024
};

typedef struct {
    uint32_t pair[RA_N][2];
} prach_window;

typedef struct {
    int id;      // -1 if absent or outside the timing gate
    int delay16; // residual, in native samples, includes uncalibrated radio group delay
    float ratio;
    unsigned clipped;
} prach_result;

// CPU1 copies only the pairs used by the two sampling phases. CPU0 never
// reads RF memory. The pair centres are 1.5 and 14 samples, exactly 12.5 apart.
static inline void prach_collect(prach_window *out, const volatile uint32_t *raw)
{
    raw += RA_SETTLE;
    for (unsigned j = 0; j < RA_N; j += 2, raw += 25) {
        out->pair[j][0] = raw[0];
        out->pair[j][1] = raw[3];
        out->pair[j + 1][0] = raw[13];
        out->pair[j + 1][1] = raw[15];
    }
}

void prach_init(void);
prach_result prach_detect(const prach_window *in, int correction_hz, int trigger_lag16);
