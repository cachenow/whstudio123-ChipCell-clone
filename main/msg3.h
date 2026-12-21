// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
#include <stdbool.h>

// TDD1: RAR in SF9, first Msg3 in the following SF7. Capture a
// 16 Msps burst starting 24 us before the nominal DL time of SF7.
enum { PUSCH_MIN_COHERENCE = 100 };
enum { MSG3_START_US = 1976, MSG3_WORDS = 15040, MSG3_SYMBOLS = 13 };
typedef struct {
    uint32_t iq[MSG3_SYMBOLS][128];
} msg3_window;
typedef struct {
    unsigned iterations, pilot_score;
    int16_t residual_hz; // DMRS estimate after the QPSK phase check
    bool crc_ok, request;
    uint8_t mac[26];
} msg3_result;
// Set only between complete playback runs, before any worker submission.
void pusch_rehearsal(bool enable);
void msg3_collect(msg3_window *out, const volatile uint32_t *raw, int lag16);
msg3_result data_receive(const msg3_window *window, int hz, unsigned rv, int8_t *history);
msg3_result pusch_receive(const msg3_window *window, int hz, unsigned rv, int8_t *history);
msg3_result msg3_receive(const msg3_window *window, int hz, unsigned rv, int8_t *history);
msg3_result msg3_decode(const msg3_window *window, int hz);
