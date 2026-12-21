// SPDX-License-Identifier: GPL-3.0-or-later
#include "bearer.h"
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif
#include "eps.h"
#include "eps_crypto.h"
#include "gateway.h"
#include <string.h>

// Two aligned IPv4 packets, with one octet immediately before the IP
// header for the PDCP SN. Neither RLC nor PDCP allocates per segment.
typedef struct {
    uint32_t count;
    unsigned sn, len;
    uint8_t pad[3], data[IP_MTU + 1];
} stream;
static stream ul, dl;
static uint8_t secret[16];
static unsigned sent, staged;
static bool connected, complete, has_prefix;
static uint8_t prefix[21];
static unsigned prefix_len;
bearer_stats drb_stats;

void drb_stop(void)
{
    if (connected)
        gateway_session(false);
    connected = complete = has_prefix = false;
    prefix_len = 0;
    eps_wipe(prefix, sizeof prefix);
    eps_wipe(secret, sizeof secret);
    eps_wipe(&ul, sizeof ul);
    eps_wipe(&dl, sizeof dl);
    sent = staged = 0;
}

void drb_start(const uint8_t key[16])
{
    drb_stop();
    memcpy(secret, key, sizeof secret);
    connected = true;
    gateway_session(true);
}

// TS 33.401. DRB1 has BEARER=0. Only the payload is ciphered.
// Never permit COUNT to wrap and reuse a keystream.
static bool cipher(stream *s, bool down)
{
    uint32_t c = s->count;
    if (c == UINT32_MAX)
        return false;
    uint8_t ctr[16] = {c >> 24, c >> 16, c >> 8, c, down ? 4 : 0};
    return eps_ctr(secret, ctr, s->data + 1, s->len - 1);
}

static bool ipv4(const uint8_t *p, unsigned n, bool down)
{
    if (n < 20 || n > IP_MTU || p[0] != 0x45 || p[2] * 256u + p[3] != n || (p[6] & 0xbf) || p[7] || !p[8])
        return false;
    const uint8_t *peer = p + (down ? 16 : 12);
    if (memcmp(peer, "\xac\x10\0\2", 4))
        return false;
    unsigned check = 0;
    for (unsigned i = 0; i < 20; i += 2)
        check += p[i] * 256u + p[i + 1];
    if ((check & 65535) + (check >> 16) != 65535)
        return false;
    if (p[9] == 6)
        return n >= 40 && p[32] >= 0x50 && 20u + (p[32] >> 4) * 4u <= n;
    if (p[9] == 17)
        return n >= 28 && p[24] * 256u + p[25] == n - 20;
#ifdef CONFIG_CHIPCELL_ECHO_PROBE
    if (!down && n == 28 && p[9] == 1 && !memcmp(p + 16, "\xac\x10\0\1\0\0", 6) &&
        p[24] == 0x43 && p[25] == 0x43)
        return true;
#endif
    return p[9] == 1 && n >= 28 && (down || (p[20] == 8 && !p[21]));
}

// UM, TS 36.322. At most 23 data octets fit a grant. One LI can
// terminate an SDU and start another. A whole IP packet cannot fit.
// Deliver after publishing the PHICH decision, retaining the next SDU prefix.
bool drb_receive(const first_ul *m, const uint8_t *mac, unsigned size)
{
    if (!connected || complete)
        return false;
    bool more = m->drb_bsr > 0;
    if (m->lcid != DRB_LCID)
        return more || ul.len != 0;
    unsigned n = m->sdu_bytes;
    if (n < 3 || size > 26 || n >= size || m->offset > size - n)
        goto invalid;
    const uint8_t *p = mac + m->offset;
    unsigned sn = ((p[0] & 3u) << 8) | p[1];
    unsigned distance = (sn - ul.sn) & 1023;
    if (distance >= 512) {
        drb_stats.duplicates++;
        return more || ul.len != 0;
    }
    if (distance) {
        drb_stats.gaps += distance;
        ul.len = 0;
    }
    ul.sn = (sn + 1) & 1023;
    bool continuation = p[0] & 16, partial = p[0] & 8;
    if (p[0] & 0xe0)
        goto invalid;
    if (!continuation)
        ul.len = 0;
    if (continuation && !ul.len && !(p[0] & 4)) {
        drb_stats.dropped++;
        return partial || more;
    }
    n -= 2;
    has_prefix = false;
    if (p[0] & 4) {
        if (n < 4 || (p[2] & 128) || (p[3] & 15) || !partial)
            goto invalid;
        unsigned li = (p[2] << 4) | (p[3] >> 4);
        if (!li || li >= n - 2)
            goto invalid;
        prefix_len = n - 2 - li;
        if (continuation && !ul.len) {
            memcpy(ul.data, p + 4 + li, prefix_len);
            ul.len = prefix_len;
            return true;
        }
        memcpy(prefix, p + 4 + li, prefix_len);
        has_prefix = more = true;
        partial = false;
        p += 2;
        n = li;
    }
    if (n > sizeof ul.data - ul.len)
        goto invalid;
    memcpy(ul.data + ul.len, p + 2, n);
    ul.len += n;
    complete = !partial;
    return partial || more;
invalid:
    ul.len = 0;
    drb_stats.invalid++;
    return more;
}

void drb_deliver(void)
{
    if (!complete)
        return;
    complete = false;
    // In-order delivery. Reject stale values across the 7-bit SN wrap.
    unsigned gap = (ul.data[0] - ul.count) & 127;
    if (ul.len < 21 || !(ul.data[0] & 128) || gap >= 64 || gap >= UINT32_MAX - ul.count) {
        drb_stats.invalid++;
    } else {
        uint32_t old = ul.count;
        ul.count += gap;
        if (!cipher(&ul, false) || !ipv4(ul.data + 1, ul.len - 1, false)) {
            ul.count = old;
            drb_stats.invalid++;
        } else {
            ul.count++;
            if (gateway_up(ul.data + 1, ul.len - 1)) {
                drb_stats.up++;
                drb_stats.bytes_up += ul.len - 1;
            } else
                drb_stats.dropped++;
        }
    }
    ul.len = has_prefix ? prefix_len : 0;
    if (has_prefix)
        memcpy(ul.data, prefix, prefix_len);
}

bool drb_pending(void)
{
    return connected && (dl.len || gateway_pending());
}
bool drb_fragment(uint8_t mac[DRB_TB])
{
    if (!connected)
        return false;
    if (!dl.len) {
        unsigned n = gateway_down(dl.data + 1);
        if (!n)
            return false;
        dl.len = n + 1;
        dl.data[0] = 128 | (dl.count & 127);
        if (!ipv4(dl.data + 1, n, true) || !cipher(&dl, true)) {
            dl.len = 0;
            drb_stats.invalid++;
            return false;
        }
        dl.count++;
    }
    unsigned left = dl.len - sent;
    staged = left < DRB_PAYLOAD ? left : DRB_PAYLOAD;
    unsigned j = 0;
    memset(mac, 0, DRB_TB);
    if (staged < DRB_PAYLOAD - 2) {
        mac[j++] = 32 | DRB_LCID;
        // A padding subheader follows this SDU. LTE MAC needs the
        // long F/L form from 128 bytes, including the RLC header.
        unsigned length = staged + 2;
        if (length >= 128)
            mac[j++] = 0x80 | (length >> 8);
        mac[j++] = (uint8_t)length;
        mac[j++] = 31;
    } else {
        while (j < DRB_PAYLOAD - staged)
            mac[j++] = 63;
        mac[j++] = DRB_LCID;
    }
    mac[j++] = (sent ? 16 : 0) | (left > staged ? 8 : 0) | (dl.sn >> 8);
    mac[j++] = dl.sn;
    memcpy(mac + j, dl.data + sent, staged);
    return true;
}
void drb_commit(void)
{
    if (!staged)
        return;
    dl.sn = (dl.sn + 1) & 1023;
    sent += staged;
    staged = 0;
    if (sent == dl.len) {
        drb_stats.down++;
        drb_stats.bytes_down += sent - 1;
        sent = dl.len = 0;
    }
}
