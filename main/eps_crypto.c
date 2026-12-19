// SPDX-License-Identifier: GPL-3.0-or-later
#include "sdkconfig.h"
#include "eps_crypto.h"
#include "psa/crypto.h"
#ifdef CONFIG_CHIPCELL_IP
#include "aes/esp_aes.h"
#include "eps.h"
#endif

static bool run(const uint8_t *key, const uint8_t *in, unsigned n, uint8_t *out, psa_algorithm_t alg)
{
    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    const bool kdf = alg == PSA_ALG_HMAC(PSA_ALG_SHA_256);
    const bool aes = alg == PSA_ALG_ECB_NO_PADDING;
    psa_set_key_type(&attr, kdf ? PSA_KEY_TYPE_HMAC : PSA_KEY_TYPE_AES);
    psa_set_key_usage_flags(&attr, aes ? PSA_KEY_USAGE_ENCRYPT : PSA_KEY_USAGE_SIGN_MESSAGE);
    psa_set_key_algorithm(&attr, alg);
    mbedtls_svc_key_id_t id;
    psa_status_t s = psa_import_key(&attr, key, kdf ? 32 : 16, &id);
    psa_reset_key_attributes(&attr);
    if (s != PSA_SUCCESS)
        return false;
    size_t written = 0;
    size_t expected = kdf ? 32 : 16;
    s = aes ? psa_cipher_encrypt(id, alg, in, n, out, expected, &written)
            : psa_mac_compute(id, alg, in, n, out, expected, &written);
    return psa_destroy_key(id) == PSA_SUCCESS && s == PSA_SUCCESS && written == expected;
}
bool eps_aes(const uint8_t *key, const uint8_t *in, uint8_t *out)
{
    return run(key, in, 16, out, PSA_ALG_ECB_NO_PADDING);
}
bool eps_mac(const uint8_t *key, const uint8_t *in, unsigned n, uint8_t *out, bool kdf)
{
    return run(key, in, n, out, kdf ? PSA_ALG_HMAC(PSA_ALG_SHA_256) : PSA_ALG_CMAC);
}

#ifdef CONFIG_CHIPCELL_IP
bool eps_ctr(const uint8_t *key, uint8_t ctr[16], uint8_t *data, unsigned len)
{
    esp_aes_context ctx;
    esp_aes_init(&ctx);
    size_t offset = 0;
    uint8_t block[16] = {0};
    bool ok = !esp_aes_setkey(&ctx, key, 128) &&
              !esp_aes_crypt_ctr(&ctx, len, &offset, ctr, block, data, data);
    esp_aes_free(&ctx);
    eps_wipe(block, sizeof block);
    return ok;
}
#endif
