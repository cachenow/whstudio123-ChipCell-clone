// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "startup.h"
#include "rf_channel.h"

// No trusted wall clock on this board. Limit consecutive cached starts.
// This is a holdover estimate, never a new observation or an age in seconds.
enum { HOLD_VERSION = 1, HOLD_LIMIT = 3 };
typedef struct {
    uint32_t version, center, used;
    boot_record ref;
} holdover;

// Short windows can veto a saved correction, never create one. Express
// both reference channels at the TX carrier before comparing their bounds.
typedef struct {
    unsigned n;
    float lo, hi;
} hold_hint;
static inline void hold_observe(hold_hint *s, int khz, float hz)
{
    float tx = hz * (RF_CENTER_HZ / 1000u) / khz;
    if (!s->n || tx < s->lo)
        s->lo = tx;
    if (!s->n || tx > s->hi)
        s->hi = tx;
    s->n++;
}
static inline bool hold_agrees(const hold_hint *s, int tx)
{
    // Same 0.2 ppm span bound as fresh calibration, plus half a
    // 200 Hz correction step when comparing against the stored value.
    float span = RF_CENTER_HZ * .2e-6f;
    return !s->n || (s->hi - s->lo <= span && s->lo >= tx - span - 100 &&
                     s->hi <= tx + span + 100);
}

static inline bool hold_valid(const holdover *h)
{
    boot_record r = h->ref;
    if (h->version != HOLD_VERSION || h->center != RF_CENTER_HZ || h->used >= HOLD_LIMIT ||
        boot_take(&r, false, true, true) != BOOT_TX || (r.ports != 1 && r.ports != 2) ||
        (r.rb != 6 && r.rb != 15 && r.rb != 25 && r.rb != 50 && r.rb != 75 && r.rb != 100))
        return false;
    // Source and target agree to within half a 200 Hz step, allowing
    // for the saved source measurement being rounded to tenths of Hz.
    double hz = r.hz10 * 0.1;
    return fabs(hz) <= r.khz * .008 + .05 &&
           fabs(hz * (RF_CENTER_HZ / 1000u) / r.khz - r.tx) <= 100.1;
}
