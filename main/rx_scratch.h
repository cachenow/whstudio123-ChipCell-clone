// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "fft128.h"
#include <stdint.h>

// Only the CPU0 radio worker owns this union. A PUSCH decode ends
// before the next PRACH job can start.
typedef struct {
    int16_t a[8];
} path;
typedef union {
    iq prach[1024];
    struct {
        iq grid[13][36];
        union {
            struct { iq input[128], bins[128]; };
            struct {
                iq tmp[36];
                float llr[708];
            };
        };
    } ul;
    struct {
        path alpha[236];
        int16_t ext[232], sys[235], par[235];
    } t;
} rx_scratch;
_Static_assert(sizeof(rx_scratch) == 8192, "receiver scratch grew");
extern rx_scratch scratch;
