// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "sdkconfig.h"
#if !CONFIG_IDF_TARGET_ESP32S31 || CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ != 320 || CONFIG_PM_ENABLE || CONFIG_FREERTOS_UNICORE
#error ChipCell requires both ESP32-S31 cores at a fixed 320 MHz
#endif
#define S31_CPU_MHZ 320u
#define S31_CPU_US(us) ((us)*S31_CPU_MHZ)
#define S31_CPU_NATIVE(points) ((points)*(S31_CPU_MHZ/16u))
