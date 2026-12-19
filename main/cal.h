// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdbool.h>
#include <stdint.h>
enum { RX_WORDS = 23000, CAL_REQUIRED = 6, CAL_MIN = 3 * CAL_REQUIRED, CAL_WINDOW = 30 };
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
    float hz, span, mad, drift;
    int used;
} estimate;
typedef struct {
    observation samples[CAL_WINDOW];
    int count;
} cal_window;
void cal_init(void);
// Both -1 for discovery, root only for a timing hint, PCI + root for tracking.
// A hint never supplies the cell identity or a frequency measurement.
#define CAL_PSS_HINT .16f
bool cal_probe(const uint32_t *raw, int offset_hz, int pci, int root, reading *r);
bool cal_track(const uint32_t *raw, int offset_hz, int pci, reading *r);
bool cal_search(const uint32_t *raw, int offset_hz, reading *out);
// Observation times use the 320 MHz S31 cycle clock, extended across wrap.
int cal_predict(const observation *last, uint64_t ticks, int peak);
bool cal_decode(const uint32_t *raw, int offset_hz, int pci, int root, const observation *last,
                uint64_t ticks, reading *r);
bool cal_add(cal_window *w, const observation *obs);
bool cal_estimate(const cal_window *w, int khz, estimate *out);
