// SPDX-License-Identifier: GPL-3.0-or-later
// CPU0 owns the exchange. CPU1 waits for publication before scheduling
// another SF4 or opening a new receive window. No crypto before PHICH.
#ifdef CONFIG_CHIPCELL_IP
#include "bearer.h"
#define DRB_JOB (1u << 26)
#endif
#define EPS_JOB (1u << 28)
typedef struct {
    eps_context ctx;
    eps_packet down;
    unsigned offset, sn, length, last_lcid, ack[2];
    bool waiting, new_input, ready, active;
    unsigned zero_pti;
    unsigned protected_auth, auth_header, auth_type;
    unsigned failed_stage, failed_length, auth_failure, failure_cause;
    unsigned attempts, auth, nas_ok, as_ok, recfg, registered, rejected, blocks, cycles;
} exchange;
static exchange cell;
static eps_registration registration;
static uint8_t initial_request[6];
static unsigned service_attempts, service_valid, service_restored;

static void reset_link(void)
{
#ifdef CONFIG_CHIPCELL_IP
    drb_stop();
#endif
    eps_wipe(&cell.ctx, sizeof cell.ctx);
    eps_wipe(&cell.down, sizeof cell.down);
    eps_wipe(initial_request, sizeof initial_request);
    cell.offset = cell.sn = cell.length = cell.last_lcid = cell.ack[0] = cell.ack[1] = 0;
    cell.waiting = cell.new_input = cell.ready = cell.active = false;
    connection_clear(&ra.rx);
    ra.rx.raw = false;
    ra.rx.lcid = 0;
}

// One AMD PDU per transport block. Reserve two octets for RLC.
// A final short segment uses subheaders or an explicit padding length.
static void fragment(uint8_t mac[18])
{
    unsigned left = cell.down.len - cell.offset;
    unsigned size = left < 15 ? left : 15;
    unsigned j = 0;
    if (size < 13) {
        mac[j++] = 0x21;
        mac[j++] = size + 2;
        mac[j++] = 31;
    } else {
        while (j < 15 - size)
            mac[j++] = 0x3f;
        mac[j++] = 1;
    }
    mac[j++] = 0x80 | (cell.offset ? 16 : 0) | (left > size ? 8 : 32) | (cell.sn >> 8);
    mac[j++] = cell.sn++;
    memcpy(mac + j, cell.down.p + cell.offset, size);
    cell.offset += size;
    cell.waiting = cell.offset == cell.down.len;
    cell.blocks++;
}

// A cumulative acknowledgement and a neutral timing advance command.
// The latter refreshes the UE's timing alignment timer in this fixed lab.
static bool render_ack(unsigned sn, unsigned lcid)
{
    uint8_t mac[18] = {0x3d, 0x20 | lcid, 2, 31, 31, sn >> 6, sn << 2};
    return dcch_render(&capture.rar, mac);
}
static void advance_link(void)
{
    unsigned start = esp_cpu_get_cycle_count();
    cell.ready = false;
    if (cell.new_input) {
        bool initial = !cell.active;
        cell.new_input = false;
        cell.offset = 0;
        if (initial)
            cell.attempts++;
        unsigned stage = cell.ctx.stage;
        bool ok;
        if (initial && cell.length == 4 && ra.rx.data[0] == 0xc7) {
            service_attempts++;
            ok = eps_service(&registration, &cell.ctx, initial_request, ra.rx.data, cell.length, &cell.down);
            service_valid += ok;
        } else if (initial) {
            ok = eps_start(&cell.ctx, ra.rx.data, cell.length, &cell.down);
            if (ok)
                eps_wipe(&registration, sizeof registration);
        } else
            ok = eps_next(&cell.ctx, cell.last_lcid, ra.rx.data, cell.length, &cell.down);
        // Keep only cause codes. No identities, RES or AUTS in diagnostics.
        if (stage == EPS_AUTH && cell.length >= 11) {
            const uint8_t *nas = ra.rx.data + 1;
            cell.auth_header = nas[0];
            if (cell.length >= 17 && nas[0] == 0x17) {
                cell.protected_auth += ok;
                nas += 6;
            }
            if (nas[0] == 7) {
                cell.auth_type = nas[1];
                if (nas[1] == 0x5c) {
                    cell.auth_failure++;
                    cell.failure_cause = nas[2];
                }
            }
        }
        connection_clear(&ra.rx);
        if (!ok) {
            cell.rejected++;
            cell.failed_stage = stage;
            cell.failed_length = cell.length;
            reset_link();
            goto done;
        }
        cell.active = true;
        if (cell.ctx.stage == EPS_NAS) {
            cell.auth++;
            if (!ra.rehearse)
                reached(CELL_AUTH_OK);
        }
        cell.nas_ok += cell.ctx.stage == EPS_AS;
        cell.as_ok += cell.ctx.stage == EPS_RECONFIG;
        cell.recfg += cell.ctx.stage == EPS_ACCEPT;
        if (cell.ctx.stage == EPS_REGISTERED) {
            service_restored += cell.ctx.resuming;
            cell.registered += !cell.ctx.resuming;
            if (!cell.ctx.resuming && !ra.rehearse)
                reached(CELL_ATTACHED);
            eps_remember(&registration, &cell.ctx);
        }
        cell.zero_pti += cell.ctx.stage == EPS_REGISTERED && cell.ctx.unassigned;
#ifdef CONFIG_CHIPCELL_IP
        if (cell.ctx.stage == EPS_REGISTERED)
            drb_start(cell.ctx.keys.up_enc);
#endif
    }
    if (cell.offset < cell.down.len) {
        uint8_t mac[18] = {0};
        fragment(mac);
        cell.ready = dcch_render(&capture.rar, mac);
    } else
        cell.waiting = cell.ctx.stage != EPS_REGISTERED;
done:;
    unsigned elapsed = esp_cpu_get_cycle_count() - start;
    if (elapsed > cell.cycles)
        cell.cycles = elapsed;
    __atomic_store_n(&ra.busy, 0, __ATOMIC_RELEASE);
}
