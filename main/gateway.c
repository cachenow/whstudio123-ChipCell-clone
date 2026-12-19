// SPDX-License-Identifier: GPL-3.0-or-later
#include "gateway.h"
#include "bearer.h"
#include "lwip/ip4.h"
#include "lwip/lwip_napt.h"
#include "lwip/tcpip.h"
#include "lwip/timeouts.h"
#include "lwip/dns.h"
#include "esp_heap_caps.h"
#include <stdio.h>
#include <string.h>

// Only tcpip_thread touches lwIP. It drains at most one UL packet per
// tick. A generation change invalidates packets still owned by either end.
typedef struct {
    unsigned generation, size;
    uint8_t bytes[IP_MTU];
} packet;
typedef struct {
    packet *slot;
    unsigned read, write;
} queue;
// Only touch the low-rate packet storage once per IP datagram. Keep
// indices polled by the PHY in HP SRAM. Slots are written before publication.
static packet storage[2][2] __attribute__((section(".rtc.bss"), aligned(16)));
static queue tx = {.slot = storage[0]}, rx = {.slot = storage[1]};
static struct netif lte;
static unsigned epoch, current, dns4;
static bool initialized;
static unsigned drops, injected, returned, sessions, offline;
#define LOAD(x) __atomic_load_n(&(x), __ATOMIC_ACQUIRE)
#define STORE(x, v) __atomic_store_n(&(x), (v), __ATOMIC_RELEASE)

static packet *reserve(queue *q, unsigned generation)
{
    if (!(generation & 1) || LOAD(q->write) - LOAD(q->read) >= 2)
        return NULL;
    packet *p = &q->slot[LOAD(q->write) % 2];
    p->generation = generation;
    return p;
}
static packet *front(queue *q, unsigned generation)
{
    while (LOAD(q->read) != LOAD(q->write)) {
        if (generation && generation != LOAD(epoch))
            return NULL;
        packet *p = &q->slot[LOAD(q->read) % 2];
        if (p->generation == generation && (generation & 1))
            return p;
        STORE(q->read, LOAD(q->read) + 1);
    }
    return NULL;
}
bool gateway_up(const uint8_t *ip, unsigned n)
{
    packet *p = reserve(&tx, LOAD(epoch));
    if (!p || n < 20 || n > IP_MTU)
        return false;
    p->size = n;
    memcpy(p->bytes, ip, n);
    STORE(tx.write, LOAD(tx.write) + 1);
    return true;
}
bool gateway_pending(void)
{
    return LOAD(rx.read) != LOAD(rx.write);
}
unsigned gateway_down(uint8_t *ip)
{
    packet *p = front(&rx, LOAD(epoch));
    if (!p)
        return 0;
    unsigned size = p->size;
    memcpy(ip, p->bytes, size);
    STORE(rx.read, LOAD(rx.read) + 1);
    return size;
}
void gateway_session(bool active)
{
    unsigned g = LOAD(epoch);
    if ((g & 1) != active)
        STORE(epoch, g + 1);
    if (!active)
        (void)front(&rx, 0);
}
uint32_t gateway_dns(void)
{
    return LOAD(dns4);
}

static err_t output(struct netif *iface, struct pbuf *b, const ip4_addr_t *dst)
{
    packet *p = reserve(&rx, current);
    if (!p || current != LOAD(epoch) || dst->addr != PP_HTONL(0xac100002) || b->tot_len > IP_MTU ||
        pbuf_copy_partial(b, p->bytes, b->tot_len, 0) != b->tot_len) {
        drops++;
        return ERR_BUF;
    }
    p->size = b->tot_len;
    STORE(rx.write, LOAD(rx.write) + 1);
    returned++;
    return ERR_OK;
}

static err_t configure(struct netif *iface)
{
    iface->name[0] = 'l';
    iface->name[1] = 't';
    iface->mtu = IP_MTU;
    iface->output = output;
    return ERR_OK;
}
static bool activate(void)
{
    ip4_addr_t addr, mask, gw;
    IP4_ADDR(&addr, 172, 16, 0, 1);
    IP4_ADDR(&mask, 255, 255, 255, 252);
    ip4_addr_set_zero(&gw);
    // The pinned IDF NAPT allocator asserts on OOM. Table = 32 x 32 B.
    if (heap_caps_get_largest_free_block(MALLOC_CAP_8BIT) < 4096 ||
        !netif_add(&lte, &addr, &mask, &gw, NULL, configure, ip4_input))
        return false;
    netif_set_link_up(&lte);
    netif_set_up(&lte);
    if (!ip_napt_enable_netif(&lte, 1)) {
        netif_remove(&lte);
        return false;
    }
    sessions++;
    return true;
}

static void deactivate(void)
{
    if (current & 1) {
        ip_napt_enable_netif(&lte, 0);
        netif_remove(&lte);
    }
    current = 0;
}

static void pump(void *unused)
{
    // DHCP can finish between the end of rehearsal and Attach Accept.
    const ip_addr_t *server = dns_getserver(0);
    STORE(dns4, server && IP_IS_V4(server) ? ip4_addr_get_u32(ip_2_ip4(server)) : 0);
    unsigned g = LOAD(epoch);
    if (g != current) {
        deactivate();
        if (!(g & 1) || activate())
            current = g;
        else
            offline++;
    }
    if (current & 1) {
        packet *s = front(&tx, current);
        if (s && current == LOAD(epoch)) {
            // Always reserve Ethernet headroom, even for a local ICMP echo.
            bool local = !memcmp(s->bytes + 16, "\xac\x10\0\1", 4);
            struct netif *wan = netif_default;
            bool ready =
                wan && wan != &lte && netif_is_up(wan) && netif_is_link_up(wan) &&
                !ip4_addr_isany(netif_ip4_addr(wan)) &&
                !ip4_addr_net_eq(netif_ip4_addr(wan), netif_ip4_addr(&lte), netif_ip4_netmask(wan));
            if (local || ready) {
                struct pbuf *b = pbuf_alloc(PBUF_LINK, s->size, PBUF_RAM);
                if (b && pbuf_take(b, s->bytes, s->size) == ERR_OK && ip4_input(b, &lte) == ERR_OK)
                    injected++;
                else {
                    if (b)
                        pbuf_free(b);
                    drops++;
                }
            } else
                offline++;
            STORE(tx.read, LOAD(tx.read) + 1);
        }
    } else if (!(g & 1)) {
        // Do not drain a new session if the renderer preempts us here.
        while (LOAD(tx.read) != LOAD(tx.write) && g == LOAD(epoch))
            STORE(tx.read, LOAD(tx.read) + 1);
    }
    sys_timeout((current & 1) ? 10 : 100, pump, NULL);
}
static void start(void *unused)
{
    if (!initialized) {
        initialized = true;
        pump(NULL);
    }
}
bool gateway_init(void)
{
    return tcpip_callback_wait(start, NULL) == ERR_OK;
}
static void report(void *unused)
{
    sys_untimeout(pump, NULL);
    deactivate();
    initialized = false;
    printf("GATEWAY sessions=%u input=%u output=%u dropped=%u offline=%u dns=%u\n", sessions, injected,
           returned, drops, offline, LOAD(dns4) != 0);
}
void gateway_report(void)
{
    if (initialized)
        tcpip_callback_wait(report, NULL);
}
