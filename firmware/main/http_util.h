#pragma once
#include <stddef.h>
#include "esp_http_client.h"

#ifdef __cplusplus
extern "C" {
#endif

// Requisição HTTP(S) com resposta em buffer PSRAM (NUL-terminado, liberar com free()).
// bearer/ctype/body opcionais; out_buf pode ser NULL. Retorna o status HTTP ou -1.
int http_request_psram(const char *url, esp_http_client_method_t method,
                       const char *bearer, const char *ctype,
                       const char *body, int body_len,
                       int timeout_ms, char **out_buf, size_t max_buf);

#ifdef __cplusplus
}
#endif
