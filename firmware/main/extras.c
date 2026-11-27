// Extras da V12: pesquisa web (Wikipedia PT / DuckDuckGo), controle de casa
// (Home Assistant REST API se configurado ou painel demonstrativo) e musica/volume,
// com telas 480x480 seguindo docs/design/referencias/09..11.
#include "extras.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio.h"
#include "cJSON.h"
#include "esp_attr.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "fonts.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "hub.h"
#include "lvgl.h"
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

static EXT_RAM_BSS_ATTR char s_web_query[128];
static EXT_RAM_BSS_ATTR char s_web_summary[512];
static EXT_RAM_BSS_ATTR char s_web_source[64];

static EXT_RAM_BSS_ATTR home_dev_t s_devs[3] = {
    {"Luz da sala", "light.sala", false},
    {"Ar-condicionado", "climate.quarto", false},
    {"Tomada mesa", "switch.mesa", true},
};
static EXT_RAM_BSS_ATTR char s_home_msg[128] = "Home Assistant nao configurado";

static const char *const k_tracks[3][2] = {
    {"Lo-fi da Mesa", "Segunda Mente"},
    {"Chuva na Janela", "Foco Calmo"},
    {"Café da Manhã", "Acústico BR"},
};
static bool s_music_playing = false;
static int s_music_idx = 0;

static SemaphoreHandle_t s_lock;
static esp_timer_handle_t s_save_timer;
static lv_obj_t *s_panel = NULL;
static int s_ui_kind = -1;  // 0=music, 1=home, 2=web

static void on_save_timer(void *arg)
{
    (void)arg;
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
    if (!s_save_timer) {
        const esp_timer_create_args_t args = {
            .callback = on_save_timer,
            .arg = NULL,
            .dispatch_method = ESP_TIMER_TASK,
            .name = "extras_save",
            .skip_unhandled_events = false,
        };
        esp_timer_create(&args, &s_save_timer);
    }
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        size_t l1 = sizeof(s_ha_url), l2 = sizeof(s_ha_tok);
        nvs_get_str(h, "ha_url", s_ha_url, &l1);
        nvs_get_str(h, "ha_tok", s_ha_tok, &l2);
        nvs_close(h);
    }
    if (!s_web_query[0]) {
        strlcpy(s_web_query, "Sem pesquisa recente", sizeof(s_web_query));
        strlcpy(s_web_summary, "Peça por voz para pesquisar um tema.", sizeof(s_web_summary));
        strlcpy(s_web_source, "Wikipedia PT", sizeof(s_web_source));
    }
}

void extras_set_ha(const char *url, const char *token)
{
    if (!s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (url) strlcpy(s_ha_url, url, sizeof(s_ha_url));
    if (token && token[0]) strlcpy(s_ha_tok, token, sizeof(s_ha_tok));
    xSemaphoreGive(s_lock);
    if (s_save_timer) {
        (void)esp_timer_stop(s_save_timer);
        esp_timer_start_once(s_save_timer, 80000);
    }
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

static void url_encode(const char *src, char *dst, size_t cap)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t o = 0;
    for (size_t i = 0; src[i] && o + 4 < cap; i++) {
        unsigned char c = (unsigned char)src[i];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.') {
            dst[o++] = (char)c;
        } else {
            dst[o++] = '%';
            dst[o++] = hex[c >> 4];
            dst[o++] = hex[c & 0x0F];
        }
    }
    dst[o] = '\0';
}

static int http_get_psram(const char *url, char **out_buf)
{
    *out_buf = NULL;
    esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_GET,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 6000,
        .buffer_size = 2048,
        .user_agent = "esp32-assistente/0.1 (segundamente)",
        .keep_alive_enable = false,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) return -1;
    int status = -1;
    if (esp_http_client_open(c, 0) == ESP_OK && esp_http_client_fetch_headers(c) >= 0) {
        status = esp_http_client_get_status_code(c);
        char *buf = heap_caps_malloc(HTTP_BUF_MAX, MALLOC_CAP_SPIRAM);
        if (buf) {
            int len = 0, n;
            while (len < HTTP_BUF_MAX - 1 &&
                   (n = esp_http_client_read(c, buf + len, HTTP_BUF_MAX - 1 - len)) > 0) {
                len += n;
            }
            buf[len] = '\0';
            *out_buf = buf;
        }
    }
    esp_http_client_cleanup(c);
    return status;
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
    int st = http_get_psram(url, &resp);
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
        st = http_get_psram(url, &resp);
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

    if (ok && s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        strlcpy(s_web_query, query, sizeof(s_web_query));
        strlcpy(s_web_summary, out_summary, sizeof(s_web_summary));
        strlcpy(s_web_source, source, sizeof(s_web_source));
        xSemaphoreGive(s_lock);
    }
    ESP_LOGI(TAG, "web_search '%s': ok=%d (%s)", query, ok ? 1 : 0, source);
    return ok;
}

static bool contains_ci(const char *hay, const char *needle)
{
    if (!hay || !needle || !needle[0]) return false;
    size_t nlen = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen) return true;
    }
    return false;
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
            if (contains_ci(s_devs[i].name, device) || contains_ci(s_devs[i].entity, device)) {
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
            snprintf(s_home_msg, sizeof(s_home_msg), "%s: %s (HA)",
                     s_devs[hit].name, s_devs[hit].on ? "ligado" : "desligado");
            strlcpy(out_reply, s_home_msg, len);
            return true;
        }
        snprintf(out_reply, len, "Não consegui alcançar o Home Assistant agora.");
        return false;
    }

    if (action && (strcmp(action, "ligar") == 0 || strcmp(action, "on") == 0)) s_devs[hit].on = true;
    else if (action && (strcmp(action, "desligar") == 0 || strcmp(action, "off") == 0)) s_devs[hit].on = false;
    else s_devs[hit].on = !s_devs[hit].on;

    snprintf(s_home_msg, sizeof(s_home_msg), "Modo demo (HA não configurado): %s %s",
             s_devs[hit].name, s_devs[hit].on ? "ligado" : "desligado");
    strlcpy(out_reply, s_home_msg, len);
    return true;
}

static bool send_pc_media(const char *act)
{
    char burl[128] = "", bkey[80] = "";
    hub_get_bridge_url(burl, sizeof(burl));
    hub_get_bridge_key(bkey, sizeof(bkey));
    if (!burl[0] || !bkey[0]) return false;

    char url[160], body[64], auth[96];
    snprintf(url, sizeof(url), "%s/v1/media", burl);
    snprintf(body, sizeof(body), "{\"action\":\"%s\"}", act);
    snprintf(auth, sizeof(auth), "Bearer %s", bkey);

    esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = 1200,
        .keep_alive_enable = false,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) return false;
    esp_http_client_set_header(c, "Authorization", auth);
    esp_http_client_set_header(c, "Content-Type", "application/json");
    bool ok = (esp_http_client_open(c, strlen(body)) == ESP_OK &&
               esp_http_client_write(c, body, strlen(body)) == (int)strlen(body) &&
               esp_http_client_fetch_headers(c) >= 0 &&
               esp_http_client_get_status_code(c) == 200);
    esp_http_client_cleanup(c);
    return ok;
}

bool extras_music_control(const char *action, char *out_reply, size_t len)
{
    if (!action || !action[0]) action = "alternar";
    const char *pc_act = "play_pause";
    if (strcmp(action, "tocar") == 0) {
        s_music_playing = true;
    } else if (strcmp(action, "pausar") == 0) {
        s_music_playing = false;
    } else if (strcmp(action, "proxima") == 0) {
        s_music_idx = (s_music_idx + 1) % 3;
        s_music_playing = true;
        pc_act = "next";
    } else if (strcmp(action, "anterior") == 0) {
        s_music_idx = (s_music_idx + 2) % 3;
        s_music_playing = true;
        pc_act = "prev";
    } else if (strcmp(action, "volume_mais") == 0) {
        audio_set_volume(audio_get_volume() + 10);
        pc_act = "vol_up";
    } else if (strcmp(action, "volume_menos") == 0) {
        audio_set_volume(audio_get_volume() - 10);
        pc_act = "vol_down";
    } else {
        s_music_playing = !s_music_playing;
    }

    bool pc = send_pc_media(pc_act);
    if (out_reply && len) {
        snprintf(out_reply, len, "%s (%s), volume %d%%.",
                 s_music_playing ? k_tracks[s_music_idx][0] : "Pausado",
                 pc ? "PC" : "local", audio_get_volume());
    }
    return true;
}

static lv_obj_t *make_lbl(lv_obj_t *parent, const lv_font_t *font, uint32_t hex, const char *txt)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(hex), 0);
    lv_label_set_text(l, txt);
    return l;
}

static void on_close(lv_event_t *e)
{
    (void)e;
    extras_ui_close_all();
}

static lv_obj_t *begin_screen(const char *title, int kind)
{
    extras_ui_close_all();
    s_ui_kind = kind;
    s_panel = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_panel);
    lv_obj_set_size(s_panel, 480, 480);
    lv_obj_set_style_bg_color(s_panel, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_panel, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_panel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_panel, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *t = make_lbl(s_panel, &font_inter_36, 0xF3EEE6, title);
    lv_obj_set_pos(t, 28, 22);

    lv_obj_t *back = lv_button_create(s_panel);
    lv_obj_set_size(back, 116, 52);
    lv_obj_align(back, LV_ALIGN_TOP_RIGHT, -20, 20);
    lv_obj_set_style_bg_color(back, lv_color_hex(0x1C1B19), 0);
    lv_obj_set_style_bg_opa(back, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(back, 1, 0);
    lv_obj_set_style_border_color(back, lv_color_hex(0x33312E), 0);
    lv_obj_set_style_radius(back, 26, 0);
    lv_obj_set_style_shadow_width(back, 0, 0);
    lv_obj_add_event_cb(back, on_close, LV_EVENT_CLICKED, NULL);
    lv_obj_t *bl = make_lbl(back, &font_inter_20, 0xE99A3D, "Voltar");
    lv_obj_center(bl);
    return s_panel;
}

static void on_music_btn(lv_event_t *e)
{
    const char *act = (const char *)lv_event_get_user_data(e);
    char unused[64];
    extras_music_control(act, unused, sizeof(unused));
    extras_music_ui_open();
}

void extras_music_ui_open(void)
{
    lv_obj_t *p = begin_screen("Música", 0);

    lv_obj_t *trk = make_lbl(p, &font_inter_36, 0xF3EEE6, k_tracks[s_music_idx][0]);
    lv_obj_set_width(trk, 424);
    lv_label_set_long_mode(trk, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_align(trk, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(trk, LV_ALIGN_TOP_MID, 0, 108);

    lv_obj_t *art = make_lbl(p, &font_inter_24, 0xAAA6A0, k_tracks[s_music_idx][1]);
    lv_obj_align(art, LV_ALIGN_TOP_MID, 0, 158);

    lv_obj_t *bar = lv_bar_create(p);
    lv_obj_set_size(bar, 380, 10);
    lv_obj_align(bar, LV_ALIGN_TOP_MID, 0, 214);
    lv_bar_set_range(bar, 0, 100);
    lv_bar_set_value(bar, s_music_playing ? 42 : 18, LV_ANIM_OFF);
    lv_obj_set_style_radius(bar, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_radius(bar, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x1C1B19), LV_PART_MAIN);
    lv_obj_set_style_bg_color(bar, lv_color_hex(0xE99A3D), LV_PART_INDICATOR);

    static const struct { const char *lbl; const char *act; int x; bool prim; } btns[3] = {
        {LV_SYMBOL_PREV, "anterior", 92, false},
        {NULL, "alternar", 200, true},
        {LV_SYMBOL_NEXT, "proxima", 308, false},
    };
    for (int i = 0; i < 3; i++) {
        lv_obj_t *b = lv_button_create(p);
        lv_obj_set_size(b, 80, 80);
        lv_obj_set_pos(b, btns[i].x, 256);
        lv_obj_set_style_radius(b, 40, 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(btns[i].prim ? 0xE99A3D : 0x1C1B19), 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(b, btns[i].prim ? 0 : 1, 0);
        lv_obj_set_style_border_color(b, lv_color_hex(0x33312E), 0);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_add_event_cb(b, on_music_btn, LV_EVENT_CLICKED, (void *)btns[i].act);
        const char *txt = btns[i].lbl ? btns[i].lbl : (s_music_playing ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
        lv_obj_t *bl = make_lbl(b, &font_inter_24, btns[i].prim ? 0x000000 : 0xF3EEE6, txt);
        lv_obj_center(bl);
    }

    char vbuf[32];
    snprintf(vbuf, sizeof(vbuf), "Volume %d%%", audio_get_volume());
    lv_obj_t *vlbl = make_lbl(p, &font_inter_20, 0xAAA6A0, vbuf);
    lv_obj_align(vlbl, LV_ALIGN_BOTTOM_MID, 0, -44);

    lv_obj_t *bm = lv_button_create(p);
    lv_obj_set_size(bm, 90, 56);
    lv_obj_set_pos(bm, 40, 396);
    lv_obj_set_style_radius(bm, 18, 0);
    lv_obj_set_style_bg_color(bm, lv_color_hex(0x1C1B19), 0);
    lv_obj_set_style_bg_opa(bm, LV_OPA_COVER, 0);
    lv_obj_set_style_shadow_width(bm, 0, 0);
    lv_obj_add_event_cb(bm, on_music_btn, LV_EVENT_CLICKED, "volume_menos");
    lv_obj_t *lbm = make_lbl(bm, &font_inter_24, 0xF3EEE6, "-");
    lv_obj_center(lbm);

    lv_obj_t *bp = lv_button_create(p);
    lv_obj_set_size(bp, 90, 56);
    lv_obj_set_pos(bp, 350, 396);
    lv_obj_set_style_radius(bp, 18, 0);
    lv_obj_set_style_bg_color(bp, lv_color_hex(0x1C1B19), 0);
    lv_obj_set_style_bg_opa(bp, LV_OPA_COVER, 0);
    lv_obj_set_style_shadow_width(bp, 0, 0);
    lv_obj_add_event_cb(bp, on_music_btn, LV_EVENT_CLICKED, "volume_mais");
    lv_obj_t *lbp = make_lbl(bp, &font_inter_24, 0xF3EEE6, "+");
    lv_obj_center(lbp);
}

static void on_home_row(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i >= 0 && i < 3) {
        char unused[96];
        extras_home_control("alternar", s_devs[i].entity, unused, sizeof(unused));
        extras_home_ui_open();
    }
}

void extras_home_ui_open(void)
{
    lv_obj_t *p = begin_screen("Casa", 1);

    lv_obj_t *sub = make_lbl(p, &font_inter_20, 0xAAA6A0, s_home_msg);
    lv_obj_set_size(sub, 424, 28);
    lv_label_set_long_mode(sub, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_pos(sub, 28, 80);

    for (int i = 0; i < 3; i++) {
        lv_obj_t *row = lv_button_create(p);
        lv_obj_set_size(row, 424, 92);
        lv_obj_set_pos(row, 28, 120 + i * 108);
        lv_obj_set_style_radius(row, 20, 0);
        lv_obj_set_style_bg_color(row, lv_color_hex(0x1C1B19), 0);
        lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(row, 1, 0);
        lv_obj_set_style_border_color(row, lv_color_hex(s_devs[i].on ? 0xE99A3D : 0x33312E), 0);
        lv_obj_set_style_shadow_width(row, 0, 0);
        lv_obj_add_event_cb(row, on_home_row, LV_EVENT_CLICKED, (void *)(intptr_t)i);

        lv_obj_t *nm = make_lbl(row, &font_inter_24, 0xF3EEE6, s_devs[i].name);
        lv_obj_align(nm, LV_ALIGN_LEFT_MID, 14, 0);

        lv_obj_t *st = make_lbl(row, &font_inter_20, s_devs[i].on ? 0xE99A3D : 0xAAA6A0,
                                s_devs[i].on ? "Ligado" : "Desligado");
        lv_obj_align(st, LV_ALIGN_RIGHT_MID, -14, 0);
    }
}

void extras_web_ui_open(void)
{
    lv_obj_t *p = begin_screen("Pesquisa", 2);

    lv_obj_t *q = make_lbl(p, &font_inter_24, 0xE99A3D, s_web_query);
    lv_obj_set_width(q, 424);
    lv_label_set_long_mode(q, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_pos(q, 28, 86);

    lv_obj_t *sc = lv_obj_create(p);
    lv_obj_remove_style_all(sc);
    lv_obj_set_size(sc, 424, 260);
    lv_obj_set_pos(sc, 28, 128);
    lv_obj_set_scroll_dir(sc, LV_DIR_VER);

    lv_obj_t *body = make_lbl(sc, &font_inter_20, 0xF3EEE6, s_web_summary);
    lv_obj_set_width(body, 412);
    lv_label_set_long_mode(body, LV_LABEL_LONG_MODE_WRAP);

    char src[96];
    snprintf(src, sizeof(src), "Fonte: %s", s_web_source);
    lv_obj_t *sf = make_lbl(p, &font_inter_20, 0xAAA6A0, src);
    lv_obj_align(sf, LV_ALIGN_BOTTOM_LEFT, 28, -26);
}

void extras_ui_close_all(void)
{
    if (s_panel) lv_obj_delete(s_panel);
    s_panel = NULL;
    s_ui_kind = -1;
}

bool extras_ui_is_open(void)
{
    return s_panel != NULL;
}

void extras_set_preview(int kind)
{
    if (kind == 0) extras_music_ui_open();
    else if (kind == 1) extras_home_ui_open();
    else extras_web_ui_open();
}
