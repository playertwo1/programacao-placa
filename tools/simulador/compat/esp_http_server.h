#pragma once
#include <stddef.h>
#include "esp_err.h"
typedef void *httpd_handle_t;
typedef struct { int method; int content_len; const char *uri; } httpd_req_t;
typedef struct { int server_port; int ctrl_port; int stack_size; int max_uri_handlers; int lru_purge_enable; } httpd_config_t;
typedef struct { const char *uri; int method; esp_err_t (*handler)(httpd_req_t *); void *user_ctx; } httpd_uri_t;
#define HTTPD_DEFAULT_CONFIG() {80, 32768, 4096, 8, 0}
#define HTTP_GET 0
#define HTTP_POST 1
#define HTTPD_500_INTERNAL_SERVER_ERROR 500
static inline esp_err_t httpd_start(httpd_handle_t *h, const httpd_config_t *c) { (void)h; (void)c; return ESP_FAIL; }
static inline esp_err_t httpd_stop(httpd_handle_t h) { (void)h; return ESP_OK; }
static inline esp_err_t httpd_register_uri_handler(httpd_handle_t h, const httpd_uri_t *u) { (void)h; (void)u; return ESP_OK; }
static inline esp_err_t httpd_resp_set_type(httpd_req_t *r, const char *t) { (void)r; (void)t; return ESP_OK; }
static inline esp_err_t httpd_resp_sendstr(httpd_req_t *r, const char *s) { (void)r; (void)s; return ESP_OK; }
static inline esp_err_t httpd_resp_send_err(httpd_req_t *r, int c, const char *m) { (void)r; (void)c; (void)m; return ESP_OK; }
static inline int httpd_req_recv(httpd_req_t *r, char *b, size_t n) { (void)r; (void)b; (void)n; return 0; }
