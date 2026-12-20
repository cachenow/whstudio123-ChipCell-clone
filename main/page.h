// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdbool.h>
struct netif;

// Called only from tcpip_thread, within one authenticated LTE session.
bool page_start(struct netif *lte);
void page_stop(void);
void page_report(void);
