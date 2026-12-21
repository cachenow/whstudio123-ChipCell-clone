// SPDX-License-Identifier: GPL-3.0-or-later
// S31 uplink for the fixed lab grant. No dynamic allocation or UE search.
#include "msg3.h"
#include "rar.h"
#include "rx_scratch.h"
#include "msg3_sf7.h"
#include "rv_sf7.h"
#include "data_sf7.h"
#include <math.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#define HOT IRAM_ATTR
#else
#define HOT
#endif
#define TAU 6.28318530718f
_Static_assert(RAR_LAB_CRNTI == 0x1234 && RAR_SF == 9 && sizeof soft_map / sizeof *soft_map == 864,
               "Msg3 profile");

// Max-log-MAP. The 8-state RSC trellis consists of four butterflies.
// Each forward state pair uses the same branch metric with opposite signs.
// Bound extrinsic information and normalise every 8 sections for int16 storage.
static inline int hi(int x, int y) { return x > y ? x : y; }
static inline int clip(int x) { return x < -96 ? -96 : (x > 96 ? 96 : x); }
static inline void normalise(path *v)
{
    int base = v->a[0];
    for (int i = 0; i < 8; i++)
        v->a[i] -= base;
}

static void HOT constituent(int k, const uint8_t *perm, uint8_t *bits)
{
    path *alpha = scratch.t.alpha;
    const int16_t *sys = scratch.t.sys, *par = scratch.t.par;
    path term = {{0, -12000, -12000, -12000, -12000, -12000, -12000, -12000}};
    alpha[0] = term;
    for (int i = 0; i < k + 3; i++) {
        int x = sys[i], y = par[i];
        const int16_t *a = alpha[i].a;
        int16_t *b = alpha[i + 1].a;
#define FWD(s, t, u, z, o)                                                                                   \
    b[t] = hi(a[s] + z, a[s + 4] + (o));                                                                     \
    b[u] = hi(a[s] + (o), a[s + 4] + z)
        FWD(0, 0, 1, 0, x + y);
        FWD(1, 2, 3, y, x);
        FWD(2, 5, 4, y, x);
        FWD(3, 7, 6, 0, x + y);
#undef FWD
        if ((i & 7) == 7)
            normalise(&alpha[i + 1]);
    }
    path next = term;
    for (int i = k + 2; i >= 0; i--) {
        int x = sys[i], y = par[i], m0 = -50000, m1 = -50000;
        const int16_t *a = alpha[i].a, *b = next.a;
        path prev;
#define BWD(s, t, u, z, o)                                                                                   \
    do {                                                                                                     \
        int h = b[t] + (o), l = b[u] + (o);                                                                  \
        prev.a[s] = hi(b[t] + z, l);                                                                         \
        prev.a[s + 4] = hi(h, b[u] + z);                                                                     \
        m0 = hi(m0, hi(a[s] + b[t], a[s + 4] + b[u]) + z);                                                   \
        m1 = hi(m1, hi(a[s] + l, a[s + 4] + h));                                                             \
    } while (0)
        BWD(0, 0, 1, 0, x + y);
        BWD(1, 2, 3, y, x);
        BWD(2, 5, 4, y, x);
        BWD(3, 7, 6, 0, x + y);
#undef BWD
        if ((i & 7) == 0)
            normalise(&prev);
        next = prev;
        if (i < k) {
            int j = perm ? perm[i] : i;
            scratch.t.ext[j] = clip(m1 - m0 - x);
            if (bits)
                bits[j] = m1 > m0;
        }
    }
}

// CRC24A on packed bytes. The single decoder owns the table. Build it
// in the dry run, with lazy setup for standalone host decodes.
static uint32_t crc24a[256];
static void prepare_crc(void)
{
    for (unsigned i = 0; i < 256; i++) {
        uint32_t x = i << 16;
        for (unsigned b = 0; b < 8; b++)
            x = (x << 1) ^ ((x & 0x800000u) ? 0x864cfbu : 0);
        crc24a[i] = x & 0xffffffu;
    }
}

// Hard decisions are exactly 0 or 1. Each product gathers four
// decisions into its top nibble of interest, most significant bit first.
static inline uint8_t pack_decisions(const uint8_t *p)
{
    uint32_t a, b;
    memcpy(&a, p, 4);
    memcpy(&b, p + 4, 4);
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    a = __builtin_bswap32(a);
    b = __builtin_bswap32(b);
#endif
    return (uint8_t)(((a * 0x08040201u) >> 20) | ((b * 0x08040201u) >> 24));
}

static int HOT valid_crc(uint8_t *bits, int k)
{
    if (!crc24a[1])
        prepare_crc();
    uint32_t crc = 0;
    // Pack in place behind the read cursor. A failed iteration overwrites
    // all k hard decisions before checking the next one.
    for (int i = 0; i < k / 8; i++) {
        uint8_t v = pack_decisions(bits + 8 * i);
        bits[i] = v;
        crc = (crc << 8) ^ crc24a[((crc >> 16) ^ v) & 255];
    }
    return !(crc & 0xffffffu);
}

static bool rehearsing;
void pusch_rehearsal(bool enable) { rehearsing = enable; }

static bool HOT decode(const int8_t *llr, uint8_t *bits, unsigned *iterations, int k)
{
    const uint8_t *perm = k == 80 ? qpp : data_qpp;
    unsigned energy = 0;
    for (int i = 0; i < 3 * k + 12; i++)
        energy |= (uint8_t)llr[i];
    if (!energy && !rehearsing)
        return false; // all-zero hard decisions also have CRC zero
    memset(scratch.t.ext, 0, k * sizeof(int16_t));
    for (int iter = 1; iter <= (k == 80 ? 6 : 2); iter++) {
        for (int half = 0; half < 2; half++) {
            for (int i = 0; i < k; i++) {
                int j = half ? perm[i] : i;
                scratch.t.sys[i] = llr[3 * j] + scratch.t.ext[j];
                scratch.t.par[i] = llr[3 * i + 1 + half];
            }
            for (int i = 0; i < 3; i++) {
                int j = 3 * k + 6 * half + 2 * i;
                scratch.t.sys[k + i] = llr[j];
                scratch.t.par[k + i] = llr[j + 1];
            }
            constituent(k, half ? perm : NULL, half ? bits : NULL);
        }
        *iterations = iter;
        if (valid_crc(bits, k) && !rehearsing)
            return true;
    }
    return false;
}

// CP removal and 25:3 sampling. Average six adjacent ADC samples before
// dropping to 1.92 Msps. Retain the original x2 output scale. Start 2
// low-rate samples inside the CP to tolerate trigger and propagation skew.
void HOT msg3_collect(msg3_window *out, const volatile uint32_t *raw, int lag16)
{
    // TDD timing offset 624 Ts = 325 ADC samples. adc_window bounds lag to 2 us.
    enum { FIRST = (2000 - MSG3_START_US) * 16 - 325, LAST = 960 + 137 * 5 + 8 + 127 };
    _Static_assert(MSG3_SYMBOLS == 13 && FIRST >= 32 + 3 && FIRST + (LAST * 25 + 1) / 3 + 2 < MSG3_WORDS,
                   "Msg3 sample bounds");
    const int origin = FIRST - lag16;
    for (int l = 0; l < MSG3_SYMBOLS; l++) {
        int t = 960 * (l / 7) + 137 * (l % 7) + 10 - 2;
        unsigned j = origin + ((t * 25 + 1) / 3);
        unsigned phase = (t + 1) % 3;
        for (int k = 0; k < 128; k++) {
            // Sum packed ADC pairs and I separately. Removing the entire
            // I sum also removes carries into Q. Ignore the 12 spare bits.
            unsigned lo = 0, both = 0;
#pragma GCC unroll 6
            for (unsigned m = 0; m < 6; m++) {
                uint32_t v = (raw[j - 3 + m] & 0xfffffu) ^ 0x80200u;
                lo += v & 1023;
                both += v;
            }
            unsigned hi = (both - lo) >> 10;
            int i = (((int)lo - 3072) * 21845 + 32768) >> 16;
            int q = ((3072 - (int)hi) * 21845 + 32768) >> 16;
            j += 8;
            if (++phase == 3) {
                phase = 0;
                ++j;
            }
            out->iq[l][k] = (uint16_t)i | ((uint32_t)q << 16);
        }
    }
}

static inline iq mul(iq a, iq b) { return (iq){a.r * b.r - a.i * b.i, a.r * b.i + a.i * b.r}; }
static inline iq conjq(iq a) { return (iq){a.r, -a.i}; }
static inline iq unit(float a) { return (iq){cosf(a), sinf(a)}; }
static inline float power(iq a) { return a.r * a.r + a.i * a.i; }
static inline iq scale(iq a, float v) { return (iq){a.r * v, a.i * v}; }
static inline iq add(iq a, iq b) { return (iq){a.r + b.r, a.i + b.i}; }
static inline iq table(const int16_t *t, int n) { return (iq){t[2 * n], t[2 * n + 1]}; }

#define W scratch.ul
static void HOT demodulate(const msg3_window *in, int hz)
{
    iq delta = unit(-TAU * (hz + 7500) / 1920000);
    iq symbol_step = unit(-TAU * hz * 137 / 1920000);
    iq phase = {1, 0};
    for (int l = 0; l < MSG3_SYMBOLS; l++) {
        // The UE's half-subcarrier shift restarts at each useful symbol.
        if (l == 7)
            phase = unit(-TAU * hz * 960 / 1920000);
        // Reject per-symbol DC before the half-tone shift. Each estimate
        // spans exactly one FFT, keeping a transient local to that symbol.
        int si = 0, sq = 0;
#pragma GCC unroll 4
        for (unsigned k = 0; k < 128; k++) {
            uint32_t v = in->iq[l][k];
            si += (int16_t)v;
            sq += (int16_t)(v >> 16);
        }
        float di = si * (1.f / 128), dq = sq * (1.f / 128);
        iq rot = phase;
        phase = mul(phase, symbol_step);
        for (int k = 0; k < 128; k++) {
            uint32_t v = in->iq[l][k];
            W.input[k] = mul((iq){(int16_t)v - di, (int16_t)(v >> 16) - dq}, rot);
            rot = mul(rot, delta);
        }
        fft128(W.input, W.bins);
        for (int k = 0; k < 36; k++)
            W.grid[l][k] = W.bins[(k - 18) & 127];
    }
}

// Two DMRS symbols. Coherence rejects noise before the turbo decoder.
// Estimate common rotation across slots and interpolate the phase.
static unsigned HOT equalize(int16_t *residual)
{
    // Short lab channel. Average neighbouring reference elements before
    // estimating slot drift. Do not smooth across the allocation edges.
    for (int k = 0; k < 36; k++) {
        W.input[k] = scale(mul(W.grid[3][k], conjq(table(dmrs, k))), 1.f / 16384);
        W.bins[k] = scale(mul(W.grid[10][k], conjq(table(dmrs, k + 36))), 1.f / 16384);
    }
    iq drift = {0};
    float p0 = 0, p1 = 0;
    for (int k = 0; k < 36; k++) {
        iq a = {0}, b = {0};
        int lo = k < 4 ? 0 : k - 4, end = k + 4 < 36 ? k + 4 : 35;
        for (int n = lo; n <= end; n++) {
            a = add(a, W.input[n]);
            b = add(b, W.bins[n]);
        }
        float g = 1.f / (end - lo + 1);
        a = scale(a, g);
        b = scale(b, g);
        drift = add(drift, mul(b, conjq(a)));
        p0 += power(a);
        p1 += power(b);
        W.grid[3][k] = a;
        W.grid[10][k] = b;
    }
    if (p0 < 1 || p1 < 1)
        return 0;
    unsigned score = (unsigned)(1000.f * power(drift) / (p0 * p1) + .5f);
    if (score < PUSCH_MIN_COHERENCE)
        return score;
    float angle = atan2f(drift.i, drift.r);
    *residual = (int16_t)lroundf(angle * (2000.f / TAU));
    iq align = unit(-angle);
    for (int k = 0; k < 36; k++) {
        iq h = scale(add(W.grid[3][k], mul(W.grid[10][k], align)), .5f);
        W.grid[3][k] = scale(conjq(h), 1.f / (power(h) + (p0 + p1) * .001f));
    }
    iq phase = unit(angle * (3.f / 7)), step = unit(-angle / 7);
    for (int l = 0; l < MSG3_SYMBOLS; l++) {
        iq rot = phase;
        phase = mul(phase, step);
        if (l == 3 || l == 10)
            continue;
        for (int k = 0; k < 36; k++)
            W.grid[l][k] = mul(rot, mul(W.grid[l][k], W.grid[3][k]));
    }
    return score;
}

static inline iq sub(iq a, iq b) { return (iq){a.r - b.r, a.i - b.i}; }

// Positive-sign radix 3, followed by a radix 2. Both six-point
// transforms are unnormalised. Only the middle twiddles need a lookup.
static inline void idft3(iq x, iq y, iq z, iq out[3])
{
    iq sum = add(y, z), diff = sub(y, z);
    iq base = sub(x, scale(sum, .5f));
    iq rot = {-0.86602540378f * diff.i, 0.86602540378f * diff.r};
    out[0] = add(x, sum);
    out[1] = add(base, rot);
    out[2] = sub(base, rot);
}
static inline void idft6(const iq *x, int stride, iq *out, int step)
{
    iq even[3], odd[3];
    idft3(x[0], x[2 * stride], x[4 * stride], even);
    idft3(x[stride], x[3 * stride], x[5 * stride], odd);
    odd[1] = mul(odd[1], (iq){.5f, .86602540378f});
    odd[2] = mul(odd[2], (iq){-.5f, .86602540378f});
    for (int k = 0; k < 3; k++) {
        out[step * k] = add(even[k], odd[k]);
        out[step * (k + 3)] = sub(even[k], odd[k]);
    }
}

// DMRS spacing is 0.5 ms. A residual just beyond +/-1 kHz wraps
// by one turn. Check the nearest alternate phase slope after de-spreading.
// Symbols adjacent to a pilot differ by +/-2*pi/7 under that hypothesis.
// At equal energy, QPSK maximizes |I*Q|. Require a clear improvement.
static int HOT phase_turn(int residual)
{
    if (!rehearsing && residual > -400 && residual < 400)
        return 0;
    int dir = residual < 0 ? 1 : -1;
    float base = 0, other = 0;
    for (int pilot = 3; pilot <= 10; pilot += 7)
        for (int side = -1; side <= 1; side += 2) {
            iq rot = {.623489802f, -.781831482f * (dir * side)};
            for (int k = 0; k < 36; k++) {
                iq a = W.grid[pilot + side][k], b = mul(a, rot);
                base += fabsf(a.r * a.i);
                other += fabsf(b.r * b.i);
            }
        }
    // Budget for the longer path in the RF-off timing rehearsal.
    return (rehearsing || other > 1.15f * base) ? dir : 0;
}

// Match lroundf (nearest, ties away) without 708 out-of-line calls
// into flash for each data block on the S31.
static inline int round_llr(float x)
{
#if defined(__riscv_flen) && __riscv_flen >= 32
    int y;
    __asm__("fcvt.w.s %0, %1, rmm" : "=r"(y) : "f"(x));
    return y;
#else
    return (int)lroundf(x);
#endif
}

// 36-point inverse DFT split into 6 x 6. Normalisation is folded into
// soft combining. The last UL symbol is an erasure in this short capture.
static void HOT combine(int8_t *llr, const int16_t *map, unsigned count, int16_t *residual)
{
    memset(W.llr, 0, count * sizeof(float));
    int bit = 0;
    for (int l = 0; l < MSG3_SYMBOLS; l++) {
        if (l == 3 || l == 10)
            continue;
        for (int a = 0; a < 6; a++)
            idft6(W.grid[l] + a, 6, W.tmp + a, 6);
        for (int b = 0; b < 6; b++) {
            iq *row = W.tmp + 6 * b;
            if (b)
                for (int a = 1; a < 6; a++)
                    row[a] = mul(row[a], scale(table(idft, a * b), 1.f / 16384));
            idft6(row, 1, W.grid[l] + b, 6);
        }
    }
    int turn = phase_turn(*residual);
    *residual += turn * 2000;
    // One common rotation per symbol. The two slots share the same
    // seven phases. No second FFT, decoder pass or extra IQ buffer.
    static const iq correction[7] = {
        {-.900968868f, .433883739f}, {-.222520934f, .974927912f}, {.623489802f, .781831482f},
        {1, 0},
        {.623489802f, -.781831482f}, {-.222520934f, -.974927912f}, {-.900968868f, -.433883739f},
    };
    for (int l = 0; l < MSG3_SYMBOLS; l++) {
        if (l == 3 || l == 10)
            continue;
        iq rot = correction[l % 7];
        rot.i *= turn;
        for (int j = 0; j < 36; j++) {
            iq sum = W.grid[l][j];
            if (turn)
                sum = mul(sum, rot);
            int i = map[bit++], q = map[bit++];
            W.llr[(i > 0 ? i : -i) - 1] += i > 0 ? sum.r : -sum.r;
            W.llr[(q > 0 ? q : -q) - 1] += q > 0 ? sum.i : -sum.i;
        }
    }
#pragma GCC unroll 4
    for (unsigned i = 0; i < count; i++) {
        int v = round_llr(W.llr[i] * (8.f / 4.24264069f));
        llr[i] = clip(v);
    }
}
#undef W

// GCC folds the hot stages into this entry point. Keep the complete
// receiver in IRAM so cold instruction fetches cannot delay PHICH.
msg3_result HOT pusch_receive(const msg3_window *window, int hz, unsigned rv, int8_t *history)
{
    msg3_result result = {0};
    if (rv > 3 || (rv && !history))
        return result;
    if (!rv && history)
        memset(history, 0, 252);
    demodulate(window, hz);
    // A dry ADC pattern may fail pilot detection and skip the entire FEC
    // path. Supply coherent references only in the timing rehearsal. Leave
    // the random data symbols intact so equalization and combining run.
    if (rehearsing)
        for (int k = 0; k < 36; k++) {
            scratch.ul.grid[3][k] = table(dmrs, k);
            scratch.ul.grid[10][k] = table(dmrs, k + 36);
        }
    result.pilot_score = equalize(&result.residual_hz);
    if (result.pilot_score < PUSCH_MIN_COHERENCE)
        return result;
    int8_t llr[252];
    _Alignas(4) uint8_t bits[80];
    combine(llr, soft_map, 252, &result.residual_hz);
    // One PID, NDI toggles only for a new transport block. Rate matching
    // changes on retransmission, so add soft bits in decoder order.
    if (history) {
        if (!rv)
            memcpy(history, llr, 252);
        else
            for (int i = 0; i < 252; i++) {
                unsigned j = rv_index[rv - 1][i];
                history[j] = clip(history[j] + llr[i]);
            }
    }
    result.crc_ok = decode(history ? history : llr, bits, &result.iterations, 80);
    if (!result.crc_ok)
        return result;
    memcpy(result.mac, bits, 7);
    return result;
}

// 3 PRB, QPSK, MCS4. Different transport size, same DMRS and DFT.
// K=232, D=236, R=8. RV shifts start in the 768-position circular
// buffer by 192 positions; null positions are excluded before combining.
msg3_result HOT data_receive(const msg3_window *window, int hz, unsigned rv, int8_t *history)
{
    msg3_result result = {0};
    if (!history || rv > 3)
        return result;
    demodulate(window, hz);
    result.pilot_score = equalize(&result.residual_hz);
    if (result.pilot_score < PUSCH_MIN_COHERENCE && !rehearsing) {
        if (!rv)
            memset(history, 0, 708);
        return result;
    }
    int8_t llr[708];
    _Alignas(4) uint8_t bits[232];
    combine(llr, data_map, 708, &result.residual_hz);
    // The equalizer normalizes amplitude even for a poorly correlated
    // pilot pair. Limit that observation's weight in the HARQ sum so
    // a cleaner retry can correct it. Keep the original first decode.
    if (rv && result.pilot_score < 600)
        for (int i = 0; i < 708; i++)
            llr[i] /= 4;
    if (!rv)
        memcpy(history, llr, 708);
    else
        for (int i = 0; i < 708; i++) {
            unsigned j = data_rv[rv - 1][i];
            history[j] = clip(history[j] + llr[i]);
        }
    result.crc_ok = decode(history, bits, &result.iterations, 232);
    if (!rv && !result.crc_ok && result.pilot_score < 600)
        for (int i = 0; i < 708; i++)
            history[i] /= 4;
    if (result.crc_ok)
        memcpy(result.mac, bits, 26);
    return result;
}

msg3_result HOT msg3_receive(const msg3_window *window, int hz, unsigned rv, int8_t *history)
{
    msg3_result result = pusch_receive(window, hz, rv, history);
    if (!result.crc_ok)
        return result;
    // One final CCCH SDU, UL-CCCH c1 / rrcConnectionRequest / release 8.
    result.request = result.mac[0] == 0 && (result.mac[1] & 0xe0) == 0x40 && !(result.mac[6] & 1) &&
                     (result.mac[6] & 14) != 14;
    return result;
}

msg3_result msg3_decode(const msg3_window *window, int hz)
{
    return msg3_receive(window, hz, 0, NULL);
}
