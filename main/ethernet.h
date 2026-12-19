// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "esp_err.h"

// Start once from app_main on CPU0. Address acquisition is asynchronous.
esp_err_t ethernet_start(void);
