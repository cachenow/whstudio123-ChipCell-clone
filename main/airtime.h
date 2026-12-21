// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdbool.h>
#include <stdint.h>

// The worker sees a PBCH job every two halves. Other jobs can be one
// half behind a pre-rendered PBCH. Reconstruct the nearest epoch instead
// of letting a large half-frame number set one of the six job flags.
enum { HALF_MASK = (1u << 26) - 1 };
static inline uint32_t job_word(uint32_t kind, uint32_t half)
{
    return kind | (half & HALF_MASK);
}
static inline uint32_t job_half(uint32_t last, uint32_t word)
{
    uint32_t mid = (HALF_MASK + 1u) / 2;
    return last + (((word - last + mid) & HALF_MASK) - mid);
}

// Exclusive deadline. A renewal includes the entire half in which the UE
// answered. End on a full frame so PBCH staging never loses the next SF0.
// Only CPU1 writes the deadline. All intervals are < 2^31 half frames.
static inline uint32_t air_deadline(uint32_t h, uint32_t window)
{
    return (h + window + 2u) & ~1u;
}
static inline bool before_end(uint32_t h, uint32_t end)
{
    return (int32_t)(end - h) > 0;
}
