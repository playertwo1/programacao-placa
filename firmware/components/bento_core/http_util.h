#pragma once
#include <stddef.h>
#include "esp_http_client.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct http_sess http_sess_t;

http_sess_t *http_sess_open(void);
void http_sess_close(http_sess_t *sess);

// Requisição HTTP(S) com resposta em buffer PSRAM (NUL-terminado, liberar com free()).
// bearer/ctype/body opcionais; out_buf pode ser NULL. Retorna o status HTTP ou -1.
int http_request_psram(const char *url, esp_http_client_method_t method,
                       const char *bearer, const char *ctype,
                       const char *body, int body_len,
                       int timeout_ms, char **out_buf, size_t max_buf);

// Variante estendida com ETag (If-None-Match / ETag) e reuso opcional de conexão Keep-Alive (`sess`).
int http_request_psram_ex(const char *url, esp_http_client_method_t method,
                          const char *bearer, const char *ctype,
                          const char *body, int body_len,
                          int timeout_ms, char **out_buf, size_t max_buf,
                          const char *if_none_match, char *out_etag, size_t out_etag_n,
                          http_sess_t *sess);

#ifdef __cplusplus
}
#endif
