// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "rar.h"
#include "replay.h"

// Leave 8 us to hand PLAY from B to A without changing RF direction.
// The 128 missing samples are at the end of the last PDSCH symbol.
enum { RAR_POINTS = 15872, RAR_TA_MAX = 17 };
void rar_tx_init(void);
bool rar_render(const uint8_t pdu[RAR_BYTES]);
// CPU1 may abandon the mix at a 128-sample boundary to recover SF9.
bool rar_stage(playback *p, uint32_t deadline);
void rar_rotate(int16_t *out, int i, int q, uint32_t phase);
bool rar_mix(uint32_t *dst, const int8_t *base, const int16_t (*symbols)[2], uint32_t deadline);
static inline bool rar_opportunity(unsigned half)
{
    // Never compete with the full SIB2 lead prepared in half 15.
    return half % 4 == 3 && half % HALF_COUNT != 15;
}
