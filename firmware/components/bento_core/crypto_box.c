// AES-256-GCM e HMAC-SHA256 do protocolo MQTT (PSA Crypto).
#include "crypto_box.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_random.h"
#include "mbedtls/base64.h"
#include "psa/crypto.h"

static bool derive_key(const char *key_text, uint8_t out[32])
{
    size_t hl = 0;
    return key_text && key_text[0] && psa_crypto_init() == PSA_SUCCESS &&
           psa_hash_compute(PSA_ALG_SHA_256, (const uint8_t *)key_text, strlen(key_text),
                            out, 32, &hl) == PSA_SUCCESS;
}

static psa_status_t import_aes(const uint8_t key[32], psa_key_usage_t use, mbedtls_svc_key_id_t *kid)
{
    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attr, PSA_KEY_TYPE_AES);
    psa_set_key_bits(&attr, 256);
    psa_set_key_algorithm(&attr, PSA_ALG_GCM);
    psa_set_key_usage_flags(&attr, use);
    return psa_import_key(&attr, key, 32, kid);
}

static bool b64_enc(const uint8_t *in, size_t n, char *out, size_t cap)
{
    size_t ol = 0;
    return mbedtls_base64_encode((unsigned char *)out, cap, &ol, in, n) == 0;
}

bool sm_seal(const char *key_text, const char *from, const char *plain, char *out_json, size_t cap)
{
    uint8_t key[32];
    if (!plain || !out_json || !derive_key(key_text, key)) return false;

    if (!from) from = "placa";
    size_t plen = strlen(plain);
    uint8_t iv[12];
    esp_fill_random(iv, sizeof(iv));
    uint8_t *ct = heap_caps_malloc(plen + 16, MALLOC_CAP_SPIRAM);
    size_t ct_cap = ((plen + 18) / 3) * 4 + 8;
    char *ct_b64 = heap_caps_malloc(ct_cap, MALLOC_CAP_SPIRAM);
    bool ok = false;
    if (ct && ct_b64) {
        mbedtls_svc_key_id_t kid = MBEDTLS_SVC_KEY_ID_INIT;
        size_t out_len = 0;
        psa_status_t st = import_aes(key, PSA_KEY_USAGE_ENCRYPT, &kid);
        if (st == PSA_SUCCESS) {
            st = psa_aead_encrypt(kid, PSA_ALG_GCM, iv, sizeof(iv), (const uint8_t *)from, strlen(from),
                                  (const uint8_t *)plain, plen, ct, plen + 16, &out_len);
            psa_destroy_key(kid);
        }
        char iv_b64[24], tag_b64[32];
        if (st == PSA_SUCCESS && out_len >= 16 &&
            b64_enc(iv, sizeof(iv), iv_b64, sizeof(iv_b64)) &&
            b64_enc(ct + out_len - 16, 16, tag_b64, sizeof(tag_b64)) &&
            b64_enc(ct, out_len - 16, ct_b64, ct_cap)) {
            int n = snprintf(out_json, cap, "{\"v\":1,\"from\":\"%s\",\"iv\":\"%s\",\"ct\":\"%s\",\"tag\":\"%s\"}",
                             from, iv_b64, ct_b64, tag_b64);
            ok = n > 0 && (size_t)n < cap;
        }
    }
    free(ct);
    free(ct_b64);
    memset(key, 0, sizeof(key));
    return ok;
}

bool sm_open(const char *key_text, const char *env_json, char *out_plain, size_t cap,
             char *out_from, size_t from_cap)
{
    uint8_t key[32];
    if (!env_json || !out_plain || cap < 2 || !derive_key(key_text, key)) return false;
    cJSON *j = cJSON_Parse(env_json);
    const char *iv_s = j ? cJSON_GetStringValue(cJSON_GetObjectItem(j, "iv")) : NULL;
    const char *ct_s = j ? cJSON_GetStringValue(cJSON_GetObjectItem(j, "ct")) : NULL;
    const char *tag_s = j ? cJSON_GetStringValue(cJSON_GetObjectItem(j, "tag")) : NULL;
    const char *from_s = j ? cJSON_GetStringValue(cJSON_GetObjectItem(j, "from")) : NULL;
    bool ok = false;
    uint8_t iv[16], tag[20];
    size_t ivl = 0, tgl = 0, ctl = 0;
    uint8_t *buf = NULL;
    if (iv_s && ct_s && tag_s && from_s &&
        mbedtls_base64_decode(iv, sizeof(iv), &ivl, (const unsigned char *)iv_s, strlen(iv_s)) == 0 && ivl == 12 &&
        mbedtls_base64_decode(tag, sizeof(tag), &tgl, (const unsigned char *)tag_s, strlen(tag_s)) == 0 && tgl == 16) {
        size_t max_ct = strlen(ct_s) / 4 * 3 + 4;
        buf = heap_caps_malloc(max_ct + 16 + cap, MALLOC_CAP_SPIRAM);
        if (buf && mbedtls_base64_decode(buf, max_ct, &ctl, (const unsigned char *)ct_s, strlen(ct_s)) == 0 &&
            ctl < cap) {
            memcpy(buf + ctl, tag, 16);
            uint8_t *pl = buf + ctl + 16;
            mbedtls_svc_key_id_t kid = MBEDTLS_SVC_KEY_ID_INIT;
            size_t pl_len = 0;
            psa_status_t st = import_aes(key, PSA_KEY_USAGE_DECRYPT, &kid);
            if (st == PSA_SUCCESS) {
                st = psa_aead_decrypt(kid, PSA_ALG_GCM, iv, ivl, (const uint8_t *)from_s, strlen(from_s), buf, ctl + 16,
                                      pl, cap, &pl_len);
                psa_destroy_key(kid);
            }
            if (st == PSA_SUCCESS && pl_len < cap) {
                memcpy(out_plain, pl, pl_len);
                out_plain[pl_len] = '\0';
                ok = true;
            }
        }
    }
    if (ok && out_from && from_cap) {
        strlcpy(out_from, from_s, from_cap);
    }
    free(buf);
    cJSON_Delete(j);
    memset(key, 0, sizeof(key));
    return ok;
}

void sm_hmac_hex(const char *key_text, const char *msg, char out_hex[65])
{
    out_hex[0] = '\0';
    if (!key_text || !key_text[0] || !msg || psa_crypto_init() != PSA_SUCCESS) return;
    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attr, PSA_KEY_TYPE_HMAC);
    psa_set_key_bits(&attr, strlen(key_text) * 8);
    psa_set_key_algorithm(&attr, PSA_ALG_HMAC(PSA_ALG_SHA_256));
    psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_SIGN_MESSAGE);
    mbedtls_svc_key_id_t kid = MBEDTLS_SVC_KEY_ID_INIT;
    if (psa_import_key(&attr, (const uint8_t *)key_text, strlen(key_text), &kid) != PSA_SUCCESS) return;
    uint8_t mac[32];
    size_t ml = 0;
    if (psa_mac_compute(kid, PSA_ALG_HMAC(PSA_ALG_SHA_256), (const uint8_t *)msg, strlen(msg),
                        mac, sizeof(mac), &ml) == PSA_SUCCESS && ml == 32) {
        for (int i = 0; i < 32; i++) sprintf(out_hex + i * 2, "%02x", mac[i]);
    }
    psa_destroy_key(kid);
}
