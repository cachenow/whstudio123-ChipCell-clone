// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include "cal.h"

// A record is consumed only once and only on a deliberate software restart.
// A failed survey leaves no pending record.
enum boot_path { BOOT_STOP, BOOT_MEASURE, BOOT_TX, BOOT_DRY };
enum { BOOT_MAGIC = 0x43435031, AUTO_HALVES = 12000, PROBE_HALVES = 400 };
typedef struct {
    uint32_t magic, check;
    int khz, pci, rb, ports, hz10, spread10, tx;
} boot_record;

static inline uint32_t boot_check(const boot_record *r)
{
    uint32_t hash = BOOT_MAGIC;
    const int fields[] = {r->khz, r->pci, r->rb, r->ports, r->hz10, r->spread10, r->tx};
    for (unsigned i = 0; i < sizeof(fields) / sizeof(*fields); i++)
        hash = (hash ^ (uint32_t)fields[i]) * 16777619u;
    return hash;
}

static inline enum boot_path boot_take(boot_record *r, bool cold, bool restart, bool lab)
{
    uint32_t magic = r->magic;
    r->magic = 0;
    if (cold)
        return BOOT_MEASURE;
    if (!restart || magic != BOOT_MAGIC || r->check != boot_check(r) || r->tx < -20000 || r->tx > 20000 ||
        r->tx % 200 || (r->khz != 2330000 && r->khz != 2624600) || r->pci < 0 || r->pci > 503 ||
        r->spread10 < 0 || r->spread10 > r->khz / 500)
        return BOOT_STOP;
    return lab ? BOOT_TX : BOOT_DRY;
}

typedef struct {
    int n;
    float hz[3];
    reading last;
} cal_groups;

// Each group is a disjoint set of six CRC-valid frames from the same cell.
static inline bool cal_group(cal_groups *g, const reading *cell, const estimate *v, int khz, boot_record *out)
{
    if (g->n && (cell->pci != g->last.pci || cell->rb != g->last.rb || cell->ports != g->last.ports))
        g->n = 0;
    g->last = *cell;
    if (g->n == 3) {
        g->hz[0] = g->hz[1];
        g->hz[1] = g->hz[2];
        g->n--;
    }
    g->hz[g->n++] = v->hz;
    if (g->n < 3)
        return false;
    float a = g->hz[0], b = g->hz[1], c = g->hz[2];
    float lo = fminf(a, fminf(b, c)), hi = fmaxf(a, fmaxf(b, c));
    if (!isfinite(a + b + c) || (hi - lo) * 1000 > khz * .2f)
        return false;
    float median = a + b + c - lo - hi;
    float ppm = median * 1000 / khz;
    if (fabsf(ppm) > 8)
        return false;
    *out = (boot_record){.khz = khz,
                         .pci = cell->pci,
                         .rb = cell->rb,
                         .ports = cell->ports,
                         .hz10 = lroundf(median * 10),
                         .spread10 = lroundf((hi - lo) * 10),
                         .tx = 200 * (int)roundf(ppm * 12.5f)};
    return true;
}

bool calibrate(void);
enum boot_path cal_resume(boot_record *out);
