// Tela de Wi-Fi (D18): lista as redes ao alcance; toque numa e digite a senha no teclado da tela.
// Roda dentro da tarefa do LVGL (eventos e timers), então não precisa travar o display.
#include "wifi_ui.h"
#include <stdio.h>
#include <string.h>
#include "fonts.h"
#include "lvgl.h"
#include "net.h"
#include "portal.h"

#define MAX_APS 20

static lv_obj_t *s_panel, *s_list, *s_status;
static lv_timer_t *s_poll;
static net_ap_t s_aps[MAX_APS];
static char s_chosen[33];

static void close_panel(void)
{
    if (portal_active()) portal_stop();
    if (s_poll) lv_timer_delete(s_poll);
    s_poll = NULL;
    if (s_panel) lv_obj_delete(s_panel);
    s_panel = s_list = s_status = NULL;
}

static lv_obj_t *text(lv_obj_t *parent, const char *t, lv_color_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, &font_inter_20, 0);
    lv_obj_set_style_text_color(l, color, 0);
    lv_label_set_text(l, t);
    return l;
}

static lv_obj_t *button(lv_obj_t *parent, const char *t, lv_event_cb_t cb, lv_color_t color)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, 180, 56);
    lv_obj_set_style_radius(b, 28, 0);
    lv_obj_set_style_bg_color(b, color, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_center(text(b, t, lv_color_black()));
    return b;
}

static void build_list_view(void);

// ---------- senha ----------

static void on_kb(lv_event_t *e)
{
    lv_obj_t *kb = lv_event_get_target(e);
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_READY) {
        const char *pass = lv_textarea_get_text(lv_keyboard_get_textarea(kb));
        net_connect_new(s_chosen, pass);
        close_panel();
    } else if (code == LV_EVENT_CANCEL) {
        build_list_view();
    }
}

static void build_password_view(void)
{
    lv_obj_clean(s_panel);
    s_list = s_status = NULL;
    if (s_poll) lv_timer_delete(s_poll);
    s_poll = NULL;

    char title[64];
    snprintf(title, sizeof(title), "Senha de %s", s_chosen);
    lv_obj_t *t = text(s_panel, title, lv_color_hex(0xF3EEE6));
    lv_obj_set_style_text_font(t, &font_inter_24, 0);
    lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 24);

    lv_obj_t *ta = lv_textarea_create(s_panel);
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_max_length(ta, 64);
    lv_obj_set_width(ta, 420);
    lv_obj_set_style_text_font(ta, &font_inter_20, 0);
    lv_obj_align(ta, LV_ALIGN_TOP_MID, 0, 70);
    lv_obj_add_state(ta, LV_STATE_FOCUSED);

    lv_obj_t *hint = text(s_panel, "OK conecta  -  X volta", lv_color_hex(0xAAA6A0));
    lv_obj_align(hint, LV_ALIGN_TOP_MID, 0, 130);

    lv_obj_t *kb = lv_keyboard_create(s_panel);
    lv_obj_set_size(kb, 480, 290);
    lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_keyboard_set_textarea(kb, ta);
    lv_obj_add_event_cb(kb, on_kb, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(kb, on_kb, LV_EVENT_CANCEL, NULL);
}

// ---------- lista ----------

static void on_ap(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    strlcpy(s_chosen, s_aps[i].ssid, sizeof(s_chosen));
    if (!s_aps[i].secure) {
        net_connect_new(s_chosen, "");
        close_panel();
    } else {
        build_password_view();
    }
}

static void on_poll(lv_timer_t *t)
{
    int n = net_scan_results(s_aps, MAX_APS);
    if (n < 0 || !s_list) return;  // ainda procurando
    lv_timer_delete(s_poll);
    s_poll = NULL;
    lv_obj_clean(s_list);
    if (n == 0) {
        lv_label_set_text(s_status, "Nenhuma rede encontrada.");
        return;
    }
    lv_label_set_text(s_status, "Toque na sua rede:");
    for (int i = 0; i < n; i++) {
        char line[128];
        const char *bars = s_aps[i].rssi > -60 ? "forte" : s_aps[i].rssi > -75 ? "médio" : "fraco";
        snprintf(line, sizeof(line), "%.32s%s  (%.7s)", s_aps[i].ssid, s_aps[i].known ? " *" : "", bars);
        lv_obj_t *b = lv_list_add_button(s_list, s_aps[i].secure ? LV_SYMBOL_WIFI : LV_SYMBOL_WIFI " ", line);
        lv_obj_set_style_text_font(b, &font_inter_20, 0);
        lv_obj_set_style_bg_color(b, lv_color_black(), 0);
        lv_obj_set_style_text_color(b, lv_color_hex(0xF3EEE6), 0);
        lv_obj_set_style_min_height(b, 56, 0);  // alvo de toque confortável
        lv_obj_add_event_cb(b, on_ap, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }
}

static void on_refresh(lv_event_t *e) { build_list_view(); }
static void on_back(lv_event_t *e) { close_panel(); }

static void on_portal_back(lv_event_t *e)
{
    (void)e;
    portal_stop();
    build_list_view();
}

static void on_portal_open(lv_event_t *e)
{
    (void)e;
    if (s_poll) lv_timer_delete(s_poll);
    s_poll = NULL;
    lv_obj_clean(s_panel);
    s_list = s_status = NULL;

    bool ok = portal_start(true);

    lv_obj_t *t = text(s_panel, "Configurar pelo celular", lv_color_hex(0xF3EEE6));
    lv_obj_set_style_text_font(t, &font_inter_24, 0);
    lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 28);

    char msg[220];
    char sta_ip[16] = "";
    net_ip(sta_ip, sizeof(sta_ip));
    if (ok) {
        snprintf(msg, sizeof(msg),
                 "1. Conecte o celular na rede:\nSegundaMente-Placa\n\n"
                 "2. Abra no navegador:\nhttp://192.168.4.1%s%s",
                 sta_ip[0] ? "\n\nou na mesma rede:\nhttp://" : "",
                 sta_ip[0] ? sta_ip : "");
    } else {
        snprintf(msg, sizeof(msg), "Não foi possível abrir o portal agora.");
    }
    lv_obj_t *info = text(s_panel, msg, lv_color_hex(0xAAA6A0));
    lv_obj_set_width(info, 420);
    lv_label_set_long_mode(info, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(info, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(info, LV_ALIGN_CENTER, 0, -12);

    lv_obj_t *b = button(s_panel, LV_SYMBOL_LEFT " Voltar", on_portal_back, lv_color_hex(0xE99A3D));
    lv_obj_align(b, LV_ALIGN_BOTTOM_MID, 0, -24);
}

static void build_list_view(void)
{
    lv_obj_clean(s_panel);
    if (s_poll) lv_timer_delete(s_poll);

    lv_obj_t *t = text(s_panel, "Redes Wi-Fi", lv_color_hex(0xF3EEE6));
    lv_obj_set_style_text_font(t, &font_inter_24, 0);
    lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 20);
    s_status = text(s_panel, "Procurando redes...", lv_color_hex(0xAAA6A0));
    lv_obj_align(s_status, LV_ALIGN_TOP_MID, 0, 56);

    s_list = lv_list_create(s_panel);
    lv_obj_set_size(s_list, 440, 290);
    lv_obj_align(s_list, LV_ALIGN_TOP_MID, 0, 88);
    lv_obj_set_style_bg_color(s_list, lv_color_black(), 0);
    lv_obj_set_style_border_color(s_list, lv_color_hex(0x33312E), 0);

    lv_obj_t *row = lv_obj_create(s_panel);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, 444, 60);
    lv_obj_align(row, LV_ALIGN_BOTTOM_MID, 0, -14);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *b1 = button(row, LV_SYMBOL_REFRESH " Buscar", on_refresh, lv_color_hex(0xE99A3D));
    lv_obj_set_size(b1, 134, 54);
    lv_obj_t *b2 = button(row, "Celular", on_portal_open, lv_color_hex(0xF3EEE6));
    lv_obj_set_size(b2, 146, 54);
    lv_obj_t *b3 = button(row, LV_SYMBOL_LEFT " Voltar", on_back, lv_color_hex(0xAAA6A0));
    lv_obj_set_size(b3, 134, 54);

    net_scan();
    s_poll = lv_timer_create(on_poll, 300, NULL);
}

void wifi_ui_open(void)
{
    if (s_panel) return;
    s_panel = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_panel);
    lv_obj_set_size(s_panel, 480, 480);
    lv_obj_set_style_bg_color(s_panel, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_panel, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_panel, LV_OBJ_FLAG_CLICKABLE);  // não deixa o toque passar para a tela de baixo
    build_list_view();
}

bool wifi_ui_is_open(void)
{
    return s_panel != NULL;
}
