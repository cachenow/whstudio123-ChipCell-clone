// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdbool.h>
#include <stdint.h>

// TS 36.321 5.1.4, 6.1.5, 6.2.3. A single RAPID and a six-octet RAR.
// For this SIB2 there is one occasion (t_id=3, f_id=0). The ten-subframe
// window opens at SF6. SF9 is an ordinary downlink subframe in TDD config 1.
enum { RAR_RNTI = 1 + 3, RAR_SF = 9, RAR_BYTES = 7, RAR_LAB_CRNTI = 0x1234 };

static inline bool rar_prepare(uint8_t pdu[RAR_BYTES], unsigned rapid, unsigned ta, unsigned crnti)
{
    if (rapid >= 64 || ta > 1282 || !crnti || crnti > 0xfff3)
        return false;
    // TS 36.213 6.2. Msg3 occupies three central PRBs at MCS 0
    // (56 bits). Hopping, UL delay and CQI request are all disabled.
    const unsigned riv = 25 * (3 - 1) + 11;
    const unsigned grant = (riv << 9) | (3u << 2);
    pdu[0] = 0x40 | rapid;
    pdu[1] = ta >> 4;
    pdu[2] = ((ta & 15) << 4) | (grant >> 16);
    pdu[3] = grant >> 8;
    pdu[4] = grant & 255;
    pdu[5] = crnti >> 8;
    pdu[6] = crnti & 255;
    return true;
}
