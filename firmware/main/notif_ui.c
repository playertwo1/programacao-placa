// Popup de notificação do celular (app/título/corpo) com filtro de apps permitidos.
#include "ui_common.h"
#include "notif_ui.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "audio.h"
#include "esp_attr.h"
#include "esp_timer.h"
#include "fonts.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "lvgl.h"

static volatile bool s_open_notif_req = false;

static EXT_RAM_BSS_ATTR char s_notif_app[32];
static EXT_RAM_BSS_ATTR char s_notif_title[64];
static EXT_RAM_BSS_ATTR char s_notif_body[160];
static SemaphoreHandle_t s_lock = NULL;
static lv_obj_t *s_notif_panel = NULL;
static lv_timer_t *s_notif_timer = NULL;
static bool s_notif_silent = false;
static int64_t s_notif_us;  // quando a ultima foi aceita (dedupe de reentrega QoS 1)

static portMUX_TYPE s_init_mux = portMUX_INITIALIZER_UNLOCKED;
static StaticSemaphore_t s_lock_buf;

static void lock_take(void)
{
    if (!s_lock) {
        // criação tardia e segura contra corrida entre tasks
        portENTER_CRITICAL(&s_init_mux);
        if (!s_lock) s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);
        portEXIT_CRITICAL(&s_init_mux);
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
}
static void lock_give(void) { if (s_lock) xSemaphoreGive(s_lock); }

static bool allowed_notif_app(const char *app)
{
    if (!app || !app[0]) return false;
    static const char *const k_apps[] = {"whatsapp", "call", "ligacao", "msg", "alert", "calendar"};
    for (size_t i = 0; i < sizeof(k_apps) / sizeof(k_apps[0]); i++) {
        if (strcasecmp(app, k_apps[i]) == 0) return true;
    }
    return false;
}

static void on_notif_close(lv_event_t *e) { (void)e; notif_ui_close(); }

static void on_notif_timeout(lv_timer_t *t)
{
    (void)t;
    notif_ui_close();   // apaga a faixa e o proprio timer
}

// Faixa na parte de baixo (v2 no01/no02): cartao de 432 px acima dos pontos da
// faixa de navegacao, y=343 (normal) ou 361 (silenciosa), termina em y=430.
// Fica em lv_layer_top() e some sozinha (4 s; 2 s se silenciosa). Toque a fecha.
static void notif_ui_open(void)
{
    if (s_notif_panel) notif_ui_close();
    char app[32], title[64], body[160];
    bool silent;
    lock_take();
    strlcpy(app, s_notif_app, sizeof(app));
    strlcpy(title, s_notif_title, sizeof(title));
    strlcpy(body, s_notif_body, sizeof(body));
    silent = s_notif_silent;
    lock_give();
    if (app[0] >= 'a' && app[0] <= 'z') app[0] = (char)(app[0] - 'a' + 'A');

    int y = silent ? 361 : 343;
    s_notif_panel = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_notif_panel);
    lv_obj_set_size(s_notif_panel, 432, 430 - y);
    lv_obj_set_pos(s_notif_panel, 24, y);
    lv_obj_set_style_radius(s_notif_panel, 16, 0);
    lv_obj_set_style_bg_color(s_notif_panel, lv_color_hex(COL_SURFACE), 0);
    lv_obj_set_style_bg_opa(s_notif_panel, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_notif_panel, 1, 0);
    lv_obj_set_style_border_color(s_notif_panel, lv_color_hex(COL_DIVIDER), 0);
    lv_obj_set_style_pad_hor(s_notif_panel, 16, 0);
    lv_obj_set_style_pad_ver(s_notif_panel, 8, 0);
    lv_obj_add_flag(s_notif_panel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_notif_panel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(s_notif_panel, on_notif_close, LV_EVENT_CLICKED, NULL);

    char hdr[112];
    snprintf(hdr, sizeof(hdr), "%s · %s", app, title);
    lv_obj_t *h = ui_label(s_notif_panel, &font_inter_20, COL_MUTED, hdr);
    lv_obj_set_width(h, 398);
    lv_label_set_long_mode(h, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_pos(h, 0, 0);

    if (body[0]) {
        lv_obj_t *bl = ui_label(s_notif_panel, silent ? &font_inter_20 : &font_inter_24,
                                COL_IVORY, body);
        lv_obj_set_width(bl, 398);
        lv_label_set_long_mode(bl, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_height(bl, silent ? 26 : 30);
        lv_obj_set_pos(bl, 0, 28);
    }

    s_notif_timer = lv_timer_create(on_notif_timeout, silent ? 2000 : 4000, NULL);
    lv_timer_set_repeat_count(s_notif_timer, 1);
}

void notif_ui_close(void)
{
    if (s_notif_timer) lv_timer_delete(s_notif_timer);
    s_notif_timer = NULL;
    if (s_notif_panel) lv_obj_delete(s_notif_panel);
    s_notif_panel = NULL;
}

bool notif_ui_is_open(void) { return s_notif_panel != NULL; }

#ifdef CONFIG_APP_DEV_TOOLS
void notif_ui_set_preview(void)
{
    lock_take();
    strlcpy(s_notif_app, "whatsapp", sizeof(s_notif_app));
    strlcpy(s_notif_title, "Rafael", sizeof(s_notif_title));
    strlcpy(s_notif_body, "Me avisa quando chegar em casa!", sizeof(s_notif_body));
    s_notif_silent = false;
    lock_give();
    notif_ui_open();
}
#endif

void notif_ui_post(const char *app, const char *title, const char *body, bool silent)
{
    if (!allowed_notif_app(app)) return;
    char t[sizeof(s_notif_title)], b[sizeof(s_notif_body)];
    strlcpy(t, (title && title[0]) ? title : "Notificação", sizeof(t));
    strlcpy(b, body ? body : "", sizeof(b));
    int64_t agora = esp_timer_get_time();
    lock_take();
    if (s_notif_us && agora - s_notif_us < 3000000LL && !strcmp(s_notif_app, app) &&
        !strcmp(s_notif_title, t) && !strcmp(s_notif_body, b)) {
        lock_give();  // igual a anterior ha menos de 3 s: reentrega (DUP) apos reconexao
        return;
    }
    s_notif_us = agora;
    strlcpy(s_notif_app, app, sizeof(s_notif_app));
    strlcpy(s_notif_title, t, sizeof(s_notif_title));
    strlcpy(s_notif_body, b, sizeof(s_notif_body));
    s_notif_silent = silent;
    lock_give();
    s_open_notif_req = true;
    if (!silent) audio_chime();
}

void notif_ui_tick_lvgl(void)
{
    if (s_open_notif_req) {
        s_open_notif_req = false;
        notif_ui_open();
    }
}
