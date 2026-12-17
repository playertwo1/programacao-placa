// Tela de Wi-Fi (D18, v2 c05/c06): rede atual, busca de redes, senha no teclado da tela e
// portal "Configurar pelo celular" com QR da rede WPA2 da placa, senha e código na tela.
// Roda dentro da tarefa do LVGL (eventos e timers), então não precisa travar o display.
// Voltar é o gesto da navegação (nav_push_back): das subtelas volta para a tela inicial do
// Wi-Fi e, dela, fecha o painel.
#include "ui_common.h"
#include "wifi_ui.h"
#include <stdio.h>
#include <string.h>
#include "esp_wifi.h"
#include "fonts.h"
#include "lvgl.h"
#include "nav.h"
#include "net.h"
#include "portal.h"

#define MAX_APS 20
#define PORTAL_SSID "Programacao-Placa"
#define CONNECT_TIMEOUT_MS 20000

typedef enum { VIEW_HOME, VIEW_LIST, VIEW_PASS, VIEW_CONNECTING, VIEW_PORTAL } view_t;

static lv_obj_t *s_panel, *s_list, *s_status;
static lv_obj_t *s_home_ssid, *s_home_status;
static lv_obj_t *s_pass_hint, *s_pass_ta, *s_pass_eye_lbl;
static lv_obj_t *s_conn_msg, *s_conn_bar, *s_conn_cancel_btn;
static lv_timer_t *s_poll;
static char s_chosen[33];
static bool s_chosen_secure;
static bool s_chosen_known;
static bool s_pass_visible;
static uint32_t s_conn_start_ms;
static view_t s_view = VIEW_HOME;

static void build_home_view(void);
static void build_list_view(bool rescan);
static void build_password_view(void);
static void build_connecting_view(void);
static void on_portal_open(lv_event_t *e);
static void nav_voltar(void);

static void stop_poll(void)
{
    if (s_poll) lv_timer_delete(s_poll);
    s_poll = NULL;
}

static void clear_view_refs(void)
{
    s_list = NULL;
    s_status = NULL;
    s_home_ssid = NULL;
    s_home_status = NULL;
    s_pass_hint = NULL;
    s_pass_ta = NULL;
    s_pass_eye_lbl = NULL;
    s_conn_msg = NULL;
    s_conn_bar = NULL;
    s_conn_cancel_btn = NULL;
}

static void set_label_if_changed(lv_obj_t *lbl, const char *text)
{
    if (!lbl || !text) return;
    if (strcmp(lv_label_get_text(lbl), text) != 0) lv_label_set_text(lbl, text);
}

void wifi_ui_close(void)
{
    nav_pop_back(nav_voltar);
    if (s_view == VIEW_CONNECTING && net_new_state() == NET_NEW_TRYING) net_connect_cancel();
    if (portal_active()) portal_stop();
    stop_poll();
    clear_view_refs();
    if (s_panel) lv_obj_delete(s_panel);
    s_panel = NULL;
    s_view = VIEW_HOME;
}

// Cabeçalho comum: botão voltar, título 36 px, resumo 20 px e divisor em y=114.
static void cabecalho(const char *titulo, const char *resumo)
{
    s_status = ui_header(s_panel, titulo, resumo, COL_MUTED, nav_in_detail());
}

static void linha_info(int y, const char *titulo, const char *texto,
                       lv_obj_t **out_titulo, lv_obj_t **out_texto)
{
    lv_obj_t *a = ui_label(s_panel, &font_inter_24, COL_IVORY, titulo);
    lv_obj_set_width(a, 432);
    lv_label_set_long_mode(a, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_pos(a, 24, y);
    lv_obj_t *b = ui_label(s_panel, &font_inter_20, COL_MUTED, texto);
    lv_obj_set_width(b, 432);
    lv_label_set_long_mode(b, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_pos(b, 24, y + 30);
    ui_divider(s_panel, 24, y + 70, 432);
    if (out_titulo) *out_titulo = a;
    if (out_texto) *out_texto = b;
}

// Gesto de voltar: subtelas voltam à tela inicial; a inicial fecha o painel.
static void nav_voltar(void)
{
    if (!s_panel) return;
    if (s_view == VIEW_HOME) {
        wifi_ui_close();
        return;
    }
    if (s_view == VIEW_CONNECTING && net_new_state() == NET_NEW_TRYING) net_connect_cancel();
    if (portal_active()) portal_stop();
    nav_push_back(nav_voltar);
    build_home_view();
}

static void entrar_subtela(void)
{
    nav_pop_back(nav_voltar);
    nav_push_back(nav_voltar);
}

// ---------- conectando ----------

static void on_retry_connect(lv_event_t *e)
{
    (void)e;
    if (nav_gesture_consumed()) return;
    if (s_chosen_secure) {
        build_password_view();
    } else {
        net_connect_new(s_chosen, "");
        build_connecting_view();
    }
}

static void on_forget_network(lv_event_t *e)
{
    (void)e;
    if (nav_gesture_consumed()) return;
    net_forget_known(s_chosen);
    s_chosen_known = false;
    build_list_view(false);
}

static void on_connect_cancel(lv_event_t *e)
{
    (void)e;
    if (nav_gesture_consumed()) return;
    stop_poll();
    net_connect_cancel();
    build_list_view(false);
}

static void build_connect_failed_view(void)
{
    stop_poll();
    clear_view_refs();
    lv_obj_clean(s_panel);
    s_view = VIEW_CONNECTING;

    cabecalho("Wi-Fi", "Falha na conexão");

    lv_obj_t *ssid_lbl = ui_label(s_panel, &font_inter_24, COL_IVORY, s_chosen);
    lv_obj_set_width(ssid_lbl, 432);
    lv_label_set_long_mode(ssid_lbl, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_pos(ssid_lbl, 24, 156);

    lv_obj_t *ico = ui_label(s_panel, &font_inter_20, COL_RED, LV_SYMBOL_WARNING);
    lv_obj_set_pos(ico, 24, 198);

    const char *err_txt = s_chosen_known
                              ? "Não foi possível conectar com a senha salva."
                              : "Não foi possível conectar. Verifique a senha.";
    lv_obj_t *msg = ui_label(s_panel, &font_inter_20, COL_RED, err_txt);
    lv_obj_set_width(msg, 396);
    lv_label_set_long_mode(msg, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_pos(msg, 60, 198);

    if (s_chosen_known) {
        lv_obj_t *retry_btn = ui_button(s_panel, 208, 80, 14, COL_SURFACE, COL_DIVIDER, 1,
                                        &font_inter_20, COL_IVORY,
                                        s_chosen_secure ? "Nova senha" : "Tentar de novo",
                                        on_retry_connect, NULL);
        lv_obj_set_pos(retry_btn, 24, 292);
        lv_obj_t *forget_btn = ui_button(s_panel, 208, 80, 14, COL_SURFACE, COL_RED, 1,
                                         &font_inter_20, COL_RED, "Esquecer rede",
                                         on_forget_network, NULL);
        lv_obj_set_pos(forget_btn, 248, 292);
    } else {
        lv_obj_t *retry_btn = ui_button(s_panel, 432, 80, 14, COL_SURFACE, COL_DIVIDER, 1,
                                        &font_inter_24, COL_IVORY,
                                        s_chosen_secure ? "Tentar senha" : "Tentar de novo",
                                        on_retry_connect, NULL);
        lv_obj_set_pos(retry_btn, 24, 292);
    }
    lv_obj_t *portal_btn = ui_button(s_panel, 432, 80, 14, COL_SURFACE, COL_DIVIDER, 1,
                                     &font_inter_24, COL_AMBER,
                                     "Configurar pelo celular", on_portal_open, NULL);
    lv_obj_set_pos(portal_btn, 24, 376);
}

static void on_connect_done(lv_timer_t *t)
{
    (void)t;
    stop_poll();
    if (!s_panel || s_view != VIEW_CONNECTING) return;
    build_home_view();
}

static void update_connect_progress(uint32_t elapsed_ms)
{
    if (elapsed_ms > CONNECT_TIMEOUT_MS) elapsed_ms = CONNECT_TIMEOUT_MS;
    int pct = (int)((elapsed_ms * 100U) / CONNECT_TIMEOUT_MS);
    if (s_conn_bar) lv_bar_set_value(s_conn_bar, pct, LV_ANIM_OFF);
    if (s_conn_msg) {
        int rem_s = (int)((CONNECT_TIMEOUT_MS - elapsed_ms + 999U) / 1000U);
        char msg[64];
        snprintf(msg, sizeof(msg), "%s (%ds)",
                 s_chosen_known ? "Conectando com senha salva..." : "Conectando...", rem_s);
        set_label_if_changed(s_conn_msg, msg);
    }
}

static void on_connect_poll(lv_timer_t *t)
{
    (void)t;
    if (!s_panel || s_view != VIEW_CONNECTING) {
        stop_poll();
        return;
    }
    net_new_state_t st = net_new_state();
    if (st == NET_NEW_TRYING) {
        uint32_t elapsed = lv_tick_elaps(s_conn_start_ms);
        if (elapsed >= CONNECT_TIMEOUT_MS) {
            net_connect_cancel();
            build_connect_failed_view();
            return;
        }
        update_connect_progress(elapsed);
        return;
    }

    stop_poll();
    if (st == NET_NEW_OK) {
        char ip[16] = "";
        net_ip(ip, sizeof(ip));
        set_label_if_changed(s_status, "Conectado");
        if (s_conn_bar) lv_bar_set_value(s_conn_bar, 100, LV_ANIM_OFF);
        if (s_conn_cancel_btn) lv_obj_add_flag(s_conn_cancel_btn, LV_OBJ_FLAG_HIDDEN);
        if (s_conn_msg) {
            char msg[64];
            if (ip[0]) snprintf(msg, sizeof(msg), "Conectado · %s", ip);
            else strlcpy(msg, "Conectado", sizeof(msg));
            lv_label_set_text(s_conn_msg, msg);
            lv_obj_set_style_text_color(s_conn_msg, lv_color_hex(COL_IVORY), 0);
        }
        s_poll = lv_timer_create(on_connect_done, 1500, NULL);
    } else if (st == NET_NEW_FAILED) {
        build_connect_failed_view();
    }
}

static void build_connecting_view(void)
{
    stop_poll();
    clear_view_refs();
    lv_obj_clean(s_panel);
    s_view = VIEW_CONNECTING;
    s_conn_start_ms = lv_tick_get();

    cabecalho("Wi-Fi", "Conectando...");

    lv_obj_t *ssid_lbl = ui_label(s_panel, &font_inter_24, COL_IVORY, s_chosen);
    lv_obj_set_width(ssid_lbl, 432);
    lv_label_set_long_mode(ssid_lbl, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_pos(ssid_lbl, 24, 140);

    s_conn_msg = ui_label(s_panel, &font_inter_20, COL_MUTED, "");
    lv_obj_set_width(s_conn_msg, 432);
    lv_label_set_long_mode(s_conn_msg, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_pos(s_conn_msg, 24, 180);

    s_conn_bar = lv_bar_create(s_panel);
    lv_obj_set_size(s_conn_bar, 432, 12);
    lv_obj_set_pos(s_conn_bar, 24, 244);
    lv_bar_set_range(s_conn_bar, 0, 100);
    lv_obj_set_style_radius(s_conn_bar, 6, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_conn_bar, lv_color_hex(COL_SURFACE), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_conn_bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(s_conn_bar, 6, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_conn_bar, lv_color_hex(COL_AMBER), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s_conn_bar, LV_OPA_COVER, LV_PART_INDICATOR);

    update_connect_progress(0);

    s_conn_cancel_btn = ui_button(s_panel, 432, 80, 14, COL_SURFACE, COL_DIVIDER, 1,
                                  &font_inter_24, COL_IVORY, "Cancelar",
                                  on_connect_cancel, NULL);
    lv_obj_set_pos(s_conn_cancel_btn, 24, 376);

    s_poll = lv_timer_create(on_connect_poll, 300, NULL);
}

// ---------- senha ----------

static void submit_password(void)
{
    if (!s_pass_ta) return;
    const char *pass = lv_textarea_get_text(s_pass_ta);
    size_t len = strlen(pass);
    if (len < 8 || len > 63) {
        if (s_pass_hint) {
            lv_label_set_text(s_pass_hint, "Senha deve ter 8 a 63 caracteres");
            lv_obj_set_style_text_color(s_pass_hint, lv_color_hex(COL_RED), 0);
        }
        return;
    }
    net_connect_new(s_chosen, pass);
    build_connecting_view();
}

static void on_pass_toggle(lv_event_t *e)
{
    (void)e;
    if (nav_gesture_consumed() || !s_pass_ta) return;
    s_pass_visible = !s_pass_visible;
    lv_textarea_set_password_mode(s_pass_ta, !s_pass_visible);
    if (s_pass_eye_lbl) {
        lv_label_set_text(s_pass_eye_lbl, s_pass_visible ? LV_SYMBOL_EYE_CLOSE : LV_SYMBOL_EYE_OPEN);
        lv_obj_set_style_text_color(s_pass_eye_lbl,
                                    lv_color_hex(s_pass_visible ? COL_AMBER : COL_IVORY), 0);
    }
}

static void on_pass_submit(lv_event_t *e)
{
    (void)e;
    if (nav_gesture_consumed()) return;
    submit_password();
}

static void on_pass_back(lv_event_t *e)
{
    (void)e;
    if (nav_gesture_consumed()) return;
    build_list_view(false);
}

static void on_kb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_READY) {
        submit_password();
    } else if (code == LV_EVENT_CANCEL) {
        build_list_view(false);
    }
}

static void build_password_view(void)
{
    stop_poll();
    clear_view_refs();
    lv_obj_clean(s_panel);
    s_view = VIEW_PASS;
    s_pass_visible = false;

    char title[64];
    snprintf(title, sizeof(title), "Senha de %.32s", s_chosen);
    lv_obj_t *t = ui_label(s_panel, &font_inter_24, COL_IVORY, title);
    lv_obj_set_width(t, 432);
    lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(t, 24, 12);

    s_pass_ta = lv_textarea_create(s_panel);
    lv_textarea_set_one_line(s_pass_ta, true);
    lv_textarea_set_password_mode(s_pass_ta, true);
    lv_textarea_set_max_length(s_pass_ta, 64);
    lv_obj_set_size(s_pass_ta, 368, 48);
    lv_obj_set_style_text_font(s_pass_ta, &font_inter_20, 0);
    lv_obj_set_pos(s_pass_ta, 24, 48);
    lv_obj_add_state(s_pass_ta, LV_STATE_FOCUSED);

    lv_obj_t *eye_btn = ui_button(s_panel, 56, 48, 12, COL_SURFACE, COL_DIVIDER, 1,
                                  &font_inter_20, COL_IVORY, LV_SYMBOL_EYE_OPEN,
                                  on_pass_toggle, NULL);
    lv_obj_set_pos(eye_btn, 400, 48);
    s_pass_eye_lbl = lv_obj_get_child(eye_btn, 0);

    s_pass_hint = ui_label(s_panel, &font_inter_20, COL_MUTED, "8 a 63 caracteres");
    lv_obj_set_width(s_pass_hint, 432);
    lv_obj_set_style_text_align(s_pass_hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(s_pass_hint, 24, 100);

    lv_obj_t *back_btn = ui_button(s_panel, 208, 48, 12, COL_SURFACE, COL_DIVIDER, 1,
                                   &font_inter_20, COL_IVORY, LV_SYMBOL_LEFT " Voltar",
                                   on_pass_back, NULL);
    lv_obj_set_pos(back_btn, 24, 128);

    lv_obj_t *conn_btn = ui_button(s_panel, 208, 48, 12, COL_SURFACE, COL_AMBER, 1,
                                   &font_inter_20, COL_AMBER, "Conectar",
                                   on_pass_submit, NULL);
    lv_obj_set_pos(conn_btn, 248, 128);

    lv_obj_t *kb = lv_keyboard_create(s_panel);
    lv_obj_set_size(kb, 480, 290);
    lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_keyboard_set_textarea(kb, s_pass_ta);
    lv_obj_add_event_cb(kb, on_kb, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(kb, on_kb, LV_EVENT_CANCEL, NULL);
}

// ---------- lista ----------

static void on_ap(lv_event_t *e)
{
    if (nav_gesture_consumed()) return;
    const net_ap_t *rede = lv_event_get_user_data(e);
    strlcpy(s_chosen, rede->ssid, sizeof(s_chosen));
    s_chosen_secure = rede->secure;
    s_chosen_known = rede->known;
    if (rede->known) {
        if (net_connect_known(s_chosen)) {
            build_connecting_view();
            return;
        }
        s_chosen_known = false;
    }
    if (!rede->secure) {
        net_connect_new(s_chosen, "");
        build_connecting_view();
    } else {
        build_password_view();
    }
}

static void liberar_rede(lv_event_t *e)
{
    lv_free(lv_event_get_user_data(e));
}

static bool populate_list(void)
{
    net_ap_t redes[MAX_APS];
    int n = net_scan_results(redes, MAX_APS);
    if (n < 0 || !s_list) return false;  // ainda procurando
    lv_obj_clean(s_list);
    if (n == 0) {
        if (s_status) lv_label_set_text(s_status, "Nenhuma rede encontrada");
        return true;
    }
    if (s_status) lv_label_set_text(s_status, "Toque na sua rede");
    for (int i = 0; i < n; i++) {
        char line[128];
        const char *bars = redes[i].rssi > -60 ? "forte" : redes[i].rssi > -75 ? "médio" : "fraco";
        snprintf(line, sizeof(line), "%.32s\n%s · %s",
                 redes[i].ssid, bars,
                 redes[i].secure ? "protegida" : "aberta");
        net_ap_t *rede = lv_malloc(sizeof(*rede));
        if (!rede) break;
        *rede = redes[i];
        lv_obj_t *b = lv_list_add_button(s_list, LV_SYMBOL_WIFI, line);
        lv_obj_set_style_text_font(b, &font_inter_20, 0);
        lv_obj_set_style_bg_color(b, lv_color_black(), 0);
        lv_obj_set_style_text_color(b, lv_color_hex(COL_IVORY), 0);
        lv_obj_set_style_min_height(b, 80, 0);  // alvo de toque confortável
        if (redes[i].known) {
            lv_obj_t *badge = ui_label(b, &font_inter_20, COL_AMBER, "Salva");
            lv_obj_set_flex_grow(badge, 0);
            lv_obj_set_style_bg_color(badge, lv_color_hex(COL_SURFACE), 0);
            lv_obj_set_style_bg_opa(badge, LV_OPA_COVER, 0);
            lv_obj_set_style_border_width(badge, 1, 0);
            lv_obj_set_style_border_color(badge, lv_color_hex(COL_AMBER), 0);
            lv_obj_set_style_border_opa(badge, LV_OPA_COVER, 0);
            lv_obj_set_style_radius(badge, 8, 0);
            lv_obj_set_style_pad_hor(badge, 10, 0);
            lv_obj_set_style_pad_ver(badge, 4, 0);
        }
        lv_obj_add_event_cb(b, on_ap, LV_EVENT_CLICKED, rede);
        lv_obj_add_event_cb(b, liberar_rede, LV_EVENT_DELETE, rede);
    }
    return true;
}

static void on_poll(lv_timer_t *t)
{
    (void)t;
    if (!s_panel || s_view != VIEW_LIST) {
        stop_poll();
        return;
    }
    if (populate_list()) stop_poll();
}

static void on_refresh(lv_event_t *e)
{
    (void)e;
    if (nav_gesture_consumed()) return;
    build_list_view(true);
}

static void build_list_view(bool rescan)
{
    stop_poll();
    clear_view_refs();
    lv_obj_clean(s_panel);
    s_view = VIEW_LIST;

    cabecalho("Redes Wi-Fi", "Procurando redes...");

    s_list = lv_list_create(s_panel);
    lv_obj_set_size(s_list, 432, 244);
    lv_obj_set_pos(s_list, 24, 122);
    lv_obj_set_scroll_dir(s_list, LV_DIR_VER);
    lv_obj_set_style_bg_color(s_list, lv_color_black(), 0);
    lv_obj_set_style_border_width(s_list, 0, 0);

    ui_button(s_panel, 432, 80, 14, COL_SURFACE, COL_DIVIDER, 1, &font_inter_24, COL_IVORY,
              LV_SYMBOL_REFRESH " Buscar de novo", on_refresh, NULL);
    lv_obj_t *b = lv_obj_get_child(s_panel, -1);
    lv_obj_set_pos(b, 24, 376);

    if (rescan) {
        net_scan();
        s_poll = lv_timer_create(on_poll, 300, NULL);
    } else if (!populate_list()) {
        s_poll = lv_timer_create(on_poll, 300, NULL);
    }
}

// ---------- portal (c06) ----------

static void on_portal_poll(lv_timer_t *t)
{
    (void)t;
    if (s_view == VIEW_PORTAL && !portal_active()) build_home_view();
}

static void on_portal_open(lv_event_t *e)
{
    (void)e;
    if (nav_gesture_consumed()) return;
    stop_poll();
    clear_view_refs();
    lv_obj_clean(s_panel);
    s_view = VIEW_PORTAL;
    entrar_subtela();

    bool ok = portal_start(true);

    cabecalho("Portal Wi-Fi", ok ? PORTAL_SSID : "Portal indisponível");
    if (!ok) {
        lv_obj_t *m = ui_label(s_panel, &font_inter_24, COL_IVORY, "Não foi possível abrir\no portal agora.");
        lv_obj_set_pos(m, 24, 142);
        return;
    }

    // QR da rede da placa (WPA2, senha nova a cada abertura): o celular entra sozinho.
    lv_obj_t *fundo = lv_obj_create(s_panel);
    lv_obj_remove_style_all(fundo);
    lv_obj_set_size(fundo, 164, 164);
    lv_obj_set_pos(fundo, 158, 122);
    lv_obj_set_style_bg_color(fundo, lv_color_hex(COL_IVORY), 0);
    lv_obj_set_style_bg_opa(fundo, LV_OPA_COVER, 0);
    lv_obj_t *qr = lv_qrcode_create(fundo);
    lv_qrcode_set_size(qr, 150);
    lv_qrcode_set_dark_color(qr, lv_color_black());
    lv_qrcode_set_light_color(qr, lv_color_hex(COL_IVORY));
    char wq[96];
    snprintf(wq, sizeof(wq), "WIFI:T:WPA;S:%s;P:%s;;", PORTAL_SSID, portal_ap_pass());
    lv_qrcode_update(qr, wq, strlen(wq));
    lv_obj_center(qr);
    memset(wq, 0, sizeof(wq));

    char t[48];
    snprintf(t, sizeof(t), "Senha do Wi-Fi: %s", portal_ap_pass());
    lv_obj_t *p = ui_label(s_panel, &font_inter_24, COL_IVORY, t);
    lv_obj_align(p, LV_ALIGN_TOP_MID, 0, 298);
    snprintf(t, sizeof(t), "Código do portal: %s", portal_code());
    lv_obj_t *c = ui_label(s_panel, &font_inter_24, COL_IVORY, t);
    lv_obj_align(c, LV_ALIGN_TOP_MID, 0, 334);
    memset(t, 0, sizeof(t));

    lv_obj_t *a = ui_label(s_panel, &font_inter_20, COL_MUTED, "O portal abre sozinho (ou 192.168.4.1)");
    lv_obj_align(a, LV_ALIGN_TOP_MID, 0, 378);
    char sta_ip[16] = "";
    net_ip(sta_ip, sizeof(sta_ip));
    if (sta_ip[0]) {
        char msg[48];
        snprintf(msg, sizeof(msg), "ou %s na mesma rede", sta_ip);
        lv_obj_t *b = ui_label(s_panel, &font_inter_20, COL_MUTED, msg);
        lv_obj_align(b, LV_ALIGN_TOP_MID, 0, 406);
    }
    // Se o portal desligar sozinho (5 min sem uso), volta para a tela inicial do Wi-Fi.
    s_poll = lv_timer_create(on_portal_poll, 1000, NULL);
}

static void on_scan_open(lv_event_t *e)
{
    (void)e;
    if (nav_gesture_consumed()) return;
    build_list_view(true);
    entrar_subtela();
}

// ---------- tela inicial (c05) ----------

static const char *forca_sinal(int rssi)
{
    return rssi > -60 ? "Sinal forte" : rssi > -75 ? "Sinal médio" : "Sinal fraco";
}

static void format_home_status(char *ssid, size_t ssid_len, char *atual, size_t atual_len)
{
    ssid[0] = '\0';
    net_ssid(ssid, ssid_len);
    if (net_connected()) {
        wifi_ap_record_t ap;
        const char *sinal = esp_wifi_sta_get_ap_info(&ap) == ESP_OK ? forca_sinal(ap.rssi) : "Sinal indisponível";
        snprintf(atual, atual_len, "%s · Conectado", sinal);
    } else {
        strlcpy(atual, ssid[0] ? "Tentando conectar" : "Sem rede conectada", atual_len);
    }
}

static void on_home_poll(lv_timer_t *t)
{
    (void)t;
    if (!s_panel || s_view != VIEW_HOME || !s_home_ssid || !s_home_status) {
        stop_poll();
        return;
    }
    char ssid[33] = "";
    char atual[80];
    format_home_status(ssid, sizeof(ssid), atual, sizeof(atual));
    set_label_if_changed(s_home_ssid, ssid[0] ? ssid : "Sem rede");
    set_label_if_changed(s_home_status, atual);
}

static void build_home_view(void)
{
    stop_poll();
    clear_view_refs();
    lv_obj_clean(s_panel);
    s_view = VIEW_HOME;

    cabecalho("Wi-Fi", "Rede atual");

    char ssid[33] = "";
    char atual[80];
    format_home_status(ssid, sizeof(ssid), atual, sizeof(atual));
    linha_info(134, ssid[0] ? ssid : "Sem rede", atual, &s_home_ssid, &s_home_status);

    char portal[64];
    snprintf(portal, sizeof(portal), "%s · 192.168.4.1", PORTAL_SSID);
    linha_info(214, "Portal da placa", portal, NULL, NULL);

    // Buscar outras redes (conectar, senha) e portal pelo celular.
    ui_button(s_panel, 432, 80, 14, COL_SURFACE, COL_DIVIDER, 1, &font_inter_24, COL_IVORY,
              "Buscar redes", on_scan_open, NULL);
    lv_obj_set_pos(lv_obj_get_child(s_panel, -1), 24, 292);
    ui_button(s_panel, 432, 80, 14, COL_SURFACE, COL_DIVIDER, 1, &font_inter_24, COL_IVORY,
              "Configurar pelo celular", on_portal_open, NULL);
    lv_obj_set_pos(lv_obj_get_child(s_panel, -1), 24, 376);

    s_poll = lv_timer_create(on_home_poll, 1000, NULL);
}

void wifi_ui_open(void)
{
    if (s_panel) {
        // ja aberta (por baixo de outra tela): traz para frente e refaz a entrada de volta
        lv_obj_move_foreground(s_panel);
        nav_pop_back(nav_voltar);
        nav_push_back(nav_voltar);
        return;
    }
    s_panel = ui_panel_fullscreen(lv_layer_top());
    lv_obj_add_flag(s_panel, LV_OBJ_FLAG_CLICKABLE);  // não deixa o toque passar para a tela de baixo
    lv_obj_remove_flag(s_panel, LV_OBJ_FLAG_SCROLLABLE);
    nav_push_back(nav_voltar);
    build_home_view();
}

bool wifi_ui_is_open(void)
{
    return s_panel != NULL;
}
