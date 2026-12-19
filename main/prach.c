// SPDX-License-Identifier: GPL-3.0-or-later
// LTE TDD format 0, root index 0, unrestricted set, ZCZ 1, PRB offset 9.
// One dominant preamble. All state belongs to the CPU0 renderer after init.
#include "prach.h"
#include "fft128.h"
#include <math.h>

enum { ZC = 839, NCS = 13, LOW_BIN = (9 * 12 - 25 * 6) * 12 + 7 + 6 };
#define TAU 6.28318530718f
#include "rx_scratch.h"
rx_scratch scratch __attribute__((aligned(64)));
#define x scratch.prach
static iq quarter[257];
static int16_t root[ZC][2];

void prach_init(void)
{
    for (int i = 0; i <= 256; i++) {
        float phase = -TAU * i / RA_N;
        quarter[i] = (iq){cosf(phase), sinf(phase)};
    }
    // DFT of Zadoff-Chu u=129 up to constant phase. Its modular
    // inverse is -13 mod 839. Reduce before converting to float.
    for (int k = 0; k < ZC; k++) {
        float angle = TAU * (((k - 13 * k * k) / 2) % ZC) / ZC;
        root[k][0] = lroundf(32767 * cosf(angle));
        root[k][1] = lroundf(32767 * sinf(angle));
    }
}

static inline iq twiddle(int k)
{
    if (k <= 256)
        return quarter[k];
    if (k <= 512)
        return (iq){-quarter[512 - k].r, quarter[512 - k].i};
    return (iq){-quarter[k - 512].r, -quarter[k - 512].i};
}

static inline int reverse10(unsigned n)
{
    n = ((n & 0x555) << 1) | ((n >> 1) & 0x555);
    n = ((n & 0x333) << 2) | ((n >> 2) & 0x333);
    n = ((n & 0xf0f) << 4) | ((n >> 4) & 0xf0f);
    return ((n & 255) << 2) | (n >> 14);
}

static inline iq add(iq a, iq b) { return (iq){a.r + b.r, a.i + b.i}; }
static inline iq sub(iq a, iq b) { return (iq){a.r - b.r, a.i - b.i}; }
static inline iq mul(iq a, iq b) { return (iq){a.r * b.r - a.i * b.i, a.r * b.i + a.i * b.r}; }

static void transform(void)
{
    for (int s = 1; s < RA_N; s *= 4) {
        int step = 256 / s;
        for (int j = 0; j < s; j++) {
            iq b = twiddle(step * j), c = twiddle(2 * step * j), d = twiddle(3 * step * j);
            for (int i = j; i < RA_N; i += 4 * s) {
                iq a0 = x[i], a1 = mul(x[i + s], c), a2 = mul(x[i + 2 * s], b), a3 = mul(x[i + 3 * s], d);
                iq u = add(a0, a1), v = sub(a0, a1), p = add(a2, a3), q = sub(a2, a3);
                iq rot = {q.i, -q.r};
                x[i] = add(u, p);
                x[i + s] = add(v, rot);
                x[i + 2 * s] = sub(u, p);
                x[i + 3 * s] = sub(v, rot);
            }
        }
    }
}

static inline iq unpack(uint32_t word, unsigned *clipped)
{
    int i = (int)((word ^ 512u) & 1023u) - 512;
    int q = (int)(((word >> 10) ^ 512u) & 1023u) - 512;
    *clipped += i == -512 || i == 511 || q == -512 || q == 511;
    return (iq){i, -q};
}

static inline iq match(int i)
{
    int k = (i - LOW_BIN) & 1023;
    if (k >= ZC)
        return (iq){0, 0};
    return mul((iq){x[i].r, -x[i].i}, (iq){root[k][0], root[k][1]});
}

prach_result prach_detect(const prach_window *in, int correction_hz, int trigger_lag16)
{
    prach_result result = {.id = -1};
    iq dc = {0};
    for (int j = 0; j < RA_N; j++) {
        iq v = add(unpack(in->pair[j][0], &result.clipped), unpack(in->pair[j][1], &result.clipped));
        x[reverse10(j)] = v;
        dc = add(dc, v);
    }
    dc.r /= RA_N;
    dc.i /= RA_N;
    float step = -TAU * correction_hz / 1280000;
    iq delta = {cosf(step), sinf(step)}, rot = {1, 0};
    for (int j = 0; j < RA_N; j++) {
        int k = reverse10(j);
        x[k] = mul(sub(x[k], dc), rot);
        rot = mul(rot, delta);
    }
    transform();
    // Conjugated inverse transform. Fuse matching with in-place bit reversal.
    for (int i = 0; i < RA_N; i++) {
        int j = reverse10(i);
        if (j < i)
            continue;
        iq a = match(i);
        x[i] = match(j);
        x[j] = a;
    }
    transform();
    float total = 0, peak = 0;
    int pos = 0;
    for (int i = 0; i < RA_N; i++) {
        float power = x[i].r * x[i].r + x[i].i * x[i].i;
        total += power;
        if (power > peak) {
            peak = power;
            pos = i;
        }
    }
    if (total <= 0)
        return result;
    result.ratio = RA_N * peak / total;
    if (result.ratio < 24)
        return result;
    // TS 36.211 8.1 and 5.7. At 16 Msps the TDD advance is 325
    // samples and the CP is 1650. The ADC starts within this CP, so
    // compensate its circular shift and the 1.5-sample pair centre.
    float expected = (3000 - RA_START_US) * 16 - 325 + 1650 - RA_SETTLE - 1.5f - trigger_lag16;
    for (int m = 0; m < 64; m++) {
        float err = pos * 12.5f + m * (NCS * (float)RA_USEFUL / ZC) - expected;
        if (err > RA_USEFUL / 2)
            err -= RA_USEFUL;
        if (err >= -32 && err <= 144) {
            result.id = m;
            result.delay16 = lroundf(err);
            break;
        }
    }
    return result;
}
