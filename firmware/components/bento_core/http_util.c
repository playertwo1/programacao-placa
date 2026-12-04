#include "http_util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"

struct http_sess {
    esp_http_client_handle_t c;
    char last_etag[40];
};

static esp_err_t on_http_event(esp_http_client_event_t *evt)
{
    if (evt && evt->event_id == HTTP_EVENT_ON_HEADER && evt->user_data &&
        evt->header_key && strcasecmp(evt->header_key, "etag") == 0) {
        struct http_sess *s = (struct http_sess *)evt->user_data;
        snprintf(s->last_etag, sizeof s->last_etag, "%s", evt->header_value ? evt->header_value : "");
    }
    return ESP_OK;
}

http_sess_t *http_sess_open(void)
{
    return heap_caps_calloc(1, sizeof(struct http_sess), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

void http_sess_close(http_sess_t *sess)
{
    if (!sess) return;
    if (sess->c) esp_http_client_cleanup(sess->c);
    free(sess);
}

int http_request_psram_ex(const char *url, esp_http_client_method_t method,
                          const char *bearer, const char *ctype,
                          const char *body, int body_len,
                          int timeout_ms, char **out_buf, size_t max_buf,
                          const char *if_none_match, char *out_etag, size_t out_etag_n,
                          http_sess_t *sess)
{
    if (out_buf) *out_buf = NULL;
    if (out_etag && out_etag_n) out_etag[0] = '\0';
    bool is_https = strncmp(url, "https://", 8) == 0;

    for (int tent = 0; tent < (sess ? 2 : 1); tent++) {
        bool reused = (sess && sess->c != NULL);
        esp_http_client_handle_t c = reused ? sess->c : NULL;
        if (!c) {
            esp_http_client_config_t cfg = {
                .url = url,
                .method = method,
                .crt_bundle_attach = is_https ? esp_crt_bundle_attach : NULL,
                .timeout_ms = timeout_ms,
                .buffer_size = 2048,
                .buffer_size_tx = 1024,
                .user_agent = "esp32-assistente/0.1",
                .keep_alive_enable = (sess != NULL),
                .event_handler = sess ? on_http_event : NULL,
                .user_data = sess,
            };
            c = esp_http_client_init(&cfg);
            if (!c) return -1;
            if (sess) sess->c = c;
        } else {
            esp_http_client_set_url(c, url);
            esp_http_client_set_method(c, method);
            esp_http_client_set_timeout_ms(c, timeout_ms);
        }

        if (sess) sess->last_etag[0] = '\0';
        if (bearer && bearer[0]) {
            char *hdr = heap_caps_malloc(192, MALLOC_CAP_SPIRAM);
            if (hdr) {
                snprintf(hdr, 192, "Bearer %s", bearer);
                esp_http_client_set_header(c, "Authorization", hdr);
                free(hdr);
            }
        } else {
            esp_http_client_delete_header(c, "Authorization");
        }
        if (ctype && ctype[0]) esp_http_client_set_header(c, "Content-Type", ctype);
        else esp_http_client_delete_header(c, "Content-Type");

        if (if_none_match && if_none_match[0]) esp_http_client_set_header(c, "If-None-Match", if_none_match);
        else esp_http_client_delete_header(c, "If-None-Match");

        int status = -1;
        bool sobrou = false;  // corpo não lido até o fim
        if (esp_http_client_open(c, body ? body_len : 0) == ESP_OK) {
            bool wr_ok = true;
            if (body && body_len > 0) {
                int off = 0;
                while (off < body_len) {
                    int w = esp_http_client_write(c, body + off, body_len - off);
                    if (w <= 0) { wr_ok = false; break; }
                    off += w;
                }
            }
            if (wr_ok && esp_http_client_fetch_headers(c) >= 0) {
                status = esp_http_client_get_status_code(c);
                if (sess && out_etag && out_etag_n && sess->last_etag[0]) {
                    snprintf(out_etag, out_etag_n, "%s", sess->last_etag);
                }
                if (out_buf && status != 304) {
                    char *buf = heap_caps_malloc(max_buf, MALLOC_CAP_SPIRAM);
                    if (buf) {
                        size_t len = 0;
                        int n;
                        while (len + 1 < max_buf &&
                               (n = esp_http_client_read(c, buf + len, (int)(max_buf - 1 - len))) > 0) {
                            len += (size_t)n;
                        }
                        buf[len] = '\0';
                        *out_buf = buf;
                        sobrou = len + 1 >= max_buf;
                    } else {
                        sobrou = true;
                    }
                } else {
                    char drain[64];
                    while (esp_http_client_read(c, drain, sizeof drain) > 0) {}
                }
                // Corpo maior que max_buf (ou sem memória): o resto ficou no socket e corromperia a
                // próxima resposta da conexão reaproveitada.
                if (sess && sobrou) {
                    esp_http_client_cleanup(c);
                    sess->c = NULL;
                } else if (!sess) {
                    esp_http_client_cleanup(c);
                }
                return status;
            }
        }
        esp_http_client_cleanup(c);
        if (sess) sess->c = NULL;
        if (!reused) break;
    }
    return -1;
}

int http_request_psram(const char *url, esp_http_client_method_t method,
                       const char *bearer, const char *ctype,
                       const char *body, int body_len,
                       int timeout_ms, char **out_buf, size_t max_buf)
{
    return http_request_psram_ex(url, method, bearer, ctype, body, body_len, timeout_ms,
                                 out_buf, max_buf, NULL, NULL, 0, NULL);
}
