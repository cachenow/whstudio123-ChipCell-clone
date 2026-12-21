// SPDX-License-Identifier: GPL-3.0-or-later
#include "page.h"
#include "progress.h"
#include "lwip/tcp.h"
#include <stdio.h>
#include <string.h>

// One response, no external assets or separate web task. lwIP can retain
// pointers to this immutable string until every byte is acknowledged.
#define BODY "<!doctype html><meta name=viewport content=\"width=device-width\">" \
             "<title>ChipCell</title><h1>Welcome to ChipCell.</h1>" \
             "<p>This page came over LTE from one ESP32-S31.</p>" \
             "<svg width=112 height=112 viewBox='0 0 64 64' role=img aria-label=ChipCell>" \
             "<path stroke='#030d3b' stroke-width='6' stroke-linecap='round' d='M20 6v52M32 6v52M44 6v52M5 20h54M5 32h54M5 44h54'/>" \
             "<rect x='8' y='9' width='48' height='46' rx='8' fill='#030d3b'/>" \
             "<path fill='white' d='M45 17l-4 4H26l-6 6v10l6 6h15l4 4-4 4H23L12 40V24l11-11h18z'/>" \
             "<circle cx='33' cy='32' r='4' fill='#34f7ad'/>" \
             "<path stroke='#34f7ad' stroke-width='4' fill='none' d='M39 25a9 9 0 0 1 0 14M45 21a15 15 0 0 1 0 22'/>" \
             "</svg>"
#define OK "HTTP/1.0 200 OK\r\nContent-Type: text/html\r\nCache-Control: no-store\r\n" \
           "Content-Length: 660\r\nConnection: close\r\n\r\n"
_Static_assert(sizeof(BODY) - 1 == 660, "Update HTTP Content-Length");
static const char page[] = OK BODY;
static const char missing[] = "HTTP/1.0 404 Not Found\r\nContent-Length: 0\r\n\r\n";
static const char bad[] = "HTTP/1.0 400 Bad Request\r\nContent-Length: 0\r\n\r\n";

typedef struct {
    struct tcp_pcb *pcb;
    unsigned bytes, tail;
    char line[18];
} client;
static client clients[3];
static struct tcp_pcb *listener;
static unsigned gets, heads, errors, timeouts;

static void release(void *arg, err_t err)
{
    ((client *)arg)->pcb = NULL;
}

static err_t cancel(struct tcp_pcb *pcb)
{
    tcp_abort(pcb);
    return ERR_ABRT;
}

static err_t expire(void *arg, struct tcp_pcb *pcb)
{
    timeouts++;
    return cancel(pcb);
}

static err_t finish(client *c, const char *response, unsigned len)
{
    struct tcp_pcb *pcb = c->pcb;
    if (len && tcp_write(pcb, response, len, 0) != ERR_OK)
        return cancel(pcb);
    tcp_recv(pcb, NULL);
    tcp_poll(pcb, NULL, 0);
    tcp_err(pcb, NULL);
    tcp_arg(pcb, NULL);
    c->pcb = NULL;
    // A client may half-close with its last request bytes. In CLOSE_WAIT
    // lwIP charges FIN one byte of receive window until this callback
    // returns. All payload was credited by tcp_recved() already. The
    // normal close would mistake that FIN for unread data and send RST.
    err_t err = len && pcb->state == CLOSE_WAIT ? tcp_close_ext(pcb, 0) : tcp_close(pcb);
    return err == ERR_OK ? ERR_OK : cancel(pcb);
}

static err_t receive(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err)
{
    client *c = arg;
    if (!p)
        return finish(c, NULL, 0);
    bool end = false;
    // Read the request line and CRLF terminator across arbitrary TCP and
    // pbuf boundaries. Never store cookies, headers or the entire request.
    for (struct pbuf *b = p; b && !end && c->bytes < 4096; b = b->next) {
        const unsigned char *s = b->payload;
        for (unsigned i = 0; i < b->len && c->bytes < 4096; i++) {
            if (c->bytes < sizeof c->line)
                c->line[c->bytes] = s[i];
            c->bytes++;
            c->tail = (c->tail << 8) | s[i];
            if (c->tail == 0x0d0a0d0a) {
                end = true;
                break;
            }
        }
    }
    tcp_recved(pcb, p->tot_len);
    pbuf_free(p);
    if (!end && c->bytes < 4096)
        return ERR_OK;
    if (!end || err != ERR_OK) {
        errors++;
        return finish(c, bad, sizeof bad - 1);
    }
    bool head = !memcmp(c->line, "HEAD / HTTP/1.", 14);
    if (!head && memcmp(c->line, "GET / HTTP/1.", 13))
        return finish(c, missing, sizeof missing - 1);
    const char *v = c->line + (head ? 14 : 13);
    if ((v[0] != '0' && v[0] != '1') || v[1] != '\r' || v[2] != '\n') {
        errors++;
        return finish(c, bad, sizeof bad - 1);
    }
    if (head)
        heads++;
    else {
        gets++;
        reached(CELL_HTTP_GET);
    }
    return finish(c, page, head ? sizeof(OK) - 1 : sizeof page - 1);
}

static err_t accept_client(void *arg, struct tcp_pcb *pcb, err_t err)
{
    if (!pcb)
        return ERR_MEM;
    reached(CELL_HTTP_CONNECTED);
    for (unsigned i = 0; i < sizeof clients / sizeof *clients; i++) {
        client *c = &clients[i];
        if (c->pcb)
            continue;
        *c = (client){.pcb = pcb};
        tcp_arg(pcb, c);
        tcp_err(pcb, release);
        tcp_recv(pcb, receive);
        tcp_poll(pcb, expire, 20); // 10 seconds for the request headers
        return ERR_OK;
    }
    return cancel(pcb);
}

bool page_start(struct netif *lte)
{
    struct tcp_pcb *pcb = tcp_new_ip_type(IPADDR_TYPE_V4);
    if (!pcb)
        return false;
#if SO_REUSE
    ip_set_option(pcb, SOF_REUSEADDR);
#endif
    tcp_bind_netif(pcb, lte);
    if (tcp_bind(pcb, &lte->ip_addr, 80) == ERR_OK)
        listener = tcp_listen_with_backlog(pcb, 3);
    if (!listener) {
        tcp_close(pcb);
        return false;
    }
    tcp_accept(listener, accept_client);
    return true;
}

void page_stop(void)
{
    if (listener)
        tcp_close(listener);
    listener = NULL;
    // netif_remove aborts remaining TCP connections and calls release().
}

void page_report(void)
{
    printf("HTTP get=%u head=%u bad=%u timeout=%u\n", gets, heads, errors, timeouts);
}
