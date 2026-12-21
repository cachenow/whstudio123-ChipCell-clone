// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "first_ul.h"

// Fixed RRC profile: EBI 5, DRB1, LCID 3, LCG1, UM10, PDCP7.
enum { IP_MTU = 1500, DRB_LCID = 3, DRB_TB = 157, DRB_PAYLOAD = DRB_TB - 3 };
_Static_assert(DRB_PAYLOAD + 2 <= 32767, "MAC SDU length exceeds the 15-bit F/L field");
typedef struct {
    unsigned gaps, duplicates, invalid, dropped, up, down, bytes_up, bytes_down;
} bearer_stats;
extern bearer_stats drb_stats;

// The renderer owns the streams until it publishes a downlink fragment.
// The scheduler commits it after playback, before releasing the next job.
void drb_start(const uint8_t key[16]);
void drb_stop(void);
bool drb_receive(const first_ul *m, const uint8_t *mac, unsigned size);
void drb_deliver(void);
bool drb_fragment(uint8_t mac[DRB_TB]);
void drb_commit(void);
bool drb_pending(void);
