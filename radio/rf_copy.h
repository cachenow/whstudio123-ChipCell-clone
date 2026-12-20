/* CPU1 ordinary-SRAM/RF transfer, under caller's ownership lease.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <stddef.h>
#include <stdint.h>
void s31_rf_copy_words(volatile uint32_t *out, const uint32_t *in, size_t words);
void s31_rf_zero_words(volatile uint32_t *out, size_t words);
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif
#ifdef CONFIG_IDF_TARGET_ESP32S31
// Both pointers aligned to 16 bytes, count in groups of four, nonzero.
void s31_overlay_pie(uint32_t *out, const int16_t *delta, unsigned groups);
#endif
