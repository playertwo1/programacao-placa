// Host unit tests for firmware/main/wifi_ui.c:
// verifies Salva badge (no " *" suffix), direct auto-connect on known networks,
// password visibility toggle + Conectar + Voltar buttons, connecting Cancelar +
// countdown/progress + timeout, failed known-network Esquecer rede / Nova senha,
// and 480x480 layout with >= 44px tap targets.
#define _POSIX_C_SOURCE 200809L

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- Lightweight LVGL 9 mock for wifi_ui.c ----

#define LV_SYMBOL_WIFI      "\xef\x87\xab"
#define LV_SYMBOL_WARNING   "\xef\x81\xb1"
#define LV_SYMBOL_REFRESH   "\xef\x80\xa1"
#define LV_SYMBOL_LEFT      "\xef\x81\x93"
#define LV_SYMBOL_EYE_OPEN  "\xef\x81\xae"
#define LV_SYMBOL_EYE_CLOSE "\xef\x81\xb0"

#define LV_OPA_COVER 255
#define LV_PART_MAIN 0
#define LV_PART_INDICATOR 1
#define LV_ANIM_OFF 0
#define LV_DIR_VER 2
#define LV_STATE_FOCUSED 1
#define LV_OBJ_FLAG_CLICKABLE (1U << 0)
#define LV_OBJ_FLAG_SCROLLABLE (1U << 1)
#define LV_OBJ_FLAG_HIDDEN (1U << 2)
#define LV_LABEL_LONG_MODE_DOTS 1
#define LV_LABEL_LONG_MODE_WRAP 2
#define LV_TEXT_ALIGN_CENTER 1
#define LV_ALIGN_TOP_MID 1
#define LV_ALIGN_BOTTOM_MID 2

typedef enum {
    LV_EVENT_CLICKED = 1,
    LV_EVENT_READY = 2,
    LV_EVENT_CANCEL = 3,
    LV_EVENT_DELETE = 4,
} lv_event_code_t;

typedef struct lv_obj_t lv_obj_t;
typedef struct lv_indev_t lv_indev_t;
typedef struct lv_font_t { int size; } lv_font_t;
#define LV_FONT_DECLARE(font_name) extern const lv_font_t font_name
typedef int32_t lv_coord_t;
typedef uint32_t lv_color_t;
typedef uint8_t lv_align_t;
typedef struct lv_event_t {
    lv_obj_t *target;
    lv_event_code_t code;
    void *user_data;
} lv_event_t;
typedef void (*lv_event_cb_t)(lv_event_t *e);
typedef struct lv_timer_t lv_timer_t;
typedef void (*lv_timer_cb_t)(lv_timer_t *t);

typedef enum {
    OBJ_GENERIC = 0,
    OBJ_PANEL,
    OBJ_LABEL,
    OBJ_BUTTON,
    OBJ_LIST,
    OBJ_LIST_BTN,
    OBJ_TEXTAREA,
    OBJ_KEYBOARD,
    OBJ_BAR,
    OBJ_QRCODE,
} mock_obj_kind_t;

typedef struct {
    lv_event_cb_t cb;
    lv_event_code_t filter;
    void *user_data;
} mock_cb_t;

struct lv_obj_t {
    mock_obj_kind_t kind;
    lv_obj_t *parent;
    lv_obj_t *children[32];
    int child_count;
    int x, y, w, h, min_h;
    uint32_t flags;
    uint32_t text_color;
    char text[160];
    bool password_mode;
    int bar_min, bar_max, bar_val;
    lv_obj_t *kb_ta;
    mock_cb_t cbs[6];
    int cb_count;
};

struct lv_timer_t {
    lv_timer_cb_t cb;
    uint32_t period;
    bool active;
};

static lv_obj_t g_root = {.kind = OBJ_GENERIC, .w = 480, .h = 480};
static lv_timer_t g_timers[8];
static uint32_t g_tick_ms = 1000;

static lv_obj_t *mock_new(lv_obj_t *parent, mock_obj_kind_t kind)
{
    lv_obj_t *o = calloc(1, sizeof(*o));
    assert(o != NULL);
    o->kind = kind;
    o->parent = parent;
    if (parent) {
        assert(parent->child_count < 32);
        parent->children[parent->child_count++] = o;
    }
    return o;
}

static void mock_emit(lv_obj_t *obj, lv_event_code_t code)
{
    mock_cb_t cbs[6];
    int n = obj->cb_count;
    memcpy(cbs, obj->cbs, (size_t)n * sizeof(mock_cb_t));
    for (int i = 0; i < n; i++) {
        if (cbs[i].filter == code && cbs[i].cb) {
            lv_event_t ev = {.target = obj, .code = code, .user_data = cbs[i].user_data};
            cbs[i].cb(&ev);
        }
    }
}

static void mock_free_subtree(lv_obj_t *obj)
{
    for (int i = 0; i < obj->child_count; i++) {
        mock_free_subtree(obj->children[i]);
    }
    obj->child_count = 0;
    mock_emit(obj, LV_EVENT_DELETE);
    free(obj);
}

static lv_obj_t *lv_layer_top(void) { return &g_root; }
static void *lv_malloc(size_t sz) { return malloc(sz); }
static void lv_free(void *p) { free(p); }
static lv_color_t lv_color_hex(uint32_t c) { return c; }
static lv_color_t lv_color_black(void) { return 0; }
static uint32_t lv_tick_get(void) { return g_tick_ms; }
static uint32_t lv_tick_elaps(uint32_t prev) { return g_tick_ms - prev; }

static lv_obj_t *lv_obj_create(lv_obj_t *p) { return mock_new(p, OBJ_GENERIC); }
static void lv_obj_remove_style_all(lv_obj_t *o) { (void)o; }
static void lv_obj_clean(lv_obj_t *o)
{
    for (int i = 0; i < o->child_count; i++) mock_free_subtree(o->children[i]);
    o->child_count = 0;
}
static void lv_obj_delete(lv_obj_t *o)
{
    if (!o) return;
    if (o->parent) {
        lv_obj_t *p = o->parent;
        for (int i = 0; i < p->child_count; i++) {
            if (p->children[i] == o) {
                memmove(&p->children[i], &p->children[i + 1],
                        (size_t)(p->child_count - i - 1) * sizeof(lv_obj_t *));
                p->child_count--;
                break;
            }
        }
    }
    mock_free_subtree(o);
}
static void lv_obj_move_foreground(lv_obj_t *o) { (void)o; }
static void lv_obj_add_flag(lv_obj_t *o, uint32_t f) { o->flags |= f; }
static void lv_obj_remove_flag(lv_obj_t *o, uint32_t f) { o->flags &= ~f; }
static void lv_obj_add_state(lv_obj_t *o, uint32_t s) { (void)o; (void)s; }
static void lv_obj_set_pos(lv_obj_t *o, int x, int y) { o->x = x; o->y = y; }
static void lv_obj_set_size(lv_obj_t *o, int w, int h) { o->w = w; o->h = h; }
static void lv_obj_set_width(lv_obj_t *o, int w) { o->w = w; }
static void lv_obj_align(lv_obj_t *o, lv_align_t a, int x, int y)
{
    if (a == LV_ALIGN_BOTTOM_MID) {
        o->x = (480 - o->w) / 2 + x;
        o->y = 480 - o->h + y;
    } else {
        o->x = (480 - o->w) / 2 + x;
        o->y = y;
    }
}
static void lv_obj_center(lv_obj_t *o) { (void)o; }
static void lv_obj_set_scroll_dir(lv_obj_t *o, int d) { (void)o; (void)d; }
static void lv_obj_set_flex_grow(lv_obj_t *o, uint8_t g) { (void)o; (void)g; }
static void lv_obj_set_style_text_font(lv_obj_t *o, const lv_font_t *f, int p) { (void)o; (void)f; (void)p; }
static void lv_obj_set_style_text_color(lv_obj_t *o, lv_color_t c, int p) { (void)p; o->text_color = c; }
static void lv_obj_set_style_text_align(lv_obj_t *o, int a, int p) { (void)o; (void)a; (void)p; }
static void lv_obj_set_style_bg_color(lv_obj_t *o, lv_color_t c, int p) { (void)o; (void)c; (void)p; }
static void lv_obj_set_style_bg_opa(lv_obj_t *o, int opa, int p) { (void)o; (void)opa; (void)p; }
static void lv_obj_set_style_border_width(lv_obj_t *o, int w, int p) { (void)o; (void)w; (void)p; }
static void lv_obj_set_style_border_color(lv_obj_t *o, lv_color_t c, int p) { (void)o; (void)c; (void)p; }
static void lv_obj_set_style_border_opa(lv_obj_t *o, int opa, int p) { (void)o; (void)opa; (void)p; }
static void lv_obj_set_style_radius(lv_obj_t *o, int r, int p) { (void)o; (void)r; (void)p; }
static void lv_obj_set_style_pad_hor(lv_obj_t *o, int v, int p) { (void)o; (void)v; (void)p; }
static void lv_obj_set_style_pad_ver(lv_obj_t *o, int v, int p) { (void)o; (void)v; (void)p; }
static void lv_obj_set_style_min_height(lv_obj_t *o, int h, int p) { (void)p; o->min_h = h; if (o->h < h) o->h = h; }

static lv_obj_t *lv_obj_get_child(lv_obj_t *o, int idx)
{
    if (!o || o->child_count == 0) return NULL;
    if (idx < 0) idx = o->child_count + idx;
    if (idx < 0 || idx >= o->child_count) return NULL;
    return o->children[idx];
}

static void lv_obj_add_event_cb(lv_obj_t *o, lv_event_cb_t cb, lv_event_code_t filter, void *ud)
{
    assert(o->cb_count < 6);
    o->cbs[o->cb_count++] = (mock_cb_t){.cb = cb, .filter = filter, .user_data = ud};
}
static lv_event_code_t lv_event_get_code(lv_event_t *e) { return e->code; }
static void *lv_event_get_user_data(lv_event_t *e) { return e->user_data; }

static void lv_label_set_text(lv_obj_t *o, const char *txt) { snprintf(o->text, sizeof(o->text), "%s", txt ? txt : ""); }
static const char *lv_label_get_text(lv_obj_t *o) { return o->text; }
static void lv_label_set_long_mode(lv_obj_t *o, int m) { (void)o; (void)m; }

static lv_obj_t *lv_list_create(lv_obj_t *p) { return mock_new(p, OBJ_LIST); }
static lv_obj_t *lv_list_add_button(lv_obj_t *list, const char *icon, const char *txt)
{
    (void)icon;
    lv_obj_t *b = mock_new(list, OBJ_LIST_BTN);
    b->w = list->w > 0 ? list->w : 432;
    lv_label_set_text(b, txt);
    return b;
}

static lv_obj_t *lv_textarea_create(lv_obj_t *p) { return mock_new(p, OBJ_TEXTAREA); }
static void lv_textarea_set_one_line(lv_obj_t *ta, bool en) { (void)ta; (void)en; }
static void lv_textarea_set_password_mode(lv_obj_t *ta, bool en) { ta->password_mode = en; }
static void lv_textarea_set_max_length(lv_obj_t *ta, uint32_t m) { (void)ta; (void)m; }
static const char *lv_textarea_get_text(lv_obj_t *ta) { return ta->text; }

static lv_obj_t *lv_keyboard_create(lv_obj_t *p) { return mock_new(p, OBJ_KEYBOARD); }
static void lv_keyboard_set_textarea(lv_obj_t *kb, lv_obj_t *ta) { kb->kb_ta = ta; }

static lv_obj_t *lv_bar_create(lv_obj_t *p) { return mock_new(p, OBJ_BAR); }
static void lv_bar_set_range(lv_obj_t *b, int min, int max) { b->bar_min = min; b->bar_max = max; }
static void lv_bar_set_value(lv_obj_t *b, int v, int anim) { (void)anim; b->bar_val = v; }

static lv_obj_t *lv_qrcode_create(lv_obj_t *p) { return mock_new(p, OBJ_QRCODE); }
static void lv_qrcode_set_size(lv_obj_t *q, int s) { (void)q; (void)s; }
static void lv_qrcode_set_dark_color(lv_obj_t *q, lv_color_t c) { (void)q; (void)c; }
static void lv_qrcode_set_light_color(lv_obj_t *q, lv_color_t c) { (void)q; (void)c; }
static void lv_qrcode_update(lv_obj_t *q, const void *d, size_t n) { (void)q; (void)d; (void)n; }

static lv_timer_t *lv_timer_create(lv_timer_cb_t cb, uint32_t period, void *ud)
{
    (void)ud;
    for (int i = 0; i < 8; i++) {
        if (!g_timers[i].active) {
            g_timers[i] = (lv_timer_t){.cb = cb, .period = period, .active = true};
            return &g_timers[i];
        }
    }
    assert(false && "out of mock timers");
    return NULL;
}
static void lv_timer_delete(lv_timer_t *t) { if (t) t->active = false; }

// Prevent real stubs/lvgl.h from redefining our mock types
#define LVGL_MOCK_ACTIVE 1
#define lvgl_h_included 1

// Fonts
const lv_font_t font_inter_20 = {20};
const lv_font_t font_inter_24 = {24};
const lv_font_t font_inter_36 = {36};
const lv_font_t font_inter_80 = {80};

// ui_common.h tokens & helpers
#define COL_BG      0x000000
#define COL_SURFACE 0x24232A
#define COL_IVORY   0xF6EADB
#define COL_MUTED   0xAAA6A0
#define COL_DIVIDER 0x302638
#define COL_AMBER   0xFFC45C
#define COL_RED     0xFA494F

lv_obj_t *ui_label(lv_obj_t *pai, const lv_font_t *fonte, uint32_t cor, const char *texto)
{
    (void)fonte;
    lv_obj_t *l = mock_new(pai, OBJ_LABEL);
    l->text_color = cor;
    lv_label_set_text(l, texto);
    return l;
}
lv_obj_t *ui_panel_fullscreen(lv_obj_t *pai)
{
    lv_obj_t *p = mock_new(pai, OBJ_PANEL);
    p->w = 480;
    p->h = 480;
    return p;
}
void ui_divider(lv_obj_t *pai, int x, int y, int largura) { (void)pai; (void)x; (void)y; (void)largura; }
lv_obj_t *ui_button(lv_obj_t *pai, int largura, int altura, int raio,
                    uint32_t fundo, uint32_t borda, int espessura,
                    const lv_font_t *fonte, uint32_t cor, const char *texto,
                    lv_event_cb_t evento, void *dados)
{
    (void)raio; (void)fundo; (void)borda; (void)espessura;
    lv_obj_t *b = mock_new(pai, OBJ_BUTTON);
    b->w = largura;
    b->h = altura;
    if (evento) lv_obj_add_event_cb(b, evento, LV_EVENT_CLICKED, dados);
    ui_label(b, fonte, cor, texto);
    return b;
}
lv_obj_t *ui_header(lv_obj_t *pai, const char *titulo, const char *subtitulo,
                    uint32_t cor_subtitulo, bool com_voltar)
{
    (void)titulo; (void)com_voltar;
    return ui_label(pai, &font_inter_20, cor_subtitulo, subtitulo);
}

// Nav & portal & net spies
#include "nav.h"
#include "portal.h"
void nav_push_back(nav_back_fn fn) { (void)fn; }
void nav_pop_back(nav_back_fn fn) { (void)fn; }
bool nav_in_detail(void) { return true; }
bool nav_gesture_consumed(void) { return false; }

bool portal_start(bool s) { (void)s; return false; }
void portal_stop(void) {}
bool portal_active(void) { return false; }
const char *portal_ap_pass(void) { return "12345678"; }
const char *portal_code(void) { return "000000"; }

#include "sdkconfig.h"
#include "esp_wifi.h"
#include "net.h"

esp_err_t esp_wifi_sta_get_ap_info(wifi_ap_record_t *ap) { (void)ap; return ESP_FAIL; }

static net_ap_t g_aps[4];
static int g_ap_count = 0;
static net_new_state_t g_net_state = NET_NEW_NONE;
static int g_connect_known_calls = 0;
static char g_last_known_ssid[33];
static int g_connect_new_calls = 0;
static char g_last_new_ssid[33];
static char g_last_new_pass[65];
static int g_forget_calls = 0;
static char g_last_forget_ssid[33];
static int g_cancel_calls = 0;

bool net_connected(void) { return false; }
void net_ip(char *b, size_t l) { test_strlcpy(b, "192.168.1.42", l); }
void net_ssid(char *b, size_t l) { test_strlcpy(b, "", l); }
void net_scan(void) {}
int net_scan_results(net_ap_t *out, int max)
{
    int n = g_ap_count < max ? g_ap_count : max;
    memcpy(out, g_aps, (size_t)n * sizeof(net_ap_t));
    return n;
}
void net_connect_new(const char *ssid, const char *pass)
{
    g_connect_new_calls++;
    test_strlcpy(g_last_new_ssid, ssid, sizeof(g_last_new_ssid));
    test_strlcpy(g_last_new_pass, pass, sizeof(g_last_new_pass));
    g_net_state = NET_NEW_TRYING;
}
bool net_connect_known(const char *ssid)
{
    g_connect_known_calls++;
    test_strlcpy(g_last_known_ssid, ssid, sizeof(g_last_known_ssid));
    for (int i = 0; i < g_ap_count; i++) {
        if (strcmp(g_aps[i].ssid, ssid) == 0 && g_aps[i].known) {
            g_net_state = NET_NEW_TRYING;
            return true;
        }
    }
    return false;
}
bool net_forget_known(const char *ssid)
{
    g_forget_calls++;
    test_strlcpy(g_last_forget_ssid, ssid, sizeof(g_last_forget_ssid));
    for (int i = 0; i < g_ap_count; i++) {
        if (strcmp(g_aps[i].ssid, ssid) == 0) g_aps[i].known = false;
    }
    return true;
}
void net_connect_cancel(void)
{
    g_cancel_calls++;
    g_net_state = NET_NEW_NONE;
}
net_new_state_t net_new_state(void) { return g_net_state; }

// Neutralize headers already provided above when including wifi_ui.c
#define UI_COMMON_H
#define FONTS_H
#define NAV_H
#define PORTAL_H

// Include wifi_ui.c directly after guarding headers via local wrappers?
// Since wifi_ui.c uses #pragma once headers, we compile with -Iwifi_ui_mock_inc or define
// minimal stub headers. Even simpler: include wifi_ui.c with -include or a tiny wrapper.
// Wait: ui_common.h, fonts.h, lvgl.h, nav.h, portal.h are included by wifi_ui.c.
// Let's check: if we put the mock in this file and include wifi_ui.c ONLY if those headers
// aren't conflicting — actually ui_common.h, fonts.h, nav.h, portal.h all use #pragma once
// and only declare functions that match our signatures above! The ONLY header that would
// conflict is lvgl.h (because stubs/lvgl.h defines lv_obj_t, lv_color_t, etc.).
// So we pass -DTEST_WIFI_UI_LVGL_MOCK to suppress stubs/lvgl.h when compiling test_wifi_ui.c!

#include "../main/wifi_ui.c"

// ---- Helpers to inspect mock widget tree ----

static lv_obj_t *find_button_by_text(lv_obj_t *root, const char *needle)
{
    if (!root) return NULL;
    if (root->kind == OBJ_BUTTON && root->child_count > 0 &&
        strstr(root->children[0]->text, needle) != NULL) {
        return root;
    }
    for (int i = 0; i < root->child_count; i++) {
        lv_obj_t *f = find_button_by_text(root->children[i], needle);
        if (f) return f;
    }
    return NULL;
}

static bool has_label_text(lv_obj_t *root, const char *exact)
{
    if (!root) return false;
    if (root->kind == OBJ_LABEL && strcmp(root->text, exact) == 0) return true;
    for (int i = 0; i < root->child_count; i++) {
        if (has_label_text(root->children[i], exact)) return true;
    }
    return false;
}

static void assert_layout_and_targets(lv_obj_t *panel)
{
    for (int i = 0; i < panel->child_count; i++) {
        lv_obj_t *c = panel->children[i];
        if (c->kind == OBJ_BUTTON || c->kind == OBJ_TEXTAREA) {
            assert(c->h >= 44);
            assert(c->x >= 0 && c->y >= 0);
            assert(c->x + c->w <= 480);
            assert(c->y + c->h <= 480);
        }
        if (c->kind == OBJ_LIST) {
            for (int j = 0; j < c->child_count; j++) {
                lv_obj_t *row = c->children[j];
                if (row->kind == OBJ_LIST_BTN) assert(row->h >= 44);
            }
        }
    }
}

int main(void)
{
    memset(g_aps, 0, sizeof(g_aps));
    test_strlcpy(g_aps[0].ssid, "CasaWiFi", sizeof(g_aps[0].ssid));
    g_aps[0].rssi = -50; g_aps[0].secure = true; g_aps[0].known = true;
    test_strlcpy(g_aps[1].ssid, "Vizinho5G", sizeof(g_aps[1].ssid));
    g_aps[1].rssi = -68; g_aps[1].secure = true; g_aps[1].known = false;
    g_ap_count = 2;

    wifi_ui_open();
    assert(s_panel != NULL && s_view == VIEW_HOME);

    // Open scan list
    lv_obj_t *scan_btn = find_button_by_text(s_panel, "Buscar redes");
    assert(scan_btn != NULL);
    mock_emit(scan_btn, LV_EVENT_CLICKED);
    assert(s_view == VIEW_LIST);
    assert(populate_list() == true);
    assert_layout_and_targets(s_panel);

    // 1. Known network shows "Salva" badge and does NOT contain " *" suffix.
    assert(s_list != NULL && s_list->child_count == 2);
    lv_obj_t *row_known = s_list->children[0];
    lv_obj_t *row_unknown = s_list->children[1];
    assert(strstr(row_known->text, " *") == NULL);
    assert(has_label_text(row_known, "Salva") == true);
    assert(has_label_text(row_unknown, "Salva") == false);

    // 2. Tapping known network connects directly without opening build_password_view.
    mock_emit(row_known, LV_EVENT_CLICKED);
    assert(s_view == VIEW_CONNECTING);
    assert(g_connect_known_calls == 1);
    assert(strcmp(g_last_known_ssid, "CasaWiFi") == 0);
    assert(s_conn_bar != NULL && s_conn_cancel_btn != NULL);
    assert(strstr(s_conn_msg->text, "(20s)") != NULL);
    assert_layout_and_targets(s_panel);

    // 3. Progress bar & countdown advance, and Cancelar returns cleanly to scan list.
    g_tick_ms += 5000;
    on_connect_poll(s_poll);
    assert(s_conn_bar->bar_val == 25);
    assert(strstr(s_conn_msg->text, "(15s)") != NULL);

    mock_emit(s_conn_cancel_btn, LV_EVENT_CLICKED);
    assert(g_cancel_calls == 1);
    assert(s_view == VIEW_LIST);
    assert(s_poll == NULL);

    // 4. Failed known-network attempt offers "Nova senha" and "Esquecer rede".
    row_known = s_list->children[0];
    mock_emit(row_known, LV_EVENT_CLICKED);
    assert(s_view == VIEW_CONNECTING);
    g_net_state = NET_NEW_FAILED;
    on_connect_poll(s_poll);
    assert_layout_and_targets(s_panel);
    lv_obj_t *nova_senha_btn = find_button_by_text(s_panel, "Nova senha");
    lv_obj_t *esquecer_btn = find_button_by_text(s_panel, "Esquecer rede");
    assert(nova_senha_btn != NULL && esquecer_btn != NULL);

    // Tapping "Nova senha" opens password view with eye toggle, Conectar, Voltar.
    mock_emit(nova_senha_btn, LV_EVENT_CLICKED);
    assert(s_view == VIEW_PASS);
    assert(s_pass_ta != NULL && s_pass_ta->password_mode == true);
    assert_layout_and_targets(s_panel);

    lv_obj_t *eye_btn = find_button_by_text(s_panel, LV_SYMBOL_EYE_OPEN);
    lv_obj_t *voltar_btn = find_button_by_text(s_panel, "Voltar");
    lv_obj_t *conectar_btn = find_button_by_text(s_panel, "Conectar");
    assert(eye_btn != NULL && voltar_btn != NULL && conectar_btn != NULL);

    // Toggle password visibility on and off
    mock_emit(eye_btn, LV_EVENT_CLICKED);
    assert(s_pass_ta->password_mode == false);
    assert(strcmp(s_pass_eye_lbl->text, LV_SYMBOL_EYE_CLOSE) == 0);
    mock_emit(eye_btn, LV_EVENT_CLICKED);
    assert(s_pass_ta->password_mode == true);
    assert(strcmp(s_pass_eye_lbl->text, LV_SYMBOL_EYE_OPEN) == 0);

    // Short password rejected by Conectar button
    test_strlcpy(s_pass_ta->text, "1234", sizeof(s_pass_ta->text));
    mock_emit(conectar_btn, LV_EVENT_CLICKED);
    assert(s_view == VIEW_PASS);
    assert(s_pass_hint->text_color == COL_RED);

    // Valid password submitted by Conectar button
    test_strlcpy(s_pass_ta->text, "NovaSenha123", sizeof(s_pass_ta->text));
    mock_emit(conectar_btn, LV_EVENT_CLICKED);
    assert(s_view == VIEW_CONNECTING);
    assert(g_connect_new_calls == 1);
    assert(strcmp(g_last_new_ssid, "CasaWiFi") == 0);
    assert(strcmp(g_last_new_pass, "NovaSenha123") == 0);

    // Timeout while trying cancels and shows failed view, then Esquecer rede forgets SSID.
    g_tick_ms += CONNECT_TIMEOUT_MS;
    on_connect_poll(s_poll);
    assert(g_cancel_calls == 2);
    esquecer_btn = find_button_by_text(s_panel, "Esquecer rede");
    assert(esquecer_btn != NULL);
    mock_emit(esquecer_btn, LV_EVENT_CLICKED);
    assert(g_forget_calls == 1);
    assert(strcmp(g_last_forget_ssid, "CasaWiFi") == 0);
    assert(s_view == VIEW_LIST);
    // After forgetting, CasaWiFi no longer has the Salva badge!
    assert(has_label_text(s_list->children[0], "Salva") == false);

    // Tapping an unknown protected network opens password view, and Voltar returns to list.
    mock_emit(s_list->children[1], LV_EVENT_CLICKED);
    assert(s_view == VIEW_PASS);
    voltar_btn = find_button_by_text(s_panel, "Voltar");
    assert(voltar_btn != NULL);
    mock_emit(voltar_btn, LV_EVENT_CLICKED);
    assert(s_view == VIEW_LIST);

    wifi_ui_close();
    assert(!wifi_ui_is_open());

    printf("test_wifi_ui: ALL PASSED\n");
    return 0;
}
