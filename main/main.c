// SPDX-License-Identifier: GPL-3.0-or-later
#include <stdio.h>
#include "esp_cpu.h"
#include "esp_attr.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "cpu_cycles.h"
#include "replay.h"
#include "startup.h"
#include "ethernet.h"
#include "esp_netif.h"
#include "eps.h"
#include "gateway.h"
#include "diagnostics.h"
#include "rf_channel.h"
#include "progress.h"

// cpu_cycles.h rejects frequency scaling and every other clock profile.
// The ROM's tick calibration can be inaccessible while RF owns bank B.
// Publish the fixed rate only after the independent timer check. In
// particular, leave the SDK RNG and its APB wait algorithm untouched.
static DRAM_ATTR unsigned verified_ticks;
extern uint32_t __real_esp_rom_get_cpu_ticks_per_us(void);
uint32_t IRAM_ATTR __wrap_esp_rom_get_cpu_ticks_per_us(void)
{
    unsigned ticks = __atomic_load_n(&verified_ticks, __ATOMIC_ACQUIRE);
    return ticks ? ticks : __real_esp_rom_get_cpu_ticks_per_us();
}

static bool clock_ok(void)
{
    int64_t begin = esp_timer_get_time(), elapsed;
    uint32_t start = esp_cpu_get_cycle_count();
    do {
        elapsed = esp_timer_get_time() - begin;
    } while (elapsed < 5000);
    uint32_t cycles = esp_cpu_get_cycle_count() - start;
    unsigned mhz = cycles / elapsed;
    CELL_DETAIL("ChipCell clock_mhz=%u\n", mhz);
    if (mhz + 3 < S31_CPU_MHZ || mhz > S31_CPU_MHZ + 3)
        return false;
    __atomic_store_n(&verified_ticks, S31_CPU_MHZ, __ATOMIC_RELEASE);
    return true;
}

static const char *run(void)
{
    boot_record record;
    enum boot_path path = cal_resume(&record);
    if (path == BOOT_STOP)
        return "no_reference_or_reset";
    if (!clock_ok())
        return "clock_failed";
    if (path == BOOT_MEASURE) {
#ifdef CONFIG_CHIPCELL_LONG_REHEARSAL
        const unsigned warmup = AUTO_HALVES;
#elif defined(CONFIG_CHIPCELL_SHIELDED_TX)
        const unsigned warmup = 2 * 1024; // exercise all SFNs, including wrap
#else
        const unsigned warmup = PROBE_HALVES;
#endif
        printf("ChipCell phase=warmup rf=off ms=%u\n", warmup * 5);
        if (!replay(false, warmup))
            return "warmup_failed";
        puts("ChipCell phase=reference rf=rx");
        bool ok = calibrate();
        if (ok)
            puts("ChipCell phase=restart calibration=ready rf=off");
        fflush(stdout);
        if (!ok)
            return "no_reference";
        vTaskDelay(pdMS_TO_TICKS(300));
        esp_restart(); // Consume the result once in a fresh PHY session.
    }

    printf("ChipCell phase=apply ref_khz=%d pci=%d tx_hz=%d\n", record.khz, record.pci, record.tx);
    if (!replay(false, 64))
        return "timing_failed";
    if (!set_tx_hz(record.tx))
        return "correction_failed";
    if (!replay(false, PROBE_HALVES))
        return "timing_failed";
#ifdef CONFIG_CHIPCELL_SHIELDED_TX
    if (path == BOOT_TX) {
#ifdef CONFIG_CHIPCELL_IP
        if (!gateway_init())
            return "gateway_failed";
#endif
#ifdef CONFIG_CHIPCELL_RAR
        unsigned count = eps_prepare();
        printf("EPS vectors=%u auth=%s\n", count, count ? "ready" : "unavailable");
#endif
        printf("ChipCell phase=broadcast MHz=%u bandwidth_MHz=5 plmn=00101 pci=42 seconds=%u timer=%s\n",
               RF_CARRIER_MHZ, (unsigned)CONFIG_CHIPCELL_LAB_SECONDS,
#ifdef CONFIG_CHIPCELL_EXTEND_ON_UE
               "idle");
#else
               "fixed");
#endif
        bool sent = replay(true, CONFIG_CHIPCELL_LAB_SECONDS * 200u);
#ifdef CONFIG_CHIPCELL_RAR
        eps_close();
#endif
#ifdef CONFIG_CHIPCELL_IP
        gateway_report();
#endif
        return sent ? "tx_complete" : "tx_failed";
    }
#endif
    return "dry_complete";
}

uint32_t milestones[CELL_MILESTONES];
static const char *finished;

static void radio_task(void *unused)
{
    const char *state = run();
    __atomic_store_n(&finished, state, __ATOMIC_RELEASE);
    vTaskDelete(NULL);
}

// Reuse the low-priority app_main task on CPU0. A slow USB host must
// never block playback, the decoder or lwIP. Report each milestone once.
static void monitor_progress(void)
{
    static const char *const lines[CELL_MILESTONES] = {
        [CELL_AIR] = "ChipCell event=on_air",
        [CELL_REQUEST] = "ChipCell event=connection_request",
        [CELL_AUTH_OK] = "ChipCell event=authenticated",
        [CELL_ATTACHED] = "ChipCell event=registered",
#ifdef CONFIG_CHIPCELL_ETHERNET
        [CELL_DATA_READY] = "ChipCell event=bearer_ready ue=172.16.0.2 mode=ethernet",
#else
        [CELL_DATA_READY] = "ChipCell event=bearer_ready ue=172.16.0.2 url=http://172.16.0.1/",
#endif
        [CELL_TIMER_ARMED] = "ChipCell event=idle_timer_renewed",
        [CELL_UE_REPLY] = "ChipCell event=ue_reply",
        [CELL_IPV4] = "ChipCell event=ipv4_up",
        [CELL_HTTP_SYN] = "ChipCell event=http_syn",
        [CELL_HTTPS_ATTEMPT] = "ChipCell event=port_443 unsupported",
        [CELL_HTTP_CONNECTED] = "ChipCell event=http_connected",
        [CELL_HTTP_GET] = "ChipCell event=http_get",
    };
    bool seen[CELL_MILESTONES] = {0};
    for (;;) {
        const char *state = __atomic_load_n(&finished, __ATOMIC_ACQUIRE);
        for (unsigned i = 0; i < CELL_MILESTONES; i++) {
            if (!seen[i] && __atomic_load_n(&milestones[i], __ATOMIC_RELAXED)) {
                seen[i] = true;
                puts(lines[i]);
            }
        }
        if (state) {
            printf("ChipCell state=%s rf=off\n", state);
            fflush(stdout);
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(200));
    }
}

void app_main(void)
{
#ifdef CONFIG_CHIPCELL_ETHERNET
    esp_err_t err = ethernet_start();
    if (err != ESP_OK) {
        printf("ETH init_failed=%s\n", esp_err_to_name(err));
#ifdef CONFIG_CHIPCELL_IP
        puts("ChipCell state=ethernet_failed rf=off");
        return;
#endif
    }
#elif defined(CONFIG_CHIPCELL_IP)
    // No Ethernet driver or DHCP. The LTE interface still needs tcpip_thread.
    if (esp_netif_init() != ESP_OK) {
        puts("ChipCell state=netif_failed rf=off");
        return;
    }
#endif
    // The IDF heap can place a task stack in slow LP RAM. Reserve both
    // timing-critical stacks in HP SRAM independently of heap pressure.
    static StaticTask_t task;
    static StackType_t stack[6144] __attribute__((aligned(16)));
    if (!xTaskCreateStaticPinnedToCore(radio_task, "chipcell", sizeof stack, NULL, 8, stack, &task, 1))
        puts("ChipCell state=no_task_memory rf=off");
    else
        monitor_progress();
}
