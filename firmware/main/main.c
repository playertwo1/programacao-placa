// Interface principal 480x480 do firmware Programação (Clawd): descanso, estados,
// erros e navegação automática.
#include "ui_common.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "alarms.h"
#include "bsp/esp-bsp.h"
#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "nvs_flash.h"
#include "audio.h"
#include "cJSON.h"
#include "battery.h"
#include "notif_ui.h"
#include "fonts.h"
#include "harness.h"
#include "historico_agentes.h"
#include "hub.h"
#include "mqtt_link.h"
#include "clawd.h"
#include "produto.h"
#include "bento_ui.h"
#include "nav.h"
#include "net.h"
#include "portal.h"
#include "sdcard_store.h"
#include "persist.h"
#include "settings_ui.h"
#include "descanso_eco.h"
#include "tasks_ui.h"
#include "troca.h"
#include "ui_state.h"
#include "weather.h"
#include "wifi_ui.h"


#define AUTO_ERROR_US 15000000LL
#define SIDE_BTN_GPIO GPIO_NUM_18

typedef enum {
    ERR_NONE = 0,
    ERR_WIFI,
    ERR_AI,
    ERR_LIMIT,
} err_kind_t;

typedef enum {
    VIEW_IDLE = 0,
    VIEW_ERR_WIFI,
    VIEW_ERR_AI,
    VIEW_ERR_LIMIT,
} view_mode_t;

static const char *TAG = "main";

static bool s_has_pmu, s_has_sd;
#ifdef CONFIG_APP_DEV_TOOLS
static ui_preview_mode_t s_preview = UI_PREVIEW_NONE;
// Prévia do harness (relógio fixo "08:21", data falsa): expira sozinha para a placa não ficar presa nela
// depois de uma sessão de capturas.
static int64_t s_preview_us;
#define PREVIA_MAX_US (120LL * 1000000LL)
#define MODO_PREVIA(modo) (s_preview == (modo))
#define LIMPAR_PREVIA() (s_preview = UI_PREVIEW_NONE)
#else
#define MODO_PREVIA(modo) ((modo) == UI_PREVIEW_NONE)
#define LIMPAR_PREVIA() ((void)0)
#endif
static bool s_err_wifi = false;
static err_kind_t s_err_kind = ERR_NONE;
static int64_t s_done_at_us = 0;
static int64_t s_last_idle_us = 0;
static audio_state_t s_last_audio = AUDIO_IDLE;
static view_mode_t s_last_view = (view_mode_t)-1;
static bool s_btn_armed = false, s_btn_down = false, s_btn_raw_prev = false;

static lv_obj_t *s_wifi_btn;
static lv_obj_t *s_agentes_contagem_faixa = NULL;
static lv_obj_t *s_agentes_cnt_lbl[3] = {0};
static lv_obj_t *s_idle_view, *s_err_view;
static lv_obj_t *s_wifi, *s_batt, *s_clock, *s_date, *s_weather_lbl;
static lv_obj_t *s_err_icon, *s_err_title, *s_err_msg, *s_err_btn1, *s_err_btn1_lbl, *s_err_btn2;

static lv_obj_t *s_dots, *s_hint_l, *s_hint_r;
// O Clawd ocupa a tela toda: a barra do topo, as dicas e os pontos só aparecem por alguns
// segundos depois de um toque (ou enquanto houver pedido pendente).
#define BARRA_VISIVEL_US (5LL * 1000 * 1000)
static lv_obj_t *s_barra;
static int64_t s_barra_ate_us;

typedef enum { ALERT_NONE = 0, ALERT_TASK, ALERT_ALARM, ALERT_EVENT } alert_kind_t;
static alert_kind_t s_alert_kind = ALERT_NONE;

bool main_alarme_ativo(void)
{
    return s_alert_kind != ALERT_NONE;
}

static void refresh_ui(lv_timer_t *t);

static lv_obj_t *make_view(lv_obj_t *scr)
{
    lv_obj_t *v = ui_panel_fullscreen(scr);
    lv_obj_set_pos(v, 0, 0);
    lv_obj_set_scrollable(v, false);
    return v;
}

static void set_visible(lv_obj_t *obj, bool visible)
{
    if (!obj) return;
    lv_obj_set_hidden(obj, !visible);
}

// lv_label_set_text sempre realoca e invalida; so grava se o texto mudou.
static void set_text_if_changed(lv_obj_t *l, const char *txt)
{
    if (!l) return;
    if (!txt) txt = "";
    if (strcmp(lv_label_get_text(l), txt) != 0) lv_label_set_text(l, txt);
}

static bool any_touch_pressed(void)
{
    for (lv_indev_t *d = lv_indev_get_next(NULL); d != NULL; d = lv_indev_get_next(d)) {
        if (lv_indev_get_type(d) == LV_INDEV_TYPE_POINTER &&
            lv_indev_get_state(d) == LV_INDEV_STATE_PRESSED) {
            return true;
        }
    }
    return false;
}

static void poll_hold_inputs(void)
{
    static int64_t inicio_panico;
    bool raw_down = (gpio_get_level(SIDE_BTN_GPIO) == 0);
    if (!s_btn_armed) {
        if (!raw_down) s_btn_armed = true;
    } else {
        if (raw_down == s_btn_raw_prev && raw_down != s_btn_down) {
            s_btn_down = raw_down;
            if (s_btn_down) {
                ESP_LOGI(TAG, "GPIO18 pressionado");
                if (descanso_eco_acordar()) return;
                if (hub_pedido_pendente()) {
                    inicio_panico = esp_timer_get_time();
                    hub_panico_progresso(1);
                } else if (!wifi_ui_is_open()) {
                    ui_close_all_overlays();
                }
            } else {
                if (inicio_panico) {
                    inicio_panico = 0;
                    hub_panico_progresso(0);
                }
                ESP_LOGI(TAG, "GPIO18 solto");
            }
        }
        s_btn_raw_prev = raw_down;
    }

    if (raw_down && inicio_panico) {
        if (!hub_pedido_pendente()) {
            inicio_panico = 0;
            hub_panico_progresso(0);
        } else {
            int64_t decorrido = esp_timer_get_time() - inicio_panico;
            if (decorrido >= 3000000) {
                inicio_panico = 0;
                hub_panico_progresso(0);
                hub_panico();
            } else {
                int pct = (int)(decorrido * 100 / 3000000);
                if (pct < 1) pct = 1;
                hub_panico_progresso(pct);
            }
        }
    }
}

static void on_wifi(lv_event_t *e)
{
    (void)e;
    if (nav_gesture_consumed()) return;
    wifi_ui_open();
}

static void on_err_btn1(lv_event_t *e)
{
    (void)e;
    if (s_err_kind == ERR_WIFI) {
        s_err_wifi = false;
        LIMPAR_PREVIA();
        refresh_ui(NULL);
        wifi_ui_open();
    } else if (s_err_kind != ERR_AI) {
        LIMPAR_PREVIA();
        refresh_ui(NULL);
    }
}

static void on_err_btn2(lv_event_t *e)
{
    (void)e;
    s_err_wifi = false;
    LIMPAR_PREVIA();
    refresh_ui(NULL);
}

static void on_sala_toque(lv_event_t *e)
{
    (void)e;
    if (nav_gesture_consumed()) return;
    s_barra_ate_us = esp_timer_get_time() + BARRA_VISIVEL_US;
    refresh_ui(NULL);
}

static void on_agentes_tap(lv_event_t *e)
{
    (void)e;
    if (nav_gesture_consumed()) return;
    nav_goto(NAV_AGENTES);
}

static bool nav_idle_provider(void) { return s_last_view == VIEW_IDLE; }

static void update_idle_widgets(bool preview_idle)
{
    static const char *dias[] = {"dom", "seg", "ter", "qua", "qui", "sex", "sáb"};
    static const char *meses[] = {"jan", "fev", "mar", "abr", "mai", "jun",
                                  "jul", "ago", "set", "out", "nov", "dez"};

    if (preview_idle) {
        lv_label_set_text(s_clock, "08:21");
        if (s_date) lv_label_set_text(s_date, "sex, 27 de nov");
        if (s_weather_lbl) {
            lv_obj_set_style_text_color(s_weather_lbl, lv_color_hex(COL_MUTED), 0);
            lv_label_set_text(s_weather_lbl, "São Paulo · 22° Limpo");
        }
    } else {
        time_t now = time(NULL);
        struct tm tm;
        localtime_r(&now, &tm);
        if (net_time_synced()) {
            lv_label_set_text_fmt(s_clock, "%02d:%02d", tm.tm_hour, tm.tm_min);
            if (s_date) {
                lv_label_set_text_fmt(s_date, "%s, %d de %s", dias[tm.tm_wday],
                                      tm.tm_mday, meses[tm.tm_mon]);
            }
        } else {
            lv_label_set_text(s_clock, "--:--");
            if (s_date) lv_label_set_text(s_date, "aguardando hora");
        }

        if (s_weather_lbl) {
            char wsum[96];
            weather_summary_idle(wsum, sizeof(wsum));
            // Mantém a linha limpa no descanso: mostra apenas cidade + tempo atual se houver " · Am."
            char *am = strstr(wsum, " · Am.");
            if (am) *am = '\0';
            lv_obj_set_style_text_color(s_weather_lbl, lv_color_hex(COL_MUTED), 0);
            lv_label_set_text(s_weather_lbl, wsum);
        }
    }

    bool wifi_ok = preview_idle || net_connected();
    if (wifi_ok) {
        lv_obj_set_style_bg_opa(s_wifi_btn, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(s_wifi_btn, 0, 0);
        lv_obj_set_style_text_color(s_wifi, lv_color_hex(COL_MUTED), 0);
        set_text_if_changed(s_wifi, LV_SYMBOL_WIFI);
        lv_obj_align(s_wifi, LV_ALIGN_LEFT_MID, 16, 0);
    } else {
        lv_obj_set_style_bg_color(s_wifi_btn, lv_color_hex(COL_SURFACE), 0);
        lv_obj_set_style_bg_opa(s_wifi_btn, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(s_wifi_btn, lv_color_hex(COL_AMBER), 0);
        lv_obj_set_style_border_width(s_wifi_btn, 1, 0);
        lv_obj_set_style_radius(s_wifi_btn, 14, 0);
        lv_obj_set_style_text_color(s_wifi, lv_color_hex(COL_AMBER), 0);
        set_text_if_changed(s_wifi, LV_SYMBOL_WIFI " Off");
        lv_obj_center(s_wifi);
    }

    battery_status_t b;
    if (s_has_pmu && battery_read(&b) == ESP_OK) {
        if (b.battery_present) {
            lv_label_set_text_fmt(s_batt, "%d%%", b.percent);
        } else if (preview_idle) {
            lv_label_set_text(s_batt, "85%");
        } else {
            lv_label_set_text(s_batt, LV_SYMBOL_USB " USB");
        }
    } else if (preview_idle) {
        lv_label_set_text(s_batt, "85%");
    } else {
        lv_label_set_text(s_batt, "--%");
    }

    // Ao lado da bateria: contagens de agentes ativos (Claude âmbar 0xD97757, Codex violeta 0xA855F7, Antigravity verde 0x3FB950)
    unsigned contagem[3] = {0};
    bool disponivel = hub_contar_trabalhando(contagem);
    if (s_agentes_contagem_faixa) {
        if (disponivel && (contagem[0] > 0 || contagem[1] > 0 || contagem[2] > 0)) {
            char buf[8];
            for (int i = 0; i < 3; i++) {
                if (s_agentes_cnt_lbl[i]) {
                    snprintf(buf, sizeof(buf), "%u", contagem[i]);
                    lv_label_set_text(s_agentes_cnt_lbl[i], buf);
                    lv_obj_set_hidden(s_agentes_cnt_lbl[i], contagem[i] == 0);
                }
            }
            lv_obj_set_hidden(s_agentes_contagem_faixa, false);
        } else {
            lv_obj_set_hidden(s_agentes_contagem_faixa, true);
        }
    }
}

static view_mode_t resolve_view_mode(void)
{
#ifdef CONFIG_APP_DEV_TOOLS
    if (s_preview == UI_PREVIEW_ERR_WIFI) return VIEW_ERR_WIFI;
    if (s_preview == UI_PREVIEW_ERR_AI) return VIEW_ERR_AI;
    if (s_preview == UI_PREVIEW_ERR_LIMIT) return VIEW_ERR_LIMIT;
#endif
    if (s_err_wifi) return VIEW_ERR_WIFI;
    return VIEW_IDLE;
}

static void refresh_ui(lv_timer_t *t)
{
    (void)t;
    if (!s_idle_view) return;
    int64_t now_us = esp_timer_get_time();
    if (t != NULL) {
#ifdef CONFIG_APP_DEV_TOOLS
        if (s_preview != UI_PREVIEW_NONE && now_us - s_preview_us > PREVIA_MAX_US) {
            LIMPAR_PREVIA();
            hub_preview_agentes(0);
        }
#endif
        poll_hold_inputs();
        hub_tick_lvgl();
        notif_ui_tick_lvgl();
    }

    audio_state_t ast = audio_state();
    if (ast == AUDIO_RECORDING && s_last_audio != AUDIO_RECORDING) {
        s_err_wifi = false;
        LIMPAR_PREVIA();
    }
    s_last_audio = ast;

    if (MODO_PREVIA(UI_PREVIEW_NONE)) {
        if (s_err_wifi && (net_connected() || now_us - s_done_at_us >= AUTO_ERROR_US)) {
            s_err_wifi = false;
        }
    }

    view_mode_t mode = resolve_view_mode();
    bool mode_changed = (mode != s_last_view);
    s_last_view = mode;
    if (t != NULL) {
        bool eco_elegivel = mode == VIEW_IDLE && MODO_PREVIA(UI_PREVIEW_NONE) && !nav_in_detail() &&
                            s_alert_kind == ALERT_NONE && !hub_alert_active() && !hub_pedido_pendente() &&
                            !notif_ui_is_open() && !settings_ui_is_open() && !wifi_ui_is_open() &&
                            !bento_showcase_is_open();
        descanso_eco_tick(eco_elegivel, s_btn_down || any_touch_pressed(), s_has_pmu);
    }
    bool economico = descanso_eco_ativo();

    bool is_idle = (mode == VIEW_IDLE);
    bool is_err = (mode == VIEW_ERR_WIFI || mode == VIEW_ERR_AI || mode == VIEW_ERR_LIMIT);

    set_visible(s_idle_view, is_idle && !economico);
    set_visible(s_err_view, is_err);
    bool sem_wifi = !MODO_PREVIA(UI_PREVIEW_IDLE) && !net_connected();
    bool barra = esp_timer_get_time() < s_barra_ate_us || hub_pedido_pendente() || sem_wifi;
    set_visible(s_barra, barra);
    set_visible(s_hint_l, is_idle && !economico && barra);
    set_visible(s_hint_r, false);  // nada à direita do Clawd
    set_visible(s_dots, is_idle && !economico && barra);

    if (economico) return;
    if (is_idle) {
        // d02: pedido pendente (P2) acende a dica da esquerda em ambar.
        static int8_t s_hint_amber = -1;
        int8_t amber = hub_pedido_pendente() ? 1 : 0;
        if (amber != s_hint_amber) {
            s_hint_amber = amber;
            lv_obj_set_style_bg_color(s_hint_l, lv_color_hex(amber ? COL_AMBER : COL_MUTED), 0);
        }

        if (mode_changed || t == NULL || (now_us - s_last_idle_us) >= 900000LL) {
            s_last_idle_us = now_us;
            update_idle_widgets(MODO_PREVIA(UI_PREVIEW_IDLE));
        }
        return;
    }

    if (mode == VIEW_ERR_WIFI) {
        s_err_kind = ERR_WIFI;
        set_text_if_changed(s_err_icon, LV_SYMBOL_WIFI);
        set_text_if_changed(s_err_title, "Sem Wi-Fi");
        set_text_if_changed(s_err_msg, "Conecte a uma rede para falar com o assistente.");
        set_text_if_changed(s_err_btn1_lbl, "Escolher rede");
        lv_obj_set_pos(s_err_btn1, 40, 364);
        set_visible(s_err_btn2, true);
    } else if (mode == VIEW_ERR_AI) {
        s_err_kind = ERR_AI;
        set_text_if_changed(s_err_icon, LV_SYMBOL_WARNING);
        set_text_if_changed(s_err_title, "Falha na IA");
        set_text_if_changed(s_err_msg, "Não consegui falar com o servidor agora.");
        set_text_if_changed(s_err_btn1_lbl, "Segure p/ falar");
        lv_obj_set_pos(s_err_btn1, 40, 364);
        set_visible(s_err_btn2, true);
    } else {
        s_err_kind = ERR_LIMIT;
        set_text_if_changed(s_err_icon, LV_SYMBOL_WARNING);
        set_text_if_changed(s_err_title, "Limite atingido");
        set_text_if_changed(s_err_msg, "Limite da assinatura atingido. Tente mais tarde.");
        set_text_if_changed(s_err_btn1_lbl, "Voltar ao descanso");
        lv_obj_set_pos(s_err_btn1, 130, 364);
        set_visible(s_err_btn2, false);
    }
}

#ifdef CONFIG_APP_DEV_TOOLS
void ui_set_preview(ui_preview_mode_t mode)
{
    s_preview = mode;
    s_preview_us = esp_timer_get_time();
    refresh_ui(NULL);
}
#endif

bool ui_alert_active(void) { return s_alert_kind != ALERT_NONE; }

static void build_idle_view(lv_obj_t *scr)
{
    s_idle_view = make_view(scr);

    // Esquerda: ícone/badge de Wi-Fi (toque abre as redes; permanece visível em âmbar quando desconectado).
    s_wifi_btn = lv_button_create(s_idle_view);
    lv_obj_remove_style_all(s_wifi_btn);
    lv_obj_set_size(s_wifi_btn, 118, 56);
    lv_obj_set_pos(s_wifi_btn, 8, 2);
    lv_obj_set_ext_click_area(s_wifi_btn, 10);
    lv_obj_add_event_cb(s_wifi_btn, on_wifi, LV_EVENT_CLICKED, NULL);
    s_wifi = ui_label(s_wifi_btn, &font_inter_20, COL_MUTED, NULL);
    lv_obj_align(s_wifi, LV_ALIGN_LEFT_MID, 16, 0);

    s_batt = ui_label(s_idle_view, &font_inter_20, COL_MUTED, NULL);
    lv_obj_align(s_batt, LV_ALIGN_TOP_RIGHT, -24, 16);

    s_agentes_contagem_faixa = lv_obj_create(s_idle_view);
    lv_obj_remove_style_all(s_agentes_contagem_faixa);
    lv_obj_set_size(s_agentes_contagem_faixa, 112, 60);
    lv_obj_set_style_bg_color(s_agentes_contagem_faixa, lv_color_hex(COL_SURFACE), 0);
    lv_obj_set_style_bg_opa(s_agentes_contagem_faixa, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_agentes_contagem_faixa, 1, 0);
    lv_obj_set_style_border_color(s_agentes_contagem_faixa, lv_color_hex(COL_DIVIDER), 0);
    lv_obj_set_style_radius(s_agentes_contagem_faixa, 16, 0);
    lv_obj_set_scrollable(s_agentes_contagem_faixa, false);
    lv_obj_set_flex_flow(s_agentes_contagem_faixa, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_agentes_contagem_faixa, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(s_agentes_contagem_faixa, 10, 0);
    lv_obj_align(s_agentes_contagem_faixa, LV_ALIGN_TOP_RIGHT, -104, 0);
    lv_obj_add_flag(s_agentes_contagem_faixa, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(s_agentes_contagem_faixa, 10);
    lv_obj_add_event_cb(s_agentes_contagem_faixa, on_agentes_tap, LV_EVENT_CLICKED, NULL);

    static const uint32_t cores_marca[3] = {0xD97757, 0xA855F7, 0x3FB950};
    for (int i = 0; i < 3; i++) {
        s_agentes_cnt_lbl[i] = ui_label(s_agentes_contagem_faixa, &font_inter_20, cores_marca[i], "");
    }
    lv_obj_set_hidden(s_agentes_contagem_faixa, true);

    s_clock = ui_label(s_idle_view, &font_inter_24, COL_IVORY, NULL);
    lv_obj_set_size(s_clock, 112, 28);
    lv_obj_set_style_text_align(s_clock, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(s_clock, 134, 16);
    s_date = NULL;
    s_weather_lbl = NULL;

    // A barra do topo aparece por 5 s ao ligar e some sozinha; um toque na tela a mostra de novo.
    // Altura 70 px transparente para que a área de toque estendida (+10 px) dos alvos de 60 px funcione até y=69.
    s_barra = lv_obj_create(s_idle_view);
    lv_obj_remove_style_all(s_barra);
    lv_obj_set_size(s_barra, 480, 70);
    lv_obj_set_pos(s_barra, 0, 0);
    lv_obj_set_scrollable(s_barra, false);
    lv_obj_t *barra_fundo = lv_obj_create(s_barra);
    lv_obj_remove_style_all(barra_fundo);
    lv_obj_set_size(barra_fundo, 480, 60);
    lv_obj_set_pos(barra_fundo, 0, 0);
    lv_obj_set_style_bg_color(barra_fundo, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(barra_fundo, LV_OPA_60, 0);
    lv_obj_set_scrollable(barra_fundo, false);
    lv_obj_t *itens[] = {s_wifi_btn, s_batt, s_agentes_contagem_faixa, s_clock};
    for (unsigned i = 0; i < sizeof itens / sizeof itens[0]; i++) lv_obj_set_parent(itens[i], s_barra);
    s_barra_ate_us = esp_timer_get_time() + BARRA_VISIVEL_US;
    lv_obj_set_hidden(s_barra, false);
    lv_obj_add_flag(s_idle_view, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_idle_view, on_sala_toque, LV_EVENT_CLICKED, NULL);

    clawd_ui_embutir(s_idle_view);
}

static lv_obj_t *make_hint(lv_obj_t *scr, int x)
{
    lv_obj_t *h = lv_obj_create(scr);
    lv_obj_remove_style_all(h);
    lv_obj_set_size(h, 4, 32);
    lv_obj_set_pos(h, x, 232);
    lv_obj_set_style_radius(h, 2, 0);
    lv_obj_set_style_bg_color(h, lv_color_hex(COL_MUTED), 0);
    lv_obj_set_style_bg_opa(h, LV_OPA_COVER, 0);
    lv_obj_remove_flag(h, LV_OBJ_FLAG_CLICKABLE);
    return h;
}

static void build_err_view(lv_obj_t *scr)
{
    s_err_view = make_view(scr);

    s_err_icon = ui_label(s_err_view, &font_inter_36, COL_AMBER, NULL);
    lv_obj_align(s_err_icon, LV_ALIGN_TOP_MID, 0, 66);

    s_err_title = ui_label(s_err_view, &font_inter_36, COL_IVORY, NULL);
    lv_obj_align(s_err_title, LV_ALIGN_TOP_MID, 0, 124);

    s_err_msg = ui_label(s_err_view, &font_inter_24, COL_MUTED, NULL);
    lv_obj_set_width(s_err_msg, 416);
    lv_label_set_long_mode(s_err_msg, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(s_err_msg, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_err_msg, LV_ALIGN_TOP_MID, 0, 184);

    ui_divider(s_err_view, 50, 342, 380);

    s_err_btn1 = lv_button_create(s_err_view);
    lv_obj_set_size(s_err_btn1, 220, 72);
    lv_obj_set_pos(s_err_btn1, 40, 364);
    lv_obj_set_style_radius(s_err_btn1, 20, 0);
    lv_obj_set_style_bg_color(s_err_btn1, lv_color_hex(COL_AMBER), 0);
    lv_obj_set_style_bg_opa(s_err_btn1, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_err_btn1, 0, 0);
    lv_obj_set_style_shadow_width(s_err_btn1, 0, 0);
    lv_obj_add_event_cb(s_err_btn1, on_err_btn1, LV_EVENT_CLICKED, NULL);
    s_err_btn1_lbl = ui_label(s_err_btn1, &font_inter_20, COL_BG, NULL);
    lv_obj_center(s_err_btn1_lbl);

    s_err_btn2 = lv_button_create(s_err_view);
    lv_obj_set_size(s_err_btn2, 160, 72);
    lv_obj_set_pos(s_err_btn2, 280, 364);
    lv_obj_set_style_radius(s_err_btn2, 20, 0);
    lv_obj_set_style_bg_color(s_err_btn2, lv_color_hex(COL_SURFACE), 0);
    lv_obj_set_style_bg_opa(s_err_btn2, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_err_btn2, 1, 0);
    lv_obj_set_style_border_color(s_err_btn2, lv_color_hex(COL_DIVIDER), 0);
    lv_obj_set_style_shadow_width(s_err_btn2, 0, 0);
    lv_obj_add_event_cb(s_err_btn2, on_err_btn2, LV_EVENT_CLICKED, NULL);
    lv_obj_t *btn2_lbl = ui_label(s_err_btn2, &font_inter_20, COL_IVORY, NULL);
    lv_label_set_text(btn2_lbl, "Voltar");
    lv_obj_center(btn2_lbl);
}

static void build_ui(void)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, lv_color_black(), 0);  // preto = pixel apagado no AMOLED
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_scrollable(scr, false);

    nav_init(bsp_display_get_input_dev());
    nav_set_idle_provider(nav_idle_provider);
    nav_set_swipe_down(settings_ui_open);
    static const nav_page_ops_t k_uso = {hub_usage_ui_open, hub_usage_ui_close};
    static const nav_page_ops_t k_agentes = {hub_agentes_ui_open, hub_agentes_ui_close};
    nav_register_page(NAV_USO, &k_uso);
    nav_register_page(NAV_AGENTES, &k_agentes);

    build_idle_view(scr);

    // Dicas de borda e pontos da faixa ficam acima do rosto (z-order).
    s_hint_l = make_hint(scr, 24);
    s_hint_r = make_hint(scr, 452);
    s_dots = nav_dots_create(scr, NAV_DESCANSO, false);

    build_err_view(scr);

    refresh_ui(NULL);
    lv_timer_create(refresh_ui, 50, NULL);
}

static void build_ui_async(void *arg)
{
    (void)arg;
    build_ui();
}

// O BSP da Waveshare põe os buffers de desenho na PSRAM. O SPI não manda PSRAM direto:
// a cada pedaço ele aloca uma cópia na memória interna, e isso falha (ESP_ERR_NO_MEM)
// quando o TLS ocupa a memória interna durante as chamadas à IA. Buffers internos com DMA,
// reservados no boot antes do Wi-Fi, dispensam essa cópia.
#define DRAW_LINES 20

static void use_internal_draw_buffers(lv_display_t *disp)
{
    const size_t bytes = BSP_LCD_H_RES * DRAW_LINES * sizeof(uint16_t);
    const uint32_t caps = MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL;
    void *a = heap_caps_aligned_alloc(LV_DRAW_BUF_ALIGN, bytes, caps);
    void *b = heap_caps_aligned_alloc(LV_DRAW_BUF_ALIGN, bytes, caps);
    if (!a || !b) {
        heap_caps_free(a);
        heap_caps_free(b);
        ESP_LOGW(TAG, "sem memória interna para os buffers de desenho; ficam na PSRAM");
        return;
    }
    bsp_display_lock(-1);
    lv_display_set_buffers(disp, a, b, bytes, LV_DISPLAY_RENDER_MODE_PARTIAL);
    bsp_display_unlock();
    ESP_LOGI(TAG, "buffers de desenho internos: 2 x %u bytes, memória interna livre %u",
             (unsigned)bytes, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
}

// Ninguém segura a trava do LVGL por 30 s em uso normal. Se acontecer, a tela
// congelou: o abort grava o coredump com a pilha de todas as tarefas e reinicia.
static void vigia_tela_task(void *arg)
{
    (void)arg;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(10000));
        if (esp_lv_adapter_lock(30000) != ESP_OK) {
            ESP_LOGE(TAG, "trava do LVGL presa ha 30 s; gravando coredump");
            esp_system_abort("tela travada: trava do LVGL presa");
        }
        esp_lv_adapter_unlock();
    }
}

static void *cjson_malloc_psram(size_t n)
{
    void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : malloc(n);
}

// Remove credenciais legadas do módulo extras (Home Assistant) e a chave b_key do hub.
static void limpar_nvs_legado(void)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open("extras", NVS_READONLY, &h);
    if (err == ESP_OK) {
        nvs_close(h);
        if (nvs_open("extras", NVS_READWRITE, &h) == ESP_OK) {
            err = nvs_erase_all(h);
            if (err == ESP_OK) {
                nvs_commit(h);
            } else if (err != ESP_ERR_NVS_NOT_FOUND) {
                ESP_LOGW(TAG, "falha ao limpar NVS legado (extras): %s", esp_err_to_name(err));
            }
            nvs_close(h);
        }
    } else if (err != ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGW(TAG, "falha ao abrir NVS legado (extras): %s", esp_err_to_name(err));
    }

    err = nvs_open("hub", NVS_READONLY, &h);
    if (err == ESP_OK) {
        nvs_close(h);
        if (nvs_open("hub", NVS_READWRITE, &h) == ESP_OK) {
            err = nvs_erase_key(h, "b_key");
            if (err == ESP_OK) {
                nvs_commit(h);
            } else if (err != ESP_ERR_NVS_NOT_FOUND) {
                ESP_LOGW(TAG, "falha ao apagar chave legada b_key: %s", esp_err_to_name(err));
            }
            nvs_close(h);
        }
    } else if (err != ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGW(TAG, "falha ao abrir NVS hub para limpeza: %s", esp_err_to_name(err));
    }
}

void app_main(void)
{
    // cJSON na PSRAM: com SPIRAM_MALLOC_ALWAYSINTERNAL=2048 todo no pequeno cairia na RAM interna.
    cJSON_Hooks hooks = {.malloc_fn = cjson_malloc_psram, .free_fn = free};
    cJSON_InitHooks(&hooks);

    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
    limpar_nvs_legado();
    persist_init();
    produto_ganchos_registrar();

    bsp_display_cfg_t disp_cfg = {
        .lv_adapter_cfg = ESP_LV_ADAPTER_DEFAULT_CONFIG(),
        .rotation = ESP_LV_ADAPTER_ROTATE_0,
        .tear_avoid_mode = ESP_LV_ADAPTER_TEAR_AVOID_MODE_NONE,
        .touch_flags = {.swap_xy = 1, .mirror_x = 0, .mirror_y = 1},
    };
    disp_cfg.lv_adapter_cfg.tick_period_ms = 5;
    disp_cfg.lv_adapter_cfg.task_stack_size = 16 * 1024;
    disp_cfg.lv_adapter_cfg.stack_in_psram = true;
    lv_display_t *disp = bsp_display_start_with_config(&disp_cfg);
    // A tarefa do LVGL já está rodando: tudo que mexe no LVGL aqui precisa do lock, senão os eventos
    // desta tarefa e os dela se cruzam e o event_head do LVGL fica apontando para esta pilha.
    bsp_display_lock(-1);
    if (disp) use_internal_draw_buffers(disp);
    settings_ui_init();
    descanso_eco_init();
    bsp_display_unlock();

    s_has_pmu = battery_init(bsp_i2c_get_handle()) == ESP_OK;
    battery_status_t b;
    if (s_has_pmu && battery_read(&b) == ESP_OK) {
        ESP_LOGI(TAG, "bateria: presente=%d usb=%d carregando=%d %d%% %d mV", b.battery_present,
                 b.usb_present, b.charging, b.percent, b.voltage_mv);
    } else {
        s_has_pmu = false;
        ESP_LOGE(TAG, "AXP2101 não respondeu");
    }

    (void)audio_start();

    gpio_config_t btn_cfg = {
        .pin_bit_mask = 1ULL << SIDE_BTN_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&btn_cfg);
    int btn_lvl = gpio_get_level(SIDE_BTN_GPIO);
    s_btn_armed = (btn_lvl == 1);
    s_btn_down = false;
    s_btn_raw_prev = false;
    ESP_LOGI(TAG, "botao lateral GPIO18: nivel_inicial=%d armado=%d", btn_lvl, s_btn_armed);

    s_has_sd = sdcard_store_init();
    if (s_has_sd) {
        uint64_t total = 0, free_b = 0;
        esp_vfs_fat_info(BSP_SD_MOUNT_POINT, &total, &free_b);
        ESP_LOGI(TAG, "cartão SD montado em %s: %llu MB livres de %llu MB",
                 BSP_SD_MOUNT_POINT,
                 (unsigned long long)(free_b / (1024 * 1024)),
                 (unsigned long long)(total / (1024 * 1024)));
    } else if (sdcard_is_present()) {
        char fs[16], cname[16];
        uint64_t cap_mb = 0;
        sdcard_get_probe_info(fs, sizeof(fs), cname, sizeof(cname), &cap_mb);
        ESP_LOGW(TAG, "cartão SD presente (%s, %llu MB, formato=%s) aguardando FAT32",
                 cname, (unsigned long long)cap_mb, fs);
    } else {
        ESP_LOGW(TAG, "cartão SD ausente no slot");
    }

    net_start();
    mqtt_link_start();
    hub_init();
    clawd_iniciar();  // Clawd na tela inicial, reagindo aos agentes do Lumen

    tasks_init();
    alarms_init();
    weather_start();

    if (!disp) {
        troca_autoteste_boot(false, NULL);
    } else {
        bsp_display_lock(-1);
        lv_async_call(build_ui_async, NULL);
        bsp_display_unlock();
        troca_autoteste_boot(true, NULL);
    }

#ifdef CONFIG_APP_DEV_TOOLS
    harness_start(disp);
#endif
    xTaskCreate(vigia_tela_task, "vigia_tela", 3072, NULL, 1, NULL);
}
