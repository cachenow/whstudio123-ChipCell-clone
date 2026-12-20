// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "replay.h"

// PUCCH format 1 on resource 0 hops between the two band edges.
// Correlate each slot separately, since their channel phases can differ.
enum { SR_SYMBOLS = 13, SR_SAMPLES = 64, SR_THRESHOLD = 100 };
typedef struct {
    uint32_t raw[SR_SYMBOLS][SR_SAMPLES];
} sr_window;
void sr_collect(sr_window *out, const volatile uint32_t *raw, int lag16);
unsigned sr_score(const sr_window *in, int hz);
bool grant_stage(playback *p, bool ndi, unsigned deadline);
bool data_grant_stage(playback *p, bool ndi, unsigned deadline);
