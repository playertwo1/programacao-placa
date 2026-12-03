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
#ifndef CONFIG_APP_TRABALHO
#include "habitat.h"
#include "hub.h"
#include "mqtt_link.h"
#endif
#ifndef CONFIG_APP_PROGRAMACAO
#include "orbit.h"
#endif
#include "net.h"
#include "sdkconfig.h"
#include "weather.h"

static const char *TAG = "portal";

static httpd_handle_t s_srv;

// Sessao do portal: senha do AP, codigo de acesso e controle de inatividade.
#define PORTAL_IDLE_US (5LL * 60 * 1000000)
#define CODE_MAX_FAILS 5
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

static esp_err_t handle_get_root(httpd_req_t *req)
{
    s_last_req_us = esp_timer_get_time();
    if (!origem_ok(req)) {
        httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Acesso negado");
        return ESP_OK;
    }
    char city[64] = {0}, city_esc[192] = {0};
    char u_url[128] = {0}, b_url[128] = {0}, r_url[128] = {0}, ha_url[128] = {0};
    char u_esc[256] = {0}, b_esc[256] = {0}, r_esc[256] = {0}, ha_esc[256] = {0};
    char o_url[128] = {0}, o_esc[256] = {0};
#ifndef CONFIG_APP_PROGRAMACAO
    orbit_obter_url(o_url, sizeof(o_url));
    html_escape(o_url, o_esc, sizeof(o_esc));
#endif
    weather_get_city(city, sizeof(city));
    extras_get_ha_url(ha_url, sizeof(ha_url));
    html_escape(city, city_esc, sizeof(city_esc));
    html_escape(ha_url, ha_esc, sizeof(ha_esc));

    char h_url[128] = {0}, h_esc[256] = {0};
    char m_uri[128] = {0}, m_user[64] = {0}, m_uri_esc[256] = {0}, m_user_esc[128] = {0};
#ifndef CONFIG_APP_TRABALHO
    habitat_obter_url(h_url, sizeof(h_url));
    html_escape(h_url, h_esc, sizeof(h_esc));
    hub_get_urls(u_url, sizeof(u_url), b_url, sizeof(b_url), r_url, sizeof(r_url));
    html_escape(u_url, u_esc, sizeof(u_esc));
    html_escape(b_url, b_esc, sizeof(b_esc));
    html_escape(r_url, r_esc, sizeof(r_esc));
    mqtt_link_get_broker(m_uri, sizeof(m_uri), m_user, sizeof(m_user));
    html_escape(m_uri, m_uri_esc, sizeof(m_uri_esc));
    html_escape(m_user, m_user_esc, sizeof(m_user_esc));
#endif

    char *html = heap_caps_malloc(8192, MALLOC_CAP_SPIRAM);
    if (!html) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Sem memoria");
        return ESP_OK;
    }

    int n = snprintf(
        html, 8192,
        "<!DOCTYPE html><html lang=\"pt-BR\"><head>"
        "<meta charset=\"utf-8\">"
        "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
        "<title>Segunda Mente</title>"
        "<style>"
        "body{margin:0;padding:24px;background:#000;color:#F3EEE6;font-family:system-ui,sans-serif;}"
        ".wrap{max-width:380px;margin:0 auto;}"
        "h1{font-size:20px;margin:0 0 14px;font-weight:600;}"
        "label{display:block;font-size:13px;margin:12px 0 4px;color:#F3EEE6;}"
        "input,select{width:100%%;box-sizing:border-box;padding:9px 11px;border-radius:8px;"
        "border:1px solid #333;background:#141414;color:#F3EEE6;font-size:14px;}"
        "button{margin-top:18px;width:100%%;padding:12px;border:0;border-radius:8px;"
        "background:#E99A3D;color:#000;font-weight:700;font-size:15px;cursor:pointer;}"
        "</style></head><body><div class=\"wrap\">"
        "<h1>Segunda Mente</h1>"
        "<form method=\"post\" action=\"/save\">"
        "<label>Código mostrado na tela da placa</label>"
        "<input name=\"code\" inputmode=\"numeric\" maxlength=\"6\" autocomplete=\"off\" required>"
        "<label>Wi-Fi (SSID)</label>"
        "<input name=\"ssid\" maxlength=\"32\" placeholder=\"Deixe vazio para manter\">"
        "<label>Senha Wi-Fi</label>"
        "<input name=\"pass\" type=\"password\" maxlength=\"64\" placeholder=\"Deixe vazio para manter\">"
        "<label>Cidade do clima</label>"
        "<input name=\"city\" maxlength=\"63\" value=\"%s\">",
        city_esc);

#ifndef CONFIG_APP_TRABALHO
    if (n > 0 && n < 8192) {
        n += snprintf(
            html + n, (size_t)(8192 - n),
            "<label>Tokenserver PC (U1)</label>"
            "<input name=\"usage_url\" maxlength=\"127\" value=\"%s\" placeholder=\"http://192.168.1.10:8737/api/tokens\">"
            "<label>Ponte Lumen PC (V6)</label>"
            "<input name=\"bridge_url\" maxlength=\"127\" value=\"%s\" placeholder=\"http://192.168.1.10:8787\">",
            u_esc, b_esc);
    }
#endif
#ifndef CONFIG_APP_PROGRAMACAO
    if (n > 0 && n < 8192) {
        n += snprintf(
            html + n, (size_t)(8192 - n),
            "<label>Orbit no notebook (URL)</label>"
            "<input name=\"orbit_url\" maxlength=\"127\" value=\"%s\" placeholder=\"http://192.168.1.10:8090\">"
            "<label>Chave do Orbit (write-only)</label>"
            "<input name=\"orbit_key\" type=\"password\" maxlength=\"95\" placeholder=\"Deixe vazio para manter\">",
            o_esc);
    }
#endif
#ifndef CONFIG_APP_TRABALHO
    if (n > 0 && n < 8192) {
        n += snprintf(
            html + n, (size_t)(8192 - n),
            "<label>Agent Habitat no PC (URL)</label>"
            "<input name=\"habitat_url\" maxlength=\"127\" value=\"%s\" placeholder=\"http://192.168.1.10:23440\">"
            "<label>Chave do Habitat (write-only)</label>"
            "<input name=\"habitat_key\" type=\"password\" maxlength=\"95\" placeholder=\"Deixe vazio para manter\">"
            "<label>Relay Cloudflare (URL)</label>"
            "<input name=\"relay_url\" maxlength=\"127\" value=\"%s\" placeholder=\"https://seu-relay.workers.dev\">"
            "<label>Chave Relay (write-only)</label>"
            "<input name=\"relay_key\" type=\"password\" maxlength=\"127\" placeholder=\"Deixe vazio para manter\">"
            "<label>Broker MQTT (URI)</label>"
            "<input name=\"mqtt_uri\" maxlength=\"127\" value=\"%s\" placeholder=\"mqtts://host.hivemq.cloud:8883\">"
            "<label>Usuário MQTT</label>"
            "<input name=\"mqtt_user\" maxlength=\"63\" value=\"%s\">"
            "<label>Senha MQTT (write-only)</label>"
            "<input name=\"mqtt_pass\" type=\"password\" maxlength=\"95\" placeholder=\"Deixe vazio para manter\">",
            h_esc, r_esc, m_uri_esc, m_user_esc);
    }
#endif
    if (n > 0 && n < 8192) {
        n += snprintf(
            html + n, (size_t)(8192 - n),
            "<label>Home Assistant (URL)</label>"
            "<input name=\"ha_url\" maxlength=\"127\" value=\"%s\" placeholder=\"http://homeassistant.local:8123\">"
            "<label>Token Home Assistant (write-only)</label>"
            "<input name=\"ha_token\" type=\"password\" maxlength=\"255\" placeholder=\"Deixe vazio para manter\">"
            "<button type=\"submit\">Salvar</button>"
            "</form></div></body></html>",
            ha_esc);
    }

    httpd_resp_set_type(req, "text/html; charset=utf-8");
    if (n > 0 && n < 8192) {
        httpd_resp_send(req, html, n);
    } else {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Erro HTML");
    }
    free(html);
    return ESP_OK;
}

static esp_err_t handle_post_save(httpd_req_t *req)
{
    s_last_req_us = esp_timer_get_time();
    if (!origem_ok(req)) {
        httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Acesso negado");
        return ESP_OK;
    }
    if (s_fails >= CODE_MAX_FAILS) {
        httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Muitas tentativas. Reabra o portal na placa.");
        return ESP_OK;
    }
    if (req->content_len <= 0 || req->content_len > 2048) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Dados invalidos");
        return ESP_OK;
    }

    char *body = heap_caps_malloc((size_t)req->content_len + 1, MALLOC_CAP_SPIRAM);
    if (!body) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Sem memoria");
        return ESP_OK;
    }
    int total = req->content_len;
    int received = 0;
    while (received < total) {
        int r = httpd_req_recv(req, body + received, total - received);
        if (r <= 0) {
            if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
            free(body);
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Erro de leitura");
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
        char o_url[128];
        char o_key[96];
        char c_o_url[128];
        char h_url[128];
        char h_key[96];
        char c_h_url[128];
        char ha_url[128];
        char ha_tok[256];
        char code[16];
        char c_m_uri[128];
        char c_u_url[128];
        char c_b_url[128];
        char c_r_url[128];
        char c_ha_url[128];
    } *campos = heap_caps_calloc(1, sizeof(*campos), MALLOC_CAP_SPIRAM);
    bool has_hub_fields = false, has_ha_fields = false, has_mqtt = false, has_orbit = false, has_habitat = false;

    if (campos) {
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
            else if (strcmp(key, "orbit_url") == 0) { strlcpy(campos->o_url, val, sizeof(campos->o_url)); has_orbit = true; }
            else if (strcmp(key, "orbit_key") == 0) { strlcpy(campos->o_key, val, sizeof(campos->o_key)); has_orbit = true; }
            else if (strcmp(key, "habitat_url") == 0) { strlcpy(campos->h_url, val, sizeof(campos->h_url)); has_habitat = true; }
            else if (strcmp(key, "habitat_key") == 0) { strlcpy(campos->h_key, val, sizeof(campos->h_key)); has_habitat = true; }
            else if (strcmp(key, "relay_url") == 0) { strlcpy(campos->r_url, val, sizeof(campos->r_url)); has_hub_fields = true; }
            else if (strcmp(key, "relay_key") == 0) { strlcpy(campos->r_key, val, sizeof(campos->r_key)); has_hub_fields = true; }
            else if (strcmp(key, "ha_url") == 0) { strlcpy(campos->ha_url, val, sizeof(campos->ha_url)); has_ha_fields = true; }
            else if (strcmp(key, "ha_token") == 0) { strlcpy(campos->ha_tok, val, sizeof(campos->ha_tok)); has_ha_fields = true; }
            else if (strcmp(key, "code") == 0) strlcpy(campos->code, val, sizeof(campos->code));
        }

        if (!codigo_ok(campos->code)) {
            free(body);
            free(campos);
            httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Codigo incorreto");
            return ESP_OK;
        }

        // So valida o que mudou: valores antigos ja guardados nao travam o salvar.
        extras_get_ha_url(campos->c_ha_url, sizeof(campos->c_ha_url));
#ifndef CONFIG_APP_PROGRAMACAO
        orbit_obter_url(campos->c_o_url, sizeof(campos->c_o_url));
#endif
#ifndef CONFIG_APP_TRABALHO
        mqtt_link_get_broker(campos->c_m_uri, sizeof(campos->c_m_uri), NULL, 0);
        hub_get_urls(campos->c_u_url, sizeof(campos->c_u_url), campos->c_b_url, sizeof(campos->c_b_url),
                     campos->c_r_url, sizeof(campos->c_r_url));
        habitat_obter_url(campos->c_h_url, sizeof(campos->c_h_url));
#endif
        const char *bad = NULL;
#ifndef CONFIG_APP_TRABALHO
        if (strcmp(campos->m_uri, campos->c_m_uri) && !url_valida(campos->m_uri, 1)) bad = "Broker MQTT precisa começar com mqtts://";
        else if (strcmp(campos->r_url, campos->c_r_url) && !url_valida(campos->r_url, 2)) bad = "Relay precisa ser https://";
        else if (strcmp(campos->b_url, campos->c_b_url) && !url_valida(campos->b_url, 0)) bad = "Ponte: use https:// ou http:// só com endereço da rede local";
        else if (strcmp(campos->u_url, campos->c_u_url) && !url_valida(campos->u_url, 0)) bad = "Tokenserver: use https:// ou http:// só com endereço da rede local";
        else if (strcmp(campos->h_url, campos->c_h_url) && campos->h_url[0] && !url_valida(campos->h_url, 0)) bad = "Habitat: use https:// ou http:// só com endereço da rede local";
        else
#endif
#ifndef CONFIG_APP_PROGRAMACAO
        if (strcmp(campos->o_url, campos->c_o_url) && campos->o_url[0] && !url_valida(campos->o_url, 0)) bad = "Orbit: use https:// ou http:// só com endereço da rede local";
        else
#endif
        if (strcmp(campos->ha_url, campos->c_ha_url) && !url_valida(campos->ha_url, 0)) bad = "Home Assistant: use https:// ou http:// só com endereço da rede local";
        if (bad) {
            free(body);
            free(campos);
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, bad);
            return ESP_OK;
        }

        if (campos->city[0]) weather_request_city(campos->city);
#ifndef CONFIG_APP_TRABALHO
        if (has_mqtt) mqtt_link_set_broker(campos->m_uri[0] ? campos->m_uri : NULL, campos->m_user, campos->m_pass);  // uri/senha vazias mantem as atuais
        if (has_hub_fields) {
            hub_set_urls(campos->u_url, campos->b_url, campos->r_url, campos->r_key[0] ? campos->r_key : NULL);
        }
        if (has_habitat) habitat_definir_acesso(campos->h_url, campos->h_key[0] ? campos->h_key : NULL);
#else
        (void)has_mqtt;
        (void)has_hub_fields;
        (void)has_habitat;
#endif
#ifndef CONFIG_APP_PROGRAMACAO
        if (has_orbit) orbit_definir_acesso(campos->o_url, campos->o_key[0] ? campos->o_key : NULL);
#else
        (void)has_orbit;
#endif
        if (has_ha_fields) {
            extras_set_ha(campos->ha_url, campos->ha_tok[0] ? campos->ha_tok : NULL);
        }
        if (campos->ssid[0]) net_connect_new(campos->ssid, campos->pass);
    }
    free(body);
    free(campos);

    static const char *resp_html =
        "<!DOCTYPE html><html lang=\"pt-BR\"><head>"
        "<meta charset=\"utf-8\">"
        "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
        "<title>Segunda Mente</title>"
        "<style>"
        "body{margin:0;padding:24px;background:#000;color:#F3EEE6;font-family:system-ui,sans-serif;text-align:center;}"
        "a{display:inline-block;margin-top:16px;padding:10px 18px;border-radius:8px;"
        "background:#E99A3D;color:#000;text-decoration:none;font-weight:700;}"
        "</style></head><body>"
        "<p>Configurações salvas na placa!</p>"
        "<a href=\"/\">Voltar</a>"
        "</body></html>";

    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_send(req, resp_html, HTTPD_RESP_USE_STRLEN);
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
    if (with_softap && !net_ap_start("SegundaMente-Placa", s_ap_pass)) {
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
    httpd_register_uri_handler(s_srv, &get_root);
    httpd_register_uri_handler(s_srv, &post_save);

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
