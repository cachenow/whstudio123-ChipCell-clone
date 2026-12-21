// SPDX-License-Identifier: GPL-3.0-or-later
#include "fft128.h"
#include <math.h>

static iq w[96];
static unsigned char rev[128];

void fft128_init(void)
{
    for (int i = 0; i < 96; i++) {
        float p = -6.28318530718f * i / 128;
        w[i] = (iq){cosf(p), sinf(p)};
    }
    for (int i = 0; i < 128; i++)
        rev[i] = (rev[i / 2] >> 1) | ((i & 1) << 6);
}

static inline iq add(iq a, iq b)
{
    return (iq){a.r + b.r, a.i + b.i};
}
static inline iq sub(iq a, iq b)
{
    return (iq){a.r - b.r, a.i - b.i};
}
static inline iq mul(iq a, iq b)
{
    return (iq){a.r * b.r - a.i * b.i, a.r * b.i + a.i * b.r};
}

// One radix-2 pass followed by three radix-4 passes.
#ifdef ESP_PLATFORM
#include "esp_attr.h"
IRAM_ATTR
#endif
void fft128(const iq *in, iq *out)
{
    for (int i = 0; i < 128; i += 2) {
        iq a = in[rev[i]], b = in[rev[i + 1]];
        out[i] = add(a, b);
        out[i + 1] = sub(a, b);
    }
    // Specialise the three radix-4 stages so the innermost strides
    // and twiddle offsets are constants, including the final single pass.
#pragma GCC unroll 3
    for (int s = 2; s < 128; s *= 4) {
        int step = 32 / s;
        for (int j = 0; j < s; j++) {
            iq b = w[step * j], c = w[2 * step * j], d = w[3 * step * j];
            for (int i = j; i < 128; i += 4 * s) {
                iq a0 = out[i], a1 = mul(out[i + s], c), a2 = mul(out[i + 2 * s], b),
                   a3 = mul(out[i + 3 * s], d);
                iq u = add(a0, a1), v = sub(a0, a1), p = add(a2, a3), q = sub(a2, a3);
                iq rot = {q.i, -q.r};
                out[i] = add(u, p);
                out[i + s] = add(v, rot);
                out[i + 2 * s] = sub(u, p);
                out[i + 3 * s] = sub(v, rot);
            }
        }
    }
}
