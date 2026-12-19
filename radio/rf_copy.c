/* No RF register, timer or layout change. Single PIE owner on CPU1 task.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include "rf_copy.h"
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#define COPY_HOT IRAM_ATTR
#else
#define COPY_HOT
#endif
#ifdef CONFIG_IDF_TARGET_ESP32S31
extern void s31_rf_copy_pie(volatile uint32_t *, const uint32_t *, unsigned);
extern void s31_rf_zero_pie(volatile uint32_t *, unsigned);
#endif
void COPY_HOT s31_rf_copy_words(volatile uint32_t *out, const uint32_t *in, size_t n)
{
#ifdef CONFIG_IDF_TARGET_ESP32S31
    if (!(((uintptr_t)out | (uintptr_t)in) & 15u) && n >= 4) {
        unsigned take = (unsigned)n & ~3u;
        s31_rf_copy_pie(out, in, take);
        out += take;
        in += take;
        n -= take;
    }
#endif
    while (n--)
        *out++ = *in++;
#ifdef CONFIG_IDF_TARGET_ESP32S31
    __asm__ volatile("fence rw,rw" ::: "memory");
#endif
}
void COPY_HOT s31_rf_zero_words(volatile uint32_t *out, size_t n)
{
#ifdef CONFIG_IDF_TARGET_ESP32S31
    while (n && ((uintptr_t)out & 15u)) {
        *out++ = 0;
        n--;
    }
    if (n >= 4) {
        unsigned take = (unsigned)n & ~3u;
        s31_rf_zero_pie(out, take);
        out += take;
        n -= take;
    }
#endif
    while (n--)
        *out++ = 0;
#ifdef CONFIG_IDF_TARGET_ESP32S31
    __asm__ volatile("fence rw,rw" ::: "memory");
#endif
}
