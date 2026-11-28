#include "ui_common.h"
#include "settings_ui.h"
#include "descanso_eco.h"

#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "sdkconfig.h"

#include "audio.h"
#include "bsp/esp-bsp.h"
#include "fonts.h"
#include "hub.h"
#include "mqtt_link.h"
#include "lvgl.h"
#include "bento_ui.h"
#include "nav.h"
#include "net.h"
#include "nvs.h"
#include "sdcard_store.h"
#include "tasks_ui.h"
#include "wifi_ui.h"

#include "esp_app_desc.h"

static const char *versao_firmware(void)
{
    return esp_app_get_description()->version;
}

static lv_obj_t *s_panel = NULL;
static lv_obj_t *s_av_panel = NULL;
static lv_obj_t *s_vol_lbl = NULL;
static lv_obj_t *s_bri_lbl = NULL;
static lv_obj_t *s_con_panel = NULL;
static lv_obj_t *s_sobre_panel = NULL;
static lv_timer_t *s_con_timer = NULL;
static lv_timer_t *s_sobre_timer = NULL;
static lv_obj_t *s_con_lbl[7] = {0};   // [0] resumo; [1..3] títulos; [4..6] detalhes
static lv_obj_t *s_sobre_lbl[2] = {0}; // memória, tempo ligado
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


// ---------- helpers de layout (v2) ----------

static lv_obj_t *nova_tela(const char *titulo, const char *resumo, lv_obj_t **resumo_lbl)
{
    lv_obj_t *p = ui_panel_fullscreen(lv_layer_top());
    lv_obj_add_flag(p, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(ui_label(p, &font_inter_36, COL_IVORY, titulo), 24, 31);
    lv_obj_t *r = ui_label(p, &font_inter_20, COL_MUTED, resumo);
    lv_obj_set_pos(r, 24, 81);
    if (resumo_lbl) *resumo_lbl = r;
    ui_divider(p, 24, 114, 432);
    return p;
}

// Linha título (24 px) + detalhe (20 px) + divisor; y é o topo do título.
static void nova_linha(lv_obj_t *p, int y, const char *titulo, const char *detalhe,
                       lv_obj_t **t_out, lv_obj_t **d_out)
{
    lv_obj_t *t = ui_label(p, &font_inter_24, COL_IVORY, titulo);
    lv_obj_set_pos(t, 24, y);
    lv_obj_t *d = ui_label(p, &font_inter_20, COL_MUTED, detalhe);
    lv_obj_set_pos(d, 24, y + 30);
    ui_divider(p, 24, y + 70, 432);
    if (t_out) *t_out = t;
    if (d_out) *d_out = d;
}

static void settings_voltar(void);
static void av_voltar(void);
static void con_voltar(void);
static void sobre_voltar(void);

// ---------- Som e Brilho (c07) ----------

static void close_av_panel(void)
{
    nav_pop_back(av_voltar);
    if (s_av_panel) lv_obj_delete(s_av_panel);
    s_av_panel = NULL;
    s_vol_lbl = NULL;
    s_bri_lbl = NULL;
}

static void refresh_av_labels(void)
{
    char buf[16];
    if (s_vol_lbl) {
        snprintf(buf, sizeof(buf), "%d", audio_get_volume());
        lv_label_set_text(s_vol_lbl, buf);
    }
    if (s_bri_lbl) {
        snprintf(buf, sizeof(buf), "%d%%", s_brightness);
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

static void av_voltar(void) { close_av_panel(); }

static void on_eco(lv_event_t *e)
{
    (void)e;
    descanso_eco_ajustes_abrir();
}

static lv_obj_t *av_bloco(lv_obj_t *p, int y_titulo, const char *titulo, lv_event_cb_t cb)
{
    lv_obj_set_pos(ui_label(p, &font_inter_24, COL_IVORY, titulo), 24, y_titulo);
    int y = y_titulo + 36;  // a geometria sobrepunha o rotulo (24 px) ao botao
    lv_obj_t *menos = ui_button(p, 96, 80, 14, COL_SURFACE, COL_DIVIDER, 1, &font_inter_36, COL_IVORY,
                                "-", cb, (void *)(intptr_t)-10);
    lv_obj_set_pos(menos, 24, y);
    lv_obj_t *mais = ui_button(p, 96, 80, 14, COL_SURFACE, COL_DIVIDER, 1, &font_inter_36, COL_IVORY,
                               "+", cb, (void *)(intptr_t)10);
    lv_obj_set_pos(mais, 360, y);
    lv_obj_t *v = ui_label(p, &font_inter_36, COL_IVORY, "");
    lv_obj_set_width(v, 200);
    lv_obj_set_style_text_align(v, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(v, 140, y + 22);
    return v;
}

static void open_av_panel(void)
{
    close_av_panel();
    s_av_panel = nova_tela("Som e Brilho", "Ajustes da placa", NULL);
    s_vol_lbl = av_bloco(s_av_panel, 120, "Volume", on_vol_delta);
    s_bri_lbl = av_bloco(s_av_panel, 238, "Brilho", on_bri_delta);
    lv_obj_t *eco = ui_button(s_av_panel, 432, 80, 14, COL_SURFACE, COL_DIVIDER, 1,
                              &font_inter_24, COL_IVORY, "Descanso econômico", on_eco, NULL);
    lv_obj_set_pos(eco, 24, 364);
    refresh_av_labels();
    nav_push_back(av_voltar);
}

// ---------- Conexões (c02) ----------

static hub_usage_t s_uso;  // estático: a struct é grande demais para a pilha do timer

static void atualizar_conexoes(void)
{
    if (!s_con_panel) return;
    mqtt_link_status_t st;
    mqtt_link_status(&st);
    char b[96];

    if (!st.has_broker) strlcpy(b, "Broker · Não configurado", sizeof(b));
    else if (st.connected) snprintf(b, sizeof(b), "Broker · Conectado · %.28s", st.host);
    else snprintf(b, sizeof(b), "Broker · %s", mqtt_link_state_text());
    lv_label_set_text(s_con_lbl[0], b);

    bool tem = hub_usage_snapshot(&s_uso);
    bool on = tem && s_uso.online;
    lv_label_set_text(s_con_lbl[1], on ? "Lumen online" : "Lumen offline");
    if (!on) strlcpy(b, tem && s_uso.has_data ? "Sem dados recentes" : "Sem dados do Lumen", sizeof(b));
    else snprintf(b, sizeof(b), "Origem dos dados · %s",
                  s_uso.via_mqtt ? "Broker" : (s_uso.via_relay ? "LAN" : "Local"));
    lv_label_set_text(s_con_lbl[4], b);

    // O contrato atual não traz presença do celular para a placa.
    lv_label_set_text(s_con_lbl[2], "Celular");
    lv_label_set_text(s_con_lbl[5], "Sem dado de presença na placa");

    lv_label_set_text(s_con_lbl[3], "Mensagens");
    if (st.last_error[0] && !st.connected) snprintf(b, sizeof(b), "%.46s", st.last_error);
    else snprintf(b, sizeof(b), "%lu recebidas · %lu enviadas", (unsigned long)st.rx, (unsigned long)st.tx);
    lv_label_set_text(s_con_lbl[6], b);
}

static void on_con_timer(lv_timer_t *t) { (void)t; atualizar_conexoes(); }

static void close_con_panel(void)
{
    nav_pop_back(con_voltar);
    if (s_con_timer) lv_timer_delete(s_con_timer);
    s_con_timer = NULL;
    if (s_con_panel) lv_obj_delete(s_con_panel);
    s_con_panel = NULL;
    memset(s_con_lbl, 0, sizeof(s_con_lbl));
}

static void con_voltar(void) { close_con_panel(); }

static void open_con_panel(void)
{
    close_con_panel();
    s_con_panel = nova_tela("Conexões", "", &s_con_lbl[0]);
    // O host do broker e longo: uma linha com reticencias, sem passar da borda.
    lv_obj_set_width(s_con_lbl[0], 432);
    lv_label_set_long_mode(s_con_lbl[0], LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_height(s_con_lbl[0], lv_font_get_line_height(&font_inter_20));
    nova_linha(s_con_panel, 134, "", "", &s_con_lbl[1], &s_con_lbl[4]);
    nova_linha(s_con_panel, 214, "", "", &s_con_lbl[2], &s_con_lbl[5]);
    nova_linha(s_con_panel, 294, "", "", &s_con_lbl[3], &s_con_lbl[6]);
    atualizar_conexoes();
    s_con_timer = lv_timer_create(on_con_timer, 1000, NULL);
    nav_push_back(con_voltar);
}

// ---------- Sobre (c09) ----------

static void atualizar_sobre(void)
{
    if (!s_sobre_panel) return;
    char b[64];
    unsigned kib = (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024);
    unsigned psram = (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / (1024 * 1024));
    if (psram) snprintf(b, sizeof(b), "%u KiB · PSRAM %u MiB", kib, psram);
    else snprintf(b, sizeof(b), "%u KiB", kib);
    lv_label_set_text(s_sobre_lbl[0], b);

    unsigned s = (unsigned)(esp_timer_get_time() / 1000000LL);
    if (s >= 3600) snprintf(b, sizeof(b), "%u h %02u min", s / 3600, (s / 60) % 60);
    else if (s >= 60) snprintf(b, sizeof(b), "%u min %02u s", s / 60, s % 60);
    else snprintf(b, sizeof(b), "%u s", s);
    lv_label_set_text(s_sobre_lbl[1], b);
}

static void on_sobre_timer(lv_timer_t *t) { (void)t; atualizar_sobre(); }

static void close_sobre_panel(void)
{
    nav_pop_back(sobre_voltar);
    if (s_sobre_timer) lv_timer_delete(s_sobre_timer);
    s_sobre_timer = NULL;
    if (s_sobre_panel) lv_obj_delete(s_sobre_panel);
    s_sobre_panel = NULL;
    memset(s_sobre_lbl, 0, sizeof(s_sobre_lbl));
}

static void sobre_voltar(void) { close_sobre_panel(); }

static void open_sobre_panel(void)
{
    close_sobre_panel();
    s_sobre_panel = nova_tela("Sobre", "ESP32-S3 · AMOLED 2,16”", NULL);
    char b[64];
    snprintf(b, sizeof(b), "Firmware %.32s", versao_firmware());
#ifdef CONFIG_APP_DEV_TOOLS
    const char *perfil = "Perfil · Teste";
#else
    const char *perfil = "Perfil · Uso";
#endif
    nova_linha(s_sobre_panel, 134, b, perfil, NULL, NULL);
    nova_linha(s_sobre_panel, 214, "Memória livre", "", NULL, &s_sobre_lbl[0]);
    nova_linha(s_sobre_panel, 294, "Tempo ligado", "", NULL, &s_sobre_lbl[1]);
    atualizar_sobre();
    s_sobre_timer = lv_timer_create(on_sobre_timer, 1000, NULL);
    nav_push_back(sobre_voltar);
}

// ---------- Configurações (c01) ----------
// Painel fora da faixa. Os subpainéis abrem por cima e mantêm este por baixo, então o gesto
// de voltar de cada um retorna para cá; daqui, para o Descanso.

static void on_wifi(lv_event_t *e) { (void)e; wifi_ui_open(); }
static void on_con(lv_event_t *e) { (void)e; open_con_panel(); }
static void on_pair(lv_event_t *e) { (void)e; hub_pair_ui_open(); }
static void on_char(lv_event_t *e)
{
    (void)e;
    settings_ui_close();
    bento_showcase_open(&font_inter_24, &font_inter_20);
}
static void on_av(lv_event_t *e) { (void)e; open_av_panel(); }
static void on_tasks(lv_event_t *e)
{
    (void)e;
    settings_ui_close();
    nav_goto(NAV_TAREFAS);
}
static void on_sd(lv_event_t *e) { (void)e; sdcard_ui_open(); }
static void on_sobre(lv_event_t *e) { (void)e; open_sobre_panel(); }

static void add_grid_btn(lv_obj_t *parent, int col, int row, const char *txt,
                         const lv_font_t *font, lv_event_cb_t cb)
{
    lv_obj_t *b = ui_button(parent, 208, 80, 14, COL_SURFACE, COL_DIVIDER, 1, font, COL_IVORY,
                            txt, cb, NULL);
    lv_obj_set_pos(b, col ? 248 : 24, 126 + 80 * row);
}

void settings_ui_open(void)
{
    if (s_panel) settings_ui_close();

    s_panel = nova_tela("Configurações", "Ajustes da placa", NULL);

    add_grid_btn(s_panel, 0, 0, "Wi-Fi e Portal", &font_inter_24, on_wifi);
    add_grid_btn(s_panel, 1, 0, "Conexões", &font_inter_24, on_con);
    add_grid_btn(s_panel, 0, 1, "Pareamento", &font_inter_24, on_pair);
    add_grid_btn(s_panel, 1, 1, "Personagem", &font_inter_24, on_char);
    add_grid_btn(s_panel, 0, 2, "Som, brilho e tela", &font_inter_20, on_av);
    add_grid_btn(s_panel, 1, 2, "Tarefas e Alarmes", &font_inter_20, on_tasks);
    add_grid_btn(s_panel, 0, 3, "Armazenamento", &font_inter_20, on_sd);
    add_grid_btn(s_panel, 1, 3, "Sobre", &font_inter_24, on_sobre);
    nav_push_back(settings_voltar);
}

void settings_ui_close(void)
{
    descanso_eco_ajustes_fechar();
    close_av_panel();
    close_con_panel();
    close_sobre_panel();
    nav_pop_back(settings_voltar);
    if (s_panel) lv_obj_delete(s_panel);
    s_panel = NULL;
}

static void settings_voltar(void) { settings_ui_close(); }

bool settings_ui_is_open(void)
{
    return s_panel != NULL || s_av_panel != NULL || s_con_panel != NULL || s_sobre_panel != NULL;
}
