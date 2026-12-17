// Host unit tests for firmware/main/portal.c:
// - codigo_ok bounds safety on NULL, empty, short, exact, and long inputs
// - origem_ok rejecting unauthorized requests without updating s_last_req_us
// - handle_get_root rendering maximum-length HTML-escaped fields without overflow
// - send_save_error PSRAM allocation and OOM fallback
// - handle_post_save deduplicated HTML confirmation (with/without wifi_connecting)
#define _POSIX_C_SOURCE 200809L

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_live_allocs = 0;
static int g_psram_allocs = 0;
static int g_fail_alloc_after = -1;

static void *test_malloc_tracked(size_t n, uint32_t caps)
{
    if (g_fail_alloc_after == 0) return NULL;
    if (g_fail_alloc_after > 0) g_fail_alloc_after--;
    void *p = malloc(n);
    if (p) {
        g_live_allocs++;
        if (caps != 0) g_psram_allocs++;
    }
    return p;
}

static void *test_calloc_tracked(size_t count, size_t sz, uint32_t caps)
{
    if (g_fail_alloc_after == 0) return NULL;
    if (g_fail_alloc_after > 0) g_fail_alloc_after--;
    void *p = calloc(count, sz);
    if (p) {
        g_live_allocs++;
        if (caps != 0) g_psram_allocs++;
    }
    return p;
}

static void test_free_tracked(void *p)
{
    if (p) {
        assert(g_live_allocs > 0);
        g_live_allocs--;
        free(p);
    }
}

void *heap_caps_malloc(size_t n, uint32_t caps)
{
    return test_malloc_tracked(n, caps);
}

void *heap_caps_calloc(size_t count, size_t sz, uint32_t caps)
{
    return test_calloc_tracked(count, sz, caps);
}

#define free(p) test_free_tracked(p)
#include "../main/portal.c"
#undef free

// ---- Stubs & spies ----

static int64_t g_now_us = 1000000;
static char g_sta_ip[16] = "192.168.1.50";
static char g_ssid[33] = "";
static char g_ha_url[128] = "";
static char g_u_url[128] = "";
static char g_b_url[128] = "";
static char g_r_url[128] = "";
static char g_m_uri[128] = "";
static char g_m_user[64] = "";
static bool g_net_configured = false;
static bool g_net_connected = false;
static bool g_has_ha_token = false;
static bool g_has_relay_key = false;
static bool g_has_mqtt_pass = false;
static int g_connect_new_calls = 0;

typedef struct {
    const char *host;
    const char *origin;
    const char *accept;
    const char *body;
    size_t body_off;
    char resp_status[64];
    char resp_type[64];
    char resp_body[PORTAL_HTML_BUF_SIZE + 64];
    size_t resp_len;
    int resp_err_code;
    bool resp_sent;
} mock_http_t;

static void mock_http_reset(mock_http_t *m, const char *host, const char *origin,
                            const char *accept, const char *body)
{
    memset(m, 0, sizeof(*m));
    m->host = host;
    m->origin = origin;
    m->accept = accept;
    m->body = body;
}

int64_t esp_timer_get_time(void) { return g_now_us; }
esp_err_t esp_timer_create(const esp_timer_create_args_t *a, esp_timer_handle_t *h)
{
    (void)a;
    *h = (esp_timer_handle_t)(uintptr_t)1;
    return ESP_OK;
}
esp_err_t esp_timer_start_periodic(esp_timer_handle_t h, uint64_t us) { (void)h; (void)us; return ESP_OK; }
esp_err_t esp_timer_stop(esp_timer_handle_t h) { (void)h; return ESP_OK; }
void sim_log(char nivel, const char *tag, const char *fmt, ...) { (void)nivel; (void)tag; (void)fmt; }

esp_err_t httpd_start(httpd_handle_t *h, const httpd_config_t *c)
{
    (void)c;
    *h = (httpd_handle_t)(uintptr_t)1;
    return ESP_OK;
}
esp_err_t httpd_stop(httpd_handle_t h) { (void)h; return ESP_OK; }
esp_err_t httpd_register_uri_handler(httpd_handle_t h, const httpd_uri_t *u) { (void)h; (void)u; return ESP_OK; }

esp_err_t httpd_req_get_hdr_value_str(httpd_req_t *r, const char *field, char *val, size_t val_size)
{
    mock_http_t *m = (mock_http_t *)r->user_ctx;
    const char *src = NULL;
    if (strcmp(field, "Host") == 0) src = m->host;
    else if (strcmp(field, "Origin") == 0) src = m->origin;
    else if (strcmp(field, "Accept") == 0) src = m->accept;
    if (!src) return ESP_ERR_NOT_FOUND;
    if (strlen(src) >= val_size) return ESP_ERR_INVALID_SIZE;
    test_strlcpy(val, src, val_size);
    return ESP_OK;
}

int httpd_req_recv(httpd_req_t *r, char *buf, size_t buf_len)
{
    mock_http_t *m = (mock_http_t *)r->user_ctx;
    if (!m->body) return 0;
    size_t total = strlen(m->body);
    if (m->body_off >= total) return 0;
    size_t avail = total - m->body_off;
    size_t n = avail < buf_len ? avail : buf_len;
    memcpy(buf, m->body + m->body_off, n);
    m->body_off += n;
    return (int)n;
}

esp_err_t httpd_resp_set_status(httpd_req_t *r, const char *status)
{
    mock_http_t *m = (mock_http_t *)r->user_ctx;
    test_strlcpy(m->resp_status, status, sizeof(m->resp_status));
    return ESP_OK;
}

esp_err_t httpd_resp_set_type(httpd_req_t *r, const char *type)
{
    mock_http_t *m = (mock_http_t *)r->user_ctx;
    test_strlcpy(m->resp_type, type, sizeof(m->resp_type));
    return ESP_OK;
}

esp_err_t httpd_resp_set_hdr(httpd_req_t *r, const char *field, const char *value)
{
    (void)r; (void)field; (void)value;
    return ESP_OK;
}

esp_err_t httpd_resp_send(httpd_req_t *r, const char *buf, ssize_t buf_len)
{
    mock_http_t *m = (mock_http_t *)r->user_ctx;
    size_t len = (buf_len == HTTPD_RESP_USE_STRLEN) ? strlen(buf) : (size_t)buf_len;
    assert(len < sizeof(m->resp_body));
    memcpy(m->resp_body, buf, len);
    m->resp_body[len] = '\0';
    m->resp_len = len;
    m->resp_sent = true;
    return ESP_OK;
}

esp_err_t httpd_resp_send_err(httpd_req_t *r, int code, const char *msg)
{
    mock_http_t *m = (mock_http_t *)r->user_ctx;
    m->resp_err_code = code;
    test_strlcpy(m->resp_body, msg ? msg : "", sizeof(m->resp_body));
    m->resp_len = strlen(m->resp_body);
    return ESP_OK;
}

bool net_configured(void) { return g_net_configured; }
bool net_connected(void) { return g_net_connected; }
void net_ip(char *buf, size_t len) { test_strlcpy(buf, g_sta_ip, len); }
void net_ssid(char *buf, size_t len) { test_strlcpy(buf, g_ssid, len); }
void net_connect_new(const char *ssid, const char *password)
{
    (void)ssid; (void)password;
    g_connect_new_calls++;
}
net_new_state_t net_new_state(void) { return NET_NEW_NONE; }
bool net_ap_start(const char *ap_ssid, const char *ap_pass) { (void)ap_ssid; (void)ap_pass; return true; }
void net_ap_stop(void) {}

void extras_get_ha_url(char *buf, size_t len) { test_strlcpy(buf, g_ha_url, len); }
bool extras_has_ha_token(void) { return g_has_ha_token; }
void extras_set_ha(const char *url, const char *token) { (void)url; (void)token; }

void hub_get_urls(char *u, size_t ul, char *b, size_t bl, char *r, size_t rl)
{
    test_strlcpy(u, g_u_url, ul);
    test_strlcpy(b, g_b_url, bl);
    test_strlcpy(r, g_r_url, rl);
}
void hub_set_urls(const char *u, const char *b, const char *r, const char *k)
{
    (void)u; (void)b; (void)r; (void)k;
}
bool hub_has_relay_key(void) { return g_has_relay_key; }
const char *hub_bridge_mode_label(void) { return "lan"; }

void mqtt_link_get_broker(char *uri, size_t ulen, char *user, size_t nlen)
{
    if (uri && ulen) test_strlcpy(uri, g_m_uri, ulen);
    if (user && nlen) test_strlcpy(user, g_m_user, nlen);
}
void mqtt_link_set_broker(const char *uri, const char *user, const char *pass)
{
    (void)uri; (void)user; (void)pass;
}
bool mqtt_link_has_pass(void) { return g_has_mqtt_pass; }
void mqtt_link_key(char *buf, size_t len)
{
    test_strlcpy(buf, "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef", len);
}
void mqtt_link_room(char *buf, size_t len) { test_strlcpy(buf, "sala-1", len); }

void weather_request_city(const char *city_name) { (void)city_name; }

// ---- Helpers ----

static char *dup_exact(const char *s)
{
    size_t n = strlen(s);
    char *p = malloc(n + 1);
    assert(p != NULL);
    memcpy(p, s, n + 1);
    return p;
}

static void fill_repeated(char *dst, size_t dst_size, char ch)
{
    assert(dst_size > 0);
    memset(dst, ch, dst_size - 1);
    dst[dst_size - 1] = '\0';
}

// ---- Tests ----

static void test_codigo_ok_bounds_and_lockout(void)
{
    test_strlcpy(s_code, "123456", sizeof(s_code));
    s_fails = 0;

    // NULL input
    assert(!codigo_ok(NULL));
    assert(s_fails == 1);

    // Exact-size heap buffers so ASan immediately flags any 1-byte over-read
    char *empty = dup_exact("");
    assert(!codigo_ok(empty));
    assert(s_fails == 2);
    free(empty);

    char *short1 = dup_exact("1");
    assert(!codigo_ok(short1));
    assert(s_fails == 3);
    free(short1);

    char *short5 = dup_exact("12345");
    assert(!codigo_ok(short5));
    assert(s_fails == 4);
    free(short5);

    // Exact match still succeeds before reaching CODE_MAX_FAILS
    char *exact = dup_exact("123456");
    assert(codigo_ok(exact));
    assert(s_fails == 4);

    // Long input with matching 6-byte prefix must fail and trigger lockout
    char *long7 = dup_exact("1234567");
    assert(!codigo_ok(long7));
    assert(s_fails == CODE_MAX_FAILS);
    free(long7);

    // Locked out: even valid code is rejected and s_fails does not grow further
    assert(!codigo_ok(exact));
    assert(s_fails == CODE_MAX_FAILS);

    // Reset and test exact-length wrong code
    s_fails = 0;
    char *wrong6 = dup_exact("123450");
    assert(!codigo_ok(wrong6));
    assert(s_fails == 1);
    assert(codigo_ok(exact));
    assert(s_fails == 1);

    free(wrong6);
    free(exact);
}

static void test_origin_check_does_not_update_idle_timer(void)
{
    test_strlcpy(s_code, "654321", sizeof(s_code));
    s_fails = 0;
    s_last_req_us = 1000000;
    g_now_us = 9000000;

    mock_http_t m;
    httpd_req_t req = {0};
    req.user_ctx = &m;

    // 1. handle_post_pairing_key with untrusted Host -> 403 and s_last_req_us unchanged
    mock_http_reset(&m, "evil.example", NULL, "application/json", "code=654321");
    req.content_len = (int)strlen(m.body);
    assert(handle_post_pairing_key(&req) == ESP_OK);
    assert(strcmp(m.resp_status, "403 Forbidden") == 0);
    assert(s_last_req_us == 1000000);

    // 2. handle_post_pairing_key with valid Host but untrusted Origin -> 403 and s_last_req_us unchanged
    mock_http_reset(&m, "192.168.4.1", "http://evil.example", "application/json", "code=654321");
    req.content_len = (int)strlen(m.body);
    assert(handle_post_pairing_key(&req) == ESP_OK);
    assert(strcmp(m.resp_status, "403 Forbidden") == 0);
    assert(s_last_req_us == 1000000);

    // 3. handle_get_root / handle_get_status / handle_post_save with untrusted Origin -> s_last_req_us unchanged
    mock_http_reset(&m, "192.168.4.1", "http://evil.example", NULL, NULL);
    assert(handle_get_root(&req) == ESP_OK);
    assert(strcmp(m.resp_status, "403 Forbidden") == 0);
    assert(s_last_req_us == 1000000);

    mock_http_reset(&m, "192.168.4.1", "http://evil.example", "application/json", NULL);
    assert(handle_get_status(&req) == ESP_OK);
    assert(strcmp(m.resp_status, "403 Forbidden") == 0);
    assert(s_last_req_us == 1000000);

    mock_http_reset(&m, "192.168.4.1", "http://evil.example", "application/json", "code=654321");
    req.content_len = (int)strlen(m.body);
    assert(handle_post_save(&req) == ESP_OK);
    assert(strcmp(m.resp_status, "403 Forbidden") == 0);
    assert(s_last_req_us == 1000000);

    // 4. Authorized handle_post_pairing_key updates s_last_req_us and returns key
    mock_http_reset(&m, "192.168.1.50:80", "http://192.168.1.50", "application/json", "code=654321");
    req.content_len = (int)strlen(m.body);
    assert(handle_post_pairing_key(&req) == ESP_OK);
    assert(strcmp(m.resp_status, "200 OK") == 0);
    assert(s_last_req_us == 9000000);
    assert(strstr(m.resp_body, "\"ok\":true") != NULL);
    assert(g_live_allocs == 0);
}

static void test_handle_get_root_max_escaped_fields(void)
{
    // Fill every field with '"' (expands 6x to &quot; in html_escape, saturating every *_esc buffer)
    fill_repeated(g_ssid, sizeof(g_ssid), '"');
    fill_repeated(g_ha_url, sizeof(g_ha_url), '"');
    fill_repeated(g_u_url, sizeof(g_u_url), '"');
    fill_repeated(g_b_url, sizeof(g_b_url), '"');
    fill_repeated(g_r_url, sizeof(g_r_url), '"');
    fill_repeated(g_m_uri, sizeof(g_m_uri), '"');
    fill_repeated(g_m_user, sizeof(g_m_user), '"');
    g_net_configured = true;
    g_has_ha_token = true;
    g_has_relay_key = true;
    g_has_mqtt_pass = true;

    mock_http_t m;
    mock_http_reset(&m, "192.168.4.1", "http://192.168.4.1", NULL, NULL);
    httpd_req_t req = {0};
    req.user_ctx = &m;

    g_now_us = 12345678;
    assert(handle_get_root(&req) == ESP_OK);
    assert(m.resp_sent);
    assert(m.resp_err_code == 0);
    assert(strcmp(m.resp_type, "text/html; charset=utf-8") == 0);
    assert(m.resp_len > 15000);
    assert(m.resp_len < PORTAL_HTML_BUF_SIZE);
    assert(strncmp(m.resp_body, "<!DOCTYPE html>", 15) == 0);
    assert(strstr(m.resp_body, "</body></html>") != NULL);
    assert(strstr(m.resp_body, "&quot;") != NULL);
    assert(g_live_allocs == 0);

    // OOM on handle_get_root sends 500 error cleanly (and falls back to static HTML if second alloc also fails)
    g_fail_alloc_after = 0;
    mock_http_reset(&m, "192.168.4.1", NULL, NULL, NULL);
    assert(handle_get_root(&req) == ESP_OK);
    assert(strcmp(m.resp_status, "500 Internal Server Error") == 0);
    assert(m.resp_sent);
    assert(strstr(m.resp_body, "Não foi possível salvar") != NULL);
    g_fail_alloc_after = -1;
    assert(g_live_allocs == 0);

    // Reset fields
    g_ssid[0] = g_ha_url[0] = g_u_url[0] = g_b_url[0] = g_r_url[0] = g_m_uri[0] = g_m_user[0] = '\0';
}

static void test_send_save_error_psram_and_oom(void)
{
    s_fails = 2;
    mock_http_t m;
    httpd_req_t req = {0};
    req.user_ctx = &m;

    // Normal HTML error allocates from PSRAM and escapes message
    int psram_before = g_psram_allocs;
    mock_http_reset(&m, "192.168.4.1", NULL, NULL, NULL);
    send_save_error(&req, false, "400 Bad Request", "code", "Erro <script>&\"'");
    assert(g_psram_allocs > psram_before);
    assert(g_live_allocs == 0);
    assert(strcmp(m.resp_status, "400 Bad Request") == 0);
    assert(strcmp(m.resp_type, "text/html; charset=utf-8") == 0);
    assert(strstr(m.resp_body, "Erro &lt;script&gt;&amp;&quot;&#39;") != NULL);
    assert(strstr(m.resp_body, "Tentativas restantes: 3 de 5") != NULL);

    // OOM fallback sends short static HTML without dereferencing NULL
    g_fail_alloc_after = 0;
    mock_http_reset(&m, "192.168.4.1", NULL, NULL, NULL);
    send_save_error(&req, false, "500 Internal Server Error", "", "Qualquer erro");
    g_fail_alloc_after = -1;
    assert(g_live_allocs == 0);
    assert(strcmp(m.resp_status, "500 Internal Server Error") == 0);
    assert(strcmp(m.resp_type, "text/html; charset=utf-8") == 0);
    assert(strstr(m.resp_body, "<h1>Não foi possível salvar</h1>") != NULL);
}

static void test_handle_post_save_deduplicated_html(void)
{
    test_strlcpy(s_code, "112233", sizeof(s_code));
    s_fails = 0;
    test_strlcpy(g_ssid, "MinhaRede", sizeof(g_ssid));
    g_connect_new_calls = 0;

    mock_http_t m;
    httpd_req_t req = {0};
    req.user_ctx = &m;

    // 1. Save without changing Wi-Fi (wifi_connecting == false)
    mock_http_reset(&m, "192.168.4.1", NULL, "text/html", "code=112233&ssid=MinhaRede");
    req.content_len = (int)strlen(m.body);
    assert(handle_post_save(&req) == ESP_OK);
    assert(m.resp_sent);
    assert(g_connect_new_calls == 0);
    assert(strstr(m.resp_body, "<h1>Configurações salvas na placa!</h1>") != NULL);
    assert(strstr(m.resp_body, "<p>Conectando ao Wi-Fi...</p>") == NULL);
    assert(strstr(m.resp_body, "<a href=\"/\">Voltar</a>") != NULL);
    assert(g_live_allocs == 0);

    // 2. Save with new Wi-Fi SSID (wifi_connecting == true)
    mock_http_reset(&m, "192.168.4.1", NULL, "text/html", "code=112233&ssid=NovaRede&pass=segredo123");
    req.content_len = (int)strlen(m.body);
    assert(handle_post_save(&req) == ESP_OK);
    assert(m.resp_sent);
    assert(g_connect_new_calls == 1);
    assert(strstr(m.resp_body, "<h1>Configurações salvas na placa!</h1>") != NULL);
    assert(strstr(m.resp_body, "<p>Conectando ao Wi-Fi...</p>") != NULL);
    assert(strstr(m.resp_body, "<a href=\"/\">Voltar</a>") != NULL);
    assert(g_live_allocs == 0);

    // 3. OOM on final HTML confirmation allocation falls back cleanly
    // handle_post_save allocates: 0=body, 1=campos, 2=resp_html -> fail on 3rd alloc (after 2)
    g_fail_alloc_after = 2;
    mock_http_reset(&m, "192.168.4.1", NULL, "text/html", "code=112233&ssid=MinhaRede");
    req.content_len = (int)strlen(m.body);
    assert(handle_post_save(&req) == ESP_OK);
    g_fail_alloc_after = -1;
    assert(m.resp_sent);
    assert(strstr(m.resp_body, "<h1>Configurações salvas na placa!</h1>") != NULL);
    assert(g_live_allocs == 0);
}

int main(void)
{
    test_codigo_ok_bounds_and_lockout();
    test_origin_check_does_not_update_idle_timer();
    test_handle_get_root_max_escaped_fields();
    test_send_save_error_psram_and_oom();
    test_handle_post_save_deduplicated_html();
    assert(g_live_allocs == 0);
    printf("test_portal: ALL PASSED\n");
    return 0;
}
