// SPDX-License-Identifier: GPL-3.0-or-later
// TDD1: SF4 -> SF8, nCCE=0, N1=12. One-slot diagnostic only.
// The scores never affect retransmission decisions or EPS state.
#include "waveform/ack_sf8.h"
#include <math.h>

static unsigned ack_due, ack_class, ack_count;
static struct {
    uint16_t h, type, power;
    int16_t score;
} ack_samples[40];
static struct {
    unsigned n, yes, no, peak, power;
} monitor[3];

static bool IRAM_ATTR measure_sf8(playback *p, const chipcell_rf_profile_t *profile, unsigned at)
{
    enum { WORDS = 8144, CAP = 8704, FIRST = 24 * 16 - 325 + 32 };
    unsigned target = at + S31_CPU_US(2976);
    if ((int32_t)(target - esp_cpu_get_cycle_count()) < (int)S31_CPU_US(150))
        return true;
    select_rx(profile, (profile->rx_gain & 0xffffffu) | (60u << 24));
    if (!adc_window(target, true, WORDS, CAP, NULL))
        return false;
    select_tx(profile);
    volatile uint32_t *b = p->b;
    int si = 0, sq = 0;
    for (unsigned k = 0; k < 448; k++) {
        uint32_t v = b[k * 17];
        si += (int)((v ^ 512) & 1023) - 512;
        sq += 512 - (int)(((v >> 10) ^ 512) & 1023);
    }
    int di = si / 448, dq = sq / 448;
    const float omega = -6.28318530718f * tx_hz() / 16000000.f;
    float dr = cosf(omega * 16), dw = sinf(omega * 16);
    float re[2] = {0}, im[2] = {0};
    unsigned rx = 0, ref = 0;
    for (unsigned l = 0; l < 7; l++) {
        unsigned j = FIRST + ((137 * l + 10) * 25 + 1) / 3 - ra.lag16;
        unsigned dmrs = l >= 2 && l <= 4;
        float r = cosf(omega * j), i = sinf(omega * j);
        for (unsigned k = 0; k < 64; k++) {
            uint32_t a = b[j + 16 * k];
            int x = (int)((a ^ 512) & 1023) - 512 - di;
            int y = 512 - (int)(((a >> 10) ^ 512) & 1023) - dq;
            int u = ack_template[l][2 * k], v = ack_template[l][2 * k + 1];
            rx += x * x + y * y;
            ref += u * u + v * v;
            float cr = x * u + y * v, ci = y * u - x * v;
            re[dmrs] += cr * r - ci * i;
            im[dmrs] += ci * r + cr * i;
            float next = r * dr - i * dw;
            i = i * dr + r * dw;
            r = next;
        }
    }
    restore_tail(p, ack_due);
    float sign = re[0] * re[1] + im[0] * im[1];
    float a = re[0] + (sign < 0 ? -re[1] : re[1]);
    float c = im[0] + (sign < 0 ? -im[1] : im[1]);
    unsigned score = rx ? (unsigned)(1000.f * (a * a + c * c) / ((float)rx * ref)) : 0;
    if (ack_count < 40 && ack_due < 65536) {
        ack_samples[ack_count].h = ack_due;
        ack_samples[ack_count].type = ack_class;
        ack_samples[ack_count].power = rx / 448 > 65535 ? 65535 : rx / 448;
        ack_samples[ack_count++].score = sign < 0 ? -(int)score : (int)score;
    }
    monitor[ack_class].n++;
    monitor[ack_class].yes += score >= 60 && sign >= 0;
    monitor[ack_class].no += score >= 60 && sign < 0;
    if (score > monitor[ack_class].peak)
        monitor[ack_class].peak = score;
    monitor[ack_class].power += rx / 448;
    return true;
}
