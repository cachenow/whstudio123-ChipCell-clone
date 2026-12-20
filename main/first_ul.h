// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdbool.h>
#include <stdint.h>

// TS 36.321 6.1.2, 6.1.3.1 and 6.2.1. One fixed-size UL-SCH block,
// on SRB1, SRB2 or DRB1. Consume CEs before an optional SDU.
// Only metadata survives the call. Never log or retain subscriber data.
typedef struct {
    unsigned bsr, group, index, sdu_bytes, offset, lcid, first_amd, drb_bsr;
} first_ul;

static inline bool parse_block(const uint8_t *mac, unsigned size, first_ul *out)
{
    unsigned lcid = 0;
    unsigned hdr = 0, ce = 0, bsr_at = 0, bsr_size = 0, len = 0;
    bool sdu = false, phr = false;
    for (;;) {
        if (hdr + ce >= size)
            return false;
        unsigned h = mac[hdr++], id = h & 31;
        bool more = h & 32;
        if (h & 0xc0)
            return false;
        if (id == 31) {
            if (more && (hdr > 2 || ce || sdu))
                return false;
        } else if ((id == 1 || id == 2 || id == 3) && !sdu) {
            sdu = true;
            lcid = id;
            if (more) {
                if (hdr >= size || !mac[hdr] || mac[hdr] > size)
                    return false;
                len = mac[hdr++];
            }
        } else if (id == 26 && !phr && !sdu) {
            phr = true;
            ce++;
        } else if (id >= 28 && id <= 30 && !bsr_size && !sdu) {
            bsr_at = ce;
            bsr_size = id == 30 ? 3 : 1;
            ce += bsr_size;
        } else
            return false;
        if (!more) {
            if (hdr + ce > size)
                return false;
            if (sdu && !len)
                len = size - hdr - ce;
            if (hdr + ce + len > size || (id != 31 && hdr + ce + len != size))
                return false;
            break;
        }
    }
    first_ul parsed = {0};
    if (bsr_size) {
        unsigned b = mac[hdr + bsr_at];
        // For long BSR extract both LCG0 (SRB) and LCG1 (DRB).
        parsed.bsr = 1;
        parsed.group = bsr_size == 3 ? 0 : b >> 6;
        parsed.index = bsr_size == 3 ? b >> 2 : b & 63;
        parsed.drb_bsr = bsr_size == 3 ? ((b & 3) << 4) | (mac[hdr + bsr_at + 1] >> 4)
                                       : (parsed.group == 1 ? parsed.index : 0);
    }
    if (sdu) {
        if (len < 2)
            return false;
        const uint8_t *rlc = mac + hdr + ce;
        parsed.sdu_bytes = len;
        parsed.lcid = lcid;
        parsed.offset = hdr + ce;
        // AMD, RF=0, FI starts at an SDU boundary, E=0, SN=0.
        // The first PDCP control-plane PDU has sequence number zero.
        parsed.first_amd = len >= 3 && (rlc[0] & 0xd7) == 0x80 && !rlc[1] && !rlc[2];
    }
    *out = parsed;
    return true;
}

static inline bool first_ul_parse(const uint8_t mac[7], first_ul *out)
{
    return parse_block(mac, 7, out);
}
