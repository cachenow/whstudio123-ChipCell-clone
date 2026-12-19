// SPDX-License-Identifier: GPL-3.0-or-later
// TDD, normal CP. One bounded ADC capture contains PBCH, SSS and PSS.
// Workspace belongs to the receive task only, outside the playback loop.
#include "cal.h"
#include "fft128.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>

#define TAU 6.28318530718f
enum { RATE = 1920000, NT = 72, N = (RX_WORDS - NT) * 3 / 25, PSS = 2204 };
typedef struct {
    iq samples[N], time[128], bins[128], pss[62], grid[5][72], h[2][72], late[72];
    iq taps[3][NT];
    int tap_offset;
    float llr[480], soft[120], metrics[2][64];
    uint64_t trace[40];
} workspace;
#ifdef ESP_PLATFORM
#include "rf_profile.h"
// CPU owns A throughout the search. ADC writes B, both banks idle for DSP.
_Static_assert(sizeof(workspace) <= 131072, "calibration workspace");
#define W (*(workspace *)RF_BANK_A)
#else
static workspace W;
#endif

static iq plus(iq a, iq b)
{
    return (iq){a.r + b.r, a.i + b.i};
}
static iq conjq(iq a)
{
    return (iq){a.r, -a.i};
}
static iq prod(iq a, iq b)
{
    return (iq){a.r * b.r - a.i * b.i, a.r * b.i + a.i * b.r};
}
static iq unit(float a)
{
    return (iq){cosf(a), sinf(a)};
}
static float power(iq a)
{
    return a.r * a.r + a.i * a.i;
}
static float angle(iq a)
{
    return atan2f(a.i, a.r);
}
static iq zc(int id, int k)
{
    const int u[] = {25, 29, 34};
    int n = k + (k >= 31);
    return unit(-TAU * ((u[id] * n * (n + 1) / 2) % 63) / 63);
}

// Tables regenerated only when changing RX mode (bank A is reused by PLAY).
typedef struct {
    // Half-subcarrier steps keep a ~7.5 kHz offset close to a template.
    iq ref[3][5][128];
    int8_t sss[3][168][62];
    int8_t branch[64];
} patterns;
#ifdef ESP_PLATFORM
#define T (*(patterns *)(RF_BANK_A + 65536))
_Static_assert(sizeof(workspace) <= 65536 && sizeof(patterns) <= 65536, "A layout");
#else
static patterns T;
#endif

void cal_init(void)
{
    fft128_init();
    W.tap_offset = INT32_MIN;
    for (int j = 0; j < 64; j++)
        T.branch[j] = 4 * __builtin_parity(j & 0x6d) + 2 * __builtin_parity(j & 0x4f) +
                      __builtin_parity(j & 0x57);
    int s[31] = {0, 0, 0, 0, 1}, c[31] = {0, 0, 0, 0, 1}, z[31] = {0, 0, 0, 0, 1};
    for (int i = 0; i < 26; i++) {
        s[i + 5] = s[i] ^ s[i + 2];
        c[i + 5] = c[i] ^ c[i + 3];
        z[i + 5] = z[i] ^ z[i + 1] ^ z[i + 2] ^ z[i + 4];
    }
    for (int id = 0; id < 3; id++) {
        for (int n = 0; n < 168; n++) {
            int q = n / 30;
            q = (n + q * (q + 1) / 2) / 30;
            int m = n + q * (q + 1) / 2, a = m % 31, b = (a + m / 31 + 1) % 31;
            for (int j = 0; j < 31; j++) {
                T.sss[id][n][2 * j] = 1 - 2 * (s[(j + a) % 31] ^ c[(j + id) % 31]);
                T.sss[id][n][2 * j + 1] =
                    1 - 2 * (s[(j + b) % 31] ^ c[(j + id + 3) % 31] ^ z[(j + a % 8) % 31]);
            }
        }
        memset(W.time, 0, sizeof W.time);
        for (int j = 0; j < 62; j++)
            W.time[(j - 31 + (j >= 31)) & 127] = conjq(zc(id, j));
        fft128(W.time, W.bins);
        for (int f = -2; f <= 2; f++)
            for (int j = 0; j < 128; j++)
                T.ref[id][2 + f][j] = prod(W.bins[j], unit(-TAU * f * j / 256));
    }
}

// Mix and resample in one 25:3 polyphase pass. RF input is I-low,Q-high,
// conjugated exactly once as in the existing S31 receiver.
static void extract(const uint32_t *raw, int offset, bool narrow)
{
    if (W.tap_offset != offset) {
        W.tap_offset = offset;
        for (int p = 0; p < 3; p++)
            for (int j = 0; j < NT; j++) {
                float d = j - 36 - p / 3.f;
                float g = (.54f - .46f * cosf(TAU * j / (NT - 1))) *
                          (d == 0 ? .115f : sinf(TAU * .0575f * d) / (.5f * TAU * d));
                iq v = unit(-TAU * offset * d / 16000000);
                W.taps[p][j] = (iq){g * v.r, g * v.i};
            }
    }
    iq step = unit(-TAU * offset / RATE), rot = {1, 0}, dc = {0};
    for (int j = 0; j < RX_WORDS; j++) {
        dc.r += (int)((raw[j] ^ 512) & 1023) - 512;
        dc.i += 512 - (int)(((raw[j] >> 10) ^ 512) & 1023);
    }
    dc.r /= RX_WORDS;
    dc.i /= RX_WORDS;
    // A centered window only needs symbols 7..16 plus timing uncertainty.
    // The exact limits also cover the two samples taken inside the CP.
    int begin = narrow ? 1920 - 96 - PSS + 960 : 0;
    int end = narrow ? 1920 + 96 + 128 : N;
    if (begin)
        rot = unit(-TAU * offset * begin / RATE);
    for (int j = begin; j < end; j++) {
        const uint32_t *p = raw + j * 25 / 3;
        const iq *tap = W.taps[j % 3];
        iq sum = {0};
        for (int k = 0; k < NT; k++) {
            uint32_t v = p[k];
            iq x = {(int)((v ^ 512) & 1023) - 512 - dc.r, 512 - (int)(((v >> 10) ^ 512) & 1023) - dc.i};
            if (offset == 0) {
                sum.r += x.r * tap[k].r;
                sum.i += x.i * tap[k].r;
            } else {
                sum = plus(sum, prod(x, tap[k]));
            }
        }
        W.samples[j] = prod(sum, rot);
        rot = prod(rot, step);
    }
}

static iq dot(int t, const iq *ref, int count)
{
    iq sum = {0};
    for (int k = 0; k < count; k++)
        sum = plus(sum, prod(W.samples[t + k], ref[k]));
    return sum;
}

static int sync_peak(reading *r, int root)
{
    float energy = 0;
    int id = -1, coarse = 0;
    // Only search PSS positions for which the preceding PBCH also fits.
    // A timing hint or a verified reference predicts PSS near 1920.
    // Search only its root in a +/- 50 us window until it expires.
    int first = root < 0 ? 1245 : 1920 - 96;
    int last = root < 0 ? N - 128 : 1920 + 96;
    for (int t = first; t <= last; t++) {
        if (t == first)
            for (int i = 0; i < 128; i++)
                energy += power(W.samples[t + i]);
        else
            energy += power(W.samples[t + 127]) - power(W.samples[t - 1]);
        if (energy < 1)
            continue;
        for (int a = root < 0 ? 0 : root; a < 3; a += root < 0 ? 1 : 3)
            for (int f = 0; f < 5; f++) {
                float metric = power(dot(t, T.ref[a][f], 128)) / (128 * 62 * energy);
                if (metric > r->pss) {
                    r->pss = metric;
                    r->peak = t;
                    id = a;
                    coarse = f;
                }
            }
    }
    if (id < 0 || r->pss < .105f)
        return -1;
    const iq *p = T.ref[id][coarse];
    iq a = dot(r->peak, p, 64), b = dot(r->peak + 64, p + 64, 64);
    r->hz = (coarse - 2) * 7500 + angle(prod(b, conjq(a))) * 30000 / TAU;
    // CP phase is modulo 15 kHz. Resolve its ambiguity with the PSS estimate.
    iq cp = {0};
    for (int j = 7; j <= 16; j++) {
        int t = r->peak - PSS + 137 * j + 1 + j / 7;
        for (int i = 1; i < 9; i++)
            cp = plus(cp, prod(W.samples[t + i + 128], conjq(W.samples[t + i])));
    }
    float rem = angle(cp) * 15000 / TAU;
    r->hz = rem + 15000 * roundf((r->hz - rem) / 15000);
    return id;
}

static void symbol(int start, int l, float hz, iq *dest)
{
    // FFT window two samples inside CP. Absolute phase is shared by all symbols.
    int t = start + l * 137 + 10 + l / 7 - 2;
    iq rot = unit(-TAU * hz * t / RATE), step = unit(-TAU * hz / RATE);
    for (int i = 0; i < 128; i++) {
        W.time[i] = prod(W.samples[t + i], rot);
        rot = prod(rot, step);
    }
    fft128(W.time, W.bins);
    for (int i = 0; i < 72; i++)
        dest[i] = W.bins[(i - 36 + (i >= 36)) & 127];
}

static bool secondary(int id, reading *r, int pci)
{
    int start = r->peak - PSS;
    symbol(start, 16, r->hz, W.grid[0]);
    symbol(start, 13, r->hz, W.grid[1]);
    float a = 0, b = 0;
    for (int j = 0; j < 62; j++) {
        iq h = prod(W.grid[0][j + 5], conjq(zc(id, j)));
        iq s = W.grid[1][j + 5];
        a += power(h);
        b += power(s);
        W.pss[j] = prod(s, conjq(h));
    }
    if (a * b <= 0)
        return false;
    // Only subframe zero contains PBCH. SSS from sf5 has reversed sequences.
    // After CRC lock the cell is known. Test just its sequence, keeping
    // the PBCH CRC and frame-number checks even for weaker SSS peaks.
    int first = pci < 0 ? 0 : pci / 3;
    int end = pci < 0 ? 168 : first + 1;
    for (int n = first; n < end; n++) {
        iq sum = {0};
        for (int j = 0; j < 62; j++) {
            int sign = T.sss[id][n][j];
            sum.r += sign * W.pss[j].r;
            sum.i += sign * W.pss[j].i;
        }
        float score = power(sum) / (a * b);
        if (score > r->sss) {
            r->sss = score;
            r->pci = 3 * n + id;
        }
    }
    if (r->sss < (pci < 0 && r->pss < CAL_PSS_HINT ? .12f : .075f))
        return false;
    iq phase = {0};
    for (int j = 0; j < 62; j++) {
        int sign = T.sss[id][r->pci / 3][j];
        phase.r += sign * W.pss[j].r;
        phase.i += sign * W.pss[j].i;
    }
    r->hz -= angle(phase) * RATE / (412 * TAU);
    return true;
}

typedef struct {
    uint32_t x, y;
} gold;
static unsigned chip(gold *g)
{
    unsigned x = g->x, y = g->y;
    g->x = (x >> 1) | (((x ^ (x >> 3)) & 1) << 30);
    g->y = (y >> 1) | (((y ^ (y >> 1) ^ (y >> 2) ^ (y >> 3)) & 1) << 30);
    return (x ^ y) & 1;
}
static gold sequence(unsigned seed, int skip)
{
    gold g = {1, seed};
    for (int i = 0; i < 1600 + skip; i++)
        chip(&g);
    return g;
}

// Estimate port 0/1 from their interleaved CRS in slot 1, symbols 0 and 4.
// De-rotate the CP window offset before interpolation, then restore it.
static void pilots(const iq *grid, int pci, int l, int port, iq *h)
{
    int v = (pci + (port ^ (l == 4)) * 3) % 6;
    gold g = sequence(1024 * (15 + l) * (2 * pci + 1) + 2 * pci + 1, 208);
    for (int i = v; i < 72; i += 6) {
        float re = chip(&g) ? -1 : 1, im = chip(&g) ? 1 : -1;
        h[i] = prod(prod(grid[i], (iq){re, im}), unit(TAU * 2 * (i - 36 + (i >= 36)) / 128));
    }
    iq prev = h[v];
    for (int i = v; i < 72; i += 6) {
        iq center = h[i], next = i + 6 < 72 ? h[i + 6] : center;
        h[i] = (iq){.25f * (prev.r + next.r + 2 * center.r), .25f * (prev.i + next.i + 2 * center.i)};
        prev = center;
    }
    for (int i = 0; i < 72; i++) {
        int j = i < v ? v : v + 6 * ((i - v) / 6);
        int k = j + 6 < 72 ? j + 6 : j;
        float f = i < j ? 0 : (i - j) / 6.f;
        h[i] = (iq){h[j].r + f * (h[k].r - h[j].r), h[j].i + f * (h[k].i - h[j].i)};
    }
    for (int i = 0; i < 72; i++)
        h[i] = prod(h[i], unit(-TAU * 2 * (i - 36 + (i >= 36)) / 128));
}

static void refine(reading *r)
{
    int start = r->peak - PSS;
    symbol(start, 7, r->hz, W.grid[0]);
    symbol(start, 11, r->hz, W.grid[1]);
    pilots(W.grid[0], r->pci, 0, 0, W.h[0]);
    pilots(W.grid[1], r->pci, 4, 0, W.h[1]);
    iq sum = {0};
    float a = 0, b = 0;
    for (int j = 0; j < 72; j++) {
        sum = plus(sum, prod(W.h[1][j], conjq(W.h[0][j])));
        a += power(W.h[0][j]);
        b += power(W.h[1][j]);
    }
    r->crs = power(sum) / (a * b + 1e-15f);
    float delta = angle(sum) * (RATE / (548 * TAU));
    if (r->crs > .5f && fabsf(delta) < 400)
        r->hz += .5f * delta;
}

// Tail-biting K=7 Viterbi. Warm the metrics for two trellis turns, trace the
// final turn and require closure. Each butterfly uses complementary signs.
static bool viterbi(int ports, int frame, reading *r)
{
    static const int rb[] = {6, 15, 25, 50, 75, 100};
    memset(W.metrics, 0, sizeof W.metrics);
    for (int t = 0; t < 120; t++) {
        float *a = W.metrics[t & 1], *b = W.metrics[1 - (t & 1)];
        float *in = W.soft + 3 * (t % 40);
        uint64_t mask = 0;
        float p = in[0] + in[1], q = in[0] - in[1];
        float branch[8] = {p + in[2], p - in[2], q + in[2], q - in[2],
                           -q + in[2], -q - in[2], -p + in[2], -p - in[2]};
        for (unsigned j = 0; j < 64; j++) {
            float m = branch[T.branch[j]];
            float l = a[j >> 1] + m, h = a[(j >> 1) + 32] - m;
            b[j] = l > h ? l : h;
            if (h > l)
                mask |= UINT64_C(1) << j;
        }
        W.trace[t % 40] = mask;
    }
    int state = 0;
    for (int j = 1; j < 64; j++)
        if (W.metrics[0][j] > W.metrics[0][state])
            state = j;
    int last = state;
    unsigned char bits[40];
    for (int j = 39; j >= 0; j--) {
        bits[j] = state & 1;
        state = (state >> 1) | (((W.trace[j] >> state) & 1) << 5);
    }
    if (state != last)
        return false;
    uint16_t crc = 0;
    for (int j = 0; j < 40; j++) {
        unsigned bit = bits[j] ^ (j >= 24 && ports == 2);
        int top = (crc >> 15) ^ bit;
        crc = (crc << 1) ^ (top ? 0x1021 : 0);
    }
    int bw = 4 * bits[0] + 2 * bits[1] + bits[2];
    if (crc || bw >= 6)
        return false;
    int sfn = 0;
    for (int i = 6; i < 14; i++)
        sfn = 2 * sfn + bits[i];
    r->rb = rb[bw];
    r->sfn = 4 * sfn + frame;
    r->ports = ports;
    return true;
}

static bool decode_mib(reading *r, int ports, int predicted)
{
    int n = 0;
    for (int l = 0; l < 4; l++) {
        int a = 0;
        bool odd = false;
        for (int j = 0; j < 72; j++) {
            if (l < 2 && j % 3 == r->pci % 3)
                continue;
            if (!odd) {
                a = j;
                odd = true;
                continue;
            }
            odd = false;
            iq x = W.grid[l][a], y = W.grid[l][j];
            iq u = prod(x, conjq(W.h[0][a])), v = prod(y, conjq(W.h[0][j]));
            if (ports == 2) {
                u = plus(u, prod(conjq(y), W.h[1][j]));
                iq d = prod(conjq(x), W.h[1][a]);
                v.r -= d.r;
                v.i -= d.i;
            }
            W.llr[n++] = u.r;
            W.llr[n++] = u.i;
            W.llr[n++] = v.r;
            W.llr[n++] = v.i;
        }
    }
    static const int perm[32] = {1, 17, 9, 25, 5, 21, 13, 29, 3, 19, 11, 27, 7, 23, 15, 31,
                                 0, 16, 8, 24, 4, 20, 12, 28, 2, 18, 10, 26, 6, 22, 14, 30};
    int first = predicted < 0 ? 0 : predicted & 3;
    int end = predicted < 0 ? 4 : first + 1;
    gold g = sequence(r->pci, 480 * first);
    for (int frame = first; frame < end; frame++) {
        memset(W.soft, 0, sizeof W.soft);
        int k = 0;
        for (int rep = 0; rep < 4; rep++)
            for (int stream = 0; stream < 3; stream++)
                for (int col = 0; col < 32; col++)
                    for (int row = 0; row < 2; row++) {
                        int pos = 32 * row + perm[col] - 24;
                        if (pos < 0)
                            continue;
                        W.soft[3 * pos + stream] += chip(&g) ? -W.llr[k] : W.llr[k];
                        k++;
                    }
        if (viterbi(ports, frame, r))
            return true;
    }
    return false;
}

bool cal_search(const uint32_t *raw, int offset_hz, reading *r)
{
    return cal_track(raw, offset_hz, -1, r);
}

bool cal_track(const uint32_t *raw, int offset_hz, int pci, reading *r)
{
    return cal_probe(raw, offset_hz, pci, pci < 0 ? -1 : pci % 3, r);
}

bool cal_probe(const uint32_t *raw, int offset_hz, int pci, int root, reading *r)
{
    return cal_decode(raw, offset_hz, pci, root, NULL, 0, r);
}

bool cal_decode(const uint32_t *raw, int offset_hz, int pci, int root, const observation *last,
                uint64_t ticks, reading *r)
{
    *r = (reading){.pci = -1, .sfn = -1};
    if (pci > 503 || pci < -1 || root < -1 || root > 2 || (pci >= 0 && root != pci % 3) ||
        (last && (last->hit.ports < 1 || last->hit.ports > 2 || last->hit.pci != pci || pci < 0)))
        return false;
    extract(raw, offset_hz, root >= 0);
    int id = sync_peak(r, root);
    r->pss_found = id >= 0;
    if (id < 0)
        return false;
    int predicted = -1;
    if (last) {
        predicted = cal_predict(last, ticks, r->peak);
        if (predicted < 0)
            return false;
        // Resolve phase ambiguity against the previous CRC-verified frame.
        // SSS/PSS phase below still measures a new residual on every capture.
        r->hz = last->hit.hz;
    }
    if (!secondary(id, r, pci))
        return false;
    r->pbch_attempted = true;
    refine(r);
    // Weak cells may have noisy CP phase and a 4.66 kHz SSS/PSS
    // ambiguity. Resolve it with the channel-coded broadcast, never by
    // reporting an unverified correlation peak.
    float base = r->hz;
    const float offsets[] = {0, -320, 320, -RATE / 412.f, RATE / 412.f};
    for (int pass = 0; pass < (last ? 3 : 5); pass++) {
        r->hz = base + offsets[pass];
        if (fabsf(r->hz) > 20000)
            continue;
        // Slot 1 CRS symbols 0 and 4 bracket the broadcast. Combine both
        // estimates after derotation. A common scale does not affect Viterbi.
        for (int l = 0; l < 5; l++)
            symbol(r->peak - PSS, 7 + l, r->hz, W.grid[l]);
        for (int p = 0; p < (last ? last->hit.ports : 2); p++) {
            pilots(W.grid[0], r->pci, 0, p, W.h[p]);
            pilots(W.grid[4], r->pci, 4, p, W.late);
            for (int k = 0; k < 72; k++)
                W.h[p][k] = plus(W.h[p][k], W.late[k]);
        }
        bool ok = last ? decode_mib(r, last->hit.ports, predicted)
                       : decode_mib(r, 1, -1) || decode_mib(r, 2, -1);
        if (ok && (!last || (r->sfn == predicted && r->rb == last->hit.rb))) {
            // +/-320 Hz probes aid decoding but do not measure CFO.
            // Only the last two hypotheses resolve a full phase turn.
            if (pass < 3)
                r->hz = base;
            return true;
        }
    }
    r->hz = base;
    return false;
}

// The ADC trigger is timestamped before the capture. Correct the elapsed
// time for the different PSS positions before rounding to 10 ms frames.
int cal_predict(const observation *last, uint64_t ticks, int peak)
{
    if (ticks <= last->ticks || ticks - last->ticks > UINT64_C(3200000000))
        return -1;
    double us = (ticks - last->ticks) / 320.0 + (peak - last->hit.peak) / 1.92;
    int frames = (int)round(us / 10000);
    if (frames < 1 || fabs(us - frames * 10000.) > 15 + .3 * frames)
        return -1;
    return (last->hit.sfn + frames) & 1023;
}

bool cal_add(cal_window *w, const observation *obs)
{
    const reading *r = &obs->hit;
    if (!isfinite(r->hz) || fabsf(r->hz) > 20000 || r->sfn < 0 || r->sfn >= 1024 ||
        r->pci < 0 || r->pci > 503 || (r->ports != 1 && r->ports != 2))
        return false;
    if (w->count) {
        const observation *first = w->samples;
        if (r->pci != first->hit.pci || r->ports != first->hit.ports || r->rb != first->hit.rb ||
            r->sfn != cal_predict(first, obs->ticks, r->peak) ||
            r->sfn != cal_predict(first + w->count - 1, obs->ticks, r->peak))
            return false;
    }
    if (w->count == CAL_WINDOW) {
        memmove(w->samples, w->samples + 1, (CAL_WINDOW - 1) * sizeof(*obs));
        w->count--;
    }
    w->samples[w->count++] = *obs;
    return true;
}

// Tiny bounded insertion sort. No heap allocation or library sort callbacks.
static float median(float *v, int n)
{
    for (int i = 1; i < n; i++) {
        float value = v[i];
        int j = i;
        while (j && v[j - 1] > value) {
            v[j] = v[j - 1];
            j--;
        }
        v[j] = value;
    }
    return .5f * (v[(n - 1) / 2] + v[n / 2]);
}

bool cal_estimate(const cal_window *w, int khz, estimate *out)
{
    *out = (estimate){0};
    int n = w->count;
    if (n < CAL_MIN || n > CAL_WINDOW || khz <= 0)
        return false;
    float v[CAL_WINDOW], edge[CAL_REQUIRED];
    float limit = fminf(500, khz * .0002f);
    // Check the raw endpoints before filtering so a moving carrier cannot
    // masquerade as a tight cluster by discarding the most recent frames.
    for (int i = 0; i < CAL_REQUIRED; i++)
        edge[i] = w->samples[i].hit.hz;
    float first = median(edge, CAL_REQUIRED);
    for (int i = 0; i < CAL_REQUIRED; i++)
        edge[i] = w->samples[n - CAL_REQUIRED + i].hit.hz;
    out->drift = median(edge, CAL_REQUIRED) - first;
    for (int i = 0; i < n; i++)
        v[i] = w->samples[i].hit.hz;
    float center = median(v, n);
    for (int i = 0; i < n; i++)
        v[i] = fabsf(v[i] - center);
    out->mad = median(v, n);
    float radius = fminf(limit * .5f, fmaxf(100, 3.5f * out->mad));
    for (int i = 0; i < n; i++) {
        float hz = w->samples[i].hit.hz;
        if (fabsf(hz - center) <= radius)
            v[out->used++] = hz;
    }
    int m = out->used;
    if (m < CAL_MIN || 3 * m < 2 * n || fabsf(out->drift) > limit * .75f)
        return false;
    out->hz = median(v, m);
    out->span = v[m - 1] - v[0];
    return out->span <= limit && fabsf(out->hz) <= khz * .008f;
}
