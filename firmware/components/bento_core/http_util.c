#include "http_util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"

int http_request_psram(const char *url, esp_http_client_method_t method,
                       const char *bearer, const char *ctype,
                       const char *body, int body_len,
                       int timeout_ms, char **out_buf, size_t max_buf)
{
    if (out_buf) *out_buf = NULL;
    bool is_https = strncmp(url, "https://", 8) == 0;
    esp_http_client_config_t cfg = {
        .url = url,
        .method = method,
        .crt_bundle_attach = is_https ? esp_crt_bundle_attach : NULL,
        .timeout_ms = timeout_ms,
        .buffer_size = 2048,
        .buffer_size_tx = 1024,
        .user_agent = "esp32-assistente/0.1",
        .keep_alive_enable = false,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) return -1;
    if (bearer && bearer[0]) {
        char *hdr = heap_caps_malloc(192, MALLOC_CAP_SPIRAM);
        if (hdr) {
            snprintf(hdr, 192, "Bearer %s", bearer);
            esp_http_client_set_header(c, "Authorization", hdr);
            free(hdr);
        }
    }
    if (ctype && ctype[0]) esp_http_client_set_header(c, "Content-Type", ctype);

    int status = -1;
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
            if (out_buf) {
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
                }
            }
        }
    }
    esp_http_client_cleanup(c);
    return status;
}
