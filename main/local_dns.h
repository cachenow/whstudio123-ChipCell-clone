// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

// One lab name, no recursion, no forwarding, no query log. Reply only
// to a single uncompressed IN question. Strip EDNS from the response.
static inline unsigned local_answer(uint8_t *msg, unsigned length, unsigned capacity)
{
    if (length < 17 || length > capacity || (msg[2] & 0xfa) || msg[4] || msg[5] != 1 ||
        msg[6] || msg[7] || msg[8] || msg[9])
        return 0;
    unsigned at = 12;
    while (at < length && msg[at]) {
        unsigned n = msg[at++];
        if (n > 63 || n > length - at)
            return 0;
        at += n;
    }
    if (at >= 12 + 255 || at + 5 > length || msg[at + 3] || msg[at + 4] != 1)
        return 0;
    static const uint8_t name[] = "\010chipcell\004test";
    bool ours = at + 1 == 12 + sizeof name;
    for (unsigned i = 0; ours && i < sizeof name; i++) {
        uint8_t b = msg[12 + i];
        if (b >= 'A' && b <= 'Z')
            b += 'a' - 'A';
        ours = b == name[i];
    }
    bool ipv4 = !msg[at + 1] && msg[at + 2] == 1;
    msg[2] = 0x80 | (msg[2] & 1) | (ours ? 4 : 0);
    msg[3] = ours ? 0 : 5; // NOERROR or REFUSED for non-local questions
    msg[10] = msg[11] = 0;
    at += 5;
    if (ours && ipv4) {
        static const uint8_t a[] = {0xc0, 12, 0, 1, 0, 1, 0, 0, 0, 30, 0, 4, 172, 16, 0, 1};
        if (capacity - at < sizeof a)
            return 0;
        msg[7] = 1;
        memcpy(msg + at, a, sizeof a);
        at += sizeof a;
    }
    return at;
}
