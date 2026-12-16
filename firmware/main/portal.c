#include "portal.h"

#include <ctype.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "esp_heap_caps.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "extras.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "hub.h"
#include "lwip/sockets.h"
#include "mqtt_link.h"
#include "net.h"
#include "sdkconfig.h"
#include "weather.h"

static const char *TAG = "portal";

static httpd_handle_t s_srv;

// Sessao do portal: senha do AP, codigo de acesso e controle de inatividade.
#define PORTAL_IDLE_US (5LL * 60 * 1000000)
#define SCAN_MIN_INTERVAL_US (5LL * 1000000)
#define CODE_MAX_FAILS 5
#define PORTAL_HTML_BUF_SIZE 24576
#define PORTAL_SCAN_BUF_SIZE 4096
#define PORTAL_SCAN_MAX_APS 20
#define PORTAL_BODY_MAX_LEN 4096
#define PORTAL_DNS_PORT 53
#define PORTAL_DNS_MAX_PKT 512
static char s_ap_pass[9];
static char s_code[7];
static volatile int64_t s_last_req_us;
static int64_t s_last_scan_us;
static int s_fails;
static esp_timer_handle_t s_idle_tmr;

static volatile bool s_dns_run;
static int s_dns_sock = -1;
static TaskHandle_t s_dns_task;
static SemaphoreHandle_t s_dns_done;

const char *portal_ap_pass(void) { return s_ap_pass; }
const char *portal_code(void) { return s_code; }

static void gen_credentials(void)
{
    // sem caracteres ambiguos (0/O, 1/I/L): 31 simbolos (o indice 31 era o terminador)
    static const char alfa[] = "ABCDEFGHJKMNPQRSTUVWXYZ23456789";
    uint8_t r[8];
    esp_fill_random(r, sizeof(r));
    for (int i = 0; i < 8; i++) s_ap_pass[i] = alfa[r[i] % (sizeof(alfa) - 1)];
    s_ap_pass[8] = '\0';
    uint32_t c;
    esp_fill_random(&c, sizeof(c));
    snprintf(s_code, sizeof(s_code), "%06u", (unsigned)(c % 1000000u));
    s_fails = 0;
}

static void idle_cb(void *arg)
{
    (void)arg;
    if (s_srv && esp_timer_get_time() - s_last_req_us > PORTAL_IDLE_US) {
        ESP_LOGI(TAG, "portal sem uso, desligando");
        portal_stop();
    }
}

static bool host_ok(const char *h, size_t n, const char *ip)
{
    // aceita "ip" ou "ip:80"
    size_t l = strlen(ip);
    if (l == 0) return false;
    if (n == l) return memcmp(h, ip, l) == 0;
    return n == l + 3 && memcmp(h, ip, l) == 0 && memcmp(h + l, ":80", 3) == 0;
}

static bool host_is_portal(httpd_req_t *req)
{
    char sta[16] = "";
    net_ip(sta, sizeof(sta));
    char h[48];
    if (httpd_req_get_hdr_value_str(req, "Host", h, sizeof(h)) != ESP_OK) return false;
    size_t hn = strlen(h);
    return host_ok(h, hn, "192.168.4.1") || host_ok(h, hn, sta);
}

// Host (e Origin, se vier) tem de ser o IP do AP ou o IP da placa na rede.
static bool origem_ok(httpd_req_t *req)
{
    if (!host_is_portal(req)) return false;
    char sta[16] = "";
    net_ip(sta, sizeof(sta));
    char o[64];
    esp_err_t e = httpd_req_get_hdr_value_str(req, "Origin", o, sizeof(o));
    if (e == ESP_ERR_NOT_FOUND) return true;
    if (e != ESP_OK || strncmp(o, "http://", 7) != 0) return false;
    size_t on = strlen(o + 7);
    return host_ok(o + 7, on, "192.168.4.1") || host_ok(o + 7, on, sta);
}

// ---------- DNS cativo (UDP/53) ----------

// Responde consultas DNS A com 192.168.4.1 e AAAA/HTTPS/outros com NOERROR vazio
// para evitar esperas de IPv6 em iOS/Android. Retorna 0 se o pacote for inválido.
static size_t dns_build_reply(const uint8_t *req, size_t req_len, uint8_t *resp, size_t resp_cap)
{
    if (!req || !resp || req_len < 12 || resp_cap < 12) return 0;
    if ((req[2] & 0x80) != 0) return 0;  // ignora respostas
    if ((req[2] & 0x78) != 0) return 0;  // aceita apenas QUERY padrão
    uint16_t qdcount = (uint16_t)((req[4] << 8) | req[5]);
    if (qdcount == 0) return 0;

    size_t off = 12;
    bool ended = false;
    while (off < req_len) {
        uint8_t lab = req[off];
        if (lab == 0) {
            off++;
            ended = true;
            break;
        }
        if ((lab & 0xC0) != 0 || lab > 63) return 0;
        if (off + 1 + lab > req_len) return 0;
        off += 1 + lab;
    }
    if (!ended || off + 4 > req_len) return 0;

    uint16_t qtype = (uint16_t)((req[off] << 8) | req[off + 1]);
    uint16_t qclass = (uint16_t)((req[off + 2] << 8) | req[off + 3]);
    size_t qend = off + 4;
    if (qend > resp_cap) return 0;

    memcpy(resp, req, qend);
    resp[2] = (uint8_t)(0x84 | (req[2] & 0x01));  // QR=1, AA=1, copia RD
    resp[3] = 0x00;                                // RA=0, RCODE=0 (NOERROR)
    resp[4] = 0x00;
    resp[5] = 0x01;  // QDCOUNT=1
    resp[6] = 0x00;
    resp[7] = 0x00;  // ANCOUNT=0
    resp[8] = 0x00;
    resp[9] = 0x00;  // NSCOUNT=0
    resp[10] = 0x00;
    resp[11] = 0x00;  // ARCOUNT=0 (descarta OPT/EDNS)

    if (qtype == 1 && (qclass == 1 || qclass == 255)) {
        if (qend + 16 > resp_cap) return 0;
        resp[7] = 0x01;  // ANCOUNT=1
        static const uint8_t ans[16] = {
            0xC0, 0x0C,              // ponteiro para QNAME no offset 12
            0x00, 0x01,              // TYPE A
            0x00, 0x01,              // CLASS IN
            0x00, 0x00, 0x00, 0x3C,  // TTL 60s
            0x00, 0x04,              // RDLENGTH 4
            192, 168, 4, 1           // 192.168.4.1
        };
        memcpy(resp + qend, ans, sizeof(ans));
        return qend + sizeof(ans);
    }
    return qend;
}

static void dns_task(void *arg)
{
    (void)arg;
    static uint8_t rx[PORTAL_DNS_MAX_PKT];
    static uint8_t tx[PORTAL_DNS_MAX_PKT];

    while (s_dns_run && s_dns_sock >= 0) {
        struct sockaddr_in src = {0};
        socklen_t slen = sizeof(src);
        int n = recvfrom(s_dns_sock, rx, sizeof(rx), 0, (struct sockaddr *)&src, &slen);
        if (n > 0) {
            size_t out = dns_build_reply(rx, (size_t)n, tx, sizeof(tx));
            if (out > 0) {
                (void)sendto(s_dns_sock, tx, out, 0, (struct sockaddr *)&src, slen);
            }
        }
    }

    if (s_dns_sock >= 0) {
        close(s_dns_sock);
        s_dns_sock = -1;
    }
    s_dns_task = NULL;
    if (s_dns_done) xSemaphoreGive(s_dns_done);
    vTaskDelete(NULL);
}

static bool dns_start(void)
{
    if (s_dns_task) return true;
    if (!s_dns_done) {
        s_dns_done = xSemaphoreCreateBinary();
        if (!s_dns_done) return false;
    }
    (void)xSemaphoreTake(s_dns_done, 0);

    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) {
        ESP_LOGW(TAG, "falha ao criar socket DNS (errno=%d)", errno);
        return false;
    }
    int yes = 1;
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    struct timeval tv = {.tv_sec = 0, .tv_usec = 200000};
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(PORTAL_DNS_PORT);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(sock, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        ESP_LOGW(TAG, "falha ao abrir UDP/53 para DNS cativo (errno=%d)", errno);
        close(sock);
        return false;
    }

    s_dns_sock = sock;
    s_dns_run = true;
    if (xTaskCreate(dns_task, "portal_dns", 3072, NULL, 4, &s_dns_task) != pdPASS) {
        s_dns_run = false;
        s_dns_task = NULL;
        close(s_dns_sock);
        s_dns_sock = -1;
        ESP_LOGW(TAG, "falha ao iniciar tarefa DNS cativo");
        return false;
    }
    ESP_LOGI(TAG, "DNS cativo ativo na porta UDP/53");
    return true;
}

static void dns_stop(void)
{
    if (!s_dns_task && s_dns_sock < 0) return;
    s_dns_run = false;
    if (s_dns_done) {
        (void)xSemaphoreTake(s_dns_done, pdMS_TO_TICKS(500));
    }
    if (s_dns_sock >= 0 && !s_dns_task) {
        close(s_dns_sock);
        s_dns_sock = -1;
    }
}

static bool codigo_ok(const char *c)
{
    if (s_fails >= CODE_MAX_FAILS) return false;
    unsigned diff = strlen(c) == 6 ? 0 : 1;
    for (int i = 0; i < 6; i++) diff |= (unsigned char)(c[i] ^ s_code[i]);
    if (diff) { s_fails++; return false; }
    return true;
}

// Host da URL e "rede local": 10/8, 172.16/12, 192.168/16 ou nome .local.
static bool host_privado(const char *h, size_t n)
{
    char b[64];
    if (n == 0 || n >= sizeof(b)) return false;
    memcpy(b, h, n);
    b[n] = '\0';
    if (strchr(b, '@')) return false;
    int a, c, d, e;
    char t;
    if (sscanf(b, "%d.%d.%d.%d%c", &a, &c, &d, &e, &t) == 4) {
        if (a < 0 || a > 255 || c < 0 || c > 255 || d < 0 || d > 255 || e < 0 || e > 255) return false;
        // 100.64/10: CGNAT do Tailscale
        return a == 10 || (a == 172 && c >= 16 && c <= 31) || (a == 192 && c == 168) ||
               (a == 100 && c >= 64 && c <= 127);
    }
    // nome sem ponto (ex.: homeassistant, meu-pc) so resolve na rede local
    return (n > 6 && strcasecmp(b + n - 6, ".local") == 0) || !strchr(b, '.');
}

// Regra por campo: 0 qualquer (https ou http local), 1 so mqtts, 2 so https.
static bool url_valida(const char *u, int regra)
{
    if (u[0] == '\0') return true;
    if (regra == 1) return strncmp(u, "mqtts://", 8) == 0 && u[8] != '\0';
    if (strncmp(u, "https://", 8) == 0) return u[8] != '\0';
    if (regra == 2 || strncmp(u, "http://", 7) != 0) return false;
    const char *h = u + 7;
    size_t n = strcspn(h, ":/?#");
    return host_privado(h, n);
}

static int hex_val(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void url_decode(const char *src, char *dst, size_t dst_len)
{
    size_t o = 0;
    for (size_t i = 0; src[i] != '\0' && o + 1 < dst_len; i++) {
        if (src[i] == '+') {
            dst[o++] = ' ';
        } else if (src[i] == '%' &&
                   isxdigit((unsigned char)src[i + 1]) &&
                   isxdigit((unsigned char)src[i + 2])) {
            int hi = hex_val(src[i + 1]);
            int lo = hex_val(src[i + 2]);
            dst[o++] = (char)((hi << 4) | lo);
            i += 2;
        } else {
            dst[o++] = src[i];
        }
    }
    if (dst_len > 0) dst[o] = '\0';
}

static void html_escape(const char *src, char *dst, size_t dst_len)
{
    size_t o = 0;
    for (size_t i = 0; src[i] != '\0'; i++) {
        const char *rep = NULL;
        switch (src[i]) {
            case '&':  rep = "&amp;";  break;
            case '<':  rep = "&lt;";   break;
            case '>':  rep = "&gt;";   break;
            case '"':  rep = "&quot;"; break;
            case '\'': rep = "&#39;";  break;
            default:   break;
        }
        if (rep) {
            size_t rlen = strlen(rep);
            if (o + rlen >= dst_len) break;
            memcpy(dst + o, rep, rlen);
            o += rlen;
        } else {
            if (o + 1 >= dst_len) break;
            dst[o++] = src[i];
        }
    }
    if (dst_len > 0) dst[o] = '\0';
}

static void json_escape(const char *src, char *dst, size_t dst_len)
{
    size_t o = 0;
    for (size_t i = 0; src && src[i] != '\0'; i++) {
        unsigned char ch = (unsigned char)src[i];
        const char *rep = NULL;
        switch (ch) {
            case '"':  rep = "\\\""; break;
            case '\\': rep = "\\\\"; break;
            case '\n': rep = "\\n";  break;
            case '\r': rep = "\\r";  break;
            case '\t': rep = "\\t";  break;
            default:   break;
        }
        if (rep) {
            size_t rlen = strlen(rep);
            if (o + rlen >= dst_len) break;
            memcpy(dst + o, rep, rlen);
            o += rlen;
        } else if (ch >= 0x20) {
            if (o + 1 >= dst_len) break;
            dst[o++] = (char)ch;
        }
    }
    if (dst_len > 0) dst[o] = '\0';
}

static bool wants_json(httpd_req_t *req)
{
    char acc[96];
    if (httpd_req_get_hdr_value_str(req, "Accept", acc, sizeof(acc)) != ESP_OK) return false;
    return strstr(acc, "application/json") != NULL;
}

static int remaining_attempts(void)
{
    int rem = CODE_MAX_FAILS - s_fails;
    return rem > 0 ? rem : 0;
}

static void send_json_resp(httpd_req_t *req, const char *status, const char *json)
{
    if (status) httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_send(req, json, HTTPD_RESP_USE_STRLEN);
}

static void send_save_error(httpd_req_t *req, bool as_json, const char *status,
                            const char *field, const char *msg)
{
    if (as_json) {
        char f_esc[48] = {0};
        char m_esc[256] = {0};
        char buf[384];
        json_escape(field ? field : "", f_esc, sizeof(f_esc));
        json_escape(msg ? msg : "Erro ao salvar.", m_esc, sizeof(m_esc));
        snprintf(buf, sizeof(buf),
                 "{\"ok\":false,\"field\":\"%s\",\"message\":\"%s\",\"remaining_attempts\":%d}",
                 f_esc, m_esc, remaining_attempts());
        send_json_resp(req, status, buf);
        return;
    }

    char m_esc[256] = {0};
    char html[1280];
    html_escape(msg ? msg : "Erro ao salvar.", m_esc, sizeof(m_esc));
    snprintf(html, sizeof(html),
             "<!DOCTYPE html><html lang=\"pt-BR\"><head>"
             "<meta charset=\"utf-8\">"
             "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
             "<title>Erro ao salvar - Programação Placa</title>"
             "<style>"
             ":root{color-scheme:dark;}"
             "body{margin:0;padding:24px;background:#000;color:#F3EEE6;font-family:system-ui,sans-serif;text-align:center;}"
             "h1{font-size:18px;margin:0 0 8px;font-weight:700;}"
             ".err{max-width:380px;margin:0 auto;padding:14px;border-radius:8px;background:#2A1212;border:1px solid #C94A4A;color:#FFD6D6;}"
             ".rem{margin:8px 0 0;font-size:12px;color:#E6B8B8;}"
             "a{display:inline-block;margin-top:16px;padding:10px 18px;border-radius:8px;"
             "background:#E99A3D;color:#000;text-decoration:none;font-weight:700;}"
             "a:focus-visible{outline:2px solid #F3EEE6;outline-offset:2px;}"
             "</style></head><body><main>"
             "<div class=\"err\" role=\"alert\"><h1>Não foi possível salvar</h1><p>%s</p><p class=\"rem\">Tentativas restantes: %d de %d</p></div>"
             "<a href=\"/\">Voltar</a>"
             "</main></body></html>",
             m_esc, remaining_attempts(), CODE_MAX_FAILS);
    if (status) httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_send(req, html, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t handle_get_status(httpd_req_t *req)
{
    if (!origem_ok(req)) {
        send_save_error(req, true, "403 Forbidden", "", "Acesso negado.");
        return ESP_OK;
    }
    s_last_req_us = esp_timer_get_time();

    const char *st_str = "none";
    switch (net_new_state()) {
        case NET_NEW_TRYING: st_str = "trying"; break;
        case NET_NEW_OK:     st_str = "ok";     break;
        case NET_NEW_FAILED: st_str = "failed"; break;
        default:             st_str = "none";   break;
    }

    char ssid[33] = "";
    char ssid_esc[96] = "";
    char ip[16] = "";
    char ip_esc[32] = "";
    char mode_esc[32] = "";
    net_ssid(ssid, sizeof(ssid));
    net_ip(ip, sizeof(ip));
    json_escape(ssid, ssid_esc, sizeof(ssid_esc));
    json_escape(ip, ip_esc, sizeof(ip_esc));
    json_escape(hub_bridge_mode_label(), mode_esc, sizeof(mode_esc));

    int64_t elapsed_us = esp_timer_get_time() - s_last_req_us;
    int64_t rem_us = PORTAL_IDLE_US - (elapsed_us > 0 ? elapsed_us : 0);
    if (rem_us < 0) rem_us = 0;
    int idle_remaining_s = (int)(rem_us / 1000000);

    char buf[320];
    snprintf(buf, sizeof(buf),
             "{\"state\":\"%s\",\"connected\":%s,\"ssid\":\"%s\",\"ip\":\"%s\",\"bridge_mode\":\"%s\",\"idle_remaining_s\":%d}",
             st_str, net_connected() ? "true" : "false", ssid_esc, ip_esc, mode_esc, idle_remaining_s);
    send_json_resp(req, "200 OK", buf);
    return ESP_OK;
}

static void send_captive_redirect(httpd_req_t *req)
{
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    httpd_resp_send(req, "Redirecting...", HTTPD_RESP_USE_STRLEN);
}

static esp_err_t handle_http_404(httpd_req_t *req, httpd_err_code_t err)
{
    (void)err;
    if (net_ap_active() && req->method == HTTP_GET) {
        send_captive_redirect(req);
        return ESP_OK;
    }
    httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Not found");
    return ESP_OK;
}

static esp_err_t handle_get_scan(httpd_req_t *req)
{
    if (!origem_ok(req)) {
        send_save_error(req, true, "403 Forbidden", "", "Acesso negado.");
        return ESP_OK;
    }
    int64_t now = esp_timer_get_time();
    s_last_req_us = now;

    char q[64] = "";
    char ref[8] = "";
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK &&
        httpd_query_key_value(q, "refresh", ref, sizeof(ref)) == ESP_OK &&
        strcmp(ref, "1") == 0) {
        bool can_scan = net_new_state() != NET_NEW_TRYING &&
                        net_scan_results(NULL, 0) >= 0 &&
                        (s_last_scan_us == 0 || (now - s_last_scan_us) >= SCAN_MIN_INTERVAL_US);
        if (can_scan) {
            net_scan();
            s_last_scan_us = now;
        }
    }

    net_ap_t aps[PORTAL_SCAN_MAX_APS];
    int n = net_scan_results(aps, PORTAL_SCAN_MAX_APS);
    bool scanning = n < 0;
    if (n < 0) n = 0;

    char *buf = heap_caps_malloc(PORTAL_SCAN_BUF_SIZE, MALLOC_CAP_SPIRAM);
    if (!buf) {
        send_save_error(req, true, "500 Internal Server Error", "", "Memória insuficiente na placa.");
        return ESP_OK;
    }

    int off = snprintf(buf, PORTAL_SCAN_BUF_SIZE, "{\"scanning\":%s,\"networks\":[",
                       scanning ? "true" : "false");
    for (int i = 0; i < n && off > 0 && off < PORTAL_SCAN_BUF_SIZE - 160; i++) {
        char ssid_esc[96] = "";
        json_escape(aps[i].ssid, ssid_esc, sizeof(ssid_esc));
        off += snprintf(buf + off, (size_t)(PORTAL_SCAN_BUF_SIZE - off),
                        "%s{\"ssid\":\"%s\",\"rssi\":%d,\"secure\":%s,\"known\":%s}",
                        i > 0 ? "," : "",
                        ssid_esc,
                        aps[i].rssi,
                        aps[i].secure ? "true" : "false",
                        aps[i].known ? "true" : "false");
    }
    if (off > 0 && off < PORTAL_SCAN_BUF_SIZE - 3) {
        buf[off++] = ']';
        buf[off++] = '}';
        buf[off] = '\0';
        send_json_resp(req, "200 OK", buf);
    } else {
        send_save_error(req, true, "500 Internal Server Error", "", "Erro ao montar lista de redes.");
    }
    free(buf);
    return ESP_OK;
}

static esp_err_t handle_get_root(httpd_req_t *req)
{
    if (!origem_ok(req)) {
        char o[8];
        bool has_origin = httpd_req_get_hdr_value_str(req, "Origin", o, sizeof(o)) != ESP_ERR_NOT_FOUND;
        if (net_ap_active() && !host_is_portal(req) && !has_origin) {
            send_captive_redirect(req);
            return ESP_OK;
        }
        send_save_error(req, false, "403 Forbidden", "", "Acesso negado.");
        return ESP_OK;
    }
    s_last_req_us = esp_timer_get_time();
    char ssid[33] = {0}, ssid_esc[128] = {0};
    char ha_url[128] = {0}, ha_esc[256] = {0};
    net_ssid(ssid, sizeof(ssid));
    html_escape(ssid, ssid_esc, sizeof(ssid_esc));
    extras_get_ha_url(ha_url, sizeof(ha_url));
    html_escape(ha_url, ha_esc, sizeof(ha_esc));

    static const char *badge_saved = "<span class=\"saved\">Salvo na placa</span>";
    const char *wifi_saved = net_configured() ? badge_saved : "";
    const char *ha_saved = extras_has_ha_token() ? badge_saved : "";

    char u_url[128] = {0}, b_url[128] = {0}, r_url[128] = {0};
    char u_esc[256] = {0}, b_esc[256] = {0}, r_esc[256] = {0};
    char m_uri[128] = {0}, m_user[64] = {0}, m_uri_esc[256] = {0}, m_user_esc[128] = {0};
    hub_get_urls(u_url, sizeof(u_url), b_url, sizeof(b_url), r_url, sizeof(r_url));
    html_escape(u_url, u_esc, sizeof(u_esc));
    html_escape(b_url, b_esc, sizeof(b_esc));
    html_escape(r_url, r_esc, sizeof(r_esc));
    mqtt_link_get_broker(m_uri, sizeof(m_uri), m_user, sizeof(m_user));
    html_escape(m_uri, m_uri_esc, sizeof(m_uri_esc));
    html_escape(m_user, m_user_esc, sizeof(m_user_esc));
    const char *relay_saved = hub_has_relay_key() ? badge_saved : "";
    const char *mqtt_saved = mqtt_link_has_pass() ? badge_saved : "";

    char *html = heap_caps_malloc(PORTAL_HTML_BUF_SIZE, MALLOC_CAP_SPIRAM);
    if (!html) {
        send_save_error(req, false, "500 Internal Server Error", "", "Memória insuficiente na placa.");
        return ESP_OK;
    }

    int n = snprintf(
        html, PORTAL_HTML_BUF_SIZE,
        "<!DOCTYPE html><html lang=\"pt-BR\"><head>"
        "<meta charset=\"utf-8\">"
        "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
        "<title>Programação Placa - Configuração</title>"
        "<style>"
        ":root{color-scheme:dark;}"
        "body{margin:0;padding:20px 16px 36px;background:#0E0E0E;color:#E5E2E1;font-family:system-ui,-apple-system,sans-serif;}"
        ".wrap{max-width:420px;margin:0 auto;}"
        "h1{font-size:26px;line-height:1.2;margin:0 0 6px;font-weight:700;letter-spacing:-.02em;}"
        "h2{font-size:17px;margin:0 0 4px;font-weight:600;color:#FFC174;}"
        ".sub{margin:0 0 18px;font-size:14px;line-height:1.4;color:#D8C3AD;}"
        ".card{border:1px solid #2A2A2A;border-radius:12px;padding:16px;background:#1C1B1B;}"
        ".msg{margin:0 0 14px;padding:11px 12px;border-radius:10px;font-size:13px;line-height:1.4;}"
        ".msg.err{background:#2A1212;border:1px solid #C94A4A;color:#FFD6D6;}"
        ".msg.ok{background:#122618;border:1px solid #3B9C5A;color:#CFF5D9;}"
        ".msg.info{background:#1E1A12;border:1px solid #F59E0B;color:#F7DFB9;}"
        ".sr{position:absolute;width:1px;height:1px;padding:0;margin:-1px;overflow:hidden;clip:rect(0,0,0,0);white-space:nowrap;border:0;}"
        ".sess{display:flex;align-items:center;justify-content:space-between;gap:12px;margin:0 0 14px;padding:10px 12px;"
        "border-radius:10px;background:#1E1408;border:1px solid #B5752A;color:#F7DFB9;}"
        ".sess[hidden]{display:none;}"
        ".sess-p{margin:0;font-size:12.5px;line-height:1.35;}"
        ".sess-btn{margin:0;width:auto;flex-shrink:0;padding:8px 12px;font-size:12px;border-radius:8px;}"
        ".lbl{display:flex;align-items:center;justify-content:space-between;gap:8px;margin:16px 0 6px;}"
        ".lbl label{margin:0;}"
        "label{display:block;font-size:14px;font-weight:600;margin:16px 0 6px;color:#E5E2E1;}"
        ".saved{font-size:11px;font-weight:500;padding:2px 8px;border-radius:999px;background:#2E4D3A;color:#C7EBD1;white-space:nowrap;}"
        ".hint{margin:6px 0 0;font-size:12px;line-height:1.35;color:#A08E7A;}"
        ".hint strong{color:#FFC174;}"
        "input,select{width:100%%;box-sizing:border-box;min-height:46px;padding:10px 12px;border-radius:8px;"
        "border:1px solid #353534;background:#201F1F;color:#E5E2E1;font-size:15px;}"
        "input:focus,select:focus{border-color:#F59E0B;outline:none;}"
        "input::placeholder{color:#A08E7A;opacity:1;}"
        "a:focus-visible,input:focus-visible,select:focus-visible,button:focus-visible,summary:focus-visible{outline:2px solid #FFC174;outline-offset:2px;}"
        "input.err{border-color:#E05A5A;background:#221212;}"
        ".whead{display:flex;align-items:center;justify-content:space-between;gap:8px;margin:16px 0 8px;}"
        ".whead span{font-size:14px;font-weight:600;color:#E5E2E1;}"
        ".wref{margin:0;width:auto;min-height:34px;padding:6px 12px;border-radius:8px;border:1px solid #353534;"
        "background:#201F1F;color:#E5E2E1;font-size:12px;font-weight:600;display:inline-flex;align-items:center;gap:6px;}"
        ".wlist{border:1px solid #2A2A2A;border-radius:12px;overflow:hidden;background:#0E0E0E;}"
        ".wrow{margin:0;width:100%%;min-height:54px;padding:10px 12px;border:0;border-bottom:1px solid #2A2A2A;border-radius:0;"
        "background:transparent;color:#E5E2E1;font-weight:500;font-size:14px;display:flex;align-items:center;justify-content:space-between;gap:10px;text-align:left;}"
        ".wrow:last-child{border-bottom:0;}"
        ".wrow:hover{background:#1C1B1B;}"
        ".wrow.sel{background:#201F1F;border-left:4px solid #F59E0B;padding-left:8px;}"
        ".wl{display:flex;align-items:center;gap:10px;min-width:0;}"
        ".wico{flex-shrink:0;color:#D8C3AD;display:inline-flex;}"
        ".wrow.sel .wico{color:#F59E0B;}"
        ".wtxt{min-width:0;display:flex;flex-direction:column;gap:2px;}"
        ".wname{font-weight:600;color:#E5E2E1;white-space:nowrap;overflow:hidden;text-overflow:ellipsis;}"
        ".wsig{font-size:11px;color:#A08E7A;}"
        ".wr{display:flex;align-items:center;gap:6px;flex-shrink:0;}"
        ".wsec{font-size:11px;color:#A08E7A;display:inline-flex;align-items:center;gap:3px;}"
        ".wmsg{padding:14px 12px;font-size:13px;color:#A08E7A;text-align:center;}"
        ".wlink{margin:8px 0 0;width:auto;padding:4px 0;border:0;background:transparent;color:#FFC174;font-size:12.5px;font-weight:500;text-align:left;}"
        ".wlink:hover{text-decoration:underline;}"
        ".mbox{margin-top:8px;}"
        ".mbox[hidden]{display:none;}"
        ".pwrap{position:relative;}"
        ".pwrap input{padding-right:44px;}"
        ".peye{position:absolute;right:4px;top:50%%;transform:translateY(-50%%);margin:0;width:36px;height:36px;padding:0;"
        "border:0;border-radius:8px;background:transparent;color:#A08E7A;display:flex;align-items:center;justify-content:center;}"
        "details{margin-top:16px;border:1px solid #2A2A2A;border-radius:12px;padding:12px 16px;background:#1C1B1B;}"
        "summary{cursor:pointer;font-size:16px;font-weight:600;color:#FFC174;list-style:none;}"
        "summary::-webkit-details-marker{display:none;}"
        "summary::before{content:'▸ ';}"
        "details[open] summary::before{content:'▾ ';}"
        "button{margin-top:18px;width:100%%;min-height:50px;padding:12px;border:0;border-radius:12px;"
        "background:#F59E0B;color:#2A1700;font-weight:700;font-size:16px;cursor:pointer;}"
        "button:disabled{opacity:.6;cursor:wait;}"
        ".btn2{margin-top:10px;min-height:42px;background:#201F1F;color:#E5E2E1;border:1px solid #353534;font-weight:600;font-size:14px;padding:10px;border-radius:8px;}"
        ".pairbox{margin-top:16px;padding-top:12px;border-top:1px solid #2A2A2A;}"
        ".pairrow{display:none;gap:8px;margin-top:10px;align-items:center;}"
        ".pairrow.show{display:flex;}"
        ".pairrow input{font-family:ui-monospace,SFMono-Regular,Consolas,monospace;font-size:12px;}"
        ".pairrow button{margin-top:0;width:auto;white-space:nowrap;padding:10px 12px;}"
        "</style></head><body><main class=\"wrap\">"
        "<h1>Programação Placa</h1>"
        "<p class=\"sub\">Configure o Wi-Fi e a conexão com o seu PC na rede local.</p>"
        "<div id=\"msg\" class=\"msg sr\" role=\"status\" aria-live=\"polite\"></div>"
        "<section id=\"sess\" class=\"sess\" hidden>"
        "<span id=\"sess-al\" class=\"sr\" role=\"alert\"></span>"
        "<p id=\"sess-cnt\" class=\"sess-p\">O portal será fechado em <span id=\"sess-s\">60</span> s por inatividade.</p>"
        "<p id=\"sess-exp\" class=\"sess-p\" hidden>O portal pode ter sido fechado por inatividade. Reabra o portal na placa.</p>"
        "<button id=\"ext\" class=\"sess-btn\" type=\"button\">Manter sessão ativa</button>"
        "</section>"
        "<form id=\"f\" method=\"post\" action=\"/save\" novalidate>"
        "<section class=\"card\"><h2>Essencial (Wi-Fi e PC)</h2>"
        "<label for=\"code\">Código mostrado na tela da placa</label>"
        "<input id=\"code\" name=\"code\" inputmode=\"numeric\" maxlength=\"6\" placeholder=\"123456\" autocomplete=\"off\" aria-describedby=\"hint-code\" required>"
        "<p id=\"hint-code\" class=\"hint\">6 dígitos (ex.: 123456).</p>"
        "<div class=\"whead\"><span>Rede Wi-Fi (SSID)</span>"
        "<button id=\"btn_scan\" class=\"wref\" type=\"button\">↻ Atualizar redes</button></div>"
        "<div id=\"wifi_list\" class=\"wlist\" role=\"group\" aria-label=\"Redes Wi-Fi próximas\">"
        "<div class=\"wmsg\">Procurando redes Wi-Fi...</div></div>"
        "<button id=\"btn_manual\" class=\"wlink\" type=\"button\" aria-expanded=\"false\">Outra rede (digitar SSID manualmente)</button>"
        "<div id=\"manual_box\" class=\"mbox\" hidden>"
        "<label for=\"ssid\">Nome da rede (SSID)</label>"
        "<input id=\"ssid\" name=\"ssid\" maxlength=\"32\" value=\"%s\" placeholder=\"Digite o nome exato da rede Wi-Fi\" aria-describedby=\"hint-ssid\">"
        "<p id=\"hint-ssid\" class=\"hint\">Deixe vazio para manter a rede atual.</p>"
        "</div>"
        "<div class=\"lbl\"><label for=\"pass\">Senha do Wi-Fi</label>%s</div>"
        "<div class=\"pwrap\">"
        "<input id=\"pass\" name=\"pass\" type=\"password\" maxlength=\"64\" placeholder=\"••••••••\" aria-describedby=\"hint-pass\">"
        "<button id=\"btn_eye\" class=\"peye\" type=\"button\" aria-label=\"Mostrar ou ocultar senha\">👁</button>"
        "</div>"
        "<p id=\"hint-pass\" class=\"hint\">Deixe vazio para manter.</p>",
        ssid_esc, wifi_saved);

    if (n > 0 && n < PORTAL_HTML_BUF_SIZE) {
        n += snprintf(
            html + n, (size_t)(PORTAL_HTML_BUF_SIZE - n),
            "<label for=\"usage_url\">Tokenserver do PC</label>"
            "<input id=\"usage_url\" name=\"usage_url\" maxlength=\"127\" value=\"%s\" placeholder=\"http://192.168.1.10:8737/api/tokens\" aria-describedby=\"hint-usage_url\">"
            "<p id=\"hint-usage_url\" class=\"hint\">https:// ou http:// local.</p>"
            "<label for=\"bridge_url\">Ponte Lumen do PC</label>"
            "<input id=\"bridge_url\" name=\"bridge_url\" maxlength=\"127\" value=\"%s\" placeholder=\"http://192.168.1.10:8737\" aria-describedby=\"hint-bridge_url\">"
            "<p id=\"hint-bridge_url\" class=\"hint\">Use https:// ou http:// local; porta <strong>:8737</strong> (não use :8787, que pode causar pausa de até 10 min).</p>"
            "<div class=\"pairbox\">"
            "<label for=\"pair_key\">Chave de pareamento (rede local)</label>"
            "<p class=\"hint\">Digite o código de 6 dígitos acima para revelar e copiar a chave para o app da bandeja do PC.</p>"
            "<button id=\"btn_pair\" class=\"btn2\" type=\"button\">Revelar chave de pareamento</button>"
            "<div id=\"pair_row\" class=\"pairrow\">"
            "<input id=\"pair_key\" type=\"text\" readonly aria-label=\"Chave de pareamento\">"
            "<button id=\"btn_copy_pair\" class=\"btn2\" type=\"button\">Copiar</button>"
            "</div>"
            "</div>",
            u_esc, b_esc);
    }
    if (n > 0 && n < PORTAL_HTML_BUF_SIZE) {
        n += snprintf(
            html + n, (size_t)(PORTAL_HTML_BUF_SIZE - n),
            "</section>"
            "<details id=\"adv\"><summary>Integrações opcionais</summary>");
    }
    if (n > 0 && n < PORTAL_HTML_BUF_SIZE) {
        n += snprintf(
            html + n, (size_t)(PORTAL_HTML_BUF_SIZE - n),
            "<label for=\"relay_url\">Relay Cloudflare</label>"
            "<input id=\"relay_url\" name=\"relay_url\" maxlength=\"127\" value=\"%s\" placeholder=\"https://seu-relay.workers.dev\" aria-describedby=\"hint-relay_url\">"
            "<p id=\"hint-relay_url\" class=\"hint\">Apenas https://.</p>"
            "<div class=\"lbl\"><label for=\"relay_key\">Chave do Relay</label>%s</div>"
            "<input id=\"relay_key\" name=\"relay_key\" type=\"password\" maxlength=\"127\" aria-describedby=\"hint-relay_key\">"
            "<p id=\"hint-relay_key\" class=\"hint\">Deixe vazio para manter.</p>"
            "<label for=\"mqtt_uri\">Servidor MQTT</label>"
            "<input id=\"mqtt_uri\" name=\"mqtt_uri\" maxlength=\"127\" value=\"%s\" placeholder=\"mqtts://host.hivemq.cloud:8883\" aria-describedby=\"hint-mqtt_uri\">"
            "<p id=\"hint-mqtt_uri\" class=\"hint\">Apenas mqtts://.</p>"
            "<label for=\"mqtt_user\">Usuário MQTT</label>"
            "<input id=\"mqtt_user\" name=\"mqtt_user\" maxlength=\"63\" value=\"%s\">"
            "<div class=\"lbl\"><label for=\"mqtt_pass\">Senha MQTT</label>%s</div>"
            "<input id=\"mqtt_pass\" name=\"mqtt_pass\" type=\"password\" maxlength=\"95\" aria-describedby=\"hint-mqtt_pass\">"
            "<p id=\"hint-mqtt_pass\" class=\"hint\">Deixe vazio para manter.</p>",
            r_esc, relay_saved, m_uri_esc, m_user_esc, mqtt_saved);
    }
    if (n > 0 && n < PORTAL_HTML_BUF_SIZE) {
        n += snprintf(
            html + n, (size_t)(PORTAL_HTML_BUF_SIZE - n),
            "<label for=\"ha_url\">Home Assistant</label>"
            "<input id=\"ha_url\" name=\"ha_url\" maxlength=\"127\" value=\"%s\" placeholder=\"http://homeassistant.local:8123\" aria-describedby=\"hint-ha_url\">"
            "<p id=\"hint-ha_url\" class=\"hint\">https:// ou http:// local.</p>"
            "<div class=\"lbl\"><label for=\"ha_token\">Token do Home Assistant</label>%s</div>"
            "<input id=\"ha_token\" name=\"ha_token\" type=\"password\" maxlength=\"255\" aria-describedby=\"hint-ha_token\">"
            "<p id=\"hint-ha_token\" class=\"hint\">Deixe vazio para manter.</p>"
            "</details>"
            "<button id=\"btn\" type=\"submit\">Salvar</button>"
            "</form></main>"
            "<script>"
            "(function(){"
            "function $(i){return document.getElementById(i);}"
            "var f=$('f'),m=$('msg'),b=$('btn'),adv=$('adv'),"
            "sb=$('sess'),sa=$('sess-al'),sc=$('sess-cnt'),se=$('sess-exp'),"
            "ss=$('sess-s'),eb=$('ext'),"
            "tm=null,dl=Date.now()+300000,warned=false,expired=false;"
            "function at(el,k,v){v?el.setAttribute(k,v):el.removeAttribute(k);}"
            "function show(t,c){var e=c==='err';at(m,'role',e?'alert':'status');at(m,'aria-live',e?'assertive':'polite');m.textContent=t;m.className='msg '+c;}"
            "function resetSess(sec){"
            "var s=(typeof sec==='number'&&sec>0)?sec:300;"
            "dl=Date.now()+s*1000;"
            "if(s>60){warned=false;expired=false;sb.hidden=true;sc.hidden=false;se.hidden=true;sa.textContent='';}"
            "}"
            "function tickSess(){"
            "var rem=Math.max(0,Math.ceil((dl-Date.now())/1000));"
            "if(rem<=60&&rem>0){"
            "ss.textContent=String(rem);"
            "sc.hidden=false;se.hidden=true;sb.hidden=false;"
            "if(!warned){warned=true;sa.textContent='O portal será fechado em '+rem+' s por inatividade. Use Manter sessão ativa para continuar.';}"
            "}else if(rem===0){"
            "sc.hidden=true;se.hidden=false;sb.hidden=false;"
            "if(!expired){expired=true;sa.textContent='Sessão do portal expirada por inatividade. Reabra o portal na placa.';}"
            "}"
            "}"
            "setInterval(tickSess,1000);"
            "eb.addEventListener('click',function(){"
            "eb.disabled=true;"
            "fetch('/status',{headers:{'Accept':'application/json'},cache:'no-store'})"
            ".then(function(r){if(!r.ok)throw new Error('st');return r.json();})"
            ".then(function(s){"
            "eb.disabled=false;"
            "resetSess(s&&s.idle_remaining_s);"
            "show('Sessão do portal renovada por mais 5 minutos.','ok');"
            "})"
            ".catch(function(){"
            "eb.disabled=false;"
            "show('Não foi possível renovar a sessão. O portal pode ter sido fechado; reabra o portal na tela da placa.','err');"
            "});"
            "});"
            "function clrEl(el){if(!el||!el.classList)return;el.classList.remove('err');at(el,'aria-invalid');at(el,'aria-describedby',(el.getAttribute('aria-describedby')||'').replace(/(^|\\s)msg(?=\\s|$)/g,'').trim());}"
            "function clr(){f.querySelectorAll('.err,[aria-invalid]').forEach(clrEl);}"
            "function stopPoll(){if(tm){clearTimeout(tm);tm=null;}}"
            "function flag(name,txt){"
            "show(txt,'err');"
            "var el=name&&f.elements[name];"
            "if(el){el.classList.add('err');at(el,'aria-invalid','true');var d=el.getAttribute('aria-describedby')||'';if(!/(^|\\s)msg(\\s|$)/.test(d))at(el,'aria-describedby',(d?d+' ':'')+'msg');if(adv&&adv.contains(el))adv.open=true;el.focus();}"
            "}"
            "function isPriv(h){"
            "if(!h||h.indexOf('@')>=0)return false;"
            "var p=h.match(/^(\\d+)\\.(\\d+)\\.(\\d+)\\.(\\d+)$/);"
            "if(p){var a=+p[1],c=+p[2],d=+p[3],e=+p[4];"
            "if(a>255||c>255||d>255||e>255)return false;"
            "return a===10||(a===172&&c>=16&&c<=31)||(a===192&&c===168)||(a===100&&c>=64&&c<=127);}"
            "return /\\.local$/i.test(h)||h.indexOf('.')<0;"
            "}"
            "function urlOk(u,r){"
            "if(!u)return true;"
            "if(r===1)return u.indexOf('mqtts://')===0&&u.length>8;"
            "if(u.indexOf('https://')===0)return u.length>8;"
            "if(r===2||u.indexOf('http://')!==0)return false;"
            "var h=u.slice(7).split(/[:\\/?#]/)[0];"
            "return isPriv(h);"
            "}"
            "function validate(){"
            "var cd=(f.elements.code?f.elements.code.value:'').trim();"
            "if(!/^\\d{6}$/.test(cd)){flag('code','Informe o código de 6 dígitos mostrado na tela da placa.');return false;}"
            "var cs=["
            "['usage_url',0,'Tokenserver: use https:// ou http:// só com endereço da rede local'],"
            "['bridge_url',0,'Ponte Lumen: use https:// ou http:// só com endereço da rede local'],"
            "['relay_url',2,'Relay precisa começar com https://'],"
            "['mqtt_uri',1,'Servidor MQTT precisa começar com mqtts://'],"
            "['ha_url',0,'Home Assistant: use https:// ou http:// só com endereço da rede local']"
            "];"
            "for(var i=0;i<cs.length;i++){"
            "var el=f.elements[cs[i][0]];"
            "if(el&&!urlOk(el.value.trim(),cs[i][1])){flag(cs[i][0],cs[i][2]);return false;}"
            "}"
            "return true;"
            "}"
            "f.addEventListener('input',function(e){var t=e.target;if(t&&t.classList&&t.classList.contains('err'))clrEl(t);});"
            "var wl=$('wifi_list'),bs=$('btn_scan'),bm=$('btn_manual'),mb=$('manual_box'),si=$('ssid'),pi=$('pass'),be=$('btn_eye'),stm=null;"
            "function sigLbl(r){return r>-60?'Sinal forte':r>-75?'Sinal médio':'Sinal fraco';}"
            "function wifiSvg(r){var p=r>-60?'M2 8.5a14 14 0 0 1 20 0M5 12a10 10 0 0 1 14 0M8.5 15.5a5 5 0 0 1 7 0':r>-75?'M5 12a10 10 0 0 1 14 0M8.5 15.5a5 5 0 0 1 7 0':'M8.5 15.5a5 5 0 0 1 7 0';"
            "return '<svg width=\"18\" height=\"18\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"2\" stroke-linecap=\"round\" aria-hidden=\"true\"><path d=\"'+p+'\"/><circle cx=\"12\" cy=\"19\" r=\"1.2\" fill=\"currentColor\"/></svg>';}"
            "function lockSvg(){return '<svg width=\"14\" height=\"14\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"2\" aria-hidden=\"true\"><rect x=\"5\" y=\"11\" width=\"14\" height=\"10\" rx=\"2\"/><path d=\"M8 11V7a4 4 0 0 1 8 0v4\"/></svg>';}"
            "function markSel(ssid){"
            "var rows=wl?wl.querySelectorAll('.wrow'):[];"
            "for(var i=0;i<rows.length;i++){var on=rows[i].dataset.ssid===ssid;rows[i].classList.toggle('sel',on);at(rows[i],'aria-pressed',on?'true':'false');}"
            "}"
            "function renderNets(nets){"
            "if(!wl)return;wl.textContent='';"
            "if(!nets||!nets.length){var d=document.createElement('div');d.className='wmsg';d.textContent='Nenhuma rede encontrada. Use Outra rede ou tente atualizar.';wl.appendChild(d);return;}"
            "var cur=si?si.value:'';"
            "for(var i=0;i<nets.length;i++){"
            "(function(net){"
            "var btn=document.createElement('button');btn.type='button';btn.className='wrow';btn.dataset.ssid=net.ssid||'';"
            "var sel=cur&&net.ssid===cur;if(sel)btn.classList.add('sel');at(btn,'aria-pressed',sel?'true':'false');"
            "var L=document.createElement('span');L.className='wl';"
            "var ico=document.createElement('span');ico.className='wico';ico.innerHTML=wifiSvg(net.rssi);"
            "var tx=document.createElement('span');tx.className='wtxt';"
            "var nm=document.createElement('span');nm.className='wname';nm.textContent=net.ssid||'';"
            "var sg=document.createElement('span');sg.className='wsig';sg.textContent=sigLbl(net.rssi);"
            "tx.appendChild(nm);tx.appendChild(sg);L.appendChild(ico);L.appendChild(tx);"
            "var R=document.createElement('span');R.className='wr';"
            "if(net.known){var sv=document.createElement('span');sv.className='saved';sv.textContent='Salvo na placa';R.appendChild(sv);}"
            "var sc=document.createElement('span');sc.className='wsec';"
            "if(net.secure){sc.innerHTML=lockSvg();var st=document.createElement('span');st.textContent='Protegida';sc.appendChild(st);}else{sc.textContent='Aberta';}"
            "R.appendChild(sc);btn.appendChild(L);btn.appendChild(R);"
            "btn.addEventListener('click',function(){"
            "if(si)si.value=net.ssid||'';markSel(net.ssid||'');"
            "if(mb&&!mb.hidden){mb.hidden=true;if(bm)at(bm,'aria-expanded','false');}"
            "if(net.secure&&pi)pi.focus();"
            "});"
            "wl.appendChild(btn);"
            "})(nets[i]);"
            "}"
            "}"
            "function stopScanPoll(){if(stm){clearTimeout(stm);stm=null;}}"
            "function loadScan(refresh,tries){"
            "stopScanPoll();"
            "if(bs&&refresh){bs.disabled=true;bs.textContent='Procurando...';}"
            "fetch(refresh?'/scan?refresh=1':'/scan',{headers:{'Accept':'application/json'},cache:'no-store'})"
            ".then(function(r){if(!r.ok)throw new Error('sc');return r.json();})"
            ".then(function(d){"
            "if(d&&d.scanning&&tries>0){"
            "if(wl&&!wl.querySelector('.wrow')){wl.textContent='';var p=document.createElement('div');p.className='wmsg';p.textContent='Procurando redes Wi-Fi...';wl.appendChild(p);}"
            "stm=setTimeout(function(){loadScan(false,tries-1);},1000);return;"
            "}"
            "if(bs){bs.disabled=false;bs.textContent='↻ Atualizar redes';}"
            "renderNets(d&&d.networks);"
            "})"
            ".catch(function(){"
            "if(bs){bs.disabled=false;bs.textContent='↻ Atualizar redes';}"
            "if(wl&&!wl.querySelector('.wrow')){wl.textContent='';var e=document.createElement('div');e.className='wmsg';e.textContent='Não foi possível listar as redes. Use Outra rede.';wl.appendChild(e);}"
            "});"
            "}"
            "if(bs)bs.addEventListener('click',function(){loadScan(true,15);});"
            "if(bm&&mb)bm.addEventListener('click',function(){"
            "var open=mb.hidden;mb.hidden=!open;at(bm,'aria-expanded',open?'true':'false');"
            "if(open&&si){markSel('');si.focus();}"
            "});"
            "if(be&&pi)be.addEventListener('click',function(){"
            "var showPass=pi.type==='password';pi.type=showPass?'text':'password';be.textContent=showPass?'🙈':'👁';"
            "});"
            "loadScan(false,15);"
            "var bp=document.getElementById('btn_pair'),pr=document.getElementById('pair_row'),"
            "pk=document.getElementById('pair_key'),bc=document.getElementById('btn_copy_pair');"
            "if(bp&&pr&&pk&&bc){"
            "bp.addEventListener('click',function(){"
            "clr();"
            "var cd=(f.elements.code?f.elements.code.value:'').trim();"
            "if(!/^\\d{6}$/.test(cd)){flag('code','Informe o código de 6 dígitos mostrado na tela da placa.');return;}"
            "bp.disabled=true;bp.textContent='Validando...';"
            "fetch('/pairing-key',{method:'POST',headers:{'Accept':'application/json','Content-Type':'application/x-www-form-urlencoded'},"
            "body:'code='+encodeURIComponent(cd)})"
            ".then(function(r){return r.json().then(function(d){return{ok:r.ok,d:d};});})"
            ".then(function(res){"
            "bp.disabled=false;bp.textContent='Revelar chave de pareamento';"
            "var d=res.d||{};"
            "if(!res.ok||!d.ok||!d.key){flag(d.field||'code',d.message||'Não foi possível obter a chave.');return;}"
            "pk.value=d.key;pr.classList.add('show');"
            "show('Chave carregada. Copie e cole em \"Parear placa...\" na bandeja do PC.','ok');"
            "})"
            ".catch(function(){"
            "bp.disabled=false;bp.textContent='Revelar chave de pareamento';"
            "show('Falha de comunicação com a placa.','err');"
            "});"
            "});"
            "bc.addEventListener('click',function(){"
            "if(!pk.value)return;"
            "function done(){bc.textContent='Copiada!';setTimeout(function(){bc.textContent='Copiar';},1500);}"
            "if(navigator.clipboard&&navigator.clipboard.writeText){"
            "navigator.clipboard.writeText(pk.value).then(done).catch(function(){pk.select();document.execCommand('copy');done();});"
            "}else{pk.select();document.execCommand('copy');done();}"
            "});"
            "}"
            "function poll(n,netErr){"
            "if(n<=0){show('A placa ainda está tentando conectar. Confira o status na tela.','info');return;}"
            "fetch('/status',{headers:{'Accept':'application/json'},cache:'no-store'})"
            ".then(function(r){return r.json();})"
            ".then(function(s){"
            "resetSess(s&&s.idle_remaining_s);"
            "var extra=(s.ssid?' ('+s.ssid+')':'')+(s.bridge_mode&&s.bridge_mode!=='none'?' · '+s.bridge_mode:'');"
            "if(s.state==='ok'){show('Conectado ao Wi-Fi'+extra+'! IP: '+(s.ip||'obtido'),'ok');return;}"
            "if(s.state==='failed'){show('Não foi possível conectar ao Wi-Fi. Verifique o nome e a senha da rede.','err');return;}"
            "show('Conectando ao Wi-Fi'+(s.ssid?' ('+s.ssid+')':'')+'...','info');"
            "tm=setTimeout(function(){poll(n-1,0);},1000);"
            "})"
            ".catch(function(){"
            "if(netErr>=5){show('Sem resposta da placa. Confira a conexão Wi-Fi na tela.','info');return;}"
            "tm=setTimeout(function(){poll(n-1,netErr+1);},1000);"
            "});"
            "}"
            "f.addEventListener('submit',function(e){"
            "e.preventDefault();stopPoll();clr();"
            "if(!validate())return;"
            "b.disabled=true;b.textContent='Salvando...';"
            "var body=new URLSearchParams(new FormData(f)).toString();"
            "fetch('/save',{method:'POST',headers:{'Accept':'application/json','Content-Type':'application/x-www-form-urlencoded'},body:body})"
            ".then(function(r){return r.json().then(function(d){return{ok:r.ok,d:d};});})"
            ".then(function(res){"
            "b.disabled=false;b.textContent='Salvar';"
            "var d=res.d||{};"
            "if(!res.ok||!d.ok){"
            "flag(d.field||'',d.message||'Não foi possível salvar. Tente novamente.');"
            "return;"
            "}"
            "resetSess(300);"
            "if(d.wifi_connecting){"
            "show('Conectando ao Wi-Fi...','info');"
            "tm=setTimeout(function(){poll(30,0);},1000);"
            "}else{"
            "show(d.message||'Configurações salvas na placa!','ok');"
            "}"
            "})"
            ".catch(function(){"
            "b.disabled=false;b.textContent='Salvar';"
            "show('Falha de comunicação com a placa. Verifique a conexão e tente novamente.','err');"
            "});"
            "});"
            "})();"
            "</script>"
            "</body></html>",
            ha_esc, ha_saved);
    }

    httpd_resp_set_type(req, "text/html; charset=utf-8");
    if (n > 0 && n < PORTAL_HTML_BUF_SIZE) {
        httpd_resp_send(req, html, n);
    } else {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Erro HTML");
    }
    free(html);
    return ESP_OK;
}

static esp_err_t handle_post_save(httpd_req_t *req)
{
    bool as_json = wants_json(req);

    if (!origem_ok(req)) {
        send_save_error(req, as_json, "403 Forbidden", "", "Acesso negado.");
        return ESP_OK;
    }
    s_last_req_us = esp_timer_get_time();
    if (s_fails >= CODE_MAX_FAILS) {
        send_save_error(req, as_json, "403 Forbidden", "code",
                        "Muitas tentativas. Reabra o portal na placa.");
        return ESP_OK;
    }
    if (req->content_len <= 0 || req->content_len > PORTAL_BODY_MAX_LEN) {
        send_save_error(req, as_json, "400 Bad Request", "", "Dados inválidos.");
        return ESP_OK;
    }

    char *body = heap_caps_malloc((size_t)req->content_len + 1, MALLOC_CAP_SPIRAM);
    if (!body) {
        send_save_error(req, as_json, "500 Internal Server Error", "",
                        "Memória insuficiente na placa. Tente novamente.");
        return ESP_OK;
    }
    int total = req->content_len;
    int received = 0;
    while (received < total) {
        int r = httpd_req_recv(req, body + received, total - received);
        if (r <= 0) {
            if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
            free(body);
            send_save_error(req, as_json, "500 Internal Server Error", "",
                            "Erro ao ler os dados enviados. Tente novamente.");
            return ESP_OK;
        }
        received += r;
    }
    body[received] = '\0';

    struct {
        char ssid[65];
        char pass[65];
        char city[65];
        char m_uri[128];
        char m_user[64];
        char m_pass[96];
        char u_url[128];
        char b_url[128];
        char r_url[128];
        char r_key[128];
        char ha_url[128];
        char ha_tok[256];
        char code[16];
        char c_m_uri[128];
        char c_u_url[128];
        char c_b_url[128];
        char c_r_url[128];
        char c_ha_url[128];
    } *campos = heap_caps_calloc(1, sizeof(*campos), MALLOC_CAP_SPIRAM);
    if (!campos) {
        free(body);
        send_save_error(req, as_json, "500 Internal Server Error", "",
                        "Memória insuficiente na placa. Tente novamente.");
        return ESP_OK;
    }

    bool has_hub_fields = false, has_ha_fields = false, has_mqtt = false;
    char *saveptr = NULL;
    for (char *pair = strtok_r(body, "&", &saveptr);
         pair != NULL;
         pair = strtok_r(NULL, "&", &saveptr)) {
        char *eq = strchr(pair, '=');
        if (!eq) continue;
        *eq = '\0';
        char key[32];
        char val[256];
        url_decode(pair, key, sizeof(key));
        url_decode(eq + 1, val, sizeof(val));

        if (strcmp(key, "ssid") == 0) strlcpy(campos->ssid, val, sizeof(campos->ssid));
        else if (strcmp(key, "pass") == 0) strlcpy(campos->pass, val, sizeof(campos->pass));
        else if (strcmp(key, "city") == 0) strlcpy(campos->city, val, sizeof(campos->city));
        else if (strcmp(key, "mqtt_uri") == 0) { strlcpy(campos->m_uri, val, sizeof(campos->m_uri)); has_mqtt = true; }
        else if (strcmp(key, "mqtt_user") == 0) strlcpy(campos->m_user, val, sizeof(campos->m_user));
        else if (strcmp(key, "mqtt_pass") == 0) strlcpy(campos->m_pass, val, sizeof(campos->m_pass));
        else if (strcmp(key, "usage_url") == 0) { strlcpy(campos->u_url, val, sizeof(campos->u_url)); has_hub_fields = true; }
        else if (strcmp(key, "bridge_url") == 0) { strlcpy(campos->b_url, val, sizeof(campos->b_url)); has_hub_fields = true; }
        else if (strcmp(key, "relay_url") == 0) { strlcpy(campos->r_url, val, sizeof(campos->r_url)); has_hub_fields = true; }
        else if (strcmp(key, "relay_key") == 0) { strlcpy(campos->r_key, val, sizeof(campos->r_key)); has_hub_fields = true; }
        else if (strcmp(key, "ha_url") == 0) { strlcpy(campos->ha_url, val, sizeof(campos->ha_url)); has_ha_fields = true; }
        else if (strcmp(key, "ha_token") == 0) { strlcpy(campos->ha_tok, val, sizeof(campos->ha_tok)); has_ha_fields = true; }
        else if (strcmp(key, "code") == 0) strlcpy(campos->code, val, sizeof(campos->code));
    }

    if (!codigo_ok(campos->code)) {
        free(body);
        free(campos);
        int rem = remaining_attempts();
        char err_msg[128];
        if (rem > 0) {
            snprintf(err_msg, sizeof(err_msg),
                     "Código incorreto. Restam %d de %d tentativas.", rem, CODE_MAX_FAILS);
        } else {
            strlcpy(err_msg, "Código incorreto. Muitas tentativas. Reabra o portal na placa.",
                    sizeof(err_msg));
        }
        send_save_error(req, as_json, "403 Forbidden", "code", err_msg);
        return ESP_OK;
    }

    // So valida o que mudou: valores antigos ja guardados nao travam o salvar.
    extras_get_ha_url(campos->c_ha_url, sizeof(campos->c_ha_url));
    mqtt_link_get_broker(campos->c_m_uri, sizeof(campos->c_m_uri), NULL, 0);
    hub_get_urls(campos->c_u_url, sizeof(campos->c_u_url), campos->c_b_url, sizeof(campos->c_b_url),
                 campos->c_r_url, sizeof(campos->c_r_url));
    const char *bad = NULL;
    const char *bad_field = "";
    if (strcmp(campos->m_uri, campos->c_m_uri) && !url_valida(campos->m_uri, 1)) {
        bad = "Servidor MQTT precisa começar com mqtts://";
        bad_field = "mqtt_uri";
    } else if (strcmp(campos->r_url, campos->c_r_url) && !url_valida(campos->r_url, 2)) {
        bad = "Relay precisa começar com https://";
        bad_field = "relay_url";
    } else if (strcmp(campos->b_url, campos->c_b_url) && !url_valida(campos->b_url, 0)) {
        bad = "Ponte Lumen: use https:// ou http:// só com endereço da rede local";
        bad_field = "bridge_url";
    } else if (strcmp(campos->u_url, campos->c_u_url) && !url_valida(campos->u_url, 0)) {
        bad = "Tokenserver: use https:// ou http:// só com endereço da rede local";
        bad_field = "usage_url";
    } else if (strcmp(campos->ha_url, campos->c_ha_url) && !url_valida(campos->ha_url, 0)) {
        bad = "Home Assistant: use https:// ou http:// só com endereço da rede local";
        bad_field = "ha_url";
    }
    if (bad) {
        free(body);
        free(campos);
        send_save_error(req, as_json, "400 Bad Request", bad_field, bad);
        return ESP_OK;
    }

    if (campos->city[0]) weather_request_city(campos->city);
    if (has_mqtt) mqtt_link_set_broker(campos->m_uri[0] ? campos->m_uri : NULL, campos->m_user, campos->m_pass);  // uri/senha vazias mantem as atuais
    if (has_hub_fields) {
        hub_set_urls(campos->u_url, campos->b_url, campos->r_url, campos->r_key[0] ? campos->r_key : NULL);
    }
    if (has_ha_fields) {
        extras_set_ha(campos->ha_url, campos->ha_tok[0] ? campos->ha_tok : NULL);
    }
    char cur_ssid[33] = "";
    net_ssid(cur_ssid, sizeof(cur_ssid));
    bool ssid_changed = campos->ssid[0] != '\0' && strcmp(campos->ssid, cur_ssid) != 0;
    bool wifi_connecting = campos->ssid[0] != '\0' && (ssid_changed || campos->pass[0] != '\0');
    if (wifi_connecting) net_connect_new(campos->ssid, campos->pass);

    free(body);
    free(campos);

    if (as_json) {
        char resp[160];
        snprintf(resp, sizeof(resp),
                 "{\"ok\":true,\"message\":\"Configurações salvas na placa!\",\"wifi_connecting\":%s}",
                 wifi_connecting ? "true" : "false");
        send_json_resp(req, "200 OK", resp);
        return ESP_OK;
    }

    static const char *resp_html_ok =
        "<!DOCTYPE html><html lang=\"pt-BR\"><head>"
        "<meta charset=\"utf-8\">"
        "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
        "<title>Configurações salvas - Programação Placa</title>"
        "<style>"
        ":root{color-scheme:dark;}"
        "body{margin:0;padding:24px;background:#000;color:#F3EEE6;font-family:system-ui,sans-serif;text-align:center;}"
        "h1{font-size:20px;margin:0 0 8px;font-weight:700;}"
        "a{display:inline-block;margin-top:16px;padding:10px 18px;border-radius:8px;"
        "background:#E99A3D;color:#000;text-decoration:none;font-weight:700;}"
        "a:focus-visible{outline:2px solid #F3EEE6;outline-offset:2px;}"
        "</style></head><body><main>"
        "<h1>Configurações salvas na placa!</h1>"
        "<a href=\"/\">Voltar</a>"
        "</main></body></html>";
    static const char *resp_html_wifi =
        "<!DOCTYPE html><html lang=\"pt-BR\"><head>"
        "<meta charset=\"utf-8\">"
        "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
        "<title>Configurações salvas - Programação Placa</title>"
        "<style>"
        ":root{color-scheme:dark;}"
        "body{margin:0;padding:24px;background:#000;color:#F3EEE6;font-family:system-ui,sans-serif;text-align:center;}"
        "h1{font-size:20px;margin:0 0 8px;font-weight:700;}"
        "a{display:inline-block;margin-top:16px;padding:10px 18px;border-radius:8px;"
        "background:#E99A3D;color:#000;text-decoration:none;font-weight:700;}"
        "a:focus-visible{outline:2px solid #F3EEE6;outline-offset:2px;}"
        "</style></head><body><main>"
        "<h1>Configurações salvas na placa!</h1>"
        "<p>Conectando ao Wi-Fi...</p>"
        "<a href=\"/\">Voltar</a>"
        "</main></body></html>";

    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_send(req, wifi_connecting ? resp_html_wifi : resp_html_ok, HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

static esp_err_t handle_post_pairing_key(httpd_req_t *req)
{
    s_last_req_us = esp_timer_get_time();
    if (!origem_ok(req)) {
        send_save_error(req, true, "403 Forbidden", "", "Acesso negado.");
        return ESP_OK;
    }
    if (s_fails >= CODE_MAX_FAILS) {
        send_save_error(req, true, "403 Forbidden", "code",
                        "Muitas tentativas. Reabra o portal na placa.");
        return ESP_OK;
    }
    if (req->content_len <= 0 || req->content_len > 256) {
        send_save_error(req, true, "400 Bad Request", "code", "Código inválido.");
        return ESP_OK;
    }

    char body[257];
    int total = req->content_len;
    int received = 0;
    while (received < total) {
        int r = httpd_req_recv(req, body + received, total - received);
        if (r <= 0) {
            if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
            send_save_error(req, true, "500 Internal Server Error", "",
                            "Erro ao ler os dados enviados.");
            return ESP_OK;
        }
        received += r;
    }
    body[received] = '\0';

    char code[16] = "";
    char *saveptr = NULL;
    for (char *pair = strtok_r(body, "&", &saveptr);
         pair != NULL;
         pair = strtok_r(NULL, "&", &saveptr)) {
        char *eq = strchr(pair, '=');
        if (!eq) continue;
        *eq = '\0';
        char key[32], val[64];
        url_decode(pair, key, sizeof(key));
        url_decode(eq + 1, val, sizeof(val));
        if (strcmp(key, "code") == 0) strlcpy(code, val, sizeof(code));
    }

    if (!codigo_ok(code)) {
        int rem = remaining_attempts();
        char err_msg[128];
        if (rem > 0) {
            snprintf(err_msg, sizeof(err_msg),
                     "Código incorreto. Restam %d de %d tentativas.", rem, CODE_MAX_FAILS);
        } else {
            strlcpy(err_msg, "Código incorreto. Muitas tentativas. Reabra o portal na placa.",
                    sizeof(err_msg));
        }
        send_save_error(req, true, "403 Forbidden", "code", err_msg);
        return ESP_OK;
    }

    char key_hex[72] = "";
    char room[16] = "";
    mqtt_link_key(key_hex, sizeof(key_hex));
    mqtt_link_room(room, sizeof(room));
    if (strlen(key_hex) != 64) {
        send_save_error(req, true, "500 Internal Server Error", "",
                        "Chave de pareamento indisponível.");
        return ESP_OK;
    }

    char key_esc[144] = "";
    char room_esc[40] = "";
    json_escape(key_hex, key_esc, sizeof(key_esc));
    json_escape(room, room_esc, sizeof(room_esc));
    char resp[256];
    snprintf(resp, sizeof(resp), "{\"ok\":true,\"key\":\"%s\",\"room\":\"%s\"}", key_esc, room_esc);
    send_json_resp(req, "200 OK", resp);
    return ESP_OK;
}

bool portal_start(bool with_softap)
{
    if (s_srv) return true;

    gen_credentials();
    s_last_req_us = esp_timer_get_time();
    if (!s_idle_tmr) {
        const esp_timer_create_args_t ta = {.callback = idle_cb, .name = "portal_idle"};
        esp_timer_create(&ta, &s_idle_tmr);
    }
    if (with_softap && !net_ap_start("Programacao-Placa", s_ap_pass)) {
        ESP_LOGW(TAG, "falha ao iniciar SoftAP");
        return false;
    }
    if (with_softap && !dns_start()) {
        ESP_LOGW(TAG, "DNS cativo indisponível; portal segue acessível em 192.168.4.1");
    }

    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.stack_size = 6144;
    cfg.max_uri_handlers = 10;
    cfg.lru_purge_enable = true;

    if (httpd_start(&s_srv, &cfg) != ESP_OK) {
        ESP_LOGE(TAG, "falha ao iniciar httpd");
        s_srv = NULL;
        if (with_softap) {
            dns_stop();
            net_ap_stop();
        }
        return false;
    }

    const httpd_uri_t get_root = {
        .uri = "/",
        .method = HTTP_GET,
        .handler = handle_get_root,
    };
    const httpd_uri_t post_save = {
        .uri = "/save",
        .method = HTTP_POST,
        .handler = handle_post_save,
    };
    const httpd_uri_t get_status = {
        .uri = "/status",
        .method = HTTP_GET,
        .handler = handle_get_status,
    };
    const httpd_uri_t get_scan = {
        .uri = "/scan",
        .method = HTTP_GET,
        .handler = handle_get_scan,
    };
    const httpd_uri_t post_pairing_key = {
        .uri = "/pairing-key",
        .method = HTTP_POST,
        .handler = handle_post_pairing_key,
    };
    httpd_register_uri_handler(s_srv, &get_root);
    httpd_register_uri_handler(s_srv, &post_save);
    httpd_register_uri_handler(s_srv, &get_status);
    httpd_register_uri_handler(s_srv, &get_scan);
    httpd_register_uri_handler(s_srv, &post_pairing_key);
    httpd_register_err_handler(s_srv, HTTPD_404_NOT_FOUND, handle_http_404);

    if (with_softap && net_new_state() != NET_NEW_TRYING && net_scan_results(NULL, 0) >= 0) {
        net_scan();
        s_last_scan_us = esp_timer_get_time();
    }

    if (s_idle_tmr) esp_timer_start_periodic(s_idle_tmr, 10 * 1000000);
    ESP_LOGI(TAG, "portal ativo (softap=%d)", with_softap ? 1 : 0);
    return true;
}

void portal_stop(void)
{
    if (s_idle_tmr) esp_timer_stop(s_idle_tmr);
    memset(s_ap_pass, 0, sizeof(s_ap_pass));
    memset(s_code, 0, sizeof(s_code));
    // o timer de inatividade (task esp_timer) e a tela (LVGL) podem parar ao mesmo tempo
    httpd_handle_t srv = __atomic_exchange_n(&s_srv, NULL, __ATOMIC_ACQ_REL);
    if (!srv) return;
    dns_stop();
    httpd_stop(srv);
    net_ap_stop();
    ESP_LOGI(TAG, "portal parado");
}

bool portal_active(void)
{
    return s_srv != NULL;
}
