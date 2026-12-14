// Extras da V12: pesquisa web (Wikipedia PT / DuckDuckGo) e controle de casa
// (Home Assistant REST API se configurado ou estado local). Sem telas: so as
// ferramentas de voz (ai.c) usam estas funcoes.
#include "extras.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "esp_attr.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "http_util.h"
#include "persist.h"
#include "util.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"

#define NVS_NS  "extras"
#define HTTP_BUF_MAX 6144

static const char *TAG = "extras";

typedef struct {
    char name[32];
    char entity[40];
    bool on;
} home_dev_t;

static EXT_RAM_BSS_ATTR char s_ha_url[128];
static EXT_RAM_BSS_ATTR char s_ha_tok[256];

static EXT_RAM_BSS_ATTR home_dev_t s_devs[3] = {
    {"Luz da sala", "light.sala", false},
    {"Ar-condicionado", "climate.quarto", false},
    {"Tomada mesa", "switch.mesa", true},
};

static SemaphoreHandle_t s_lock;
static persist_debounce_t s_save_db;

static void on_save_timer(void)
{
    char url[128], tok[256];
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(url, s_ha_url, sizeof(url));
    strlcpy(tok, s_ha_tok, sizeof(tok));
    xSemaphoreGive(s_lock);

    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_str(h, "ha_url", url);
        nvs_set_str(h, "ha_tok", tok);
        nvs_commit(h);
        nvs_close(h);
    }
}

void extras_init(void)
{
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    persist_debounce_init(&s_save_db, "extras_save", on_save_timer);
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        size_t l1 = sizeof(s_ha_url), l2 = sizeof(s_ha_tok);
        nvs_get_str(h, "ha_url", s_ha_url, &l1);
        nvs_get_str(h, "ha_tok", s_ha_tok, &l2);
        nvs_close(h);
    }
}

void extras_set_ha(const char *url, const char *token)
{
    if (!s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (url) strlcpy(s_ha_url, url, sizeof(s_ha_url));
    if (token && token[0]) strlcpy(s_ha_tok, token, sizeof(s_ha_tok));
    xSemaphoreGive(s_lock);
    persist_debounce_kick(&s_save_db);
}

void extras_get_ha_url(char *buf, size_t len)
{
    if (!buf || !len) return;
    buf[0] = '\0';
    if (!s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(buf, s_ha_url, len);
    xSemaphoreGive(s_lock);
}

bool extras_has_ha_token(void)
{
    if (!s_lock) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool has = s_ha_tok[0] != '\0';
    xSemaphoreGive(s_lock);
    return has;
}

static void clean_extract(char *s)
{
    // Remove pronúncia IPA fora do subset Latino da fonte e parênteses vazios "()" do texto wiki.
    unsigned char *r = (unsigned char *)s, *w = (unsigned char *)s;
    while (*r) {
        if (*r < 0x80) {
            if (r[0] == '(' && r[1] == ')') { r += 2; continue; }
            if (r[0] == '[' && r[1] == ']') { r += 2; continue; }
            *w++ = *r++;
        } else if ((*r & 0xE0) == 0xC0 && r[1]) {
            uint32_t cp = ((uint32_t)(r[0] & 0x1F) << 6) | (r[1] & 0x3F);
            if (cp <= 0x017F) { *w++ = r[0]; *w++ = r[1]; }
            r += 2;
        } else if ((*r & 0xF0) == 0xE0 && r[1] && r[2]) {
            uint32_t cp = ((uint32_t)(r[0] & 0x0F) << 12) | ((r[1] & 0x3F) << 6) | (r[2] & 0x3F);
            if (cp == 0x2013 || cp == 0x2014 || cp == 0x2018 || cp == 0x2019 ||
                cp == 0x201C || cp == 0x201D || cp == 0x2026) {
                *w++ = r[0]; *w++ = r[1]; *w++ = r[2];
            }
            r += 3;
        } else if ((*r & 0xF8) == 0xF0 && r[1] && r[2] && r[3]) {
            r += 4;
        } else {
            r++;
        }
    }
    *w = '\0';
}

bool extras_web_search(const char *query, char *out_summary, size_t len)
{
    if (!query || !query[0] || !out_summary || !len) return false;
    out_summary[0] = '\0';

    char enc[192], url[384];
    url_encode(query, enc, sizeof(enc));

    snprintf(url, sizeof(url),
             "https://pt.wikipedia.org/w/api.php?action=query&generator=search"
             "&gsrsearch=%s&gsrlimit=1&prop=extracts&exintro=1&explaintext=1"
             "&exsentences=3&format=json&utf8=1",
             enc);

    char *resp = NULL;
    int st = http_request_psram(url, HTTP_METHOD_GET, NULL, NULL, NULL, 0, 6000, &resp, HTTP_BUF_MAX);
    bool ok = false;
    char source[64] = "Wikipedia PT";

    if (st == 200 && resp) {
        cJSON *root = cJSON_Parse(resp);
        cJSON *pages = root ? cJSON_GetObjectItem(cJSON_GetObjectItem(root, "query"), "pages") : NULL;
        cJSON *first = (pages && pages->child) ? pages->child : NULL;
        const char *ext = first ? cJSON_GetStringValue(cJSON_GetObjectItem(first, "extract")) : NULL;
        if (ext && ext[0]) {
            strlcpy(out_summary, ext, len);
            ok = true;
        }
        cJSON_Delete(root);
    }
    free(resp);
    resp = NULL;

    if (!ok) {
        snprintf(url, sizeof(url),
                 "https://api.duckduckgo.com/?q=%s&format=json&no_html=1&skip_disambig=1", enc);
        st = http_request_psram(url, HTTP_METHOD_GET, NULL, NULL, NULL, 0, 6000, &resp, HTTP_BUF_MAX);
        if (st == 200 && resp) {
            cJSON *root = cJSON_Parse(resp);
            const char *abs = root ? cJSON_GetStringValue(cJSON_GetObjectItem(root, "AbstractText")) : NULL;
            if (abs && abs[0]) {
                strlcpy(out_summary, abs, len);
                strlcpy(source, "DuckDuckGo", sizeof(source));
                ok = true;
            }
            cJSON_Delete(root);
        }
        free(resp);
    }

    if (ok) clean_extract(out_summary);

    ESP_LOGI(TAG, "web_search '%s': ok=%d (%s)", query, ok ? 1 : 0, source);
    return ok;
}

static bool send_ha_service(const char *ha_url, const char *ha_tok, const char *action, const char *entity)
{
    const char *svc = "toggle";
    if (action && (strcmp(action, "ligar") == 0 || strcmp(action, "on") == 0)) svc = "turn_on";
    else if (action && (strcmp(action, "desligar") == 0 || strcmp(action, "off") == 0)) svc = "turn_off";

    char url[200];
    snprintf(url, sizeof(url), "%s/api/services/homeassistant/%s", ha_url, svc);
    char body[96];
    snprintf(body, sizeof(body), "{\"entity_id\":\"%s\"}", entity);

    esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 3000,
        .buffer_size = 1024,
        .buffer_size_tx = 1024,
        .keep_alive_enable = false,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) return false;
    char *auth = heap_caps_malloc(300, MALLOC_CAP_SPIRAM);
    if (!auth) {
        esp_http_client_cleanup(c);
        return false;
    }
    snprintf(auth, 300, "Bearer %s", ha_tok);
    esp_http_client_set_header(c, "Authorization", auth);
    esp_http_client_set_header(c, "Content-Type", "application/json");
    free(auth);

    bool ok = false;
    if (esp_http_client_open(c, strlen(body)) == ESP_OK &&
        esp_http_client_write(c, body, strlen(body)) == (int)strlen(body) &&
        esp_http_client_fetch_headers(c) >= 0) {
        int st = esp_http_client_get_status_code(c);
        ok = (st >= 200 && st < 300);
    }
    esp_http_client_cleanup(c);
    return ok;
}

bool extras_home_control(const char *action, const char *device, char *out_reply, size_t len)
{
    if (!out_reply || !len) return false;
    out_reply[0] = '\0';

    char ha_url[128] = "", ha_tok[256] = "";
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        strlcpy(ha_url, s_ha_url, sizeof(ha_url));
        strlcpy(ha_tok, s_ha_tok, sizeof(ha_tok));
        xSemaphoreGive(s_lock);
    }

    int hit = 0;
    if (device && device[0]) {
        for (int i = 0; i < 3; i++) {
            if (str_contains_ci(s_devs[i].name, device) || str_contains_ci(s_devs[i].entity, device)) {
                hit = i;
                break;
            }
        }
    }

    if (action && strcmp(action, "listar") == 0) {
        snprintf(out_reply, len, "%s: %s; %s: %s; %s: %s.",
                 s_devs[0].name, s_devs[0].on ? "ligada" : "desligada",
                 s_devs[1].name, s_devs[1].on ? "ligado" : "desligado",
                 s_devs[2].name, s_devs[2].on ? "ligada" : "desligada");
        return true;
    }

    if (ha_url[0] && ha_tok[0]) {
        const char *ent = (device && strchr(device, '.')) ? device : s_devs[hit].entity;
        bool ok = send_ha_service(ha_url, ha_tok, action, ent);
        if (ok) {
            if (action && strcmp(action, "ligar") == 0) s_devs[hit].on = true;
            else if (action && strcmp(action, "desligar") == 0) s_devs[hit].on = false;
            else s_devs[hit].on = !s_devs[hit].on;
            snprintf(out_reply, len, "%s: %s (HA)",
                     s_devs[hit].name, s_devs[hit].on ? "ligado" : "desligado");
            return true;
        }
        snprintf(out_reply, len, "Não consegui alcançar o Home Assistant agora.");
        return false;
    }

    if (action && (strcmp(action, "ligar") == 0 || strcmp(action, "on") == 0)) s_devs[hit].on = true;
    else if (action && (strcmp(action, "desligar") == 0 || strcmp(action, "off") == 0)) s_devs[hit].on = false;
    else s_devs[hit].on = !s_devs[hit].on;

    snprintf(out_reply, len, "Modo demo (HA não configurado): %s %s",
             s_devs[hit].name, s_devs[hit].on ? "ligado" : "desligado");
    return true;
}

