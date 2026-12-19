// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdbool.h>
#include <stdint.h>
enum { RX_WORDS = 23000, CAL_REQUIRED = 6 };
typedef struct {
    int pci, rb, ports, sfn, peak;
    float hz, pss, sss, crs;
    bool pss_found, pbch_attempted;
} reading;
typedef struct {
    uint64_t ticks;
    reading hit;
} observation;
typedef struct {
    float hz, ppm, span, sfo_ppm;
    int tx;
    bool sfo_valid;
} estimate;
void cal_init(void);
// Both -1 for discovery, root only for a timing hint, PCI + root for tracking.
// A hint never supplies the cell identity or a frequency measurement.
#define CAL_PSS_HINT .16f
bool cal_probe(const uint32_t *raw, int offset_hz, int pci, int root, reading *r);
bool cal_track(const uint32_t *raw, int offset_hz, int pci, reading *r);
bool cal_search(const uint32_t *raw, int offset_hz, reading *out);
bool cal_estimate(const observation *samples, int carrier_khz, int cpu_mhz, estimate *out);
