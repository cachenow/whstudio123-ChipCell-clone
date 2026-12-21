// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "msg3.h"

// CPU1 only. Self-test before staging A. Collect only after the ADC
// releases B and the previous CPU0 job has released decoder scratch.
bool iq_pipe_init(msg3_window *reference, uint32_t *a, uint32_t *b);
bool iq_pipe_collect(msg3_window *dst, uint32_t *b, unsigned lag);
