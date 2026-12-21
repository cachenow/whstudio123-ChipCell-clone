// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
#include <stdbool.h>

enum {
    PAGE = 128,
    HALF = 625,
    LEAD = 153,
    TAIL = 108,
    PHICH_START = 16000,
    PHICH_SAMPLES = 1152,
    HALF_COUNT = 16,
    // Never consume memory in the ROM stack or above the RF reservation.
    A_WORDS = 32768,
    B_WORDS = (0x2f07af00 - 0x2f060000) / 4
};
typedef struct {
    uint32_t *a, *b;
    unsigned cached;
    bool can_overlap, lead_pending;
    bool dirty_tail, dirty_phich, dirty_grant;
} playback;
int tx_hz(void);
bool set_tx_hz(int hz);
bool preload(playback *p, uint32_t *a, uint32_t *b);
bool playback_cached(const playback *p);
void render_pbch(unsigned sfn);
void overlay(playback *p);
void begin_si(playback *p);
void finish_si(playback *p);
void stage_base(playback *p, unsigned half);
void stage_lead(playback *p, unsigned half);
void restore_tail(playback *p, unsigned half);
void stage_tail(playback *p, unsigned half);
static inline void stage(playback *p, unsigned half)
{
    stage_lead(p, half);
    stage_tail(p, half);
}
bool verify(const playback *p, unsigned half);
bool replay(bool radiate, unsigned halves);

// Check the initial uncorrected RF RAM before enabling playback. Include the changing PBCH overlay in the
// comparison.
static inline uint32_t bank_digest(const playback *p)
{
    uint32_t value = 2166136261u;
    for (unsigned j = 0; j < LEAD * PAGE; j++)
        value = (value ^ p->a[j]) * 16777619u;
    for (unsigned j = 0; j < TAIL * PAGE; j++)
        value = (value ^ p->b[j]) * 16777619u;
    return value;
}
