// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "first_ul.h"

// One pre-security SRB1 SDU, no allocation, no sequence wrap in this window.
enum { SETUP_CAP = 512, SETUP_GRANTS = 136 };
typedef struct {
    uint16_t sn, bytes;
    uint8_t lcid;
    bool raw;
    uint8_t data[SETUP_CAP];
} connection_rx;
typedef struct {
    unsigned length;
    const uint8_t *nas; // Borrowed until the receiver is cleared.
    bool attach;
} setup_complete;
enum segment_result { SEG_MORE, SEG_DUPLICATE, SEG_COMPLETE, SEG_INVALID, SEG_GAP, SEG_LIMIT };
enum segment_result connection_push(connection_rx *r, const first_ul *m, const uint8_t mac[7],
                                    setup_complete *out);
void connection_clear(connection_rx *r);
