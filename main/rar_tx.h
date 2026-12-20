// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif
#include "rar.h"
#include "replay.h"

// Leave 8 us to hand PLAY from B to A without changing RF direction.
// The 128 missing samples are at the end of the last PDSCH symbol.
enum { RAR_POINTS = 15872, RAR_TA_MAX = 17 };
enum { RAR_START = 275, RAR_IQ = 1920 - RAR_START };
typedef struct {
    int16_t iq16[RAR_IQ + 1][2];
} rar_window;
void rar_tx_init(void);
// Both localized grants use PRBs 11..13 and the same 128-point IFFT.
bool setup_render(rar_window *out, const uint8_t identity[6]);
bool setup_stage(playback *p, const rar_window *in, uint32_t deadline);
bool status_render(rar_window *out, unsigned sn);
bool status_stage(playback *p, const rar_window *in, unsigned deadline);
bool dcch_render(rar_window *out, const uint8_t mac[18]);
bool dcch_stage(playback *p, const rar_window *in, bool ndi, unsigned deadline);
#ifdef CONFIG_CHIPCELL_IP
#include "bearer.h"
bool drb_render(rar_window *out, const uint8_t mac[DRB_TB]);
bool drb_stage(playback *p, const rar_window *in, bool ndi, unsigned deadline);
#endif
enum { CONTROL_SAMPLES = 2292 };
#ifdef CONFIG_SPIRAM
void cache_control(unsigned slot, const int8_t *control, unsigned start);
void cache_grants(void);
#ifdef CONFIG_CHIPCELL_IP
bool prepare_continuation(bool ndi);
void commit_continuation(playback *p);
#endif
#endif
bool grant_write(playback *p, const int8_t *control, unsigned deadline);
void phich_prepare(const int8_t *delta);
void phich_apply(playback *p, bool ack);
bool rar_render(rar_window *out, const uint8_t pdu[RAR_BYTES]);
// CPU1 may abandon the mix at a 128-sample boundary to recover SF9.
bool rar_stage(playback *p, const rar_window *in, uint32_t deadline);
void rar_rotate(int16_t *out, int i, int q, uint32_t phase);
bool rar_mix(uint32_t *dst, const int8_t *base, const int16_t (*symbols)[2], uint32_t deadline);
static inline bool rar_opportunity(unsigned half)
{
    // Never compete with the full SIB2 lead prepared in half 15.
    return half % 4 == 3 && half % HALF_COUNT != 15;
}
