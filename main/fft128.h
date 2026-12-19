// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
typedef struct {
    float r, i;
} iq;
void fft128_init(void);
void fft128(const iq *in, iq *out);
