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
        iq input[128], bins[128], grid[13][36], tmp[36];
        float llr[252];
    } ul;
    struct {
        path alpha[84];
        int16_t ext[80], sys[83], par[83];
    } t;
} rx_scratch;
_Static_assert(sizeof(rx_scratch) == 8192, "receiver scratch grew");
extern rx_scratch scratch;
