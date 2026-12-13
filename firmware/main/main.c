// Interface principal 480x480 estilo Segunda Mente: descanso, estados do assistente,
// erros e navegação automática, usando o rosto animado bento e a lista de tarefas.
#include "ui_common.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#if !defined(CONFIG_APP_TRABALHO) && !defined(CONFIG_APP_PROGRAMACAO)
#include "agenda_ui.h"
#include "ai.h"
#else
typedef enum { AI_OFF = 0, AI_TRANSCRIBING, AI_THINKING, AI_SPEAKING, AI_DONE, AI_ERROR } ai_state_t;
static inline ai_state_t ai_state(void) { return AI_OFF; }
static inline bool ai_ask(const int16_t *p, int n, int r) { (void)p; (void)n; (void)r; return false; }
static inline void ai_texts(char *h, size_t hn, char *a, size_t an) { if (hn) h[0] = 0; if (an) a[0] = 0; }
static inline bool ai_last_added_task(char *o, size_t n) { if (n) o[0] = 0; return false; }
static inline bool agenda_poll_due(int64_t t, char *s, size_t n, int64_t *o) { (void)t; (void)s; (void)n; (void)o; return false; }
#endif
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
#ifndef CONFIG_APP_TRABALHO
#include "historico_agentes.h"
#include "hub.h"
#include "mqtt_link.h"
#include "clawd.h"
#else
static inline void hub_init(void) {}
static inline void hub_tick_lvgl(void) {}
static inline void hub_panico(void) {}
static inline bool hub_pedido_pendente(void) { return false; }
static inline bool hub_alert_active(void) { return false; }
static inline bool hub_animacao_ativa(void) { return false; }
static inline bool hub_contar_trabalhando(unsigned c[3]) { (void)c; return false; }
static inline lv_obj_t *hub_faixa_agentes(lv_obj_t *p, int x, int y, int w) { (void)p; (void)x; (void)y; (void)w; return NULL; }
static inline void hub_atualizar_faixa(lv_obj_t *f) { (void)f; }
#endif
#ifndef CONFIG_APP_PROGRAMACAO
#include "orbit.h"
#endif
#include "produto.h"
#include "memory.h"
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
#ifndef CONFIG_APP_PROGRAMACAO
#include "trabalho_ui.h"
#else
static inline bool trabalho_ui_is_open(void) { return false; }
#endif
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
#ifdef CONFIG_APP_PROGRAMACAO
// O Clawd ocupa a tela toda: a barra do topo, as dicas e os pontos só aparecem por alguns
// segundos depois de um toque (ou enquanto houver pedido pendente).
#define BARRA_VISIVEL_US (5LL * 1000 * 1000)
static lv_obj_t *s_barra;
static int64_t s_barra_ate_us;
#endif
static bool s_face_hold_active = false;
static int64_t s_face_hold_start_us = 0;
static lv_point_t s_face_hold_pt;
static lv_indev_t *s_face_hold_indev = NULL;
static EXT_RAM_BSS_ATTR memory_turn_t s_chat_turns[8];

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

#ifndef CONFIG_APP_PROGRAMACAO
static void on_recorded(const int16_t *pcm, int samples, int rate)
{
    // O toque mínimo conta só o tempo segurado, sem o pré-roll que vem no começo do buffer.
    int held = samples - audio_preroll_samples();
    int ms = (rate > 0 && held > 0) ? (int)((int64_t)held * 1000 / rate) : 0;
    if (ms < MIN_HOLD_MS) {
        s_short_hold_us = esp_timer_get_time();
        ESP_LOGI(TAG, "toque curto (%d ms): segure enquanto fala", ms);
        return;
    }
    ESP_LOGI(TAG, "fala gravada (%d ms): enviando para IA", ms);
    ai_ask(pcm, samples, rate);
}
#endif

static void begin_hold_talk(hold_src_t src, lv_indev_t *indev)
{
#ifdef CONFIG_APP_PROGRAMACAO
    (void)indev;
    (void)src;
#else
    if (!s_has_ai || !s_has_audio || s_hold_src != HOLD_NONE) return;
    ai_state_t ast_ai = ai_state();
    if (s_has_ai && (ast_ai == AI_TRANSCRIBING || ast_ai == AI_THINKING || ast_ai == AI_SPEAKING)) {
        return;
    }
    if (s_has_ai && !net_connected()) {
        s_err_wifi = true;
        s_err_kind = ERR_WIFI;
        s_done_at_us = esp_timer_get_time();
        LIMPAR_PREVIA();
        refresh_ui(NULL);
        return;
    }
    if (src == HOLD_TOUCH && indev != NULL) {
        lv_indev_wait_release(indev);
    }
    if (audio_record_start(s_has_ai ? on_recorded : NULL)) {
        s_hold_src = src;
        s_hold_indev = indev;
        s_err_wifi = false;
        s_dismissed = false;
        LIMPAR_PREVIA();
        s_short_hold_us = 0;
        refresh_ui(NULL);
    }
#endif
}

#ifndef CONFIG_APP_PROGRAMACAO
static void end_hold_talk(void)
{
    s_hold_src = HOLD_NONE;
    s_hold_indev = NULL;
    audio_record_stop();
}
#endif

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

#ifndef CONFIG_APP_PROGRAMACAO
static void on_rem_snooze(lv_event_t *e);
#endif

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
#ifndef CONFIG_APP_PROGRAMACAO
                if (s_alert_kind != ALERT_NONE) {
                    on_rem_snooze(NULL);
                    return;
                }
#endif
                if (trabalho_ui_is_open()) return;  // no Trabalho o lateral troca de página
                if (descanso_eco_acordar()) return;
                if (hub_pedido_pendente()) inicio_panico = esp_timer_get_time();
                else if (!wifi_ui_is_open()) {
                    ui_close_all_overlays();
                    begin_hold_talk(HOLD_BTN, NULL);
                }
            } else {
                inicio_panico = 0;
                ESP_LOGI(TAG, "GPIO18 solto");
#ifndef CONFIG_APP_PROGRAMACAO
                if (s_hold_src == HOLD_BTN) {
                    end_hold_talk();
                }
#endif
            }
        }
        s_btn_raw_prev = raw_down;
    }

    if (raw_down && inicio_panico && esp_timer_get_time() - inicio_panico >= 3000000) {
        inicio_panico = 0;
        hub_panico();
    }

#ifndef CONFIG_APP_PROGRAMACAO
    if (s_hold_src == HOLD_TOUCH && !any_touch_pressed()) {
        ESP_LOGI(TAG, "toque solto");
        end_hold_talk();
    }

    if (s_hold_src != HOLD_NONE && audio_state() != AUDIO_RECORDING) {
        s_hold_src = HOLD_NONE;
        s_hold_indev = NULL;
    }

    // Segurar 2 segundos no Bento na tela inicial abre a tela de conversa
    if (s_face_hold_active) {
        if (s_last_view != VIEW_IDLE || !any_touch_pressed()) {
            s_face_hold_active = false;
            s_face_hold_indev = NULL;
        } else {
            if (s_face_hold_indev) {
                lv_point_t cur;
                lv_indev_get_point(s_face_hold_indev, &cur);
                if (abs(cur.x - s_face_hold_pt.x) > 35 || abs(cur.y - s_face_hold_pt.y) > 35) {
                    s_face_hold_active = false;
                    s_face_hold_indev = NULL;
                }
            }
            if (s_face_hold_active && (esp_timer_get_time() - s_face_hold_start_us) >= 2000000LL) {
                s_face_hold_active = false;
                s_face_hold_indev = NULL;
                nav_mark_consumed();
                s_chat_manual_open = true;
                s_chat_expanded = false;
                s_chat_dirty = true;
                s_dismissed = false;
                LIMPAR_PREVIA();
                s_done_at_us = esp_timer_get_time();
                audio_beep();
                ESP_LOGI(TAG, "hold 2s no Bento: abrindo conversa");
            }
        }
    }
#endif
}

static void on_wifi(lv_event_t *e)
{
    (void)e;
    if (nav_gesture_consumed()) return;
    wifi_ui_open();
}

#ifndef CONFIG_APP_PROGRAMACAO
// So o rosto trata o toque aqui: pressao de 2 s abre a Conversa. Os gestos de
// deslize da v2 sao detectados em nav.c.
static void on_idle_touch(lv_event_t *e)
{
    if (s_last_view != VIEW_IDLE) return;
    lv_indev_t *indev = lv_indev_active();
    if (!indev) return;
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED) {
        lv_point_t pt;
        lv_indev_get_point(indev, &pt);
        s_face_hold_active = true;
        s_face_hold_start_us = esp_timer_get_time();
        s_face_hold_pt = pt;
        s_face_hold_indev = indev;
    } else if (code == LV_EVENT_RELEASED) {
        s_face_hold_active = false;
        s_face_hold_indev = NULL;
    }
}

static void on_talk_press(lv_event_t *e)
{
    (void)e;
    begin_hold_talk(HOLD_TOUCH, lv_indev_active());
}

static void on_face_click(lv_event_t *e)
{
    (void)e;
    if (nav_gesture_consumed()) return;
    if (s_last_view == VIEW_IDLE) {
        bento_showcase_open(&font_inter_24, &font_inter_20);
    } else if (s_chat_expanded) {
        s_chat_expanded = false;
        refresh_ui(NULL);
    }
}

static void on_act_text_click(lv_event_t *e)
{
    (void)e;
    if (s_last_view == VIEW_SPEAKING || s_last_view == VIEW_THINKING) {
        s_chat_expanded = true;
        s_chat_dirty = true;
        s_done_at_us = esp_timer_get_time();
        refresh_ui(NULL);
    }
}

static void on_act_show_bento(lv_event_t *e)
{
    (void)e;
    s_chat_expanded = false;
    s_done_at_us = esp_timer_get_time();
    refresh_ui(NULL);
}

static void on_act_scroll(lv_event_t *e)
{
    (void)e;
    if (ai_state() == AI_DONE) {
        s_done_at_us = esp_timer_get_time();
    }
}

static void on_act_foot(lv_event_t *e)
{
    (void)e;
    if (MODO_PREVIA(UI_PREVIEW_NONE) &&
        (audio_state() == AUDIO_RECORDING || ai_state() == AI_SPEAKING)) {
        return;
    }
    s_chat_expanded = false;
    s_chat_manual_open = false;
    s_dismissed = true;
    LIMPAR_PREVIA();
    refresh_ui(NULL);
}
#endif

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

#ifndef CONFIG_APP_PROGRAMACAO
static void on_task_added_view(lv_event_t *e)
{
    (void)e;
    s_dismissed = true;
    LIMPAR_PREVIA();
    refresh_ui(NULL);
    tasks_ui_open();
}

static void on_task_added_close(lv_event_t *e)
{
    (void)e;
    s_dismissed = true;
    LIMPAR_PREVIA();
    refresh_ui(NULL);
}
#endif

#ifdef CONFIG_APP_PROGRAMACAO
static void on_sala_toque(lv_event_t *e)
{
    (void)e;
    if (nav_gesture_consumed()) return;
    s_barra_ate_us = esp_timer_get_time() + BARRA_VISIVEL_US;
    refresh_ui(NULL);
}
#endif

static void on_agentes_tap(lv_event_t *e)
{
    (void)e;
    if (nav_gesture_consumed()) return;
    nav_goto(NAV_AGENTES);
}

static bool nav_idle_provider(void) { return s_last_view == VIEW_IDLE; }

#ifndef CONFIG_APP_PROGRAMACAO
static void on_rem_snooze(lv_event_t *e)
{
    (void)e;
    if (MODO_PREVIA(UI_PREVIEW_REMINDER)) {
        LIMPAR_PREVIA();
    } else if (s_alert_kind == ALERT_TASK) {
        tasks_snooze(s_alert_id, 600);
    } else if (s_alert_kind == ALERT_ALARM) {
        bool limite = false;
        alarms_snooze_occurrence(s_alert_id, &limite);  // no limite, silencia e preserva as próximas
    } else if (s_alert_kind == ALERT_EVENT) {
        s_ev_adiado_ts = (int64_t)time(NULL) + 600;
        strlcpy(s_ev_adiado_titulo, s_alert_title, sizeof(s_ev_adiado_titulo));
    }
    s_alert_kind = ALERT_NONE;
#ifdef CONFIG_APP_TRABALHO
    trabalho_ui_ocultar(false);
#endif
    refresh_ui(NULL);
}

static void on_rem_done(lv_event_t *e)
{
    (void)e;
    if (MODO_PREVIA(UI_PREVIEW_REMINDER)) {
        LIMPAR_PREVIA();
    } else if (s_alert_kind == ALERT_TASK) {
        tasks_complete_id(s_alert_id);
    } else if (s_alert_kind == ALERT_ALARM) {
        alarms_complete_id(s_alert_id);
    }
    s_alert_kind = ALERT_NONE;
#ifdef CONFIG_APP_TRABALHO
    trabalho_ui_ocultar(false);
#endif
    refresh_ui(NULL);
}

static void tocar_aviso(alert_kind_t kind)
{
    switch (kind) {
    case ALERT_ALARM: audio_play_category(AUDIO_CAT_ALARMES); break;
    case ALERT_TASK: audio_play_category(AUDIO_CAT_TAREFAS); break;
    case ALERT_EVENT: audio_play_category(AUDIO_CAT_AGENDA); break;
    default: audio_chime(); break;
    }
}

static void abrir_aviso(alert_kind_t kind, uint32_t id, int64_t now_us)
{
    s_alert_kind = kind;
    s_alert_id = id;
    s_alert_chimes = 1;
    s_alert_chime_us = now_us;
    s_dismissed = false;
    ui_close_all_overlays();  // o alerta fica na raiz: nada da faixa ou de Ajustes pode cobri-lo
    tocar_aviso(kind);
}

static void poll_alerts_1s(int64_t now_us)
{
    if (s_alert_kind != ALERT_NONE) {
        // Repete continuamente a cada 1.8s até o usuário apertar Parar ou Adiar (teto de segurança ~5 min)
        if (s_alert_chimes < 160 && audio_state() == AUDIO_IDLE &&
            (now_us - s_alert_chime_us) >= 1800000LL) {
            s_alert_chimes++;
            s_alert_chime_us = now_us;
            tocar_aviso(s_alert_kind);
        }
        return;
    }
    time_t now_s = time(NULL);
    if (now_s == s_last_poll_s) return;
    s_last_poll_s = now_s;

    if (now_s <= 1700000000 || !MODO_PREVIA(UI_PREVIEW_NONE) ||
        audio_state() != AUDIO_IDLE || wifi_ui_is_open() ||
        hub_alert_active() || notif_ui_is_open() || hub_animacao_ativa()) {
        return;
    }

    // Ordem quando vencem juntos: alarme, tarefa, evento (um de cada vez)
    uint32_t aid = 0;
    char alabel[96] = "";
    char arep[64] = "";
    int64_t awhen = 0;
    if (alarms_take_missed(&aid, alabel, sizeof(alabel), &awhen)) {
        time_t wts = (time_t)awhen;
        struct tm tm;
        localtime_r(&wts, &tm);
        snprintf(s_alert_hhmm, sizeof(s_alert_hhmm), "%02d:%02d", tm.tm_hour, tm.tm_min);
        strlcpy(s_alert_title, alabel, sizeof(s_alert_title));
        snprintf(s_alert_sub, sizeof(s_alert_sub), "Passou às %s, com o Bento desligado", s_alert_hhmm);
        abrir_aviso(ALERT_ALARM, aid, now_us);
        return;
    }
    if (alarms_poll_due(now_s, &aid, alabel, sizeof(alabel), arep, sizeof(arep))) {
        struct tm tm;
        localtime_r(&now_s, &tm);
        snprintf(s_alert_hhmm, sizeof(s_alert_hhmm), "%02d:%02d", tm.tm_hour, tm.tm_min);
        strlcpy(s_alert_title, alabel, sizeof(s_alert_title));
        strlcpy(s_alert_sub, arep, sizeof(s_alert_sub));
        abrir_aviso(ALERT_ALARM, aid, now_us);
        return;
    }

    uint32_t tid = 0;
    int64_t tdue = 0;
    bool missed = false;
    char ttitle[96] = "";
    if (tasks_poll_due((int64_t)now_s, &tid, ttitle, sizeof(ttitle), &tdue, &missed)) {
        time_t dts = (time_t)tdue;
        struct tm tm;
        localtime_r(&dts, &tm);
        snprintf(s_alert_hhmm, sizeof(s_alert_hhmm), "%02d:%02d", tm.tm_hour, tm.tm_min);
        strlcpy(s_alert_title, ttitle, sizeof(s_alert_title));
        if (missed) {
            snprintf(s_alert_sub, sizeof(s_alert_sub), "Perdido às %s", s_alert_hhmm);
        } else {
            strlcpy(s_alert_sub, "Agora", sizeof(s_alert_sub));
        }
        abrir_aviso(ALERT_TASK, tid, now_us);
        return;
    }

    if (s_ev_adiado_ts > 0 && (int64_t)now_s >= s_ev_adiado_ts) {
        s_ev_adiado_ts = 0;
        struct tm tm;
        localtime_r(&now_s, &tm);
        snprintf(s_alert_hhmm, sizeof(s_alert_hhmm), "%02d:%02d", tm.tm_hour, tm.tm_min);
        strlcpy(s_alert_title, s_ev_adiado_titulo, sizeof(s_alert_title));
        strlcpy(s_alert_sub, "Adiado", sizeof(s_alert_sub));
        abrir_aviso(ALERT_EVENT, 0, now_us);
        return;
    }

    char etitle[96] = "";
    int64_t eocc = 0;
    if (agenda_poll_due((int64_t)now_s, etitle, sizeof(etitle), &eocc)) {
        time_t ots = (time_t)eocc;
        struct tm tm;
        localtime_r(&ots, &tm);
        snprintf(s_alert_hhmm, sizeof(s_alert_hhmm), "%02d:%02d", tm.tm_hour, tm.tm_min);
        strlcpy(s_alert_title, etitle, sizeof(s_alert_title));
        strlcpy(s_alert_sub, eocc > (int64_t)now_s ? "Em breve" : "Agora", sizeof(s_alert_sub));
        abrir_aviso(ALERT_EVENT, 0, now_us);
    }
}

static void add_chat_bubble(const char *text, bool is_user)
{
    if (!text || !text[0] || !s_chat_scroll) return;

    lv_obj_t *row = lv_obj_create(s_chat_scroll);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, 436, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, is_user ? LV_FLEX_ALIGN_END : LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *bubble = lv_obj_create(row);
    lv_obj_remove_style_all(bubble);
    lv_obj_set_size(bubble, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_max_width(bubble, 368, 0);
    lv_obj_set_style_radius(bubble, 16, 0);
    lv_obj_set_style_bg_color(bubble, lv_color_hex(is_user ? 0x1A1816 : 0x141311), 0);
    lv_obj_set_style_bg_opa(bubble, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(bubble, 1, 0);
    lv_obj_set_style_border_color(bubble, lv_color_hex(0x2E2C29), 0);
    lv_obj_set_style_pad_ver(bubble, 11, 0);
    lv_obj_set_style_pad_hor(bubble, 15, 0);

    lv_obj_t *lbl = ui_label(bubble, &font_inter_20, COL_IVORY, NULL);
    lv_label_set_text(lbl, text);
    lv_obj_set_style_max_width(lbl, 336, 0);
    lv_label_set_long_mode(lbl, LV_LABEL_LONG_MODE_WRAP);
}

static void rebuild_chat_bubbles(void)
{
    if (!s_chat_scroll) return;
    lv_obj_clean(s_chat_scroll);

    if (MODO_PREVIA(UI_PREVIEW_SPEAKING)) {
        add_chat_bubble("Meu número da sorte é 13.", true);
        add_chat_bubble("Anotei o número 13.", false);
        add_chat_bubble("Me lembra amanhã às 09:00?\nE o que você guardou sobre mim?", true);
        add_chat_bubble("Você me disse que seu número da sorte é 13. Anotei também o lembrete para amanhã às 09:00 e deixei tudo salvo na memória da placa.", false);
    } else {
        int n = memory_get_recent_turns(s_chat_turns, 8);
        for (int i = 0; i < n; ++i) {
            add_chat_bubble(s_chat_turns[i].user, true);
            add_chat_bubble(s_chat_turns[i].assistant, false);
        }
        ai_texts(s_heard, sizeof(s_heard), s_answer, sizeof(s_answer));
        bool last_matches = (n > 0 && s_answer[0] &&
                             strncmp(s_chat_turns[n - 1].assistant, s_answer, 40) == 0);
        if (!last_matches) {
            if (s_heard[0]) add_chat_bubble(s_heard, true);
            if (s_answer[0]) add_chat_bubble(s_answer, false);
        }
    }

    lv_obj_update_layout(s_chat_scroll);
    lv_obj_scroll_to_y(s_chat_scroll, LV_COORD_MAX, LV_ANIM_OFF);
    s_chat_dirty = false;
}
#endif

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
        lv_label_set_text(s_wifi, LV_SYMBOL_WIFI);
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

        lv_label_set_text(s_wifi, net_connected() ? LV_SYMBOL_WIFI : "");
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
#ifdef CONFIG_APP_PROGRAMACAO
    (void)ast;
    (void)st;
#ifdef CONFIG_APP_DEV_TOOLS
    if (s_preview == UI_PREVIEW_ERR_WIFI) return VIEW_ERR_WIFI;
    if (s_preview == UI_PREVIEW_ERR_AI) return VIEW_ERR_AI;
    if (s_preview == UI_PREVIEW_ERR_LIMIT) return VIEW_ERR_LIMIT;
#endif
    if (s_err_wifi) return VIEW_ERR_WIFI;
    return VIEW_IDLE;
#else
#ifdef CONFIG_APP_DEV_TOOLS
    switch (s_preview) {
    case UI_PREVIEW_IDLE:      return VIEW_IDLE;
    case UI_PREVIEW_LISTENING: return VIEW_LISTENING;
    case UI_PREVIEW_THINKING:  return VIEW_THINKING;
    case UI_PREVIEW_SPEAKING:  return VIEW_SPEAKING;
    case UI_PREVIEW_ERR_WIFI:   return VIEW_ERR_WIFI;
    case UI_PREVIEW_ERR_AI:     return VIEW_ERR_AI;
    case UI_PREVIEW_ERR_LIMIT:  return VIEW_ERR_LIMIT;
    case UI_PREVIEW_TASK_ADDED: return VIEW_TASK_ADDED;
    case UI_PREVIEW_REMINDER:   return VIEW_REMINDER;
    default: break;
    }

#endif

    if (s_err_wifi) return VIEW_ERR_WIFI;
    if (ast == AUDIO_RECORDING) return VIEW_LISTENING;
    if (s_alert_kind != ALERT_NONE) return VIEW_REMINDER;
    if (st == AI_TRANSCRIBING) return VIEW_TRANSCRIBING;
    if (st == AI_THINKING) return VIEW_THINKING;
    if (st == AI_SPEAKING) return VIEW_SPEAKING;
    if (st == AI_DONE && !s_dismissed) {
        char added[96];
        if (ai_last_added_task(added, sizeof(added))) return VIEW_TASK_ADDED;
        return VIEW_SPEAKING;
    }
    if (st == AI_ERROR && !s_dismissed) {
        ai_texts(s_heard, sizeof(s_heard), s_answer, sizeof(s_answer));
        if (strstr(s_answer, "Limite") || strstr(s_answer, "limite")) {
            return VIEW_ERR_LIMIT;
        }
        return VIEW_ERR_AI;
    }
    if (s_chat_manual_open) return VIEW_SPEAKING;
    return VIEW_IDLE;
#endif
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
#ifndef CONFIG_APP_TRABALHO
            hub_preview_agentes(0);
#endif
        }
#endif
        poll_hold_inputs();
#ifndef CONFIG_APP_PROGRAMACAO
        poll_alerts_1s(now_us);
#endif
        hub_tick_lvgl();
        notif_ui_tick_lvgl();
    }
#if !defined(CONFIG_APP_TRABALHO) && !defined(CONFIG_APP_PROGRAMACAO)
    tasks_ui_refresh_if_dirty();
    agenda_ui_refresh_if_dirty();  // mudanças do MQTT só marcam; o redesenho é aqui, na tarefa do LVGL
#elif defined(CONFIG_APP_TRABALHO)
    tasks_ui_refresh_if_dirty();
#endif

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
#ifndef CONFIG_APP_PROGRAMACAO
    set_visible(s_active_view, is_act);
    set_visible(s_task_view, is_task);
    set_visible(s_rem_view, is_rem);
#endif
    set_visible(s_err_view, is_err);
#if defined(CONFIG_APP_PROGRAMACAO) || defined(CONFIG_APP_TRABALHO)
    set_visible(s_face, false);
#else
    set_visible(s_face, !economico && !is_err && !is_task && !is_rem);
#endif
#ifdef CONFIG_APP_PROGRAMACAO
    bool barra = esp_timer_get_time() < s_barra_ate_us || hub_pedido_pendente();
    set_visible(s_barra, barra);
    set_visible(s_hint_l, is_idle && !economico && barra);
    set_visible(s_hint_r, false);  // nada à direita do Clawd
    set_visible(s_dots, is_idle && !economico && barra);
#else
    set_visible(s_hint_l, is_idle && !economico);
    set_visible(s_hint_r, is_idle && !economico);
    set_visible(s_dots, is_idle && !economico);
#endif
#ifndef CONFIG_APP_PROGRAMACAO
    set_visible(s_act_back_btn, is_act);
    set_visible(s_act_mic_btn, is_act && s_has_audio && s_has_ai);
#endif

    if (economico) return;
    if (is_idle) {
#ifdef CONFIG_APP_TRABALHO
        if (trabalho_ui_is_open()) return;
#endif
#if !defined(CONFIG_APP_PROGRAMACAO) && !defined(CONFIG_APP_TRABALHO)
        bento_face_set_compact(false);
        lv_obj_set_pos(s_face, 0, 180);
#endif
        // d02: pedido pendente (P2) acende a dica da esquerda em ambar.
        static int8_t s_hint_amber = -1;
        int8_t amber = hub_pedido_pendente() ? 1 : 0;
        if (amber != s_hint_amber) {
            s_hint_amber = amber;
            lv_obj_set_style_bg_color(s_hint_l, lv_color_hex(amber ? COL_AMBER : COL_MUTED), 0);
        }
#if !defined(CONFIG_APP_PROGRAMACAO) && !defined(CONFIG_APP_TRABALHO)
        bool holding_face = (s_face_hold_active && (now_us - s_face_hold_start_us) >= 300000LL);
        bento_face_set_state(holding_face ? BENTO_FACE_LISTENING : BENTO_FACE_CALM, holding_face ? 40 : 0);
#endif

        bool want_short = (MODO_PREVIA(UI_PREVIEW_NONE) && s_short_hold_us > 0 && (now_us - s_short_hold_us) < 3500000LL);
        if (mode_changed || t == NULL || want_short != s_short_hint_shown || (now_us - s_last_idle_us) >= 900000LL) {
            s_last_idle_us = now_us;
            update_idle_widgets(MODO_PREVIA(UI_PREVIEW_IDLE));
        }
        return;
    }

#ifndef CONFIG_APP_PROGRAMACAO
    if (is_act) {
        if (!s_active_view || !s_face) return;
        bool allow_expand = (mode == VIEW_SPEAKING || mode == VIEW_THINKING);
        if (allow_expand && s_faixa_conversa) {
            int fx = (mode == VIEW_THINKING) ? 148 : 110;
            int fw = (mode == VIEW_THINKING) ? 144 : 180;
            if (lv_obj_get_x(s_faixa_conversa) != fx) lv_obj_set_x(s_faixa_conversa, fx);
            if (lv_obj_get_width(s_faixa_conversa) != fw) lv_obj_set_width(s_faixa_conversa, fw);
            hub_atualizar_faixa(s_faixa_conversa);
        } else if (s_faixa_conversa) {
            lv_obj_set_hidden(s_faixa_conversa, true);
        }
        if (!allow_expand) s_chat_expanded = false;

        set_visible(s_act_show_bento_btn, s_chat_expanded);
        set_visible(s_chat_scroll, s_chat_expanded);
        set_visible(s_act_scroll, !s_chat_expanded);

        if (s_chat_expanded) {
            bento_face_set_compact(true);
            lv_obj_set_pos(s_face, 130, 392);
            set_visible(s_meter, false);
            set_text_if_changed(s_act_badge, "Bento");
            bool mouth_anim = (MODO_PREVIA(UI_PREVIEW_SPEAKING)) || (st == AI_SPEAKING);
            bento_face_set_state(mouth_anim ? BENTO_FACE_SPEAKING : BENTO_FACE_CALM, 0);
            if (s_chat_dirty || mode_changed) {
                rebuild_chat_bubbles();
            }
            return;
        }

        bento_face_set_compact(false);
        lv_obj_set_pos(s_face, 0, 224);

        if (mode == VIEW_LISTENING) {
            int lvl = (MODO_PREVIA(UI_PREVIEW_LISTENING)) ? 62 : audio_level();
            int ms = (MODO_PREVIA(UI_PREVIEW_LISTENING)) ? 1400 : audio_record_ms();
            bento_face_set_state(BENTO_FACE_LISTENING, lvl);
            set_text_if_changed(s_act_badge, "Ouvindo");
            set_visible(s_meter, true);
            lv_bar_set_value(s_meter, lvl, LV_ANIM_OFF);
            lv_obj_set_pos(s_act_scroll, 26, 82);
            lv_obj_set_size(s_act_scroll, 428, 136);
            char sec[48];
            snprintf(sec, sizeof(sec), "Solte para enviar · %d.%d s", ms / 1000, (ms % 1000) / 100);
            set_active_body(sec, COL_MUTED, mode_changed, false);
        } else if (mode == VIEW_TRANSCRIBING) {
            bento_face_set_state(BENTO_FACE_THINKING, 0);
            set_text_if_changed(s_act_badge, "Transcrevendo");
            set_visible(s_meter, false);
            lv_obj_set_pos(s_act_scroll, 26, 56);
            lv_obj_set_size(s_act_scroll, 428, 168);
            set_active_body("Entendendo o que você disse...", COL_MUTED, mode_changed, false);
        } else if (mode == VIEW_THINKING) {
            bento_face_set_state(BENTO_FACE_THINKING, 0);
            set_text_if_changed(s_act_badge, "Pensando");
            set_visible(s_meter, false);
            lv_obj_set_pos(s_act_scroll, 26, 56);
            lv_obj_set_size(s_act_scroll, 428, 168);
            const char *q = NULL;
            if (MODO_PREVIA(UI_PREVIEW_THINKING)) {
                q = "Qual é a previsão do tempo hoje?";
            } else {
                ai_texts(s_heard, sizeof(s_heard), s_answer, sizeof(s_answer));
                q = s_heard[0] ? s_heard : "Pensando na resposta...";
            }
            set_active_body(q, COL_MUTED, mode_changed, false);
        } else {
            bool mouth_anim = (MODO_PREVIA(UI_PREVIEW_SPEAKING)) || (st == AI_SPEAKING) ||
                              (st == AI_DONE && (now_us - s_done_at_us) < 600000LL);
            bento_face_set_state(mouth_anim ? BENTO_FACE_SPEAKING : BENTO_FACE_CALM, 0);
            set_text_if_changed(s_act_badge, "Bento");
            set_visible(s_meter, false);
            lv_obj_set_pos(s_act_scroll, 26, 56);
            lv_obj_set_size(s_act_scroll, 428, 168);
            const char *ans = NULL;
            if (MODO_PREVIA(UI_PREVIEW_SPEAKING)) {
                ans = "Você me disse que seu número da sorte é 13. Anotei também o lembrete para amanhã às 09:00 e deixei tudo salvo na memória da placa.";
            } else {
                ai_texts(s_heard, sizeof(s_heard), s_answer, sizeof(s_answer));
                ans = s_answer[0] ? s_answer : "Olá! Segure o microfone ou o botão lateral para conversar. Toque aqui para ver o histórico.";
            }
            set_active_body(ans, COL_IVORY, mode_changed, st == AI_SPEAKING);
        }
        return;
    }

    if (is_task) {
        if (!s_task_view) return;
        if (MODO_PREVIA(UI_PREVIEW_TASK_ADDED)) {
            set_text_if_changed(s_task_added_title, "Comprar leite");
            set_text_if_changed(s_task_added_sub, "Adicionada à lista de tarefas");
        } else {
            char added[96];
            ai_last_added_task(added, sizeof(added));
            ai_texts(s_heard, sizeof(s_heard), s_answer, sizeof(s_answer));
            set_text_if_changed(s_task_added_title, added[0] ? added : "Tarefa");
            set_text_if_changed(s_task_added_sub, s_answer[0] ? s_answer : "Adicionada à lista de tarefas");
        }
        return;
    }

    if (is_rem) {
        if (MODO_PREVIA(UI_PREVIEW_REMINDER)) {
            set_text_if_changed(s_rem_badge, LV_SYMBOL_BELL " Lembrete");
            set_text_if_changed(s_rem_time, "15:00");
            set_text_if_changed(s_rem_title, "Tomar remédio");
            set_text_if_changed(s_rem_sub, "Todos os dias");
        } else {
            set_text_if_changed(s_rem_badge, s_alert_kind == ALERT_ALARM   ? LV_SYMBOL_BELL " Alarme"
                                             : s_alert_kind == ALERT_EVENT ? LV_SYMBOL_BELL " Evento"
                                                                           : LV_SYMBOL_BELL " Lembrete");
            set_text_if_changed(s_rem_time, s_alert_hhmm);
            set_text_if_changed(s_rem_title, s_alert_title);
            set_text_if_changed(s_rem_sub, s_alert_sub);
        }
        return;
    }
#else
    (void)mode_changed;
    (void)is_task;
    (void)is_rem;
    (void)is_act;
#endif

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

    // Esquerda: ícone de Wi-Fi (toque abre as redes).
    s_wifi_btn = lv_button_create(s_idle_view);
    lv_obj_remove_style_all(s_wifi_btn);
#ifdef CONFIG_APP_PROGRAMACAO
    lv_obj_set_size(s_wifi_btn, 112, 60);
    lv_obj_set_pos(s_wifi_btn, 0, 0);
    lv_obj_set_ext_click_area(s_wifi_btn, 10);
    lv_obj_add_event_cb(s_wifi_btn, on_wifi, LV_EVENT_CLICKED, NULL);
    s_wifi = ui_label(s_wifi_btn, &font_inter_20, COL_MUTED, NULL);
    lv_obj_set_pos(s_wifi, 24, 16);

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
#else
    lv_obj_set_size(s_wifi_btn, 128, 80);
    lv_obj_set_pos(s_wifi_btn, 0, 0);
    lv_obj_add_event_cb(s_wifi_btn, on_wifi, LV_EVENT_CLICKED, NULL);
    s_wifi = ui_label(s_wifi_btn, &font_inter_20, COL_MUTED, NULL);
    lv_obj_set_pos(s_wifi, 24, 24);

    // Direita: números de agentes em atividade nas cores da marca + porcentagem da bateria.
    // Claude em âmbar (0xD97757), Codex em violeta (0xA855F7) e Antigravity em verde (0x3FB950)
    s_batt = ui_label(s_idle_view, &font_inter_20, COL_MUTED, NULL);
    lv_obj_align(s_batt, LV_ALIGN_TOP_RIGHT, -24, 24);

    s_agentes_contagem_faixa = lv_obj_create(s_idle_view);
    lv_obj_remove_style_all(s_agentes_contagem_faixa);
    lv_obj_set_size(s_agentes_contagem_faixa, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s_agentes_contagem_faixa, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(s_agentes_contagem_faixa, 8, 0);
    lv_obj_align(s_agentes_contagem_faixa, LV_ALIGN_TOP_RIGHT, -96, 24);
    lv_obj_add_flag(s_agentes_contagem_faixa, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_agentes_contagem_faixa, on_agentes_tap, LV_EVENT_CLICKED, NULL);

    static const uint32_t cores_marca[3] = {0xD97757, 0xA855F7, 0x3FB950};
    for (int i = 0; i < 3; i++) {
        s_agentes_cnt_lbl[i] = ui_label(s_agentes_contagem_faixa, &font_inter_20, cores_marca[i], "");
    }
    lv_obj_set_hidden(s_agentes_contagem_faixa, true);

    // Hora sem alvo de toque.
    s_clock = ui_label(s_idle_view, &font_inter_80, COL_IVORY, NULL);
    lv_obj_set_size(s_clock, 480, 70);
    lv_obj_set_style_text_align(s_clock, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(s_clock, 0, 54);

    s_date = ui_label(s_idle_view, &font_inter_20, COL_MUTED, NULL);
    lv_obj_set_size(s_date, 480, 26);
    lv_obj_set_style_text_align(s_date, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(s_date, 0, 132);

    s_weather_lbl = ui_label(s_idle_view, &font_inter_20, COL_MUTED, NULL);
    lv_obj_set_size(s_weather_lbl, 432, 26);
    lv_label_set_long_mode(s_weather_lbl, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_align(s_weather_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(s_weather_lbl, 24, 160);
#endif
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

#ifndef CONFIG_APP_PROGRAMACAO
static void build_active_view(lv_obj_t *scr)
{
    s_active_view = make_view(scr);

    s_faixa_conversa = hub_faixa_agentes(s_active_view, 110, 12, 180);
    s_act_badge = ui_label(s_active_view, &font_inter_24, COL_AMBER, NULL);
    lv_obj_set_pos(s_act_badge, 26, 16);

    s_act_show_bento_btn = lv_button_create(s_active_view);
    lv_obj_remove_style_all(s_act_show_bento_btn);
    lv_obj_set_size(s_act_show_bento_btn, 166, 38);
    lv_obj_set_pos(s_act_show_bento_btn, 292, 12);
    lv_obj_set_style_bg_opa(s_act_show_bento_btn, LV_OPA_TRANSP, 0);
    lv_obj_add_event_cb(s_act_show_bento_btn, on_act_show_bento, LV_EVENT_CLICKED, NULL);
    lv_obj_t *sm_lbl = ui_label(s_act_show_bento_btn, &font_inter_20, COL_AMBER, NULL);
    lv_label_set_text(sm_lbl, "Mostrar Bento");
    lv_obj_align(sm_lbl, LV_ALIGN_RIGHT_MID, 0, 0);
    set_visible(s_act_show_bento_btn, false);

    s_meter = lv_bar_create(s_active_view);
    lv_obj_set_size(s_meter, 428, 10);
    lv_obj_set_pos(s_meter, 26, 56);
    lv_bar_set_range(s_meter, 0, 100);
    lv_obj_set_style_radius(s_meter, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_radius(s_meter, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_meter, lv_color_hex(COL_SURFACE), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_meter, lv_color_hex(COL_AMBER), LV_PART_INDICATOR);

    s_act_scroll = lv_obj_create(s_active_view);
    lv_obj_remove_style_all(s_act_scroll);
    lv_obj_set_pos(s_act_scroll, 26, 56);
    lv_obj_set_size(s_act_scroll, 428, 168);
    lv_obj_set_scroll_dir(s_act_scroll, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(s_act_scroll, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_add_flag(s_act_scroll, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_act_scroll, on_act_scroll, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_act_scroll, on_act_scroll, LV_EVENT_SCROLL, NULL);
    lv_obj_add_event_cb(s_act_scroll, on_act_text_click, LV_EVENT_CLICKED, NULL);

    s_act_body = ui_label(s_act_scroll, &font_inter_24, COL_IVORY, NULL);
    lv_obj_set_width(s_act_body, 424);
    lv_label_set_long_mode(s_act_body, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(s_act_body, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_set_style_text_line_space(s_act_body, 4, 0);
    lv_obj_align(s_act_body, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_add_flag(s_act_body, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_EVENT_BUBBLE);

    s_chat_scroll = lv_obj_create(s_active_view);
    lv_obj_remove_style_all(s_chat_scroll);
    lv_obj_set_pos(s_chat_scroll, 18, 56);
    lv_obj_set_size(s_chat_scroll, 444, 326);
    lv_obj_set_flex_flow(s_chat_scroll, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_chat_scroll, 12, 0);
    lv_obj_set_style_pad_bottom(s_chat_scroll, 12, 0);
    lv_obj_set_scroll_dir(s_chat_scroll, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(s_chat_scroll, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_event_cb(s_chat_scroll, on_act_scroll, LV_EVENT_SCROLL, NULL);
    set_visible(s_chat_scroll, false);
}

static void build_active_overlay_buttons(lv_obj_t *scr)
{
    s_act_back_btn = lv_button_create(scr);
    lv_obj_set_size(s_act_back_btn, 48, 48);
    lv_obj_set_pos(s_act_back_btn, 18, 414);
    lv_obj_set_style_radius(s_act_back_btn, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_act_back_btn, lv_color_hex(0x161412), 0);
    lv_obj_set_style_bg_opa(s_act_back_btn, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_act_back_btn, 1, 0);
    lv_obj_set_style_border_color(s_act_back_btn, lv_color_hex(COL_DIVIDER), 0);
    lv_obj_set_style_shadow_width(s_act_back_btn, 0, 0);
    lv_obj_add_event_cb(s_act_back_btn, on_act_foot, LV_EVENT_CLICKED, NULL);
    lv_obj_t *back_lbl = ui_label(s_act_back_btn, &font_inter_20, COL_IVORY, NULL);
    lv_label_set_text(back_lbl, LV_SYMBOL_LEFT);
    lv_obj_center(back_lbl);

    s_act_mic_btn = lv_button_create(scr);
    lv_obj_set_size(s_act_mic_btn, 48, 48);
    lv_obj_set_pos(s_act_mic_btn, 414, 414);
    lv_obj_set_style_radius(s_act_mic_btn, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_act_mic_btn, lv_color_hex(0x161412), 0);
    lv_obj_set_style_bg_opa(s_act_mic_btn, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_act_mic_btn, 2, 0);
    lv_obj_set_style_border_color(s_act_mic_btn, lv_color_hex(COL_AMBER), 0);
    lv_obj_set_style_shadow_width(s_act_mic_btn, 0, 0);
    lv_obj_add_event_cb(s_act_mic_btn, on_talk_press, LV_EVENT_PRESSED, NULL);

    // Ícone geométrico de microfone em âmbar (cápsula + arco + haste + base)
    lv_obj_t *cap = lv_obj_create(s_act_mic_btn);
    lv_obj_remove_style_all(cap);
    lv_obj_set_size(cap, 8, 13);
    lv_obj_set_style_radius(cap, 4, 0);
    lv_obj_set_style_border_width(cap, 2, 0);
    lv_obj_set_style_border_color(cap, lv_color_hex(COL_AMBER), 0);
    lv_obj_set_style_bg_opa(cap, LV_OPA_TRANSP, 0);
    lv_obj_align(cap, LV_ALIGN_CENTER, 0, -4);
    lv_obj_remove_flag(cap, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *cup = lv_obj_create(s_act_mic_btn);
    lv_obj_remove_style_all(cup);
    lv_obj_set_size(cup, 16, 10);
    lv_obj_set_style_radius(cup, 8, 0);
    lv_obj_set_style_border_width(cup, 2, 0);
    lv_obj_set_style_border_side(cup, LV_BORDER_SIDE_BOTTOM | LV_BORDER_SIDE_LEFT | LV_BORDER_SIDE_RIGHT, 0);
    lv_obj_set_style_border_color(cup, lv_color_hex(COL_AMBER), 0);
    lv_obj_set_style_bg_opa(cup, LV_OPA_TRANSP, 0);
    lv_obj_align(cup, LV_ALIGN_CENTER, 0, 1);
    lv_obj_remove_flag(cup, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *stem = lv_obj_create(s_act_mic_btn);
    lv_obj_remove_style_all(stem);
    lv_obj_set_size(stem, 2, 5);
    lv_obj_set_style_bg_color(stem, lv_color_hex(COL_AMBER), 0);
    lv_obj_set_style_bg_opa(stem, LV_OPA_COVER, 0);
    lv_obj_align(stem, LV_ALIGN_CENTER, 0, 8);
    lv_obj_remove_flag(stem, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *base = lv_obj_create(s_act_mic_btn);
    lv_obj_remove_style_all(base);
    lv_obj_set_size(base, 10, 2);
    lv_obj_set_style_bg_color(base, lv_color_hex(COL_AMBER), 0);
    lv_obj_set_style_bg_opa(base, LV_OPA_COVER, 0);
    lv_obj_align(base, LV_ALIGN_CENTER, 0, 11);
    lv_obj_remove_flag(base, LV_OBJ_FLAG_CLICKABLE);

    set_visible(s_act_back_btn, false);
    set_visible(s_act_mic_btn, false);
}
#endif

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

#ifndef CONFIG_APP_PROGRAMACAO
static void build_task_view(lv_obj_t *scr)
{
    s_task_view = make_view(scr);

    lv_obj_t *badge = lv_obj_create(s_task_view);
    lv_obj_remove_style_all(badge);
    lv_obj_set_size(badge, 64, 64);
    lv_obj_align(badge, LV_ALIGN_TOP_MID, 0, 56);
    lv_obj_set_style_radius(badge, 32, 0);
    lv_obj_set_style_bg_color(badge, lv_color_hex(COL_BG), 0);
    lv_obj_set_style_bg_opa(badge, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(badge, 2, 0);
    lv_obj_set_style_border_color(badge, lv_color_hex(COL_AMBER), 0);
    lv_obj_t *check = ui_label(badge, &font_inter_24, COL_AMBER, NULL);
    lv_label_set_text(check, LV_SYMBOL_OK);
    lv_obj_center(check);

    lv_obj_t *title = ui_label(s_task_view, &font_inter_36, COL_IVORY, NULL);
    lv_label_set_text(title, "Anotado");
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 138);

    s_task_added_title = ui_label(s_task_view, &font_inter_24, COL_IVORY, NULL);
    lv_obj_set_width(s_task_added_title, 420);
    lv_label_set_long_mode(s_task_added_title, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(s_task_added_title, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_task_added_title, LV_ALIGN_TOP_MID, 0, 194);

    s_task_added_sub = ui_label(s_task_view, &font_inter_20, COL_MUTED, NULL);
    lv_obj_set_width(s_task_added_sub, 420);
    lv_label_set_long_mode(s_task_added_sub, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(s_task_added_sub, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_task_added_sub, LV_ALIGN_TOP_MID, 0, 262);

    ui_divider(s_task_view, 28, 398, 424);

    lv_obj_t *b_ver = lv_button_create(s_task_view);
    lv_obj_set_size(b_ver, 148, 58);
    lv_obj_set_pos(b_ver, 28, 412);
    lv_obj_set_style_radius(b_ver, 18, 0);
    lv_obj_set_style_bg_color(b_ver, lv_color_hex(COL_SURFACE), 0);
    lv_obj_set_style_bg_opa(b_ver, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(b_ver, 1, 0);
    lv_obj_set_style_border_color(b_ver, lv_color_hex(COL_AMBER), 0);
    lv_obj_set_style_shadow_width(b_ver, 0, 0);
    lv_obj_add_event_cb(b_ver, on_task_added_view, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l_ver = ui_label(b_ver, &font_inter_20, COL_AMBER, NULL);
    lv_label_set_text(l_ver, "Ver tarefas");
    lv_obj_center(l_ver);

    lv_obj_t *b_talk = lv_button_create(s_task_view);
    lv_obj_set_size(b_talk, 164, 58);
    lv_obj_set_pos(b_talk, 186, 412);
    lv_obj_set_style_radius(b_talk, 18, 0);
    lv_obj_set_style_bg_color(b_talk, lv_color_hex(COL_SURFACE), 0);
    lv_obj_set_style_bg_opa(b_talk, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(b_talk, 1, 0);
    lv_obj_set_style_border_color(b_talk, lv_color_hex(COL_DIVIDER), 0);
    lv_obj_set_style_shadow_width(b_talk, 0, 0);
    lv_obj_add_event_cb(b_talk, on_talk_press, LV_EVENT_PRESSED, NULL);
    lv_obj_t *l_talk = ui_label(b_talk, &font_inter_20, COL_IVORY, NULL);
    lv_label_set_text(l_talk, "Segure p/ falar");
    lv_obj_center(l_talk);

    lv_obj_t *b_close = lv_button_create(s_task_view);
    lv_obj_remove_style_all(b_close);
    lv_obj_set_size(b_close, 92, 58);
    lv_obj_set_pos(b_close, 360, 412);
    lv_obj_set_style_bg_color(b_close, lv_color_hex(COL_BG), 0);
    lv_obj_set_style_bg_opa(b_close, LV_OPA_COVER, 0);
    lv_obj_add_event_cb(b_close, on_task_added_close, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l_close = ui_label(b_close, &font_inter_20, COL_MUTED, NULL);
    lv_label_set_text(l_close, "Fechar");
    lv_obj_center(l_close);
}

static void build_rem_view(lv_obj_t *scr)
{
    s_rem_view = make_view(scr);

    s_rem_badge = ui_label(s_rem_view, &font_inter_20, COL_AMBER, NULL);
    lv_obj_align(s_rem_badge, LV_ALIGN_TOP_MID, 0, 42);

    s_rem_time = ui_label(s_rem_view, &font_inter_80, COL_IVORY, NULL);
    lv_obj_align(s_rem_time, LV_ALIGN_TOP_MID, 0, 92);

    s_rem_title = ui_label(s_rem_view, &font_inter_36, COL_IVORY, NULL);
    lv_obj_set_width(s_rem_title, 424);
    lv_label_set_long_mode(s_rem_title, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(s_rem_title, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_rem_title, LV_ALIGN_TOP_MID, 0, 206);

    s_rem_sub = ui_label(s_rem_view, &font_inter_20, COL_MUTED, NULL);
    lv_obj_align(s_rem_sub, LV_ALIGN_TOP_MID, 0, 296);

    ui_divider(s_rem_view, 28, 384, 424);

    lv_obj_t *vdiv = lv_obj_create(s_rem_view);
    lv_obj_remove_style_all(vdiv);
    lv_obj_set_size(vdiv, 1, 76);
    lv_obj_set_pos(vdiv, 240, 392);
    lv_obj_set_style_bg_color(vdiv, lv_color_hex(COL_DIVIDER), 0);
    lv_obj_set_style_bg_opa(vdiv, LV_OPA_COVER, 0);

    lv_obj_t *b_snooze = lv_button_create(s_rem_view);
    lv_obj_remove_style_all(b_snooze);
    lv_obj_set_size(b_snooze, 206, 72);
    lv_obj_set_pos(b_snooze, 28, 394);
    lv_obj_set_style_bg_color(b_snooze, lv_color_hex(COL_BG), 0);
    lv_obj_set_style_bg_opa(b_snooze, LV_OPA_COVER, 0);
    lv_obj_add_event_cb(b_snooze, on_rem_snooze, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l_snz = ui_label(b_snooze, &font_inter_20, COL_MUTED, NULL);
    lv_label_set_text(l_snz, "Adiar 10 min");
    lv_obj_center(l_snz);

    lv_obj_t *b_done = lv_button_create(s_rem_view);
    lv_obj_remove_style_all(b_done);
    lv_obj_set_size(b_done, 206, 72);
    lv_obj_set_pos(b_done, 246, 394);
    lv_obj_set_style_bg_color(b_done, lv_color_hex(COL_BG), 0);
    lv_obj_set_style_bg_opa(b_done, LV_OPA_COVER, 0);
    lv_obj_add_event_cb(b_done, on_rem_done, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l_done = ui_label(b_done, &font_inter_24, COL_AMBER, NULL);
    lv_label_set_text(l_done, "Parar");
    lv_obj_center(l_done);
}
#endif

static void build_ui(void)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, lv_color_black(), 0);  // preto = pixel apagado no AMOLED
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_scrollable(scr, false);

    nav_init(bsp_display_get_input_dev());
    nav_set_idle_provider(nav_idle_provider);
    nav_set_swipe_down(settings_ui_open);
#ifndef CONFIG_APP_TRABALHO
    static const nav_page_ops_t k_uso = {hub_usage_ui_open, hub_usage_ui_close};
    static const nav_page_ops_t k_agentes = {hub_agentes_ui_open, hub_agentes_ui_close};
    nav_register_page(NAV_USO, &k_uso);
    nav_register_page(NAV_AGENTES, &k_agentes);
#endif
#ifdef CONFIG_APP_PROGRAMACAO
#elif !defined(CONFIG_APP_TRABALHO)
    static const nav_page_ops_t k_tarefas = {tasks_ui_open, tasks_ui_close};
    static const nav_page_ops_t k_alarmes = {alarms_ui_open, alarms_ui_close};
    static const nav_page_ops_t k_agenda = {agenda_ui_open, agenda_ui_close};
    nav_register_page(NAV_TAREFAS, &k_tarefas);
    nav_register_page(NAV_ALARMES, &k_alarmes);
    nav_register_page(NAV_AGENDA, &k_agenda);
#endif

    build_idle_view(scr);
#if !defined(CONFIG_APP_PROGRAMACAO) && !defined(CONFIG_APP_TRABALHO)
    build_active_view(scr);

    s_face = bento_face_create(scr, 480);
    if (s_face) {
        lv_obj_set_pos(s_face, 0, 180);
        lv_obj_set_clickable(s_face, true);
        lv_obj_add_event_cb(s_face, on_idle_touch, LV_EVENT_PRESSED, NULL);
        lv_obj_add_event_cb(s_face, on_idle_touch, LV_EVENT_RELEASED, NULL);
        lv_obj_add_event_cb(s_face, on_face_click, LV_EVENT_CLICKED, NULL);
    }
#endif

    // Dicas de borda e pontos da faixa ficam acima do rosto (z-order).
    s_hint_l = make_hint(scr, 24);
    s_hint_r = make_hint(scr, 452);
#ifdef CONFIG_APP_PROGRAMACAO
    s_dots = nav_dots_create(scr, NAV_DESCANSO, false);
#else
    s_dots = nav_dots_create(scr, NAV_DESCANSO, true);
#endif

#if !defined(CONFIG_APP_PROGRAMACAO) && !defined(CONFIG_APP_TRABALHO)
    build_active_overlay_buttons(scr);
    build_task_view(scr);
#endif
#ifndef CONFIG_APP_PROGRAMACAO
    build_rem_view(scr);
#endif
    build_err_view(scr);

    refresh_ui(NULL);
    lv_timer_create(refresh_ui, 50, NULL);
#ifdef CONFIG_APP_TRABALHO
    trabalho_ui_open();  // no produto Trabalho esta tela é o início
#endif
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
#ifndef CONFIG_APP_TRABALHO
    mqtt_link_start();
#endif
    extras_init();
#ifndef CONFIG_APP_TRABALHO
    hub_init();
#endif
#ifndef CONFIG_APP_PROGRAMACAO
    orbit_iniciar();
#endif
#ifndef CONFIG_APP_TRABALHO
    clawd_iniciar();  // Clawd na tela inicial, reagindo aos agentes do Lumen
#endif
#if !defined(CONFIG_APP_TRABALHO) && !defined(CONFIG_APP_PROGRAMACAO)
    s_has_ai = ai_start();  // Trabalho e Programação não têm voz (D7)
#endif

#if !defined(CONFIG_APP_PROGRAMACAO) && !defined(CONFIG_APP_TRABALHO)
    bento_init();
#endif
    tasks_init();
#if !defined(CONFIG_APP_TRABALHO) && !defined(CONFIG_APP_PROGRAMACAO)
    agenda_ui_init();
#endif
#if !defined(CONFIG_APP_PROGRAMACAO) && !defined(CONFIG_APP_TRABALHO)
    memory_init();
#endif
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
