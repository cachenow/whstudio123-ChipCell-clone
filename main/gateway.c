// SPDX-License-Identifier: GPL-3.0-or-later
#include "gateway.h"
#include "progress.h"
#include "diagnostics.h"
#include "bearer.h"
#include "lwip/ip4.h"
#ifdef CONFIG_CHIPCELL_ETHERNET
#include "lwip/lwip_napt.h"
#include "lwip/dns.h"
#else
#include "page.h"
#include "lwip/udp.h"
#include "local_dns.h"
#endif
#include "lwip/tcpip.h"
#include "lwip/timeouts.h"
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
    unsigned read, write, mask;
} queue;
// Only touch the low-rate packet storage once per IP datagram. Keep
// indices polled by the PHY in HP SRAM. Slots are written before publication.
static packet storage[2][2] __attribute__((section(".rtc.bss"), aligned(16)));
enum { ECHO, STREAM, DATAGRAM, LANES };
static queue tx = {.slot = storage[0], .mask = 1};
static queue rx[LANES] = {{.slot = storage[1], .mask = 1}};
static unsigned cursor, rejected[LANES], accepted[LANES];
static unsigned lane(unsigned proto)
{
    if (!rx[STREAM].slot)
        return ECHO;
    return proto == 6 ? STREAM : proto == 17 ? DATAGRAM : ECHO;
}
static struct netif lte;
static unsigned epoch, current, dns4;
static bool initialized;
static unsigned drops, injected, returned, sessions, offline;
#define LOAD(x) __atomic_load_n(&(x), __ATOMIC_ACQUIRE)
#define STORE(x, v) __atomic_store_n(&(x), (v), __ATOMIC_RELEASE)

#ifndef CONFIG_CHIPCELL_ETHERNET
static struct udp_pcb *resolver;
static unsigned questions, answers;

static void local_query(void *arg, struct udp_pcb *pcb, struct pbuf *b, const ip_addr_t *src, u16_t port)
{
    uint8_t msg[288];
    unsigned size = b->tot_len;
    if (IP_IS_V4(src) && ip4_addr_get_u32(ip_2_ip4(src)) == PP_HTONL(0xac100002) && port &&
        size <= sizeof msg && pbuf_copy_partial(b, msg, size, 0) == size) {
        size = local_answer(msg, size, sizeof msg);
        if (size) {
            questions++;
            struct pbuf *reply = pbuf_alloc(PBUF_TRANSPORT, size, PBUF_RAM);
            if (reply) {
                if (pbuf_take(reply, msg, size) == ERR_OK && udp_sendto(pcb, reply, src, port) == ERR_OK)
                    answers++;
                pbuf_free(reply);
            }
        }
    }
    pbuf_free(b);
}
#endif

static packet *reserve(queue *q, unsigned generation)
{
    if (!(generation & 1) || LOAD(q->write) - LOAD(q->read) > q->mask)
        return NULL;
    packet *p = &q->slot[LOAD(q->write) & q->mask];
    p->generation = generation;
    return p;
}
static packet *front(queue *q, unsigned generation)
{
    while (LOAD(q->read) != LOAD(q->write)) {
        if (generation && generation != LOAD(epoch))
            return NULL;
        packet *p = &q->slot[LOAD(q->read) & q->mask];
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
    for (unsigned i = 0; i < LANES; i++)
        if (LOAD(rx[i].read) != LOAD(rx[i].write))
            return true;
    return false;
}
unsigned gateway_down(uint8_t *ip)
{
    // Packet boundaries only. TCP packets share one FIFO to preserve order.
    static const uint8_t turns[] = {STREAM, ECHO, STREAM, DATAGRAM};
    unsigned generation = LOAD(epoch);
    for (unsigned i = 0; i < sizeof turns; i++) {
        queue *q = &rx[turns[cursor]];
        cursor = (cursor + 1) % sizeof turns;
        packet *p = front(q, generation);
        if (p) {
            unsigned size = p->size;
            memcpy(ip, p->bytes, size);
            STORE(q->read, LOAD(q->read) + 1);
            return size;
        }
    }
    return 0;
}
void gateway_session(bool active)
{
    unsigned g = LOAD(epoch);
    if ((g & 1) != active)
        STORE(epoch, g + 1);
    if (!active)
        for (unsigned i = 0; i < LANES; i++)
            (void)front(&rx[i], 0);
}
uint32_t gateway_dns(void)
{
    return LOAD(dns4);
}

static err_t output(struct netif *iface, struct pbuf *b, const ip4_addr_t *dst)
{
    unsigned id = lane(pbuf_get_at(b, 9));
    queue *q = &rx[id];
    packet *p = reserve(q, current);
    if (!p || current != LOAD(epoch) || dst->addr != PP_HTONL(0xac100002) || b->tot_len > IP_MTU ||
        pbuf_copy_partial(b, p->bytes, b->tot_len, 0) != b->tot_len) {
        rejected[id]++;
        drops++;
        return ERR_BUF;
    }
    p->size = b->tot_len;
    STORE(q->write, LOAD(q->write) + 1);
    accepted[id]++;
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
    // The pinned IDF NAPT allocator asserts on OOM. Allow room for 64 entries.
    if (heap_caps_get_largest_free_block(MALLOC_CAP_8BIT) < 4096 ||
        !netif_add(&lte, &addr, &mask, &gw, NULL, configure, ip4_input))
        return false;
    netif_set_link_up(&lte);
    netif_set_up(&lte);
#ifdef CONFIG_CHIPCELL_ETHERNET
    if (!ip_napt_enable_netif(&lte, 1)) {
#else
    resolver = udp_new_ip_type(IPADDR_TYPE_V4);
    if (resolver) {
        udp_bind_netif(resolver, &lte);
        udp_recv(resolver, local_query, NULL);
    }
    if (!resolver || udp_bind(resolver, &lte.ip_addr, 53) != ERR_OK || !page_start(&lte)) {
        if (resolver)
            udp_remove(resolver);
        resolver = NULL;
#endif
        netif_remove(&lte);
        return false;
    }
    sessions++;
    reached(CELL_DATA_READY);
    return true;
}

static void deactivate(void)
{
    if (current & 1) {
#ifdef CONFIG_CHIPCELL_ETHERNET
        ip_napt_enable_netif(&lte, 0);
#else
        udp_remove(resolver);
        resolver = NULL;
        page_stop();
#endif
        netif_remove(&lte);
    }
    current = 0;
}

#ifdef CONFIG_CHIPCELL_ECHO_PROBE
#include "lwip/inet_chksum.h"
static unsigned probes, probe_epoch, next_probe, seq;
static void probe_phone(void)
{
    unsigned now = sys_now();
    if (current != probe_epoch) {
        probe_epoch = current;
        next_probe = now;
        seq = 0;
    }
    if (seq >= 12 || (int32_t)(now - next_probe) < 0 || gateway_pending())
        return;
    packet *p = reserve(&rx[ECHO], current);
    if (!p)
        return;
    uint8_t echo[28] = {0x45, 0, 0, 28, 0, 0, 0, 0, 64, 1, 0, 0, 172, 16, 0, 1,
                        172, 16, 0, 2, 8, 0, 0, 0, 0x43, 0x43, 0, ++seq};
    uint16_t sum = inet_chksum(echo, 20);
    memcpy(echo + 10, &sum, 2);
    sum = inet_chksum(echo + 20, 8);
    memcpy(echo + 22, &sum, 2);
    p->size = sizeof echo;
    memcpy(p->bytes, echo, sizeof echo);
    STORE(rx[ECHO].write, LOAD(rx[ECHO].write) + 1);
    probes++;
    next_probe = now + 5000;
}
#endif

static void pump(void *unused)
{
#ifdef CONFIG_CHIPCELL_ETHERNET
    // DHCP can finish between the end of rehearsal and Attach Accept.
    const ip_addr_t *server = dns_getserver(0);
    STORE(dns4, server && IP_IS_V4(server) ? ip4_addr_get_u32(ip_2_ip4(server)) : 0);
#endif
    unsigned g = LOAD(epoch);
    if (g != current) {
        deactivate();
        if (!(g & 1) || activate())
            current = g;
        else
            offline++;
    }
    if (current & 1) {
#ifdef CONFIG_CHIPCELL_ECHO_PROBE
        probe_phone();
#endif
        packet *s = front(&tx, current);
        if (s && current == LOAD(epoch)) {
            reached(CELL_IPV4);
            // Always reserve Ethernet headroom, even for a local ICMP echo.
            bool local = !memcmp(s->bytes + 16, "\xac\x10\0\1", 4);
#ifdef CONFIG_CHIPCELL_ETHERNET
            struct netif *wan = netif_default;
            bool ready =
                wan && wan != &lte && netif_is_up(wan) && netif_is_link_up(wan) &&
                !ip4_addr_isany(netif_ip4_addr(wan)) &&
                !ip4_addr_net_eq(netif_ip4_addr(wan), netif_ip4_addr(&lte), netif_ip4_netmask(wan));
            if (local || ready) {
#else
            // Never route the phone's background traffic in local mode.
            if (local) {
                // bearer.c accepts only IPv4 with a 20-byte header. Report
                // local web attempts before lwIP, never inspect the payload.
                const uint8_t *ip = s->bytes;
                unsigned port = s->size >= 24 ? (ip[22] << 8) | ip[23] : 0;
                bool syn = s->size >= 40 && ip[9] == 6 && (ip[33] & 0x12) == 0x02;
                if (syn && port == 80)
                    reached(CELL_HTTP_SYN);
                if (port == 443 && (syn || (s->size >= 28 && ip[9] == 17)))
                    reached(CELL_HTTPS_ATTEMPT);
#endif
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
#ifdef CONFIG_SPIRAM
        // One allocation, owned for the firmware lifetime. With no external
        // memory, keep the original two-slot FIFO for all protocols.
        if (!rx[STREAM].slot) {
            packet *extra = heap_caps_malloc(20 * sizeof(packet), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (extra) {
                // Absorb a short SYN/ACK, payload, FIN burst without
                // extending a saturated FIFO indefinitely.
                rx[STREAM] = (queue){.slot = extra, .mask = 15};
                rx[DATAGRAM] = (queue){.slot = extra + 16, .mask = 3};
            }
        }
#endif
#ifndef CONFIG_CHIPCELL_ETHERNET
        STORE(dns4, PP_HTONL(0xac100001));
#endif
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
#ifdef CONFIG_CHIPCELL_ECHO_PROBE
    printf("PROBE sent=%u\n", probes);
#endif
    deactivate();
#ifndef CONFIG_CHIPCELL_ETHERNET
    printf("LOCAL_DNS queries=%u replies=%u\n", questions, answers);
    page_report();
#endif
    initialized = false;
    CELL_DETAIL("EGRESS lanes=%u icmp=%u/%u tcp=%u/%u udp=%u/%u\n", rx[STREAM].slot ? LANES : 1,
           accepted[ECHO], rejected[ECHO], accepted[STREAM], rejected[STREAM],
           accepted[DATAGRAM], rejected[DATAGRAM]);
    printf("GATEWAY sessions=%u input=%u output=%u dropped=%u offline=%u dns=%u\n", sessions, injected,
           returned, drops, offline, LOAD(dns4) != 0);
}
void gateway_report(void)
{
    if (initialized)
        tcpip_callback_wait(report, NULL);
}
