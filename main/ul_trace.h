// SPDX-License-Identifier: GPL-3.0-or-later
// Included by pbch_worker.h. Single writer (decoder), drained after RF shutdown.
// Never retain MAC, subscriber data or data symbols. Keep one failed pilot pair.
#ifdef CONFIG_CHIPCELL_UL_TRACE
// Frequent empty Msg3 windows must not evict actual access traffic.
enum { TRACE_DEPTH = 128 };
typedef struct {
    uint32_t half, power;
    uint16_t score, clip, sn, bytes;
    uint8_t round, iters, crc, result, stage, lcid, ack, bsr;
} ul_event;
static struct {
    ul_event events[TRACE_DEPTH];
    uint32_t pilot[2][128];
} ul_log __attribute__((section(".rtc.bss"), aligned(16)));
// Only include coherent, CRC-valid blocks. Store one-second aggregates
// rather than changing the transmitter based on a UE following our clock.
static struct {
    int32_t sum;
    unsigned abs_error;
    unsigned count;
    unsigned attempts, power, score;
    int min_hz, max_hz;
} offset_bins[60];
static unsigned empty_head, ul_head, early_head, pilot_half, pilot_priority, ul_clip;

static void trace_adc(const volatile uint32_t *b)
{
    unsigned clipped = 0;
    for (unsigned j = 0; j < 256; j++) {
        uint32_t v = b[128 + j * 58];
        unsigned i = (v ^ 512) & 1023, q = ((v >> 10) ^ 512) & 1023;
        clipped += !i || i == 1023 || !q || q == 1023;
    }
    ul_clip = clipped;
}

static void trace_pusch(unsigned half, const msg3_result *r, unsigned round, unsigned result)
{
    if (ra.rehearse)
        return;
    unsigned power = 0;
    int si = 0, sq = 0;
    for (unsigned l = 3; l <= 10; l += 7)
        for (unsigned k = 0; k < 128; k++) {
            uint32_t v = capture.msg3.iq[l][k];
            int i = (int16_t)v, q = (int16_t)(v >> 16);
            power += i * i + q * q;
            si += i;
            sq += q;
        }
    if (round < 4 && cell.ctx.stage == EPS_REGISTERED && half < 12000) {
        __typeof__(offset_bins[0]) *b = &offset_bins[half / 200];
        b->attempts++;
        b->power += power / 256;
        b->score += r->pilot_score;
        if (r->crc_ok && r->pilot_score >= 500) {
            if (!b->count || r->residual_hz < b->min_hz)
                b->min_hz = r->residual_hz;
            if (!b->count || r->residual_hz > b->max_hz)
                b->max_hz = r->residual_hz;
            b->sum += r->residual_hz;
#ifdef CONFIG_CHIPCELL_IP
            int error = r->residual_hz - ra.rx_applied;
            b->abs_error += error < 0 ? -error : error;
#endif
            b->count++;
        }
    }
    unsigned index;
    if (round >= 4 && !r->crc_ok)
        index = empty_head++ % 16;
    else if (cell.ctx.stage == EPS_REGISTERED && early_head < 48)
        index = 16 + early_head++;
    else
        index = 64 + ul_head++ % 64;
    ul_log.events[index] =
        (ul_event){half,          power / 256, r->pilot_score, ul_clip,        ra.rx.sn, ra.rx.bytes, round,
                   r->iterations, r->crc_ok,   result,         cell.ctx.stage, 0,        255,         255};
    first_ul m;
    if (round < 4 && r->crc_ok && parse_block(r->mac, cell.ctx.stage == EPS_REGISTERED ? 26 : 7, &m)) {
        ul_event *e = &ul_log.events[index];
        e->lcid = m.lcid;
        if (m.bsr)
            e->bsr = m.index;
        const uint8_t *p = r->mac + m.offset;
        if (m.lcid == 1 && m.sdu_bytes >= 2 && !(p[0] & 0xf0))
            e->ack = (p[0] << 6) | (p[1] >> 2);
    }
    unsigned ac = power / 256 - (unsigned)(((int64_t)si * si + (int64_t)sq * sq) >> 16);
    unsigned priority = ac + (round < 4 ? (1u << 24) : 0u);
    if (!r->crc_ok && (!pilot_half || priority > pilot_priority)) {
        pilot_half = half;
        pilot_priority = priority;
        for (unsigned n = 0; n < 2; n++)
            memcpy(ul_log.pilot[n], capture.msg3.iq[3 + 7 * n], sizeof ul_log.pilot[n]);
    }
}

static void trace_events(unsigned start, unsigned size, unsigned head)
{
    for (unsigned j = head > size ? head - size : 0; j < head; j++) {
        const ul_event *e = &ul_log.events[start + j % size];
        printf("UL_TRACE h=%u round=%u power=%u clip=%u score=%u iter=%u crc=%u sn=%u bytes=%u result=%u "
               "stage=%u lc=%u ack=%u bsr=%u\n",
               (unsigned)e->half, e->round, (unsigned)e->power, e->clip, e->score, e->iters, e->crc, e->sn,
               e->bytes, e->result, e->stage, e->lcid, e->ack, e->bsr);
    }
}

static void trace_dump(void)
{
    for (unsigned i = 0; i < 60; i++) {
        __typeof__(offset_bins[0]) *b = &offset_bins[i];
        if (b->count)
            printf("UL_OFFSET second=%u n=%u mean_hz=%d min_hz=%d max_hz=%d rx_mae_hz=%u\n", i, b->count,
                   (int)(b->sum / (int32_t)b->count), b->min_hz, b->max_hz, b->abs_error / b->count);
        if (b->attempts)
            printf("UL_SIGNAL second=%u attempts=%u coherent_crc=%u power=%u score=%u\n", i,
                   b->attempts, b->count, b->power / b->attempts, b->score / b->attempts);
    }
    memset(offset_bins, 0, sizeof offset_bins);
    trace_events(0, 16, empty_head);
    trace_events(16, 48, early_head);
    trace_events(64, 64, ul_head);
    if (pilot_half)
        for (unsigned n = 0; n < 2; n++)
            for (unsigned j = 0; j < 128; j += 8) {
                printf("UL_PILOT h=%u slot=%u k=%u iq=", pilot_half, n, j);
                for (unsigned k = 0; k < 8; k++)
                    printf("%08x", (unsigned)ul_log.pilot[n][j + k]);
                putchar('\n');
            }
    early_head = empty_head = ul_head = pilot_half = pilot_priority = 0;
}
#else
#define trace_adc(b) ((void)0)
#define trace_pusch(h, r, n, s) ((void)0)
#define trace_dump() ((void)0)
#endif
