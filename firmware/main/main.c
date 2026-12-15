// Interface principal 480x480 do firmware Programação (Clawd): descanso, estados,
// erros e navegação automática.
#include "ui_common.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
typedef enum { AI_OFF = 0, AI_TRANSCRIBING, AI_THINKING, AI_SPEAKING, AI_DONE, AI_ERROR } ai_state_t;
static inline ai_state_t ai_state(void) { return AI_OFF; }
static inline void ai_texts(char *h, size_t hn, char *a, size_t an) { if (hn) h[0] = 0; if (an) a[0] = 0; }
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
#include "extras.h"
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


#define AUTO_DONE_US  10000000LL
#define AUTO_ERROR_US 15000000LL
#define SIDE_BTN_GPIO GPIO_NUM_18
#define MIN_HOLD_MS   300

typedef enum {
    HOLD_NONE = 0,
    HOLD_BTN,
    HOLD_TOUCH,
} hold_src_t;

typedef enum {
    ERR_NONE = 0,
    ERR_WIFI,
    ERR_AI,
    ERR_LIMIT,
} err_kind_t;

typedef enum {
    VIEW_IDLE = 0,
    VIEW_LISTENING,
    VIEW_TRANSCRIBING,
    VIEW_THINKING,
    VIEW_SPEAKING,
    VIEW_TASK_ADDED,
    VIEW_REMINDER,
    VIEW_ERR_WIFI,
    VIEW_ERR_AI,
    VIEW_ERR_LIMIT,
} view_mode_t;

static const char *TAG = "main";

static bool s_has_pmu, s_has_audio, s_has_ai, s_has_sd;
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
static bool s_dismissed = false;
static bool s_err_wifi = false;
static err_kind_t s_err_kind = ERR_NONE;
static int64_t s_done_at_us = 0;
static int64_t s_last_idle_us = 0;
static ai_state_t s_last_ai = AI_OFF;
static audio_state_t s_last_audio = AUDIO_IDLE;
static view_mode_t s_last_view = (view_mode_t)-1;
static hold_src_t s_hold_src = HOLD_NONE;
static lv_indev_t *s_hold_indev = NULL;
static bool s_btn_armed = false, s_btn_down = false, s_btn_raw_prev = false;
static int64_t s_short_hold_us = 0;
static bool s_short_hint_shown = false;

static lv_obj_t *s_face;
static EXT_RAM_BSS_ATTR lv_obj_t *s_faixa_conversa, *s_wifi_btn;
static lv_obj_t *s_agentes_contagem_faixa = NULL;
static lv_obj_t *s_agentes_cnt_lbl[3] = {0};
static lv_obj_t *s_idle_view, *s_active_view, *s_task_view, *s_rem_view, *s_err_view;
static lv_obj_t *s_wifi, *s_batt, *s_clock, *s_date, *s_weather_lbl;
static lv_obj_t *s_act_badge, *s_act_show_bento_btn, *s_meter, *s_act_scroll, *s_act_body, *s_chat_scroll;
static lv_obj_t *s_act_back_btn, *s_act_mic_btn;
static lv_obj_t *s_task_added_title, *s_task_added_sub;
static lv_obj_t *s_rem_badge, *s_rem_time, *s_rem_title, *s_rem_sub;
static lv_obj_t *s_err_icon, *s_err_title, *s_err_msg, *s_err_btn1, *s_err_btn1_lbl, *s_err_btn2;

static bool s_chat_expanded = false;
static bool s_chat_dirty = true;
static bool s_chat_manual_open = false;
static lv_obj_t *s_dots, *s_hint_l, *s_hint_r;
// O Clawd ocupa a tela toda: a barra do topo, as dicas e os pontos só aparecem por alguns
// segundos depois de um toque (ou enquanto houver pedido pendente).
#define BARRA_VISIVEL_US (5LL * 1000 * 1000)
static lv_obj_t *s_barra;
static int64_t s_barra_ate_us;
static bool s_face_hold_active = false;
static int64_t s_face_hold_start_us = 0;
static lv_point_t s_face_hold_pt;
static lv_indev_t *s_face_hold_indev = NULL;

typedef enum { ALERT_NONE = 0, ALERT_TASK, ALERT_ALARM, ALERT_EVENT } alert_kind_t;
static alert_kind_t s_alert_kind = ALERT_NONE;

bool main_alarme_ativo(void)
{
    return s_alert_kind != ALERT_NONE;
}
static uint32_t s_alert_id = 0;
static char s_alert_hhmm[8] = "";
static char s_alert_title[96] = "";
static char s_alert_sub[64] = "";
static int64_t s_ev_adiado_ts = 0;      // evento adiado: volta a tocar nesta hora (so na placa)
static char s_ev_adiado_titulo[96] = "";
static int64_t s_alert_chime_us = 0;
static int s_alert_chimes = 0;
static time_t s_last_poll_s = 0;

static EXT_RAM_BSS_ATTR char s_heard[512], s_answer[2048], s_last_body[2048];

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

static void begin_hold_talk(hold_src_t src, lv_indev_t *indev)
{
    (void)indev;
    (void)src;
}

static bool any_touch_pressed(void)
{
    if (s_hold_indev && lv_indev_get_state(s_hold_indev) == LV_INDEV_STATE_PRESSED) {
        return true;
    }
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
                if (hub_pedido_pendente()) inicio_panico = esp_timer_get_time();
                else if (!wifi_ui_is_open()) {
                    ui_close_all_overlays();
                    begin_hold_talk(HOLD_BTN, NULL);
                }
            } else {
                inicio_panico = 0;
                ESP_LOGI(TAG, "GPIO18 solto");
            }
        }
        s_btn_raw_prev = raw_down;
    }

    if (raw_down && inicio_panico && esp_timer_get_time() - inicio_panico >= 3000000) {
        inicio_panico = 0;
        hub_panico();
    }
}

static void on_wifi(lv_event_t *e)
{
    (void)e;
    if (nav_gesture_consumed()) return;
    wifi_ui_open();
}

static void on_err_btn1_press(lv_event_t *e)
{
    (void)e;
    if (s_err_kind == ERR_AI) {
        begin_hold_talk(HOLD_TOUCH, lv_indev_active());
    }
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
        s_dismissed = true;
        LIMPAR_PREVIA();
        refresh_ui(NULL);
    }
}

static void on_err_btn2(lv_event_t *e)
{
    (void)e;
    s_err_wifi = false;
    s_dismissed = true;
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
        s_short_hint_shown = false;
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

        bool short_hint = (s_short_hold_us > 0 && (esp_timer_get_time() - s_short_hold_us) < 3500000LL);
        s_short_hint_shown = short_hint;
        if (s_weather_lbl) {
            if (short_hint) {
                lv_obj_set_style_text_color(s_weather_lbl, lv_color_hex(COL_AMBER), 0);
                lv_label_set_text(s_weather_lbl, "Segure enquanto fala e solte ao terminar");
            } else {
                char wsum[96];
                weather_summary_idle(wsum, sizeof(wsum));
                // Mantém a linha limpa no descanso: mostra apenas cidade + tempo atual se houver " · Am."
                char *am = strstr(wsum, " · Am.");
                if (am) *am = '\0';
                lv_obj_set_style_text_color(s_weather_lbl, lv_color_hex(COL_MUTED), 0);
                lv_label_set_text(s_weather_lbl, wsum);
            }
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

static void set_active_body(const char *txt, uint32_t color_hex, bool mode_changed, bool follow_end)
{
    if (!txt) txt = "";
    if (mode_changed || strcmp(s_last_body, txt) != 0) {
        strlcpy(s_last_body, txt, sizeof(s_last_body));
        lv_label_set_text(s_act_body, txt);
        if (mode_changed) {
            lv_obj_scroll_to_y(s_act_scroll, 0, LV_ANIM_OFF);
        } else if (follow_end) {
            lv_obj_update_layout(s_act_scroll);
            if (lv_obj_get_scroll_bottom(s_act_scroll) > 0) {
                lv_obj_scroll_to_y(s_act_scroll, LV_COORD_MAX, LV_ANIM_OFF);
            }
        }
    }
    static uint32_t s_body_cor = 0xFFFFFFFFu;
    if (color_hex != s_body_cor) {
        s_body_cor = color_hex;
        lv_obj_set_style_text_color(s_act_body, lv_color_hex(color_hex), 0);
    }
}

static view_mode_t resolve_view_mode(audio_state_t ast, ai_state_t st)
{
    (void)ast;
    (void)st;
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
    ai_state_t st = ai_state();

    if ((ast == AUDIO_RECORDING && s_last_audio != AUDIO_RECORDING) ||
        ((st == AI_TRANSCRIBING || st == AI_THINKING || st == AI_SPEAKING) && st != s_last_ai)) {
        s_dismissed = false;
        s_err_wifi = false;
        LIMPAR_PREVIA();
        if (ast == AUDIO_RECORDING || st == AI_TRANSCRIBING) {
            s_chat_expanded = false;
        }
        s_chat_dirty = true;
    }
    if (st != s_last_ai && (st == AI_DONE || st == AI_ERROR)) {
        audio_beep();
        s_done_at_us = now_us;
        s_dismissed = false;
        s_chat_dirty = true;
    }
    s_last_ai = st;
    s_last_audio = ast;

    if (MODO_PREVIA(UI_PREVIEW_NONE)) {
        if (s_err_wifi && net_connected()) {
            s_err_wifi = false;
        } else if (s_err_wifi && now_us - s_done_at_us >= AUTO_ERROR_US) {
            s_err_wifi = false;
        } else if (!s_dismissed && ast != AUDIO_RECORDING) {
            if (!s_chat_expanded && !s_chat_manual_open && st == AI_DONE && now_us - s_done_at_us >= AUTO_DONE_US) {
                s_dismissed = true;
            } else if (st == AI_ERROR && now_us - s_done_at_us >= AUTO_ERROR_US) {
                s_dismissed = true;
            }
        }
    }

    view_mode_t mode = resolve_view_mode(ast, st);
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
    bool is_task = (mode == VIEW_TASK_ADDED);
    bool is_rem = (mode == VIEW_REMINDER);
    bool is_act = (!is_idle && !is_err && !is_task && !is_rem);

    if (!is_act) {
        s_chat_expanded = false;
    }

    set_visible(s_idle_view, is_idle && !economico);
    set_visible(s_err_view, is_err);
    set_visible(s_face, false);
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

        bool want_short = (MODO_PREVIA(UI_PREVIEW_NONE) && s_short_hold_us > 0 && (now_us - s_short_hold_us) < 3500000LL);
        if (mode_changed || t == NULL || want_short != s_short_hint_shown || (now_us - s_last_idle_us) >= 900000LL) {
            s_last_idle_us = now_us;
            update_idle_widgets(MODO_PREVIA(UI_PREVIEW_IDLE));
        }
        return;
    }

    (void)mode_changed;
    (void)is_task;
    (void)is_rem;
    (void)is_act;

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
        const char *msg = "Não consegui falar com o servidor agora.";
        if (MODO_PREVIA(UI_PREVIEW_NONE)) {
            ai_texts(s_heard, sizeof(s_heard), s_answer, sizeof(s_answer));
            if (s_answer[0]) msg = s_answer;
        }
        set_text_if_changed(s_err_msg, msg);
        set_text_if_changed(s_err_btn1_lbl, "Segure p/ falar");
        lv_obj_set_pos(s_err_btn1, 40, 364);
        set_visible(s_err_btn2, true);
    } else {
        s_err_kind = ERR_LIMIT;
        set_text_if_changed(s_err_icon, LV_SYMBOL_WARNING);
        set_text_if_changed(s_err_title, "Limite atingido");
        const char *msg = "Limite da assinatura atingido. Tente mais tarde.";
        if (MODO_PREVIA(UI_PREVIEW_NONE)) {
            ai_texts(s_heard, sizeof(s_heard), s_answer, sizeof(s_answer));
            if (s_answer[0]) msg = s_answer;
        }
        set_text_if_changed(s_err_msg, msg);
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
    lv_obj_add_event_cb(s_err_btn1, on_err_btn1_press, LV_EVENT_PRESSED, NULL);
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

    s_has_audio = audio_start();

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
    extras_init();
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
