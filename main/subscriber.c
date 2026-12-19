// SPDX-License-Identifier: GPL-3.0-or-later
#include "eps.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "bootloader_random.h"
#include "esp_random.h"
#include "psa/crypto.h"
#include <string.h>

// A boot reserves a short batch in NVS before any RAND can be used.
// No subscriber secrets in the image. Absent provisioning disables EPS.
static eps_vector vectors[8];
static unsigned left;
static uint8_t id[8];
static bool reserve(eps_sim *sim)
{
    nvs_handle_t h;
    if (nvs_flash_init() != ESP_OK || nvs_open("chipcell", NVS_READWRITE, &h) != ESP_OK)
        return false;
    size_t n = 40;
    bool ok = nvs_get_blob(h, "subscriber", sim, &n) == ESP_OK && n == 40 &&
              nvs_get_u64(h, "sqn", &sim->sqn) == ESP_OK && sim->sqn < ((1ULL << 48) - 256) &&
              nvs_set_u64(h, "sqn", sim->sqn + 256) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
}
void eps_close(void)
{
    left = 0;
    eps_wipe(vectors, sizeof vectors);
    eps_wipe(id, sizeof id);
}
unsigned eps_prepare(void)
{
    eps_sim sim = {0};
    uint8_t r[16];
    eps_close();
    if (psa_crypto_init() == PSA_SUCCESS && reserve(&sim)) {
        memcpy(id, sim.identity, 8);
        bootloader_random_enable();
        for (int i = 7; i >= 0; i--) {
            esp_fill_random(r, 16);
            if (!eps_generate(&vectors[i], &sim, sim.sqn, r)) {
                eps_close();
                break;
            }
            sim.sqn += 32;
            left++;
        }
        bootloader_random_disable();
    }
    eps_wipe(&sim, sizeof sim);
    eps_wipe(r, sizeof r);
    return left;
}
bool eps_start(eps_context *c, const uint8_t *nas, unsigned length, eps_packet *out)
{
    if (!left || !eps_begin(c, id, &vectors[left - 1], nas, length, out))
        return false;
    left--;
    return true;
}
