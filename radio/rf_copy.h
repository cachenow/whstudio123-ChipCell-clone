/* CPU1 ordinary-SRAM/RF transfer, under caller's ownership lease.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <stddef.h>
#include <stdint.h>
void s31_rf_copy_words(volatile uint32_t *out, const uint32_t *in, size_t words);
void s31_rf_zero_words(volatile uint32_t *out, size_t words);
