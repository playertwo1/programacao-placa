#include "portal.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_http_server.h"
#include "esp_log.h"
#include "mochi_ui.h"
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
    char city[64] = {0};
    char city_esc[192] = {0};
    weather_get_city(city, sizeof(city));
    html_escape(city, city_esc, sizeof(city_esc));

    int cur_char = mochi_get_character();

    char *html = malloc(2048);
    if (!html) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Sem memoria");
        return ESP_OK;
    }

    int n = snprintf(
        html, 2048,
        "<!DOCTYPE html><html lang=\"pt-BR\"><head>"
        "<meta charset=\"utf-8\">"
        "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
        "<title>Segunda Mente</title>"
        "<style>"
        "body{margin:0;padding:24px;background:#000;color:#F3EEE6;font-family:system-ui,sans-serif;}"
        ".wrap{max-width:380px;margin:0 auto;}"
        "h1{font-size:20px;margin:0 0 18px;font-weight:600;}"
        "label{display:block;font-size:13px;margin:14px 0 6px;color:#F3EEE6;}"
        "input,select{width:100%%;box-sizing:border-box;padding:10px 12px;border-radius:8px;"
        "border:1px solid #333;background:#141414;color:#F3EEE6;font-size:15px;}"
        "button{margin-top:20px;width:100%%;padding:12px;border:0;border-radius:8px;"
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
        "<label>Personagem</label>"
        "<select name=\"char_idx\">"
        "<option value=\"0\"%s>Mochi</option>"
        "<option value=\"1\"%s>Sprout</option>"
        "<option value=\"2\"%s>Peach</option>"
        "<option value=\"3\"%s>Nimbus</option>"
        "</select>"
        "<button type=\"submit\">Salvar</button>"
        "</form></div></body></html>",
        city_esc,
        cur_char == 0 ? " selected" : "",
        cur_char == 1 ? " selected" : "",
        cur_char == 2 ? " selected" : "",
        cur_char == 3 ? " selected" : "");

    httpd_resp_set_type(req, "text/html; charset=utf-8");
    if (n > 0 && n < 2048) {
        httpd_resp_send(req, html, n);
    } else {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Erro HTML");
    }
    free(html);
    return ESP_OK;
}

static esp_err_t handle_post_save(httpd_req_t *req)
{
    if (req->content_len <= 0 || req->content_len > 512) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Dados invalidos");
        return ESP_OK;
    }

    char body[513];
    int total = req->content_len;
    int received = 0;
    while (received < total) {
        int r = httpd_req_recv(req, body + received, total - received);
        if (r <= 0) {
            if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Erro de leitura");
            return ESP_OK;
        }
        received += r;
    }
    body[received] = '\0';

    char ssid[65] = {0};
    char pass[65] = {0};
    char city[65] = {0};
    char char_idx_str[16] = {0};

    char *saveptr = NULL;
    for (char *pair = strtok_r(body, "&", &saveptr);
         pair != NULL;
         pair = strtok_r(NULL, "&", &saveptr)) {
        char *eq = strchr(pair, '=');
        if (!eq) continue;
        *eq = '\0';
        char key[32];
        char val[128];
        url_decode(pair, key, sizeof(key));
        url_decode(eq + 1, val, sizeof(val));

        if (strcmp(key, "ssid") == 0) {
            strlcpy(ssid, val, sizeof(ssid));
        } else if (strcmp(key, "pass") == 0) {
            strlcpy(pass, val, sizeof(pass));
        } else if (strcmp(key, "city") == 0) {
            strlcpy(city, val, sizeof(city));
        } else if (strcmp(key, "char_idx") == 0) {
            strlcpy(char_idx_str, val, sizeof(char_idx_str));
        }
    }

    if (city[0]) {
        weather_request_city(city);
    }

    if (char_idx_str[0]) {
        char *end = NULL;
        long idx = strtol(char_idx_str, &end, 10);
        if (end != char_idx_str && *end == '\0' && idx >= 0 && idx <= 3 &&
            idx < mochi_character_count()) {
            mochi_set_character((int)idx);
        }
    }

    if (ssid[0]) {
        net_connect_new(ssid, pass);
    }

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
        if (with_softap) net_ap_stop();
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
