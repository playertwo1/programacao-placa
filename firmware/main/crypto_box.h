#pragma once
#include <stdbool.h>
#include <stddef.h>

// Envelope cifrado do protocolo MQTT: {"v":1,"from":..,"iv","ct","tag"} (AES-256-GCM, sem AAD).
// Chave AES = SHA-256 do texto da chave da sala.
bool sm_seal(const char *key_text, const char *from, const char *plain, char *out_json, size_t cap);
// Verifica a tag. out_from pode ser NULL.
bool sm_open(const char *key_text, const char *env_json, char *out_plain, size_t cap,
             char *out_from, size_t from_cap);
// HMAC-SHA256 (hex minusculo) com o texto da chave como chave.
void sm_hmac_hex(const char *key_text, const char *msg, char out_hex[65]);
