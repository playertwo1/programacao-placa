#include "portal.h"

#include <ctype.h>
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
#include "hub.h"
#include "mqtt_link.h"
#include "net.h"
#include "sdkconfig.h"
#include "weather.h"

static const char *TAG = "portal";

static httpd_handle_t s_srv;

// Sessao do portal: senha do AP, codigo de acesso e controle de inatividade.
#define PORTAL_IDLE_US (5LL * 60 * 1000000)
#define CODE_MAX_FAILS 5
#define PORTAL_HTML_BUF_SIZE 32768
#define PORTAL_BODY_MAX_LEN 4096
static char s_ap_pass[9];
static char s_code[7];
static volatile int64_t s_last_req_us;
static int s_fails;
static esp_timer_handle_t s_idle_tmr;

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

// Host (e Origin, se vier) tem de ser o IP do AP ou o IP da placa na rede.
static bool origem_ok(httpd_req_t *req)
{
    char sta[16] = "";
    net_ip(sta, sizeof(sta));
    char h[48];
    if (httpd_req_get_hdr_value_str(req, "Host", h, sizeof(h)) != ESP_OK) return false;
    size_t hn = strlen(h);
    if (!host_ok(h, hn, "192.168.4.1") && !host_ok(h, hn, sta)) return false;
    char o[64];
    esp_err_t e = httpd_req_get_hdr_value_str(req, "Origin", o, sizeof(o));
    if (e == ESP_ERR_NOT_FOUND) return true;
    if (e != ESP_OK || strncmp(o, "http://", 7) != 0) return false;
    size_t on = strlen(o + 7);
    return host_ok(o + 7, on, "192.168.4.1") || host_ok(o + 7, on, sta);
}

static bool codigo_ok(const char *c)
{
    if (s_fails >= CODE_MAX_FAILS) return false;
    size_t len = c ? strlen(c) : 0;
    unsigned diff = len == 6 ? 0 : 1;
    for (int i = 0; i < 6; i++) {
        unsigned char ch = (size_t)i < len ? (unsigned char)c[i] : 0;
        diff |= (unsigned char)(ch ^ (unsigned char)s_code[i]);
    }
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

    if (status) httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "text/html; charset=utf-8");

    struct {
        char m_esc[256];
        char html[1280];
    } *err_buf = heap_caps_malloc(sizeof(*err_buf), MALLOC_CAP_SPIRAM);
    if (!err_buf) {
        static const char fallback_html[] =
            "<!DOCTYPE html><html lang=\"pt-BR\"><head><meta charset=\"utf-8\">"
            "<title>Erro ao salvar</title></head><body><main>"
            "<h1>Não foi possível salvar</h1><a href=\"/\">Voltar</a>"
            "</main></body></html>";
        httpd_resp_send(req, fallback_html, HTTPD_RESP_USE_STRLEN);
        return;
    }
    err_buf->m_esc[0] = '\0';
    html_escape(msg ? msg : "Erro ao salvar.", err_buf->m_esc, sizeof(err_buf->m_esc));
    snprintf(err_buf->html, sizeof(err_buf->html),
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
             err_buf->m_esc, remaining_attempts(), CODE_MAX_FAILS);
    httpd_resp_send(req, err_buf->html, HTTPD_RESP_USE_STRLEN);
    free(err_buf);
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

static esp_err_t handle_get_root(httpd_req_t *req)
{
    if (!origem_ok(req)) {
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

    int n = 0;
    bool html_ok = true;
    int w = snprintf(
        html, PORTAL_HTML_BUF_SIZE,
        "<!DOCTYPE html><html lang=\"pt-BR\"><head>"
        "<meta charset=\"utf-8\">"
        "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
        "<title>Programação Placa - Configuração</title>"
        "<style>"
        ":root{color-scheme:dark;}"
        "body{margin:0;padding:24px 18px 32px;background:#000;color:#F3EEE6;font-family:system-ui,sans-serif;}"
        ".wrap{max-width:400px;margin:0 auto;}"
        "h1{font-size:22px;margin:0 0 6px;font-weight:700;}"
        "h2{font-size:15px;margin:0 0 6px;font-weight:600;color:#E99A3D;}"
        ".sub{margin:0 0 16px;font-size:13px;color:#A8A29A;}"
        ".card{border:1px solid #6E6E6E;border-radius:10px;padding:12px;background:#0B0B0B;}"
        ".msg{margin:0 0 14px;padding:11px 12px;border-radius:8px;font-size:13px;line-height:1.4;}"
        ".msg.err{background:#2A1212;border:1px solid #C94A4A;color:#FFD6D6;}"
        ".msg.ok{background:#122618;border:1px solid #3B9C5A;color:#CFF5D9;}"
        ".msg.info{background:#1E1A12;border:1px solid #E99A3D;color:#F7DFB9;}"
        ".sr{position:absolute;width:1px;height:1px;padding:0;margin:-1px;overflow:hidden;clip:rect(0,0,0,0);white-space:nowrap;border:0;}"
        ".sess{display:flex;align-items:center;justify-content:space-between;gap:12px;margin:0 0 14px;padding:10px 12px;"
        "border-radius:10px;background:#1E1408;border:1px solid #B5752A;color:#F7DFB9;}"
        ".sess[hidden]{display:none;}"
        ".sess-p{margin:0;font-size:12.5px;line-height:1.35;}"
        ".sess-btn{margin:0;width:auto;flex-shrink:0;padding:8px 12px;font-size:12px;border-radius:8px;}"
        ".lbl{display:flex;align-items:center;justify-content:space-between;gap:8px;margin:12px 0 4px;}"
        ".lbl label{margin:0;}"
        "label{display:block;font-size:13px;margin:12px 0 4px;color:#F3EEE6;}"
        ".saved{font-size:11px;padding:2px 7px;border-radius:999px;background:#122618;border:1px solid #3B9C5A;color:#CFF5D9;white-space:nowrap;}"
        ".hint{margin:6px 0 0;font-size:12px;line-height:1.35;color:#B8B2AA;}"
        ".hint strong{color:#E99A3D;}"
        "input,select{width:100%%;box-sizing:border-box;padding:10px 11px;border-radius:8px;"
        "border:1px solid #8E8E8E;background:#141414;color:#F3EEE6;font-size:14px;}"
        "input::placeholder{color:#A8A29E;opacity:1;}"
        "a:focus-visible,input:focus-visible,select:focus-visible,button:focus-visible,summary:focus-visible{outline:2px solid #F3EEE6;outline-offset:2px;}"
        "input.err{border-color:#E05A5A;background:#221212;}"
        "details{margin-top:16px;border:1px solid #6E6E6E;border-radius:10px;padding:10px 12px;background:#0B0B0B;}"
        "summary{cursor:pointer;font-size:14px;font-weight:600;color:#E99A3D;list-style:none;}"
        "summary::-webkit-details-marker{display:none;}"
        "summary::before{content:'▸ ';}"
        "details[open] summary::before{content:'▾ ';}"
        "button{margin-top:18px;width:100%%;padding:12px;border:0;border-radius:8px;"
        "background:#E99A3D;color:#000;font-weight:700;font-size:15px;cursor:pointer;}"
        "button:disabled{opacity:.6;cursor:wait;}"
        ".btn2{margin-top:10px;background:#1A1A1A;color:#F3EEE6;border:1px solid #8E8E8E;font-weight:600;font-size:14px;padding:10px;}"
        ".pairbox{margin-top:14px;padding-top:12px;border-top:1px solid #333;}"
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
        "<input id=\"code\" name=\"code\" inputmode=\"numeric\" maxlength=\"6\" autocomplete=\"off\" aria-describedby=\"hint-code\" required>"
        "<p id=\"hint-code\" class=\"hint\">6 dígitos (ex.: 123456).</p>"
        "<label for=\"ssid\">Rede Wi-Fi (SSID)</label>"
        "<input id=\"ssid\" name=\"ssid\" maxlength=\"32\" value=\"%s\" aria-describedby=\"hint-ssid\">"
        "<p id=\"hint-ssid\" class=\"hint\">Deixe vazio para manter.</p>"
        "<div class=\"lbl\"><label for=\"pass\">Senha do Wi-Fi</label>%s</div>"
        "<input id=\"pass\" name=\"pass\" type=\"password\" maxlength=\"64\" aria-describedby=\"hint-pass\">"
        "<p id=\"hint-pass\" class=\"hint\">Deixe vazio para manter.</p>",
        ssid_esc, wifi_saved);
    if (w < 0 || w >= PORTAL_HTML_BUF_SIZE) {
        html_ok = false;
    } else {
        n += w;
    }

    if (html_ok) {
        int rem = PORTAL_HTML_BUF_SIZE - n;
        w = snprintf(
            html + n, (size_t)rem,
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
        if (w < 0 || w >= rem) {
            html_ok = false;
        } else {
            n += w;
        }
    }
    if (html_ok) {
        int rem = PORTAL_HTML_BUF_SIZE - n;
        w = snprintf(
            html + n, (size_t)rem,
            "</section>"
            "<details id=\"adv\"><summary>Integrações opcionais</summary>");
        if (w < 0 || w >= rem) {
            html_ok = false;
        } else {
            n += w;
        }
    }
    if (html_ok) {
        int rem = PORTAL_HTML_BUF_SIZE - n;
        w = snprintf(
            html + n, (size_t)rem,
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
        if (w < 0 || w >= rem) {
            html_ok = false;
        } else {
            n += w;
        }
    }
    if (html_ok) {
        int rem = PORTAL_HTML_BUF_SIZE - n;
        w = snprintf(
            html + n, (size_t)rem,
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
        if (w < 0 || w >= rem) {
            html_ok = false;
        } else {
            n += w;
        }
    }

    httpd_resp_set_type(req, "text/html; charset=utf-8");
    if (html_ok && n > 0 && n < PORTAL_HTML_BUF_SIZE) {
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

    static const char resp_html_tpl[] =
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
        "%s"
        "<a href=\"/\">Voltar</a>"
        "</main></body></html>";

    const char *wifi_msg = wifi_connecting ? "<p>Conectando ao Wi-Fi...</p>" : "";
    size_t html_cap = sizeof(resp_html_tpl) + strlen(wifi_msg);
    char *resp_html = heap_caps_malloc(html_cap, MALLOC_CAP_SPIRAM);
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    if (resp_html) {
        int n = snprintf(resp_html, html_cap, resp_html_tpl, wifi_msg);
        if (n > 0 && (size_t)n < html_cap) {
            httpd_resp_send(req, resp_html, n);
        } else {
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Erro HTML");
        }
        free(resp_html);
    } else {
        static const char fallback_ok[] =
            "<!DOCTYPE html><html lang=\"pt-BR\"><head><meta charset=\"utf-8\">"
            "<title>Configurações salvas</title></head><body><main>"
            "<h1>Configurações salvas na placa!</h1><a href=\"/\">Voltar</a>"
            "</main></body></html>";
        httpd_resp_send(req, fallback_ok, HTTPD_RESP_USE_STRLEN);
    }
    return ESP_OK;
}

static esp_err_t handle_post_pairing_key(httpd_req_t *req)
{
    if (!origem_ok(req)) {
        send_save_error(req, true, "403 Forbidden", "", "Acesso negado.");
        return ESP_OK;
    }
    s_last_req_us = esp_timer_get_time();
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

    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.stack_size = 6144;

    if (httpd_start(&s_srv, &cfg) != ESP_OK) {
        ESP_LOGE(TAG, "falha ao iniciar httpd");
        s_srv = NULL;
        if (with_softap) {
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
    httpd_register_uri_handler(s_srv, &get_root);
    httpd_register_uri_handler(s_srv, &post_save);
    httpd_register_uri_handler(s_srv, &get_status);
    const httpd_uri_t post_pairing_key = {
        .uri = "/pairing-key",
        .method = HTTP_POST,
        .handler = handle_post_pairing_key,
    };
    httpd_register_uri_handler(s_srv, &post_pairing_key);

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
    httpd_stop(srv);
    net_ap_stop();
    ESP_LOGI(TAG, "portal parado");
}

bool portal_active(void)
{
    return s_srv != NULL;
}
