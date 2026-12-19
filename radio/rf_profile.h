// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
#include "esp_err.h"
#define RF_BANK_A 0x2f040000u
#define RF_BANK_B 0x2f060000u
#define RF_WRITER_POINTS 16384u
typedef struct {
    uint32_t tx_clock;
    uint32_t tx_power_ctrl;
    unsigned count;
    uint32_t tx_commands[12];
    uint32_t rx_commands[12], rx_clock, rx_gain, rx_request;
} chipcell_rf_profile_t;
esp_err_t chipcell_rf_init(chipcell_rf_profile_t *profile);
void chipcell_rf_off(void);
