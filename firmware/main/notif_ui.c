// Popup de notificação do celular (app/título/corpo) com filtro de apps permitidos.
#include "notif_ui.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "audio.h"
#include "esp_attr.h"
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

static lv_obj_t *make_lbl(lv_obj_t *parent, const lv_font_t *font, uint32_t hex, const char *txt)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(hex), 0);
    lv_label_set_text(l, txt);
    return l;
}

static void on_notif_close(lv_event_t *e) { (void)e; notif_ui_close(); }

static void notif_ui_open(void)
{
    if (s_notif_panel) notif_ui_close();
    char app[32], title[64], body[160];
    lock_take();
    strlcpy(app, s_notif_app, sizeof(app));
    strlcpy(title, s_notif_title, sizeof(title));
    strlcpy(body, s_notif_body, sizeof(body));
    lock_give();

    s_notif_panel = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_notif_panel);
    lv_obj_set_size(s_notif_panel, 480, 480);
    lv_obj_set_style_bg_color(s_notif_panel, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_notif_panel, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_notif_panel, 2, 0);
    lv_obj_set_style_border_color(s_notif_panel, lv_color_hex(0xE99A3D), 0);
    lv_obj_add_flag(s_notif_panel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_notif_panel, LV_OBJ_FLAG_SCROLLABLE);

    char hdr[48];
    snprintf(hdr, sizeof(hdr), LV_SYMBOL_BELL " Celular · %s", app);
    make_lbl(s_notif_panel, &font_inter_20, 0xE99A3D, hdr);
    lv_obj_set_pos(lv_obj_get_child(s_notif_panel, 0), 28, 28);

    lv_obj_t *tl = make_lbl(s_notif_panel, &font_inter_36, 0xF3EEE6, title);
    lv_obj_set_width(tl, 424);
    lv_label_set_long_mode(tl, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_pos(tl, 28, 78);

    lv_obj_t *card = lv_obj_create(s_notif_panel);
    lv_obj_remove_style_all(card);
    lv_obj_set_size(card, 424, 210);
    lv_obj_set_pos(card, 28, 152);
    lv_obj_set_style_radius(card, 20, 0);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x1C1B19), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(card, 20, 0);

    lv_obj_t *bl = make_lbl(card, &font_inter_24, 0xF3EEE6, body);
    lv_obj_set_width(bl, 384);
    lv_label_set_long_mode(bl, LV_LABEL_LONG_MODE_WRAP);

    lv_obj_t *btn = lv_button_create(s_notif_panel);
    lv_obj_set_size(btn, 220, 66);
    lv_obj_align(btn, LV_ALIGN_BOTTOM_MID, 0, -28);
    lv_obj_set_style_radius(btn, 20, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0xE99A3D), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_add_event_cb(btn, on_notif_close, LV_EVENT_CLICKED, NULL);
    lv_obj_t *okl = make_lbl(btn, &font_inter_20, 0x000000, "Dispensar");
    lv_obj_center(okl);
}

void notif_ui_close(void)
{
    if (s_notif_panel) lv_obj_delete(s_notif_panel);
    s_notif_panel = NULL;
}

bool notif_ui_is_open(void) { return s_notif_panel != NULL; }

void notif_ui_set_preview(void)
{
    lock_take();
    strlcpy(s_notif_app, "whatsapp", sizeof(s_notif_app));
    strlcpy(s_notif_title, "Rafael", sizeof(s_notif_title));
    strlcpy(s_notif_body, "Me avisa quando chegar em casa!", sizeof(s_notif_body));
    lock_give();
    notif_ui_open();
}

void notif_ui_post(const char *app, const char *title, const char *body, bool silent)
{
    if (!allowed_notif_app(app)) return;
    lock_take();
    strlcpy(s_notif_app, app, sizeof(s_notif_app));
    strlcpy(s_notif_title, (title && title[0]) ? title : "Notificação", sizeof(s_notif_title));
    strlcpy(s_notif_body, body ? body : "", sizeof(s_notif_body));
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
