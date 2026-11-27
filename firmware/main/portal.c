#include "portal.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "extras.h"
#include "hub.h"
#include "mqtt_link.h"
#include "net.h"
#include "weather.h"

static const char *TAG = "portal";

static httpd_handle_t s_srv;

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
    char city[64] = {0}, city_esc[192] = {0};
    char u_url[128] = {0}, b_url[128] = {0}, r_url[128] = {0}, ha_url[128] = {0};
    char u_esc[256] = {0}, b_esc[256] = {0}, r_esc[256] = {0}, ha_esc[256] = {0};
    weather_get_city(city, sizeof(city));
    hub_get_urls(u_url, sizeof(u_url), b_url, sizeof(b_url), r_url, sizeof(r_url));
    extras_get_ha_url(ha_url, sizeof(ha_url));
    html_escape(city, city_esc, sizeof(city_esc));
    html_escape(u_url, u_esc, sizeof(u_esc));
    html_escape(b_url, b_esc, sizeof(b_esc));
    html_escape(r_url, r_esc, sizeof(r_esc));
    html_escape(ha_url, ha_esc, sizeof(ha_esc));

    char m_uri[128] = {0}, m_user[64] = {0}, m_uri_esc[256] = {0}, m_user_esc[128] = {0};
    mqtt_link_get_broker(m_uri, sizeof(m_uri), m_user, sizeof(m_user));
    html_escape(m_uri, m_uri_esc, sizeof(m_uri_esc));
    html_escape(m_user, m_user_esc, sizeof(m_user_esc));

    char *html = heap_caps_malloc(4096, MALLOC_CAP_SPIRAM);
    if (!html) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Sem memoria");
        return ESP_OK;
    }

    int n = snprintf(
        html, 4096,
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
        "<label>Wi-Fi (SSID)</label>"
        "<input name=\"ssid\" maxlength=\"32\" placeholder=\"Deixe vazio para manter\">"
        "<label>Senha Wi-Fi</label>"
        "<input name=\"pass\" type=\"password\" maxlength=\"64\" placeholder=\"Deixe vazio para manter\">"
        "<label>Cidade do clima</label>"
        "<input name=\"city\" maxlength=\"63\" value=\"%s\">"
        "<label>Tokenserver PC (U1)</label>"
        "<input name=\"usage_url\" maxlength=\"127\" value=\"%s\" placeholder=\"http://192.168.1.10:8737/api/tokens\">"
        "<label>Ponte Lumen PC (V6)</label>"
        "<input name=\"bridge_url\" maxlength=\"127\" value=\"%s\" placeholder=\"http://192.168.1.10:8787\">"
        "<label>Relay Cloudflare (URL)</label>"
        "<input name=\"relay_url\" maxlength=\"127\" value=\"%s\" placeholder=\"https://seu-relay.workers.dev\">"
        "<label>Chave Relay (write-only)</label>"
        "<input name=\"relay_key\" type=\"password\" maxlength=\"127\" placeholder=\"Deixe vazio para manter\">"
        "<label>Home Assistant (URL)</label>"
        "<input name=\"ha_url\" maxlength=\"127\" value=\"%s\" placeholder=\"http://homeassistant.local:8123\">"
        "<label>Token Home Assistant (write-only)</label>"
        "<input name=\"ha_token\" type=\"password\" maxlength=\"255\" placeholder=\"Deixe vazio para manter\">"
        "<label>Broker MQTT (URI)</label>"
        "<input name=\"mqtt_uri\" maxlength=\"127\" value=\"%s\" placeholder=\"mqtts://host.hivemq.cloud:8883\">"
        "<label>Usuário MQTT</label>"
        "<input name=\"mqtt_user\" maxlength=\"63\" value=\"%s\">"
        "<label>Senha MQTT (write-only)</label>"
        "<input name=\"mqtt_pass\" type=\"password\" maxlength=\"95\" placeholder=\"Deixe vazio para manter\">"
        "<button type=\"submit\">Salvar</button>"
        "</form></div></body></html>",
        city_esc, u_esc, b_esc, r_esc, ha_esc, m_uri_esc, m_user_esc);

    httpd_resp_set_type(req, "text/html; charset=utf-8");
    if (n > 0 && n < 4096) {
        httpd_resp_send(req, html, n);
    } else {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Erro HTML");
    }
    free(html);
    return ESP_OK;
}

static esp_err_t handle_post_save(httpd_req_t *req)
{
    if (req->content_len <= 0 || req->content_len > 1536) {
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

    char *ssid = heap_caps_calloc(1, 65, MALLOC_CAP_SPIRAM);
    char *pass = heap_caps_calloc(1, 65, MALLOC_CAP_SPIRAM);
    char *city = heap_caps_calloc(1, 65, MALLOC_CAP_SPIRAM);
    char *m_uri = heap_caps_calloc(1, 128, MALLOC_CAP_SPIRAM);
    char *m_user = heap_caps_calloc(1, 64, MALLOC_CAP_SPIRAM);
    char *m_pass = heap_caps_calloc(1, 96, MALLOC_CAP_SPIRAM);
    char *u_url = heap_caps_calloc(1, 128, MALLOC_CAP_SPIRAM);
    char *b_url = heap_caps_calloc(1, 128, MALLOC_CAP_SPIRAM);
    char *r_url = heap_caps_calloc(1, 128, MALLOC_CAP_SPIRAM);
    char *r_key = heap_caps_calloc(1, 128, MALLOC_CAP_SPIRAM);
    char *ha_url = heap_caps_calloc(1, 128, MALLOC_CAP_SPIRAM);
    char *ha_tok = heap_caps_calloc(1, 256, MALLOC_CAP_SPIRAM);
    bool has_hub_fields = false, has_ha_fields = false, has_mqtt = false;

    if (ssid && pass && city && m_uri && m_user && m_pass && u_url && b_url && r_url && r_key && ha_url && ha_tok) {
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

            if (strcmp(key, "ssid") == 0) strlcpy(ssid, val, 65);
            else if (strcmp(key, "pass") == 0) strlcpy(pass, val, 65);
            else if (strcmp(key, "city") == 0) strlcpy(city, val, 65);
            else if (strcmp(key, "mqtt_uri") == 0) { strlcpy(m_uri, val, 128); has_mqtt = true; }
            else if (strcmp(key, "mqtt_user") == 0) strlcpy(m_user, val, 64);
            else if (strcmp(key, "mqtt_pass") == 0) strlcpy(m_pass, val, 96);
            else if (strcmp(key, "usage_url") == 0) { strlcpy(u_url, val, 128); has_hub_fields = true; }
            else if (strcmp(key, "bridge_url") == 0) { strlcpy(b_url, val, 128); has_hub_fields = true; }
            else if (strcmp(key, "relay_url") == 0) { strlcpy(r_url, val, 128); has_hub_fields = true; }
            else if (strcmp(key, "relay_key") == 0) { strlcpy(r_key, val, 128); has_hub_fields = true; }
            else if (strcmp(key, "ha_url") == 0) { strlcpy(ha_url, val, 128); has_ha_fields = true; }
            else if (strcmp(key, "ha_token") == 0) { strlcpy(ha_tok, val, 256); has_ha_fields = true; }
        }

        if (city[0]) weather_request_city(city);
        if (has_mqtt) mqtt_link_set_broker(m_uri, m_user, m_pass);  // senha vazia mantem a atual
        if (has_hub_fields) {
            hub_set_urls(u_url, b_url, r_url, r_key[0] ? r_key : NULL);
        }
        if (has_ha_fields) {
            extras_set_ha(ha_url, ha_tok[0] ? ha_tok : NULL);
        }
        if (ssid[0]) net_connect_new(ssid, pass);
    }
    free(body); free(ssid); free(pass); free(city); free(m_uri); free(m_user); free(m_pass);
    free(u_url); free(b_url); free(r_url); free(r_key); free(ha_url); free(ha_tok);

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

    if (with_softap && !net_ap_start("SegundaMente-Placa")) {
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

    ESP_LOGI(TAG, "portal ativo (softap=%d)", with_softap ? 1 : 0);
    return true;
}

void portal_stop(void)
{
    if (s_srv) {
        httpd_stop(s_srv);
        s_srv = NULL;
    }
    net_ap_stop();
    ESP_LOGI(TAG, "portal parado");
}

bool portal_active(void)
{
    return s_srv != NULL;
}
