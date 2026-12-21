// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "fft128.h"
#include <stdint.h>

// The radio worker owns this union while busy. CPU1 may borrow it
// for SF7 DMA after acquiring idle and before releasing the next job.
// The PBCH renderer runs independently and never touches these bytes.
typedef struct {
    int16_t a[8];
} path;
typedef union {
    uint32_t dma_words[2048];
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
