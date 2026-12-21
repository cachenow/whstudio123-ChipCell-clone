// SPDX-License-Identifier: GPL-3.0-or-later
#include "rar_tx.h"
#include "rar_sf9.h"
#include "setup_sf4.h"
#include "complete_sf.h"
#include "dcch_sf4.h"
#include "rx_scratch.h"
#ifdef CONFIG_CHIPCELL_IP
#include "drb_sf4.h"
#ifdef CONFIG_SPIRAM
#include "esp_heap_caps.h"
#endif
#endif
#include <math.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#define HOT IRAM_ATTR
#else
#define HOT
#endif

// CPU0 produces 12 low-rate symbols after correlation. CPU1 consumes
// them only for this same frame. LTE symbols 0 and 1 carry the DCI.
enum { MASK_BYTES = 104 };
_Static_assert(sizeof(rar_masks) == 12 * MASK_BYTES && sizeof(rar_base) == 4584, "SF9 table mismatch");
_Static_assert(RAR_RNTI == 4 && RAR_LAB_CRNTI == 0x1234 && RAR_SF == 9, "regenerate RAR tables");

_Static_assert(sizeof(setup_masks) == 49 * MASK_BYTES && sizeof(setup_base) == sizeof(rar_base) &&
                   sizeof(phich_delta) == 2 * PHICH_SAMPLES,
               "Msg4 profile");
#ifdef CONFIG_CHIPCELL_IP
enum { DRB_BINS = 8 * 12, DRB_MASK_BYTES = (DRB_BINS * 23 + 31) / 32 * 4, WORDS = DRB_MASK_BYTES / 4 };
_Static_assert(sizeof drb_masks == (1 + 8 * DRB_TB) * DRB_MASK_BYTES, "DRB MCS 9 basis");
_Static_assert(sizeof drb_ctrl0 == sizeof setup_base && sizeof drb_ctrl1 == sizeof setup_base,
               "DRB control size");
#ifdef CONFIG_SPIRAM
// Expand only public coding differences once, before radio playback.
// A byte selects one contiguous row instead of two separate PSRAM reads.
static uint32_t *byte_masks;
static void prepare_drb(void)
{
    if (byte_masks)
        return;
    uint32_t *rows = heap_caps_aligned_alloc(64, DRB_TB * 256 * DRB_MASK_BYTES,
                                             MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!rows)
        return;
    for (unsigned k = 0; k < DRB_TB; k++) {
        uint32_t *base = rows + k * 256 * WORDS;
        memset(base, 0, DRB_MASK_BYTES);
        for (unsigned v = 1; v < 256; v++) {
            const uint32_t *prev = base + (v & (v - 1)) * WORDS;
            const uint32_t *bit = drb_masks + (1 + k * 8 + __builtin_ctz(v)) * WORDS;
            for (unsigned j = 0; j < WORDS; j++)
                base[v * WORDS + j] = prev[j] ^ bit[j];
        }
    }
    byte_masks = rows;
}
#endif
#endif

void rar_tx_init(void)
{
    fft128_init();
    phich_prepare(phich_delta);
#ifdef CONFIG_SPIRAM
    cache_control(0, rar_base, 64000);
    cache_control(1, setup_base, 64000);
    cache_control(2, dcch_zero, 64000);
    cache_control(3, status_control, 64000);
    cache_grants();
#ifdef CONFIG_CHIPCELL_IP
    cache_control(8, drb_ctrl0, 64000);
    cache_control(9, drb_ctrl1, 64000);
    prepare_drb();
#endif
#endif
}

static inline float component(const uint8_t *bits, int bit)
{
    return (bits[bit / 8] & (128u >> (bit % 8))) ? -RAR_SCALE : RAR_SCALE;
}

static bool render(rar_window *out, const uint8_t *bits, int width);

bool rar_render(rar_window *out, const uint8_t pdu[RAR_BYTES])
{
    unsigned id = pdu[0] & 63;
    unsigned ta = (pdu[1] << 4) | (pdu[2] >> 4);
    // Reject changes to the lab grant even if rar_prepare has changed
    // since the basis was generated.
    static const uint8_t lab_grant[] = {0x7a, 0x0c, 0x12, 0x34};
    if ((pdu[2] & 15) || memcmp(pdu + 3, lab_grant, sizeof lab_grant))
        return false;
    uint8_t fixed[RAR_BYTES];
    if (ta > RAR_TA_MAX || !rar_prepare(fixed, id, ta, RAR_LAB_CRNTI) || memcmp(fixed, pdu, RAR_BYTES))
        return false;

    // With fixed length, grant, RV and scrambling, CRC24, Turbo encoding
    // and rate matching are affine in the eleven changing input bits.
    // Combine the zero codeword and the selected basis differences.
    uint8_t bits[MASK_BYTES];
    memcpy(bits, rar_masks, MASK_BYTES);
    unsigned code = id | (ta << 6);
    for (int i = 0; i < 11; i++)
        if (code & (1u << i))
            for (int k = 0; k < MASK_BYTES; k++)
                bits[k] ^= rar_masks[(1 + i) * MASK_BYTES + k];

    return render(out, bits, 36);
}

// DL-SCH, 144 bits. Two padding subheaders, contention resolution CE,
// then an eight-byte RRCConnectionSetup on CCCH. Only the six CE bytes
// change. Each mask corresponds to one input bit, LSB first per byte.
bool setup_render(rar_window *out, const uint8_t identity[6])
{
    uint8_t bits[MASK_BYTES];
    memcpy(bits, setup_masks, sizeof bits);
    for (unsigned i = 0; i < 48; i++)
        if (identity[i / 8] & (1u << (i % 8)))
            for (int k = 0; k < MASK_BYTES; k++)
                bits[k] ^= setup_masks[(1 + i) * MASK_BYTES + k];
    return render(out, bits, 36);
}

// SF4, DL HARQ process 1. RLC STATUS acknowledges all SN below ACK_SN.
// Send only after an in-order SDU, so the NACK list is empty.
bool status_render(rar_window *out, unsigned sn)
{
    _Static_assert(sizeof status_masks == 11 * MASK_BYTES && sizeof status_control == sizeof setup_base,
                   "STATUS profile");
    if (!sn || sn >= 1024)
        return false;
    uint8_t bits[MASK_BYTES];
    memcpy(bits, status_masks, sizeof bits);
    for (unsigned i = 0; i < 10; i++)
        if (sn & (1u << i))
            for (unsigned k = 0; k < MASK_BYTES; k++)
                bits[k] ^= status_masks[(i + 1) * MASK_BYTES + k];
    return render(out, bits, 36);
}
bool dcch_render(rar_window *out, const uint8_t mac[18])
{
    _Static_assert(sizeof dcch_masks == 145 * MASK_BYTES, "DCCH profile");
    uint8_t bits[MASK_BYTES];
    memcpy(bits, dcch_masks, MASK_BYTES);
    for (unsigned i = 0; i < 144; i++)
        if (mac[i / 8] & (1u << (i % 8)))
            for (unsigned j = 0; j < MASK_BYTES; j++)
                bits[j] ^= dcch_masks[(i + 1) * MASK_BYTES + j];
    return render(out, bits, 36);
}
#ifdef CONFIG_CHIPCELL_IP
// PRBs 8 through 15, 1104 QPSK RE. The same 128-point IFFT handles both widths.
bool drb_render(rar_window *out, const uint8_t mac[DRB_TB])
{
    uint32_t bits[WORDS] __attribute__((aligned(16)));
    memcpy(bits, drb_masks, DRB_MASK_BYTES);
    for (unsigned k = 0; k < DRB_TB; k++) {
        unsigned v = mac[k];
        if (!v)
            continue;
#ifdef CONFIG_SPIRAM
        if (byte_masks) {
            const uint32_t *row = byte_masks + (k * 256 + v) * WORDS;
            for (unsigned j = 0; j < WORDS; j++)
                bits[j] ^= row[j];
            continue;
        }
#endif
        for (; v; v &= v - 1) {
            const uint32_t *row = drb_masks + (1 + k * 8 + __builtin_ctz(v)) * WORDS;
            for (unsigned j = 0; j < WORDS; j++)
                bits[j] ^= row[j];
        }
    }
    return render(out, (const uint8_t *)bits, DRB_BINS);
}
bool HOT drb_stage(playback *p, const rar_window *in, bool ndi, unsigned deadline)
{
    p->dirty_tail = true;
    return rar_mix(p->b, ndi ? drb_ctrl1 : drb_ctrl0, in->iq16, deadline);
}
#endif
bool HOT dcch_stage(playback *p, const rar_window *in, bool ndi, unsigned deadline)
{
    p->dirty_tail = true;
    return rar_mix(p->b, ndi ? status_control : dcch_zero, in->iq16, deadline);
}
bool HOT status_stage(playback *p, const rar_window *in, unsigned deadline)
{
    p->dirty_tail = true;
    return rar_mix(p->b, status_control, in->iq16, deadline);
}

static bool render(rar_window *out, const uint8_t *bits, int width)
{
    // Start after two control symbols at 1.92 Msps. Carry phase from
    // the half-frame epoch, including the first four subframes, into the first CP sample.
    uint32_t step = (uint32_t)llround(tx_hz() * (4294967296.0 / 1920000));
    uint32_t phase = (7680u + RAR_START) * step;
    // Place whole PRBs on the 25 RB grid. 8 PRBs start at 8, so 54 bins precede DC.
    const int negative = 150 - ((25 - width / 12) / 2) * 12;
    // The correlation has finished. Clear all inactive bins once, including DC.
    iq *bins = scratch.ul.input, *time_iq = scratch.ul.bins;
    memset(bins, 0, sizeof scratch.ul.input);
    int bit = 0, n = 0;
    for (int l = 2; l < 14; l++) {
        bool crs = l == 4 || l == 7 || l == 11;
        for (int j = 0; j < width; j++) {
            // Localized PRBs straddle the unused centre bin.
            int k = j < negative ? 128 - negative + j : j - negative + 1;
            if (crs && j % 6 == (l == 7 ? 0 : 3)) {
                bins[k] = (iq){0, 0};
                continue;
            }
            bins[k] = (iq){component(bits, bit), -component(bits, bit + 1)};
            bit += 2;
        }
        fft128(bins, time_iq);
        for (int k = -(l == 7 ? 10 : 9); k < 128; k++) {
            int i = (int)(time_iq[k & 127].r * 16);
            int q = (int)(-time_iq[k & 127].i * 16);
            rar_rotate(out->iq16[n], i, q, phase);
            phase += step;
            n++;
        }
    }
    out->iq16[RAR_IQ][0] = out->iq16[RAR_IQ][1] = 0;
    return bit == width * 23 && n == RAR_IQ;
}

bool HOT rar_stage(playback *p, const rar_window *in, uint32_t deadline)
{
    // Even an aborted mix invalidates every delta-update assumption.
    p->dirty_tail = true;
    return rar_mix(p->b, rar_base, in->iq16, deadline);
}

bool HOT setup_stage(playback *p, const rar_window *in, uint32_t deadline)
{
    p->dirty_tail = true;
    return rar_mix(p->b, setup_base, in->iq16, deadline);
}
