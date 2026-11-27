#include "settings_ui.h"

#include <stdio.h>
#include <string.h>

#include "audio.h"
#include "bsp/esp-bsp.h"
#include "fonts.h"
#include "hub.h"
#include "lvgl.h"
#include "mochi_ui.h"
#include "net.h"
#include "nvs.h"
#include "sdcard_store.h"
#include "tasks_ui.h"
#include "wifi_ui.h"

static lv_obj_t *s_panel = NULL;
static lv_obj_t *s_av_panel = NULL;
static lv_obj_t *s_vol_lbl = NULL;
static lv_obj_t *s_bri_lbl = NULL;
static int s_brightness = 80;

static void save_brightness(int val)
{
    if (val < 10) val = 10;
    if (val > 100) val = 100;
    s_brightness = val;
    bsp_display_brightness_set(s_brightness);
    nvs_handle_t h;
    if (nvs_open("ui", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, "bright", s_brightness);
        nvs_commit(h);
        nvs_close(h);
    }
}

void settings_ui_init(void)
{
    nvs_handle_t h;
    if (nvs_open("ui", NVS_READONLY, &h) == ESP_OK) {
        int32_t v = 80;
        if (nvs_get_i32(h, "bright", &v) == ESP_OK && v >= 10 && v <= 100) {
            s_brightness = (int)v;
        }
        nvs_close(h);
    }
    bsp_display_brightness_set(s_brightness);
}

int settings_get_brightness(void) { return s_brightness; }

static lv_obj_t *make_lbl(lv_obj_t *parent, const lv_font_t *font, uint32_t hex, const char *txt)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(hex), 0);
    lv_label_set_text(l, txt);
    return l;
}

static void add_back_btn(lv_obj_t *parent, lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, 108, 42);
    lv_obj_align(b, LV_ALIGN_TOP_RIGHT, -22, 12);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x1C1B19), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(0x33312E), 0);
    lv_obj_set_style_radius(b, 21, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = make_lbl(b, &font_inter_20, 0xE99A3D, "Voltar");
    lv_obj_center(l);
}

static void close_av_panel(void)
{
    if (s_av_panel) lv_obj_delete(s_av_panel);
    s_av_panel = NULL;
    s_vol_lbl = NULL;
    s_bri_lbl = NULL;
}

static void refresh_av_labels(void)
{
    char buf[32];
    if (s_vol_lbl) {
        snprintf(buf, sizeof(buf), "Volume: %d%%", audio_get_volume());
        lv_label_set_text(s_vol_lbl, buf);
    }
    if (s_bri_lbl) {
        snprintf(buf, sizeof(buf), "Brilho: %d%%", s_brightness);
        lv_label_set_text(s_bri_lbl, buf);
    }
}

static void on_vol_delta(lv_event_t *e)
{
    int delta = (int)(intptr_t)lv_event_get_user_data(e);
    int v = audio_get_volume() + delta;
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    audio_set_volume(v);
    audio_beep();
    refresh_av_labels();
}

static void on_bri_delta(lv_event_t *e)
{
    int delta = (int)(intptr_t)lv_event_get_user_data(e);
    save_brightness(s_brightness + delta);
    refresh_av_labels();
}

static void on_av_back(lv_event_t *e)
{
    (void)e;
    close_av_panel();
    settings_ui_open();
}

static void add_step_btn(lv_obj_t *parent, const char *txt, int x, int y, lv_event_cb_t cb, int delta)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, 120, 56);
    lv_obj_set_pos(b, x, y);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x1C1B19), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(0x33312E), 0);
    lv_obj_set_style_radius(b, 14, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)(intptr_t)delta);
    lv_obj_t *l = make_lbl(b, &font_inter_24, 0xE99A3D, txt);
    lv_obj_center(l);
}

static void open_av_panel(void)
{
    close_av_panel();
    s_av_panel = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_av_panel);
    lv_obj_set_size(s_av_panel, 480, 480);
    lv_obj_set_style_bg_color(s_av_panel, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_av_panel, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_av_panel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_av_panel, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *t = make_lbl(s_av_panel, &font_inter_36, 0xF3EEE6, "Som e Brilho");
    lv_obj_set_pos(t, 24, 12);
    add_back_btn(s_av_panel, on_av_back);

    lv_obj_t *c1 = lv_obj_create(s_av_panel);
    lv_obj_remove_style_all(c1);
    lv_obj_set_size(c1, 432, 136);
    lv_obj_set_pos(c1, 24, 96);
    lv_obj_set_style_radius(c1, 14, 0);
    lv_obj_set_style_bg_color(c1, lv_color_hex(0x161412), 0);
    lv_obj_set_style_bg_opa(c1, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(c1, 1, 0);
    lv_obj_set_style_border_color(c1, lv_color_hex(0x33312E), 0);
    s_vol_lbl = make_lbl(c1, &font_inter_24, 0xF3EEE6, "");
    lv_obj_set_pos(s_vol_lbl, 20, 16);
    add_step_btn(c1, "- 10%", 20, 62, on_vol_delta, -10);
    add_step_btn(c1, "+ 10%", 292, 62, on_vol_delta, 10);

    lv_obj_t *c2 = lv_obj_create(s_av_panel);
    lv_obj_remove_style_all(c2);
    lv_obj_set_size(c2, 432, 136);
    lv_obj_set_pos(c2, 24, 248);
    lv_obj_set_style_radius(c2, 14, 0);
    lv_obj_set_style_bg_color(c2, lv_color_hex(0x161412), 0);
    lv_obj_set_style_bg_opa(c2, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(c2, 1, 0);
    lv_obj_set_style_border_color(c2, lv_color_hex(0x33312E), 0);
    s_bri_lbl = make_lbl(c2, &font_inter_24, 0xF3EEE6, "");
    lv_obj_set_pos(s_bri_lbl, 20, 16);
    add_step_btn(c2, "- 10%", 20, 62, on_bri_delta, -10);
    add_step_btn(c2, "+ 10%", 292, 62, on_bri_delta, 10);

    refresh_av_labels();
}

static void on_back(lv_event_t *e) { (void)e; settings_ui_close(); }
static void on_wifi(lv_event_t *e) { (void)e; settings_ui_close(); wifi_ui_open(); }
static void on_pair(lv_event_t *e) { (void)e; settings_ui_close(); hub_pair_ui_open(); }
static void on_char(lv_event_t *e)
{
    (void)e;
    settings_ui_close();
    mochi_showcase_open(&font_inter_24, &font_inter_20);
}
static void on_av(lv_event_t *e) { (void)e; settings_ui_close(); open_av_panel(); }
static void on_tasks(lv_event_t *e) { (void)e; settings_ui_close(); tasks_ui_open(); }
static void on_sd(lv_event_t *e) { (void)e; settings_ui_close(); sdcard_ui_open(); }

static void add_item_card(lv_obj_t *parent, const char *title, const char *sub,
                          uint32_t sub_color, int y, lv_event_cb_t cb)
{
    lv_obj_t *card = lv_button_create(parent);
    lv_obj_remove_style_all(card);
    lv_obj_set_size(card, 432, 56);
    lv_obj_set_pos(card, 24, y);
    lv_obj_set_style_radius(card, 14, 0);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x161412), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(0x33312E), 0);
    lv_obj_add_event_cb(card, cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *tl = make_lbl(card, &font_inter_24, 0xF3EEE6, title);
    lv_obj_set_pos(tl, 16, 4);

    lv_obj_t *sl = make_lbl(card, &font_inter_20, sub_color, sub);
    lv_obj_set_pos(sl, 16, 30);

    lv_obj_t *ch = make_lbl(card, &font_inter_24, 0x85817B, ">");
    lv_obj_align(ch, LV_ALIGN_RIGHT_MID, -16, 0);
}

void settings_ui_open(void)
{
    if (s_panel) settings_ui_close();
    close_av_panel();

    s_panel = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_panel);
    lv_obj_set_size(s_panel, 480, 480);
    lv_obj_set_style_bg_color(s_panel, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_panel, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_panel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_panel, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *t = make_lbl(s_panel, &font_inter_36, 0xF3EEE6, "Configurações");
    lv_obj_set_pos(t, 24, 8);
    lv_obj_t *sub = make_lbl(s_panel, &font_inter_20, 0xAAA6A0, "Ajustes do sistema e conexões");
    lv_obj_set_pos(sub, 24, 52);
    add_back_btn(s_panel, on_back);

    char wifi_sub[64];
    char ssid[33] = "";
    net_ssid(ssid, sizeof(ssid));
    bool w_ok = net_connected();
    if (w_ok && ssid[0]) snprintf(wifi_sub, sizeof(wifi_sub), "Conectado · %.24s", ssid);
    else if (w_ok) strlcpy(wifi_sub, "Conectado", sizeof(wifi_sub));
    else strlcpy(wifi_sub, "Desconectado", sizeof(wifi_sub));

    char pair_sub[64];
    bool paired = hub_is_paired();
    snprintf(pair_sub, sizeof(pair_sub), "%s · %s",
             hub_bridge_mode_label(), paired ? "Pareado" : "Não pareado");

    char av_sub[48];
    snprintf(av_sub, sizeof(av_sub), "Volume %d%% · Brilho %d%%", audio_get_volume(), s_brightness);

    char sd_sub[48];
    if (sdcard_is_mounted()) strlcpy(sd_sub, "Cartão montado · OK", sizeof(sd_sub));
    else snprintf(sd_sub, sizeof(sd_sub), "Cartão · %s", sdcard_status_short());

    add_item_card(s_panel, "Wi-Fi e Portal", wifi_sub, w_ok ? 0xE99A3D : 0x85817B, 86, on_wifi);
    add_item_card(s_panel, "Pareamento Lumen", pair_sub, paired ? 0xE99A3D : 0x85817B, 148, on_pair);
    add_item_card(s_panel, "Personagem", "Escolher mascote e reações", 0x85817B, 210, on_char);
    add_item_card(s_panel, "Som e Brilho", av_sub, 0x85817B, 272, on_av);
    add_item_card(s_panel, "Tarefas e Alarmes", "Gerenciar lembretes e sync", 0x85817B, 334, on_tasks);
    add_item_card(s_panel, "Armazenamento (SD)", sd_sub, 0x85817B, 396, on_sd);
}

void settings_ui_close(void)
{
    close_av_panel();
    if (s_panel) lv_obj_delete(s_panel);
    s_panel = NULL;
}

bool settings_ui_is_open(void) { return s_panel != NULL || s_av_panel != NULL; }
