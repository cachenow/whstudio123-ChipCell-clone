// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "startup.h"
#include "rf_channel.h"

// Preserve the v1 layout. The old cached-start counter is reserved,
// including records that reached the previous three-start limit.
enum { HOLD_VERSION = 1 };
typedef struct {
    uint32_t version, center, reserved;
    boot_record ref;
} holdover;

static inline bool hold_valid(const holdover *h)
{
    boot_record r = h->ref;
    if (h->version != HOLD_VERSION || h->center != RF_CENTER_HZ ||
        boot_take(&r, false, true, true) != BOOT_TX || (r.ports != 1 && r.ports != 2) ||
        (r.rb != 6 && r.rb != 15 && r.rb != 25 && r.rb != 50 && r.rb != 75 && r.rb != 100))
        return false;
    // Source and target agree to within half a 200 Hz step, allowing
    // for the saved source measurement being rounded to tenths of Hz.
    double hz = r.hz10 * 0.1;
    return fabs(hz) <= r.khz * .008 + .05 &&
           fabs(hz * (RF_CENTER_HZ / 1000u) / r.khz - r.tx) <= 100.1;
}
