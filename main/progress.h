// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>

// Sticky first occurrences for one timed broadcast. Each flag has a
// single writer. No serial I/O, locks or task notifications in the PHY.
enum milestone {
    CELL_AIR, CELL_REQUEST, CELL_AUTH_OK, CELL_ATTACHED,
    CELL_DATA_READY, CELL_TIMER_ARMED, CELL_UE_REPLY, CELL_IPV4, CELL_HTTP_SYN, CELL_HTTPS_ATTEMPT, CELL_HTTP_CONNECTED,
    CELL_HTTP_GET, CELL_MILESTONES
};
extern uint32_t milestones[CELL_MILESTONES];
static inline void reached(enum milestone step)
{
    __atomic_store_n(&milestones[step], 1, __ATOMIC_RELAXED);
}
