// SPDX-License-Identifier: GPL-3.0-or-later
#include "connection.h"
#include <string.h>

void connection_clear(connection_rx *r)
{
    volatile uint8_t *p = r->data;
    for (unsigned i = 0; i < r->bytes; i++)
        p[i] = 0;
    r->bytes = r->sn = 0;
}

// TS 36.331 unaligned PER, UL-DCCH c1 RRCConnectionSetupComplete-r8.
// Decode the root NAS field only. Later non-critical extensions remain opaque.
typedef struct {
    const uint8_t *data;
    unsigned pos, end;
    bool bad;
} reader;
static unsigned take(reader *b, unsigned n)
{
    if (n > b->end - b->pos) {
        b->bad = true;
        return 0;
    }
    unsigned v = 0;
    while (n--) {
        unsigned k = b->pos++;
        v = v * 2 + ((b->data[k / 8] >> (7 - k % 8)) & 1);
    }
    return v;
}
static bool digits(reader *b, unsigned n)
{
    while (n--)
        if (take(b, 4) > 9)
            return false;
    return !b->bad;
}
// Check the mandatory LV containers of an unprotected EMM Attach Request.
// Do not interpret identity contents or authenticate this message here.
static bool attach_request(const uint8_t *p, unsigned n)
{
    if (n >= 6 && p[0] == 0x17) {
        p += 6;
        n -= 6;
    }
    if (n < 4 || p[0] != 7 || p[1] != 0x41)
        return false;
    unsigned pos = 3;
    for (unsigned i = 0; i < 2; i++) {
        if (pos >= n)
            return false;
        unsigned size = p[pos++];
        if (size < (i ? 2u : 1u) || size > n - pos)
            return false;
        pos += size;
    }
    if (n - pos < 2)
        return false;
    unsigned esm = p[pos] * 256u + p[pos + 1];
    return esm >= 3 && esm <= n - pos - 2;
}
static bool unpack(connection_rx *r, setup_complete *out)
{
    // Initial control-plane PDCP SN=0 with four zero MAC-I octets.
    if (r->bytes < 9 || r->data[0] || memcmp(r->data + r->bytes - 4, "\0\0\0\0", 4))
        return false;
    reader b = {r->data + 1, 0, 8u * (r->bytes - 5u), false};
    if (take(&b, 5) != 4 || take(&b, 2) != 0 || take(&b, 3) != 0)
        return false;
    bool registered = take(&b, 1), extensions = take(&b, 1);
    if (take(&b, 3) != 0)
        return false; // SIB1 advertises one PLMN.
    if (registered) {
        if (take(&b, 1)) {
            if (take(&b, 1) && !digits(&b, 3))
                return false;
            unsigned count = 2 + take(&b, 1);
            if (!digits(&b, count))
                return false;
        }
        take(&b, 24); // MME group and code
    }
    unsigned n = take(&b, 8);
    if (n & 128) {
        if (n & 64)
            return false;
        n = ((n & 63) << 8) | take(&b, 8);
        if (n < 128)
            return false;
    }
    if (b.bad || !n || n > (b.end - b.pos) / 8)
        return false;
    // The output always trails the bit reader by several bytes.
    for (unsigned i = 0; i < n; i++)
        r->data[i] = take(&b, 8);
    unsigned remain = b.end - b.pos;
    if (extensions ? remain < 2 : (remain >= 8 || take(&b, remain) != 0))
        return false;
    *out = (setup_complete){n, r->data, attach_request(r->data, n)};
    return true;
}
enum segment_result connection_push(connection_rx *r, const first_ul *m, const uint8_t mac[7],
                                    setup_complete *out)
{
    *out = (setup_complete){0};
    if (m->lcid > 2)
        return SEG_INVALID;
    if (!m->sdu_bytes)
        return SEG_MORE;
    if (m->sdu_bytes < 2 || m->sdu_bytes > 6 || m->offset > 7 - m->sdu_bytes)
        return SEG_INVALID;
    const uint8_t *p = mac + m->offset;
    if (r->raw && !(p[0] & 128))
        return SEG_MORE; // Peer RLC STATUS.
    if ((!r->raw && m->lcid != 1) || (r->lcid && r->lcid != m->lcid))
        return SEG_INVALID;
    r->lcid = m->lcid;
    // AMD PDU, no resegmentation or length indicators. Poll is independent of FI.
    if (m->sdu_bytes < 3 || (p[0] & 0xc4) != 0x80)
        return SEG_INVALID;
    unsigned sn = ((p[0] & 3) << 8) | p[1];
    if (sn < r->sn)
        return SEG_DUPLICATE;
    if (sn != r->sn)
        return SEG_GAP;
    if (!!(p[0] & 16) != !!r->bytes)
        return SEG_INVALID;
    unsigned n = m->sdu_bytes - 2;
    if (n > sizeof r->data - r->bytes)
        return SEG_LIMIT;
    memcpy(r->data + r->bytes, p + 2, n);
    r->bytes += n;
    r->sn++;
    if (p[0] & 8)
        return SEG_MORE;
    if (r->raw)
        return SEG_COMPLETE;
    return unpack(r, out) ? SEG_COMPLETE : SEG_INVALID;
}
