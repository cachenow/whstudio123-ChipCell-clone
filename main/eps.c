// SPDX-License-Identifier: GPL-3.0-or-later
#include "eps.h"
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif
#ifdef CONFIG_CHIPCELL_IP
#include "gateway.h"
#endif
#include "eps_crypto.h"
#include <string.h>

void eps_wipe(void *p, unsigned n)
{
    volatile uint8_t *b = p;
    while (n--)
        *b++ = 0;
}
static bool equal(const uint8_t *a, const uint8_t *b, unsigned n)
{
    volatile unsigned diff = 0;
    for (unsigned i = 0; i < n; i++)
        diff |= a[i] ^ b[i];
    return diff == 0;
}
// TS 35.206 Milenage f1, f2..f5 with OPc. TS 33.401 Annex A.
// Prepare vectors before the radio starts; never write SQN in a timed frame.
typedef struct {
    uint8_t t[16], x[16], y[16], ckik[32], asme[32], enb[32], key[32];
} workspace;
static bool generate(workspace *w, eps_vector *v, const eps_sim *s, uint64_t sqn, const uint8_t rand[16])
{
    const uint8_t *op = s->opc;
    memcpy(v->rand, rand, 16);
    for (int i = 0; i < 16; i++)
        w->x[i] = rand[i] ^ op[i];
    if (!eps_aes(s->k, w->x, w->t))
        return false;
    for (int i = 0; i < 6; i++)
        v->autn[i] = sqn >> (40 - 8 * i);
    v->autn[6] = 0x80;
    v->autn[7] = 0;
    for (int i = 0; i < 16; i++)
        w->x[i] = w->t[i] ^ op[(i + 8) % 16] ^ v->autn[i % 8];
    if (!eps_aes(s->k, w->x, w->y))
        return false;
    for (int i = 0; i < 8; i++)
        v->autn[8 + i] = w->y[i] ^ op[i];
    for (int j = 0; j < 3; j++) {
        for (int i = 0; i < 16; i++) {
            unsigned k = (i + 4 * j) % 16;
            w->x[i] = w->t[k] ^ op[k];
        }
        w->x[15] ^= 1 << j;
        if (!eps_aes(s->k, w->x, w->y))
            return false;
        for (int i = 0; i < 16; i++)
            w->y[i] ^= op[i];
        if (!j) {
            for (int i = 0; i < 6; i++)
                v->autn[i] ^= w->y[i];
            memcpy(v->res, w->y + 8, 8);
        } else
            memcpy(w->ckik + 16 * (j - 1), w->y, 16);
    }
    uint8_t net[14] = {0x10, 0x00, 0xf1, 0x10, 0, 3};
    memcpy(net + 6, v->autn, 6);
    net[13] = 6;
    if (!eps_mac(w->ckik, net, sizeof net, w->asme, true))
        return false;
    memcpy(v->asme, w->asme, 32);
    return true;
}
static bool derive(workspace *w, eps_vector *v, unsigned count, bool service)
{
    // The service procedure uses the authenticated NAS uplink COUNT.
    const uint8_t access[] = {0x11, count >> 24, count >> 16, count >> 8, count, 0, 4};
    if (!eps_mac(w->asme, access, sizeof access, w->enb, true))
        return false;
    uint8_t *keys[] = {v->enc, v->integ, v->rrc_enc, v->rrc_int, v->up_enc};
    for (unsigned i = service ? 2 : 0; i < 5; i++) {
        uint8_t d[] = {0x15, i + 1, 0, 1, 2, 0, 1};
        if (!eps_mac(i < 2 ? w->asme : w->enb, d, sizeof d, w->key, true))
            return false;
        memcpy(keys[i], w->key + 16, 16);
    }
    return true;
}
bool eps_generate(eps_vector *v, const eps_sim *s, uint64_t sqn, const uint8_t rand[16])
{
    workspace w;
    bool ok = sqn < (1ULL << 48) && generate(&w, v, s, sqn, rand) && derive(&w, v, 0, false);
    eps_wipe(&w, sizeof w);
    if (!ok)
        eps_wipe(v, sizeof *v);
    return ok;
}
// The initial exchange has fewer than 32 messages. COUNT never wraps.
// EIA2 authenticates NAS ciphertext but PDCP plaintext including the header.
static bool protect(const uint8_t *key, unsigned count, unsigned bearer, bool dl, uint8_t *p, unsigned n,
                    uint8_t *tag)
{
    uint8_t input[8 + 112] = {0, 0, 0, count, (bearer << 3) | (dl << 2)}, mac[16];
    if (n > 112)
        return false;
    memcpy(input + 8, p, n);
    bool ok = eps_mac(key, input, n + 8, mac, false);
    if (ok && dl)
        memcpy(tag, mac, 4);
    if (ok && !dl)
        ok = equal(mac, tag, 4);
    eps_wipe(input, sizeof input);
    eps_wipe(mac, sizeof mac);
    return ok;
}
static bool cipher(const uint8_t *key, unsigned count, unsigned bearer, bool dl, uint8_t *p, unsigned n)
{
    uint8_t ctr[16] = {0, 0, 0, count, (bearer << 3) | (dl << 2)}, stream[16];
    bool ok = true;
    for (unsigned i = 0; i < n; i++) {
        if (!(i % 16)) {
            ctr[15] = i / 16;
            if (!eps_aes(key, ctr, stream)) {
                ok = false;
                break;
            }
        }
        p[i] ^= stream[i % 16];
    }
    eps_wipe(stream, sizeof stream);
    return ok;
}

// TS 36.331 DLInformationTransfer and RRCConnectionReconfiguration-r8.
// NAS starts at bit 21 or 29. The fixed RRC message configures
// SRB2 and DRB1 (EBI 5, LCID 3, UM 10 bit, PDCP 7 bit, LCG1).
static bool send_rrc(eps_context *c, eps_packet *out, const uint8_t *nas, unsigned len)
{
    uint8_t *p = out->p;
    unsigned n = 1;
    bool secure = c->stage >= EPS_AS;
    p[0] = c->dl;
    if (c->stage == EPS_AS) {
        const uint8_t smc[] = {0x32, 0x02, 0x20};
        memcpy(p + n, smc, 3);
        n += 3;
    } else if (c->stage == EPS_RECONFIG && c->resuming) {
        // Same SRB2/DRB1 and infinite discard timer, no second Attach Accept.
        const uint8_t cfg[] = {0x24, 0x02, 0x30, 0x3e, 0x0f, 0xa8, 0x17, 0x87, 0x50, 0x70, 0xe5};
        memcpy(p + n, cfg, sizeof cfg);
        n += sizeof cfg;
    } else {
        bool drb = c->stage == EPS_RECONFIG;
        p[n++] = drb ? 0x24 : 0x08;
        if (drb)
            p[n++] = 0x06;
        p[n++] = len >> 5;
        p[n] = len << 3;
        for (unsigned i = 0; i < len; i++) {
            p[n++] |= nas[i] >> 5;
            p[n] = nas[i] << 3;
        }
        if (drb) {
            // Add SRB2 and DRB1 in the same RRC procedure as the EPS
            // default bearer. PDCP discardTimer = infinity.
            p[n] |= 3;
            const uint8_t config[] = {0x03, 0xe0, 0xfa, 0x81, 0x78, 0x75, 0x07, 0x0e, 0x50};
            memcpy(p + n + 1, config, sizeof config);
            n += sizeof config;
        }
        n++;
    }
    memset(p + n, 0, 4);
    if (secure && !protect(c->keys.rrc_int, c->dl, 0, true, p, n, p + n))
        return false;
    if (c->stage >= EPS_RECONFIG && !cipher(c->keys.rrc_enc, c->dl, 0, true, p + 1, n + 3))
        return false;
    c->dl++;
    out->len = n + 4;
    return true;
}
void eps_remember(eps_registration *reg, const eps_context *c)
{
    if (c->stage != EPS_REGISTERED || c->resuming)
        return;
    memcpy(reg->asme, c->keys.asme, 32);
    memcpy(reg->integ, c->keys.integ, 16);
    reg->stmsi[0] = 1;
    memcpy(reg->stmsi + 1, c->keys.rand + 12, 4);
    reg->stmsi[1] &= 0x7f;
    reg->next = 2; // Security Mode Complete and Attach Complete
}

bool eps_service(eps_registration *reg, eps_context *c, const uint8_t request[6],
                 const uint8_t *nas, unsigned len, eps_packet *out)
{
    out->len = 0;
    if (!reg->next || c->stage != EPS_IDLE || len != 4 || nas[0] != 0xc7 ||
        (nas[1] >> 5) != 0 || (request[0] >> 4) != 4)
        return false;
    uint8_t id[5];
    for (unsigned i = 0; i < 5; ++i)
        id[i] = (request[i] << 4) | (request[i + 1] >> 4);
    if (!equal(id, reg->stmsi, 5))
        return false;
    // Reconstruct exactly one forward COUNT. Short MAC is the low 16
    // bits of EIA2. A replay or an unconfirmed request cannot start IP.
    unsigned count = reg->next + ((nas[1] - reg->next) & 31);
    if (count >= (1u << 24) || count - reg->next > 15)
        return false;
    uint8_t input[] = {count >> 24, count >> 16, count >> 8, count, 0, 0, 0, 0, nas[0], nas[1]};
    uint8_t mac[16];
    bool valid = eps_mac(reg->integ, input, sizeof input, mac, false) && equal(mac + 2, nas + 2, 2);
    eps_wipe(mac, sizeof mac);
    if (!valid)
        return false;
    reg->next = count + 1;
    workspace w;
    memcpy(w.asme, reg->asme, 32);
    eps_wipe(c, sizeof *c);
    c->stage = EPS_AS;
    c->resuming = true;
    c->ul = 1;
    bool ok = derive(&w, &c->keys, count, true) && send_rrc(c, out, NULL, 0);
    eps_wipe(&w, sizeof w);
    if (!ok)
        eps_wipe(c, sizeof *c);
    return ok;
}
static bool accept_request(eps_context *c, const uint8_t id[8], const uint8_t *p, unsigned n)
{
    // No cached security context. An old clear integrity envelope can only
    // initiate fresh AKA; it never restores a bearer or authenticates the UE.
    if (n >= 6 && p[0] == 0x17) {
        p += 6;
        n -= 6;
    }
    if (n < 21 || p[0] != 7 || p[1] != 0x41 || ((p[2] & 7) != 1 && (p[2] & 7) != 2))
        return false;
    c->combined = (p[2] & 7) == 2;
    // A local GUTI can select our sole test profile, never an arbitrary IMSI.
    const uint8_t local[] = {0xf6, 0, 0xf1, 0x10};
    if (!((p[3] == 8 && equal(id, p + 4, 8)) || (p[3] == 11 && !memcmp(p + 4, local, 4))))
        return false;
    unsigned off = 4 + p[3], cap = p[off++];
    if (n - off < 8 || cap < 2 || cap > n - off - 6 || !(p[off] & p[off + 1] & 0x20))
        return false;
    c->len = cap > 4 ? 4 : cap;
    memcpy(c->caps, p + off, c->len);
    if (c->len == 4)
        c->caps[3] &= 127;
    off += cap;
    unsigned esm = p[off] * 256u + p[off + 1];
    off += 2;
    if (esm < 4 || esm > n - off || p[off] != 2 || !p[off + 1] || p[off + 1] == 255 || p[off + 2] != 0xd0 ||
        ((p[off + 3] & 0x70) != 0x10 && (p[off + 3] & 0x70) != 0x30))
        return false;
    c->pti = p[off + 1];
    c->dual_stack = (p[off + 3] & 0x70) == 0x30;
    // MS network capability can supply the legacy GEA bits for the replay.
    off += esm;
    while (off < n) {
        unsigned ie = p[off++];
        if (ie & 128)
            continue;
        if (ie == 0x19 || ie == 0x52 || ie == 0x13 || ie == 0x5c) {
            off += ie == 0x19 ? 3 : ie == 0x5c ? 2 : 5;
            if (off > n)
                return false;
            continue;
        }
        if (off >= n)
            return false;
        unsigned bytes = p[off++];
        if (bytes > n - off)
            return false;
        if (ie == 0x31 && bytes >= 2) {
            c->caps[4] = ((p[off] & 128) >> 1) | ((p[off + 1] & 0x7e) >> 1);
            c->len = 5;
        }
        off += bytes;
    }
    return true;
}
bool eps_begin(eps_context *c, const uint8_t id[8], eps_vector *once, const uint8_t *p, unsigned n,
               eps_packet *out)
{
    eps_wipe(c, sizeof *c);
    out->len = 0;
    if (!accept_request(c, id, p, n))
        return false;
    c->keys = *once;
    eps_wipe(once, sizeof *once);
    uint8_t req[36] = {7, 0x52, 0};
    memcpy(req + 3, c->keys.rand, 16);
    req[19] = 16;
    memcpy(req + 20, c->keys.autn, 16);
    c->stage = EPS_AUTH;
    c->ul = 1;
    return send_rrc(c, out, req, sizeof req);
}
static bool send_nas(eps_context *c, eps_packet *out)
{
    bool accept = c->stage == EPS_RECONFIG;
    uint8_t nas[84] = {accept ? 0x27 : 0x37, 0, 0, 0, 0, accept, 7, 0x5d, 0x22, 0, c->len};
    unsigned n = 11 + c->len;
    if (!accept)
        memcpy(nas + 11, c->caps, c->len);
    else {
        // Single test subscriber, T3412=30 min, one TAI, default bearer/QCI9, fixed IPv4.
        const uint8_t body[] = {7,   0x42, 1,    0x3e,   6,    0, 0, 0xf1, 0x10, 0,   1,
                                0,   20,   0x52, c->pti, 0xc1, 1, 9, 8,    7,    'b', 'a',
                                'b', 'y',  'l',  't',    'e',  5, 1, 172,  16,   0,   2};
        memcpy(nas + 6, body, sizeof body);
        n = 6 + sizeof body;
        if (c->dual_stack) {
            nas[n++] = 0x58;
            nas[n++] = 50; // PDN type IPv4 only allowed
        }
#ifdef CONFIG_CHIPCELL_IP
        // PCO, IPv4 DNS server address (0x000d), network byte order.
        uint32_t dns = gateway_dns();
        if (dns) {
            const uint8_t pco[] = {0x27, 8, 0x80, 0, 13, 4};
            memcpy(nas + n, pco, sizeof pco);
            memcpy(nas + n + sizeof pco, &dns, 4);
            n += 10;
        }
#endif
        nas[6 + 12] = n - (6 + 13);
        // Allocate a new local temporary identity on successful AKA.
        // Single UE, MME group 1, MME code 1. Never restore an old key.
        const uint8_t guti[] = {0x50, 11, 0xf6, 0, 0xf1, 0x10, 0, 1, 1};
        memcpy(nas + n, guti, sizeof guti);
        n += sizeof guti;
        memcpy(nas + n, c->keys.rand + 12, 4);
        nas[n] &= 0x7f;
        n += 4;
        if (c->combined) {
            // Match srsEPC's combined lab registration. Use LAC=TAC
            // and the same temporary identity in both domains.
            nas[8] = 2;
            const uint8_t location[] = {0x13, 0, 0xf1, 0x10, 0, 1, 0x23, 5, 0xf4};
            memcpy(nas + n, location, sizeof location);
            n += sizeof location;
            memcpy(nas + n, nas + n - sizeof location - 4, 4);
            n += 4;
        }
        if (!cipher(c->keys.enc, 1, 0, true, nas + 6, n - 6))
            return false;
    }
    return protect(c->keys.integ, accept, 0, true, nas + 5, n - 5, nas + 1) && send_rrc(c, out, nas, n);
}

// Accept only the expected PDCP COUNT and matching transaction. No NAS
// success until both reconfiguration and the protected EBI 5 accept arrive.
static const char *last_failure = "none";
const char *eps_failure(void) { return last_failure; }
static bool fail_at(const char *site)
{
    last_failure = site;
    return false;
}
static bool receive(eps_context *c, unsigned lcid, uint8_t *p, unsigned n, eps_packet *out)
{
    bool srb2 = lcid == 2;
    unsigned count = srb2 ? 0 : c->ul;
    if ((lcid != 1 && !srb2) || (srb2 && c->stage != EPS_ACCEPT) || n < 7 || n > 112 || p[0] != count)
        return fail_at("pdcp_header");
    if (c->stage >= EPS_RECONFIG && !cipher(c->keys.rrc_enc, count, lcid - 1, false, p + 1, n - 1))
        return fail_at("pdcp_cipher");
    if (c->stage >= EPS_AS) {
        if (!protect(c->keys.rrc_int, count, lcid - 1, false, p, n - 4, p + n - 4))
            return fail_at("pdcp_integrity");
    } else if (memcmp(p + n - 4, "\0\0\0\0", 4))
        return fail_at("pdcp_trailer");
    if (!srb2)
        c->ul++;
    p++;
    n -= 5;
    if (c->stage == EPS_AS || c->stage == EPS_RECONFIG) {
        bool as = c->stage == EPS_AS;
        if (n != 2 || p[0] != (as ? 0x2a : 0x14) || p[1])
            return fail_at("rrc_complete");
        if (c->resuming) {
            c->stage = as ? EPS_RECONFIG : EPS_REGISTERED;
            return !as || send_rrc(c, out, NULL, 0);
        }
        c->stage = as ? EPS_RECONFIG : EPS_ACCEPT;
        return !as || send_nas(c, out);
    }
    if (n < 4 || p[0] != 0x48 || (p[1] & 0xf0) || (p[n - 1] & 31))
        return fail_at("ul_info");
    unsigned len = (p[1] << 3) | (p[2] >> 5);
    if (len + 3 != n)
        return fail_at("ul_length");
    for (unsigned i = 0; i < len; i++)
        p[i] = (p[i + 2] << 3) | (p[i + 3] >> 5);
    if (c->stage == EPS_AUTH) {
        // A UE with a previous context can send the fresh AKA response
        // under its old integrity-only envelope. Do not import that
        // context or its COUNT. Only a complete fresh challenge response
        // can advance to establishment of new NAS security.
        if (len == 17 && p[0] == 0x17) {
            p += 6;
            len -= 6;
        }
        if (len != 11 || p[0] != 7 || p[1] != 0x53 || p[2] != 8 || !equal(p + 3, c->keys.res, 8))
            return fail_at("auth_response");
        eps_wipe(c->keys.res, 8);
        c->stage = EPS_NAS;
        return send_nas(c, out);
    }
    bool final = c->stage == EPS_ACCEPT;
    if (len < 8 || p[0] != (final ? 0x27 : 0x47))
        return fail_at("nas_header");
    if (p[5] != final)
        return fail_at("nas_count");
    if (!protect(c->keys.integ, final, 0, false, p + 5, len - 5, p + 1))
        return fail_at("nas_integrity");
    if (!cipher(c->keys.enc, final, 0, false, p + 6, len - 6) || p[6] != 7)
        return fail_at("nas_cipher");
    if (!final) {
        if (len != 8 || p[7] != 0x5e)
            return fail_at("nas_complete");
        c->stage = EPS_AS;
        return send_rrc(c, out, NULL, 0);
    }
    if (len < 13 || p[7] != 0x43 || p[8] * 256u + p[9] != len - 10)
        return fail_at("attach_length");
    if (p[10] != 0x52 || p[12] != 0xc2)
        return fail_at("bearer_accept");
    // The PDN transaction has ended. The sole pending default bearer
    // is identified by EBI 5. Some UEs return "unassigned" in the ESM
    // accept. Reject a conflicting explicit PTI, including reserved 255.
    if (p[11] && p[11] != c->pti)
        return fail_at("bearer_pti");
    c->unassigned = !p[11];
    c->stage = EPS_REGISTERED;
    return true;
}
bool eps_next(eps_context *c, unsigned lcid, uint8_t *p, unsigned n, eps_packet *out)
{
    out->len = 0;
    if (c->stage == EPS_IDLE || c->stage == EPS_REGISTERED)
        return false;
    if (receive(c, lcid, p, n, out))
        return true;
    eps_wipe(c, sizeof *c);
    eps_wipe(out, sizeof *out);
    return false;
}
