// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdbool.h>
#include <stdint.h>
bool eps_aes(const uint8_t *key, const uint8_t *in, uint8_t *out);
bool eps_mac(const uint8_t *key, const uint8_t *in, unsigned n, uint8_t *out, bool kdf);
bool eps_ctr(const uint8_t *key, uint8_t ctr[16], uint8_t *data, unsigned len);
