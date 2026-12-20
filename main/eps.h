// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdbool.h>
#include <stdint.h>

// One fixed PLMN (001-01), one provisioned laboratory subscriber.
typedef struct {
    uint8_t identity[8], k[16], opc[16];
    uint64_t sqn;
} eps_sim;
typedef struct {
    uint8_t rand[16], autn[16], res[8], enc[16], integ[16], rrc_enc[16], rrc_int[16], up_enc[16];
    uint8_t asme[32];
} eps_vector;
// One live EPS registration, RAM only. No reusable AS or PDCP counters.
typedef struct {
    uint8_t asme[32], integ[16], stmsi[5];
    unsigned next;
} eps_registration;
enum eps_stage { EPS_IDLE, EPS_AUTH, EPS_NAS, EPS_AS, EPS_RECONFIG, EPS_ACCEPT, EPS_REGISTERED };
typedef struct {
    eps_vector keys;
    enum eps_stage stage;
    uint8_t caps[5], len, pti, ul, dl;
    bool combined, dual_stack, unassigned, resuming;
} eps_context;

typedef struct {
    unsigned len;
    uint8_t p[112];
} eps_packet;

void eps_wipe(void *p, unsigned n);
void eps_remember(eps_registration *reg, const eps_context *c);
bool eps_service(eps_registration *reg, eps_context *c, const uint8_t request[6],
                 const uint8_t *nas, unsigned len, eps_packet *out);
bool eps_generate(eps_vector *v, const eps_sim *sim, uint64_t sqn, const uint8_t rand[16]);
bool eps_begin(eps_context *c, const uint8_t identity[8], eps_vector *once, const uint8_t *nas, unsigned len,
               eps_packet *out);
const char *eps_failure(void);
bool eps_next(eps_context *c, unsigned bearer, uint8_t *pdcp, unsigned len, eps_packet *out);
unsigned eps_prepare(void);
void eps_close(void);
bool eps_start(eps_context *c, const uint8_t *nas, unsigned length, eps_packet *out);
