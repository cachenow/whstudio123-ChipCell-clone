// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdbool.h>
#include <stdint.h>

bool gateway_init(void);
void gateway_report(void);
void gateway_session(bool active);
bool gateway_up(const uint8_t *ip, unsigned n);
bool gateway_pending(void);
unsigned gateway_down(uint8_t *ip);
uint32_t gateway_dns(void);
