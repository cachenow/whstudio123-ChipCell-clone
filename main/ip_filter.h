// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Run before NAPT rewrites the WAN destination. Never forward a direct
// Ethernet packet addressed to the private LTE subnet to the handset.
static inline int chipcell_filter(struct pbuf *p, struct netif *inp)
{
    if (p->len >= 20) {
        const unsigned char *ip = p->payload;
        if (ip[16] == 172 && ip[17] == 16 && !ip[18] && ip[19] == 2) {
            pbuf_free(p);
            return 1;
        }
    }
    return 0;
}
#define LWIP_HOOK_IP4_INPUT chipcell_filter
