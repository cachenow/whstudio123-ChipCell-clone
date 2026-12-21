// SPDX-License-Identifier: GPL-3.0-or-later
// IDF normally supplies this hook using ROM functions. Use the original
// lwIP implementation with the same API and no radio bank dependencies.
#include "lwip_default_hooks.h"
#include "tcp_isn/tcp_isn.c"

// The hook already includes the software digest declarations. Enable
// the matching implementation in this translation unit only, without
// enabling the PPP stack in lwIP.
#undef PPP_SUPPORT
#define PPP_SUPPORT 1
#include "netif/ppp/polarssl/md5.c"
