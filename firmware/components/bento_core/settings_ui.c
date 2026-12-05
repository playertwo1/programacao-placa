#include "ui_common.h"
#include "settings_ui.h"
#include "descanso_eco.h"

#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "sdkconfig.h"

#include "audio.h"
#include "bsp/esp-bsp.h"
#include "fonts.h"
#include "produto.h"
#include "lvgl.h"
#include "bento_ui.h"
#include "nav.h"
#include "net.h"
#include "nvs.h"
#include "persist.h"
#include "sdcard_store.h"
#include "tasks_ui.h"
#include "troca.h"

#include "esp_app_desc.h"
#include "esp_lcd_touch.h"
#include "esp_lv_adapter_input.h"
#include "driver/gpio.h"

static const char *TAG = "settings";

static const char *versao_firmware(void)
{
    return esp_app_get_description()->version;
}

static lv_obj_t *s_panel = NULL;
static lv_obj_t *s_av_panel = NULL;
static lv_obj_t *s_tela_panel = NULL;
#ifndef CONFIG_APP_PROGRAMACAO
static lv_obj_t *s_som_panel = NULL;
static lv_obj_t *s_cat_panel = NULL;
#endif
static lv_obj_t *s_vol_lbl = NULL;
static lv_obj_t *s_bri_lbl = NULL;
static lv_obj_t *s_con_panel = NULL;
static lv_obj_t *s_sobre_panel = NULL;
static lv_obj_t *s_tema_panel = NULL;
static lv_obj_t *s_troca_panel = NULL;
static lv_obj_t *s_tema_btns[4] = {0};
static lv_timer_t *s_con_timer = NULL;
static lv_timer_t *s_sobre_timer = NULL;
static lv_obj_t *s_con_lbl[7] = {0};   // [0] resumo; [1..3] títulos; [4..6] detalhes
static lv_obj_t *s_sobre_lbl[2] = {0}; // memória, tempo ligado
static lv_obj_t *s_troca_lbl[2] = {0}; // destino, verificação
static lv_obj_t *s_troca_btn_ok = NULL;
static troca_alvo_t s_troca_alvo = TROCA_ALVO_PADRAO;
static int s_brightness = 80;

static void on_eco(lv_event_t *e);
static lv_obj_t *av_bloco(lv_obj_t *p, int y_titulo, const char *titulo, lv_event_cb_t cb);

static settings_charger_pos_t s_charger_pos = SETTINGS_CHARGER_RIGHT;

// Toque. A calibração de base do BSP (swap_xy=1, mirror_x=0, mirror_y=1) casa
// com o MADCTL 0xA0 da init, não com o 0x00 do padrão. Em duas etapas:
//  1) ponto calibrado -> espaço da imagem em 0x00: x' = y, y' = N - x
//     (o espelho do driver usa x_max = 480, então x vem em 1..480);
//  2) o inverso do giro que o MADCTL aplica à imagem em relação a 0x00.
// Corre dentro de lvgl_touch_read (esp_lvgl_adapter), antes de gravar last_point.
// Escrito no task do LVGL (ou no boot, antes do primeiro toque).
static volatile int s_touch_deg;
static bool s_touch_hooked;

static int32_t touch_clamp(int32_t v)
{
    const int32_t n = BSP_LCD_H_RES;
    return v < 0 ? 0 : (v > n - 1 ? n - 1 : v);
}

// Diagnóstico do toque (harness "!toque"). Escritos no task do LVGL.
static volatile bool s_touch_pressionado;
static volatile uint32_t s_touch_leituras, s_touch_erros, s_touch_vigia_irq, s_touch_acks;
static volatile int64_t s_touch_ultima_us, s_touch_ultimo_toque_us;
static volatile esp_err_t s_touch_ultimo_err;

static esp_lcd_touch_handle_t s_tp;

// O CST9217 só gera o próximo quadro (e a próxima borda em INT) depois que o host confirma o atual
// gravando 0xAB em 0xD000. O driver da Waveshare lê e nunca confirma: às vezes o chip segue mesmo
// assim, às vezes fica preso no último quadro (em geral o da soltura), INT para e o toque morre até
// reiniciar. Confirmamos todo quadro válido (ACK 0xAB no byte 6).
static void touch_ack(esp_lcd_touch_handle_t tp)
{
    const uint8_t ack[2] = {0x00, 0xAB};
    if (esp_lcd_panel_io_tx_param(tp->io, 0xD0, ack, sizeof ack) == ESP_OK) s_touch_acks++;
}

static esp_err_t touch_read_rotated(esp_lcd_touch_handle_t tp, esp_lcd_touch_point_data_t *pts,
                                    uint8_t *count, uint8_t max_count, void *user_ctx)
{
    (void)user_ctx;
    s_tp = tp;
    s_touch_leituras++;
    s_touch_ultima_us = esp_timer_get_time();
    esp_err_t lido = esp_lcd_touch_read_data(tp);
    esp_err_t ret = esp_lcd_touch_get_data(tp, pts, count, max_count);
    if (lido == ESP_OK) {
        touch_ack(tp);
    } else {
        // INVALID_RESPONSE = nenhum quadro pronto (normal sem dedo); ESP_FAIL = I2C. Os pontos do driver
        // seriam os da leitura anterior: repassá-los deixaria o dedo "preso" na tela.
        s_touch_erros++;
        s_touch_ultimo_err = lido;
        *count = 0;
        ret = ESP_OK;
    }
    if (ret != ESP_OK) *count = 0;
    s_touch_pressionado = *count > 0;
    if (*count > 0) s_touch_ultimo_toque_us = s_touch_ultima_us;
    if (ret != ESP_OK) return ret;

    const int32_t n = BSP_LCD_H_RES;
    const int deg = s_touch_deg;
    for (uint8_t i = 0; i < *count; i++) {
        const int32_t x = touch_clamp(pts[i].y);
        const int32_t y = touch_clamp(n - pts[i].x);
        int32_t nx = x, ny = y;
        switch (deg) {
        case 90:  nx = y;         ny = n - 1 - x; break;  // MADCTL 0x60
        case 180: nx = n - 1 - x; ny = n - 1 - y; break;  // MADCTL 0xC0
        case 270: nx = n - 1 - y; ny = x;         break;  // MADCTL 0xA0
        default: break;                                    // MADCTL 0x00
        }
        pts[i].x = (uint16_t)nx;
        pts[i].y = (uint16_t)ny;
    }
    return ESP_OK;
}

// No modo IRQ o adaptador só lê o chip quando a ISR sinaliza uma borda em INT e repete o último
// estado entre leituras. O vigia força uma leitura enquanto INT estiver em baixo, enquanto o último
// estado lido for "pressionado" (até ler a soltura) e, por segurança, a cada 2 s sem leitura, para
// confirmar um quadro que tenha ficado pendente.
static lv_indev_t *s_touch_indev;
#define TOUCH_LEITURA_SEGURANCA_US (2 * 1000 * 1000)

static void touch_int_vigia(lv_timer_t *t)
{
    (void)t;
    if (!s_touch_indev) return;
    bool parado = esp_timer_get_time() - s_touch_ultima_us > TOUCH_LEITURA_SEGURANCA_US;
    if (parado || s_touch_pressionado || gpio_get_level(BSP_LCD_TOUCH_INT) == 0) {
        s_touch_vigia_irq++;
        esp_lv_adapter_touch_notify_interrupt(s_touch_indev);
    }
}

// Leitura crua de 0xD000 (diagnóstico). acao: 0 = só lê, 1 = manda 0xD109 antes, 2 = manda ACK depois.
void settings_touch_raw(char *out, size_t n, int acao)
{
    if (!s_tp) { snprintf(out, n, "sem handle"); return; }
    esp_err_t e1 = ESP_OK, e2, e3 = ESP_OK;
    if (acao == 1) { uint8_t v = 0x09; e1 = esp_lcd_panel_io_tx_param(s_tp->io, 0xD1, &v, 1); vTaskDelay(pdMS_TO_TICKS(20)); }
    uint8_t r = 0x00, d[10] = {0};
    e2 = esp_lcd_panel_io_tx_param(s_tp->io, 0xD0, &r, 1);
    vTaskDelay(pdMS_TO_TICKS(2));
    if (e2 == ESP_OK) e2 = esp_lcd_panel_io_rx_param(s_tp->io, -1, d, sizeof d);
    if (acao == 2) { uint8_t a[2] = {0x00, 0xAB}; e3 = esp_lcd_panel_io_tx_param(s_tp->io, 0xD0, a, 2); }
    snprintf(out, n, "e1=%s e2=%s e3=%s int=%d d=%02x %02x %02x %02x %02x %02x %02x %02x %02x %02x",
             esp_err_to_name(e1), esp_err_to_name(e2), esp_err_to_name(e3), gpio_get_level(BSP_LCD_TOUCH_INT),
             d[0], d[1], d[2], d[3], d[4], d[5], d[6], d[7], d[8], d[9]);
}

void settings_touch_diag(char *out, size_t n)
{
    int64_t agora = esp_timer_get_time();
    snprintf(out, n, "int=%d pressionado=%d acks=%lu leituras=%lu erros=%lu ultimo_err=%s vigia=%lu "
                     "ultima_leitura_ms=%lld ultimo_toque_ms=%lld indev=%d",
             gpio_get_level(BSP_LCD_TOUCH_INT), s_touch_pressionado ? 1 : 0, (unsigned long)s_touch_acks,
             (unsigned long)s_touch_leituras, (unsigned long)s_touch_erros,
             esp_err_to_name(s_touch_ultimo_err), (unsigned long)s_touch_vigia_irq,
             s_touch_ultima_us ? (long long)((agora - s_touch_ultima_us) / 1000) : -1LL,
             s_touch_ultimo_toque_us ? (long long)((agora - s_touch_ultimo_toque_us) / 1000) : -1LL,
             s_touch_indev ? (int)lv_indev_get_state(s_touch_indev) : -1);
}

static void touch_hook(void)
{
    if (s_touch_hooked) return;
    lv_indev_t *indev = bsp_display_get_input_dev();
    esp_err_t err = ESP_ERR_INVALID_STATE;
    if (indev) {
        const esp_lv_adapter_touch_callbacks_t cbs = {.custom_touch_read = touch_read_rotated};
        err = esp_lv_adapter_set_touch_callbacks(indev, &cbs);
    }
    s_touch_hooked = err == ESP_OK;
    if (s_touch_hooked) {
        s_touch_indev = indev;
        lv_timer_create(touch_int_vigia, 50, NULL);
    }
    ESP_LOGI(TAG, "toque: custom_touch_read %s", esp_err_to_name(err));
}

settings_charger_pos_t settings_get_charger_pos(void)
{
    return s_charger_pos;
}

void settings_apply_rotation(void)
{
    bsp_display_rotation_t bsp_rot = BSP_DISPLAY_ROTATE_0;
    int deg = 0;
    switch (s_charger_pos) {
    case SETTINGS_CHARGER_BOTTOM: bsp_rot = BSP_DISPLAY_ROTATE_90;  deg = 90;  break;
    case SETTINGS_CHARGER_LEFT:   bsp_rot = BSP_DISPLAY_ROTATE_180; deg = 180; break;
    case SETTINGS_CHARGER_TOP:    bsp_rot = BSP_DISPLAY_ROTATE_270; deg = 270; break;
    default: break;
    }

    // O painel gira no MADCTL. O LVGL fica em 0; o adapter SPI não gira o flush.
    bsp_display_rotation_set(bsp_rot);
    lv_display_t *disp = lv_display_get_default();
    if (disp) {
        lv_display_set_rotation(disp, LV_DISPLAY_ROTATION_0);
        lv_obj_t *scr = lv_display_get_screen_active(disp);
        if (scr) lv_obj_invalidate(scr);
        lv_obj_invalidate(lv_layer_top());
    }

    s_touch_deg = deg;
    touch_hook();
    ESP_LOGI(TAG, "orientação: charger_pos=%d rot=%d", (int)s_charger_pos, deg);
}

void settings_set_charger_pos(settings_charger_pos_t pos)
{
    if (pos >= SETTINGS_CHARGER_POS_COUNT) pos = SETTINGS_CHARGER_RIGHT;
    s_charger_pos = pos;
    if (persist_ui_pode_gravar()) {
        nvs_handle_t h;
        if (nvs_open("ui", NVS_READWRITE, &h) == ESP_OK) {
            nvs_set_i32(h, "charger_pos", (int32_t)s_charger_pos);
            nvs_commit(h);
            nvs_close(h);
        }
    }
    settings_apply_rotation();
}

static void save_brightness(int val)
{
    if (val < 10) val = 10;
    if (val > 100) val = 100;
    s_brightness = val;
    bsp_display_brightness_set(s_brightness);
    if (persist_ui_pode_gravar()) {
        nvs_handle_t h;
        if (nvs_open("ui", NVS_READWRITE, &h) == ESP_OK) {
            nvs_set_i32(h, "bright", s_brightness);
            nvs_commit(h);
            nvs_close(h);
        }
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
        int32_t cpos = 0;
        if (nvs_get_i32(h, "charger_pos", &cpos) == ESP_OK && cpos >= 0 && cpos < SETTINGS_CHARGER_POS_COUNT) {
            s_charger_pos = (settings_charger_pos_t)cpos;
        }
        nvs_close(h);
    }
    bsp_display_brightness_set(s_brightness);
    settings_apply_rotation();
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
static void tela_voltar(void);
#ifndef CONFIG_APP_PROGRAMACAO
static void som_voltar(void);
static void cat_voltar(void);
#endif
static void con_voltar(void);
static void sobre_voltar(void);
static void tema_voltar(void);
static void troca_voltar(void);
static void on_sd(lv_event_t *e);

// ---------- Tela (Orientação por posição do carregador e Brilho) ----------

static lv_obj_t *s_tela_cpos_btns[SETTINGS_CHARGER_POS_COUNT] = {0};

static void close_tela_panel(void)
{
    nav_pop_back(tela_voltar);
    if (s_tela_panel) lv_obj_delete(s_tela_panel);
    s_tela_panel = NULL;
    memset(s_tela_cpos_btns, 0, sizeof(s_tela_cpos_btns));
}

static void tela_voltar(void) { close_tela_panel(); }

static void atualizar_tela_cpos_botoes(void)
{
    for (int i = 0; i < SETTINGS_CHARGER_POS_COUNT; i++) {
        if (!s_tela_cpos_btns[i]) continue;
        bool sel = (i == (int)s_charger_pos);
        lv_obj_set_style_border_color(s_tela_cpos_btns[i], lv_color_hex(sel ? COL_AMBER : COL_DIVIDER), 0);
        lv_obj_t *lbl = lv_obj_get_child(s_tela_cpos_btns[i], 0);
        if (lbl) {
            lv_obj_set_style_text_color(lbl, lv_color_hex(sel ? COL_AMBER : COL_IVORY), 0);
        }
    }
}

static void on_charger_pos_click(lv_event_t *e)
{
    if (nav_gesture_consumed()) return;
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    settings_set_charger_pos((settings_charger_pos_t)idx);
    atualizar_tela_cpos_botoes();
    audio_beep();
}

static void open_tela_panel(void)
{
    close_tela_panel();
    s_tela_panel = nova_tela("Tela", "Posição do carregador", NULL);

    // 4 opções de posição: à direita (padrão), embaixo, à esquerda, em cima
    const char *const titulos[SETTINGS_CHARGER_POS_COUNT] = {
        "À direita (padrão)", "Embaixo", "À esquerda", "Em cima"
    };

    for (int i = 0; i < SETTINGS_CHARGER_POS_COUNT; i++) {
        int col = i % 2;
        int row = i / 2;
        lv_obj_t *b = ui_button(s_tela_panel, 208, 80, 14, COL_SURFACE, COL_DIVIDER, 1,
                                &font_inter_20, COL_IVORY, titulos[i],
                                on_charger_pos_click, (void *)(intptr_t)i);
        lv_obj_set_pos(b, col ? 248 : 24, 134 + row * 92);
        s_tela_cpos_btns[i] = b;
    }

    lv_obj_t *eco = ui_button(s_tela_panel, 432, 80, 14, COL_SURFACE, COL_DIVIDER, 1,
                              &font_inter_24, COL_IVORY, "Descanso econômico", on_eco, NULL);
    lv_obj_set_pos(eco, 24, 344);

    atualizar_tela_cpos_botoes();
    nav_push_back(tela_voltar);
}

// ---------- Ajustes de Som por categoria (Tarefas, Alarmes, Agenda) ----------
#ifndef CONFIG_APP_PROGRAMACAO
static audio_category_t s_selected_cat = AUDIO_CAT_TAREFAS;
static lv_obj_t *s_cat_vol_lbl = NULL;
static lv_obj_t *s_cat_snd_btns[AUDIO_BEEP_COUNT] = {0};

static void close_cat_panel(void)
{
    nav_pop_back(cat_voltar);
    if (s_cat_panel) lv_obj_delete(s_cat_panel);
    s_cat_panel = NULL;
    s_cat_vol_lbl = NULL;
    memset(s_cat_snd_btns, 0, sizeof(s_cat_snd_btns));
}

static void cat_voltar(void) { close_cat_panel(); }

static void refresh_cat_vol_label(void)
{
    if (s_cat_vol_lbl) {
        char buf[16];
        snprintf(buf, sizeof(buf), "%d%%", audio_get_cat_volume(s_selected_cat));
        lv_label_set_text(s_cat_vol_lbl, buf);
    }
}

static void atualizar_cat_snd_botoes(void)
{
    int current_snd = audio_get_cat_sound(s_selected_cat);
    for (int i = 0; i < AUDIO_BEEP_COUNT; i++) {
        if (!s_cat_snd_btns[i]) continue;
        bool sel = (i == current_snd);
        lv_obj_set_style_border_color(s_cat_snd_btns[i], lv_color_hex(sel ? COL_AMBER : COL_DIVIDER), 0);
        lv_obj_t *lbl = lv_obj_get_child(s_cat_snd_btns[i], 0);
        if (lbl) {
            lv_obj_set_style_text_color(lbl, lv_color_hex(sel ? COL_AMBER : COL_IVORY), 0);
        }
    }
}

static void on_cat_vol_delta(lv_event_t *e)
{
    int delta = (int)(intptr_t)lv_event_get_user_data(e);
    int cur = audio_get_cat_volume(s_selected_cat);
    int max_v = (s_selected_cat == AUDIO_CAT_AGENDA) ? 100 : 200;
    int nv = cur + delta;
    if (nv < 0) nv = 0;
    if (nv > max_v) nv = max_v;
    audio_set_cat_volume(s_selected_cat, nv);
    refresh_cat_vol_label();
    // Toca prévia imediata com o novo ganho
    audio_play_beep_tone(audio_get_cat_sound(s_selected_cat), nv);
}

static void on_cat_snd_click(lv_event_t *e)
{
    if (nav_gesture_consumed()) return;
    int snd_id = (int)(intptr_t)lv_event_get_user_data(e);
    audio_set_cat_sound(s_selected_cat, snd_id);
    atualizar_cat_snd_botoes();
    // Prévia imediata ao selecionar
    audio_play_beep_tone(snd_id, audio_get_cat_volume(s_selected_cat));
}

static void open_cat_panel(audio_category_t cat)
{
    close_cat_panel();
    s_selected_cat = cat;

    const char *titulos[AUDIO_CAT_COUNT] = {"Som · Tarefas", "Som · Alarmes", "Som · Agenda"};
    const char *sub = (cat == AUDIO_CAT_AGENDA) ? "Volume (0 a 100%)" : "Volume e Ganho (0 a 200%)";
    s_cat_panel = nova_tela(titulos[cat], sub, NULL);

    // Bloco de volume
    s_cat_vol_lbl = av_bloco(s_cat_panel, 120, "Volume", on_cat_vol_delta);
    refresh_cat_vol_label();

    // 5 bipes distintos
    lv_obj_set_pos(ui_label(s_cat_panel, &font_inter_24, COL_IVORY, "Tom"), 24, 238);

    for (int i = 0; i < AUDIO_BEEP_COUNT; i++) {
        const char *name = audio_get_beep_name(i);
        lv_obj_t *b = NULL;
        if (i < 4) {
            int col = i % 2;
            int row = i / 2;
            b = ui_button(s_cat_panel, 208, 60, 14, COL_SURFACE, COL_DIVIDER, 1,
                          &font_inter_20, COL_IVORY, name, on_cat_snd_click, (void *)(intptr_t)i);
            lv_obj_set_pos(b, col ? 248 : 24, 274 + row * 68);
        } else {
            // 5º bipe centralizado ocupando a largura toda ou 432 px
            b = ui_button(s_cat_panel, 432, 60, 14, COL_SURFACE, COL_DIVIDER, 1,
                          &font_inter_20, COL_IVORY, name, on_cat_snd_click, (void *)(intptr_t)i);
            lv_obj_set_pos(b, 24, 410);
        }
        s_cat_snd_btns[i] = b;
    }
    atualizar_cat_snd_botoes();
    nav_push_back(cat_voltar);
}

// Subpainel geral de Som (com escolha entre Tarefas, Alarmes e Agenda)
static void close_som_panel(void)
{
    close_cat_panel();
    nav_pop_back(som_voltar);
    if (s_som_panel) lv_obj_delete(s_som_panel);
    s_som_panel = NULL;
}

static void som_voltar(void) { close_som_panel(); }

static void on_cat_tarefas(lv_event_t *e) { (void)e; open_cat_panel(AUDIO_CAT_TAREFAS); }
static void on_cat_alarmes(lv_event_t *e) { (void)e; open_cat_panel(AUDIO_CAT_ALARMES); }
static void on_cat_agenda(lv_event_t *e) { (void)e; open_cat_panel(AUDIO_CAT_AGENDA); }

static void open_som_panel(void)
{
    close_som_panel();
    s_som_panel = nova_tela("Sons e Bipes", "Som e volume por categoria", NULL);

    lv_obj_t *b_tar = ui_button(s_som_panel, 432, 80, 14, COL_SURFACE, COL_DIVIDER, 1,
                                &font_inter_24, COL_IVORY, "Tarefas (ganho até 200%)", on_cat_tarefas, NULL);
    lv_obj_set_pos(b_tar, 24, 134);

    lv_obj_t *b_ala = ui_button(s_som_panel, 432, 80, 14, COL_SURFACE, COL_DIVIDER, 1,
                                &font_inter_24, COL_IVORY, "Alarmes (ganho até 200%)", on_cat_alarmes, NULL);
    lv_obj_set_pos(b_ala, 24, 230);

    lv_obj_t *b_age = ui_button(s_som_panel, 432, 80, 14, COL_SURFACE, COL_DIVIDER, 1,
                                &font_inter_24, COL_IVORY, "Agenda (0 a 100%)", on_cat_agenda, NULL);
    lv_obj_set_pos(b_age, 24, 326);

    nav_push_back(som_voltar);
}
#endif

// ---------- Som e Brilho (c07) ----------

static void close_av_panel(void)
{
    close_tela_panel();
#ifndef CONFIG_APP_PROGRAMACAO
    close_som_panel();
#endif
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

static void on_tela_opt(lv_event_t *e)
{
    (void)e;
    open_tela_panel();
}

#ifndef CONFIG_APP_PROGRAMACAO
static void on_som_opt(lv_event_t *e)
{
    (void)e;
    open_som_panel();
}
#endif

static void on_eco(lv_event_t *e)
{
    (void)e;
    descanso_eco_ajustes_abrir();
}

static lv_obj_t *av_bloco(lv_obj_t *p, int y_titulo, const char *titulo, lv_event_cb_t cb)
{
    lv_obj_set_pos(ui_label(p, &font_inter_24, COL_IVORY, titulo), 24, y_titulo);
    int y = y_titulo + 36;
    lv_obj_t *menos = ui_button(p, 96, 76, 14, COL_SURFACE, COL_DIVIDER, 1, &font_inter_36, COL_IVORY,
                                "-", cb, (void *)(intptr_t)-10);
    lv_obj_set_pos(menos, 24, y);
    lv_obj_t *mais = ui_button(p, 96, 76, 14, COL_SURFACE, COL_DIVIDER, 1, &font_inter_36, COL_IVORY,
                               "+", cb, (void *)(intptr_t)10);
    lv_obj_set_pos(mais, 360, y);
    lv_obj_t *v = ui_label(p, &font_inter_36, COL_IVORY, "");
    lv_obj_set_width(v, 200);
    lv_obj_set_style_text_align(v, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(v, 140, y + 20);
    return v;
}

static void open_av_panel(void)
{
    close_av_panel();
#ifdef CONFIG_APP_PROGRAMACAO
    s_av_panel = nova_tela("Som e Tela", "Avisos, brilho e economia", NULL);
    s_vol_lbl = av_bloco(s_av_panel, 118, "Volume dos avisos", on_vol_delta);
    s_bri_lbl = av_bloco(s_av_panel, 230, "Brilho", on_bri_delta);

    lv_obj_t *b_tela = ui_button(s_av_panel, 208, 76, 14, COL_SURFACE, COL_DIVIDER, 1,
                                 &font_inter_20, COL_IVORY, "Orientação / Tela", on_tela_opt, NULL);
    lv_obj_set_pos(b_tela, 24, 350);

    lv_obj_t *b_eco = ui_button(s_av_panel, 208, 76, 14, COL_SURFACE, COL_DIVIDER, 1,
                                &font_inter_20, COL_IVORY, "Descanso econ.", on_eco, NULL);
    lv_obj_set_pos(b_eco, 248, 350);
#else
    s_av_panel = nova_tela("Som, Brilho e Tela", "Ajustes da placa", NULL);
    s_vol_lbl = av_bloco(s_av_panel, 118, "Volume geral", on_vol_delta);
    s_bri_lbl = av_bloco(s_av_panel, 230, "Brilho", on_bri_delta);

    lv_obj_t *b_tela = ui_button(s_av_panel, 208, 76, 14, COL_SURFACE, COL_DIVIDER, 1,
                                 &font_inter_20, COL_IVORY, "Orientação / Tela", on_tela_opt, NULL);
    lv_obj_set_pos(b_tela, 24, 350);

    lv_obj_t *b_som = ui_button(s_av_panel, 208, 76, 14, COL_SURFACE, COL_DIVIDER, 1,
                                &font_inter_20, COL_IVORY, "Sons por categoria", on_som_opt, NULL);
    lv_obj_set_pos(b_som, 248, 350);
#endif

    refresh_av_labels();
    nav_push_back(av_voltar);
}

// ---------- Conexões (c02) ----------

static void atualizar_conexoes(void)
{
    if (!s_con_panel) return;
    if (produto()->saude) {
        char sub[96] = "", t[3][48] = {{0}}, d[3][96] = {{0}};
        uint32_t cor[3] = {0};
        produto()->saude(sub, sizeof sub, t, d, cor);
        lv_label_set_text(s_con_lbl[0], sub);
        for (int i = 0; i < 3; i++) {
            lv_label_set_text(s_con_lbl[1 + i], t[i]);
            lv_obj_set_style_text_color(s_con_lbl[1 + i], lv_color_hex(cor[i] ? cor[i] : COL_IVORY), 0);
            lv_label_set_text(s_con_lbl[4 + i], d[i]);
        }
        return;
    }
    char b[96], t[48], d[96], m[64];
    b[0] = t[0] = d[0] = m[0] = 0;
    if (produto()->conexoes) produto()->conexoes(b, sizeof b, t, sizeof t, d, sizeof d, m, sizeof m);
    else strlcpy(b, "Broker · Não configurado", sizeof b);
    lv_label_set_text(s_con_lbl[0], b);
    lv_label_set_text(s_con_lbl[1], t[0] ? t : "Lumen offline");
    lv_label_set_text(s_con_lbl[4], d[0] ? d : "Sem dados do Lumen");

    // O contrato atual não traz presença do celular para a placa.
    lv_label_set_text(s_con_lbl[2], "Celular");
    lv_label_set_text(s_con_lbl[5], "Sem dado de presença na placa");

    lv_label_set_text(s_con_lbl[3], "Mensagens");
    lv_label_set_text(s_con_lbl[6], m);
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
#ifdef CONFIG_APP_PROGRAMACAO
    s_con_panel = nova_tela("Saúde", "", &s_con_lbl[0]);
#else
    s_con_panel = nova_tela("Conexões", "", &s_con_lbl[0]);
#endif
    // O host do broker e longo: uma linha com reticencias, sem passar da borda.
    lv_obj_set_width(s_con_lbl[0], 432);
    lv_label_set_long_mode(s_con_lbl[0], LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_height(s_con_lbl[0], lv_font_get_line_height(&font_inter_20));
    nova_linha(s_con_panel, 134, "", "", &s_con_lbl[1], &s_con_lbl[4]);
    nova_linha(s_con_panel, 214, "", "", &s_con_lbl[2], &s_con_lbl[5]);
    nova_linha(s_con_panel, 294, "", "", &s_con_lbl[3], &s_con_lbl[6]);
    for (int i = 0; i < 3; i++) {
        lv_obj_set_width(s_con_lbl[4 + i], 432);
        lv_label_set_long_mode(s_con_lbl[4 + i], LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_height(s_con_lbl[4 + i], lv_font_get_line_height(&font_inter_20));
    }
    atualizar_conexoes();
    s_con_timer = lv_timer_create(on_con_timer, 1000, NULL);
    nav_push_back(con_voltar);
}

void settings_conexoes_open(void)
{
    open_con_panel();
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
#ifdef CONFIG_APP_PROGRAMACAO
    nova_linha(s_sobre_panel, 124, b, perfil, NULL, NULL);
    nova_linha(s_sobre_panel, 198, "Memória livre", "", NULL, &s_sobre_lbl[0]);
    nova_linha(s_sobre_panel, 272, "Tempo ligado", "", NULL, &s_sobre_lbl[1]);
    lv_obj_t *b_sd = ui_button(s_sobre_panel, 432, 64, 14, COL_SURFACE, COL_DIVIDER, 1,
                               &font_inter_20, COL_IVORY, "Armazenamento", on_sd, NULL);
    lv_obj_set_pos(b_sd, 24, 372);
#else
    nova_linha(s_sobre_panel, 134, b, perfil, NULL, NULL);
    nova_linha(s_sobre_panel, 214, "Memória livre", "", NULL, &s_sobre_lbl[0]);
    nova_linha(s_sobre_panel, 294, "Tempo ligado", "", NULL, &s_sobre_lbl[1]);
#endif
    atualizar_sobre();
    s_sobre_timer = lv_timer_create(on_sobre_timer, 1000, NULL);
    nav_push_back(sobre_voltar);
}

// ---------- Tema da Casa Viva (Programação) ----------

static void close_tema_panel(void)
{
    nav_pop_back(tema_voltar);
    if (s_tema_panel) lv_obj_delete(s_tema_panel);
    s_tema_panel = NULL;
    memset(s_tema_btns, 0, sizeof s_tema_btns);
}

static void tema_voltar(void) { close_tema_panel(); }

static void atualizar_tema_botoes(void)
{
    int cur = produto()->tema_casa ? produto()->tema_casa(-1) : 0;
    for (int i = 0; i < 4; i++) {
        if (!s_tema_btns[i]) continue;
        bool sel = (i == cur);
        lv_obj_set_style_border_color(s_tema_btns[i], lv_color_hex(sel ? COL_AMBER : COL_DIVIDER), 0);
        lv_obj_t *lbl = lv_obj_get_child(s_tema_btns[i], 0);
        if (lbl) lv_obj_set_style_text_color(lbl, lv_color_hex(sel ? COL_AMBER : COL_IVORY), 0);
    }
}

static void on_tema_click(lv_event_t *e)
{
    if (nav_gesture_consumed()) return;
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (produto()->tema_casa) produto()->tema_casa(idx);
    atualizar_tema_botoes();
    audio_beep();
}

static void open_tema_panel(void)
{
    close_tema_panel();
    s_tema_panel = nova_tela("Tema da Casa", "Cenário da Casa Viva", NULL);
    static const char *const k_temas[4] = {
        "Cozy Cottage v2", "Cozy Cottage", "Jardim Japonês", "Vila Fantasia"
    };
    for (int i = 0; i < 4; i++) {
        lv_obj_t *b = ui_button(s_tema_panel, 432, 72, 14, COL_SURFACE, COL_DIVIDER, 1,
                                &font_inter_24, COL_IVORY, k_temas[i], on_tema_click, (void *)(intptr_t)i);
        lv_obj_set_pos(b, 24, 130 + i * 82);
        s_tema_btns[i] = b;
    }
    atualizar_tema_botoes();
    nav_push_back(tema_voltar);
}

// ---------- Troca de firmware (F4.1) ----------

static void close_troca_panel(void)
{
    nav_pop_back(troca_voltar);
    if (s_troca_panel) lv_obj_delete(s_troca_panel);
    s_troca_panel = NULL;
    s_troca_btn_ok = NULL;
    memset(s_troca_lbl, 0, sizeof(s_troca_lbl));
}

static void troca_voltar(void) { close_troca_panel(); }

static void on_troca_cancelar(lv_event_t *e)
{
    (void)e;
    if (nav_gesture_consumed()) return;
    close_troca_panel();
}

static void atualizar_troca_painel(const troca_info_t *info)
{
    if (!s_troca_panel || !info) return;
    char dst[64];
    if (info->alvo_versao[0]) snprintf(dst, sizeof dst, "%s · v%.24s", info->alvo_nome, info->alvo_versao);
    else snprintf(dst, sizeof dst, "%s", info->alvo_nome);
    lv_label_set_text(s_troca_lbl[0], dst);
    lv_label_set_text(s_troca_lbl[1], info->motivo);
    lv_obj_set_style_text_color(s_troca_lbl[1], lv_color_hex(info->disponivel ? COL_IVORY : COL_AMBER), 0);
    if (s_troca_btn_ok) {
        if (info->disponivel) lv_obj_remove_state(s_troca_btn_ok, LV_STATE_DISABLED);
        else lv_obj_add_state(s_troca_btn_ok, LV_STATE_DISABLED);
        lv_obj_set_style_border_color(s_troca_btn_ok, lv_color_hex(info->disponivel ? COL_AMBER : COL_DIVIDER), 0);
        lv_obj_t *lbl = lv_obj_get_child(s_troca_btn_ok, 0);
        if (lbl) lv_obj_set_style_text_color(lbl, lv_color_hex(info->disponivel ? COL_AMBER : COL_MUTED), 0);
    }
}

static void on_troca_confirmar(lv_event_t *e)
{
    (void)e;
    if (nav_gesture_consumed()) return;
    char motivo[80] = "";
    troca_estado_t st = troca_executar_alvo(s_troca_alvo, motivo, sizeof motivo);
    if (st != TROCA_OK) {
        troca_info_t info;
        troca_consultar_alvo(s_troca_alvo, &info);
        if (motivo[0]) snprintf(info.motivo, sizeof info.motivo, "%s", motivo);
        atualizar_troca_painel(&info);
    }
}

static void open_troca_panel(troca_alvo_t alvo)
{
    close_troca_panel();
    s_troca_alvo = alvo;
    troca_info_t info;
    troca_consultar_alvo(alvo, &info);
    char sub[64];
    snprintf(sub, sizeof sub, "Em uso: %s · v%.20s", info.em_uso, info.versao_uso);
    s_troca_panel = nova_tela("Trocar firmware", sub, NULL);
    nova_linha(s_troca_panel, 134, "Destino", "", NULL, &s_troca_lbl[0]);
    nova_linha(s_troca_panel, 214, "Estado antes do reinício", "", NULL, &s_troca_lbl[1]);
    lv_obj_set_width(s_troca_lbl[1], 432);
    lv_label_set_long_mode(s_troca_lbl[1], LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_height(s_troca_lbl[1], lv_font_get_line_height(&font_inter_20));

    lv_obj_t *av = ui_label(s_troca_panel, &font_inter_20, COL_MUTED,
                            "Tarefas, alarmes e ajustes ficam salvos antes de reiniciar.");
    lv_obj_set_width(av, 432);
    lv_label_set_long_mode(av, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_pos(av, 24, 304);

    lv_obj_t *b_cancel = ui_button(s_troca_panel, 204, 72, 14, COL_SURFACE, COL_DIVIDER, 1,
                                   &font_inter_24, COL_IVORY, "Cancelar", on_troca_cancelar, NULL);
    lv_obj_set_pos(b_cancel, 24, 382);

    s_troca_btn_ok = ui_button(s_troca_panel, 212, 72, 14, COL_SURFACE, COL_AMBER, 1,
                               &font_inter_24, COL_AMBER, "Reiniciar", on_troca_confirmar, NULL);
    lv_obj_set_pos(s_troca_btn_ok, 244, 382);

    atualizar_troca_painel(&info);
    nav_push_back(troca_voltar);
}

// ---------- Configurações (c01) ----------
// Painel fora da faixa. Os subpainéis abrem por cima e mantêm este por baixo, então o gesto
// de voltar de cada um retorna para cá; daqui, para o Descanso.

static void on_wifi(lv_event_t *e) { (void)e; if (nav_gesture_consumed()) return; if (produto()->abrir_wifi) produto()->abrir_wifi(); }
static void on_con(lv_event_t *e) { (void)e; if (nav_gesture_consumed()) return; open_con_panel(); }
static void on_pair(lv_event_t *e) { (void)e; if (nav_gesture_consumed()) return; if (produto()->parear) produto()->parear(); }
static void on_char(lv_event_t *e)
{
    (void)e;
    if (nav_gesture_consumed()) return;
#ifdef CONFIG_APP_PROGRAMACAO
    if (produto()->abrir_galeria_casa) produto()->abrir_galeria_casa();
    else open_tema_panel();
#else
    settings_ui_close();
    bento_showcase_open(&font_inter_24, &font_inter_20);
#endif
}
static void on_av(lv_event_t *e) { (void)e; if (nav_gesture_consumed()) return; open_av_panel(); }
#if !defined(CONFIG_APP_PROGRAMACAO) && !defined(CONFIG_APP_TRABALHO)
static void on_tasks(lv_event_t *e)
{
    (void)e;
    if (nav_gesture_consumed()) return;
    settings_ui_close();
    nav_goto(NAV_TAREFAS);
}
#endif
static void on_sd(lv_event_t *e) { (void)e; if (nav_gesture_consumed()) return; sdcard_ui_open(); }
static void on_sobre(lv_event_t *e) { (void)e; if (nav_gesture_consumed()) return; open_sobre_panel(); }
static void on_troca(lv_event_t *e)
{
    if (nav_gesture_consumed()) return;
    troca_alvo_t alvo = (troca_alvo_t)(intptr_t)lv_event_get_user_data(e);
    open_troca_panel(alvo);
}

static void add_troca_btn(lv_obj_t *parent, int x, int y, int w, int h,
                          const char *rotulo, troca_alvo_t alvo)
{
    lv_obj_t *b = ui_button(parent, w, h, 14, COL_SURFACE, COL_AMBER, 1,
                            &font_inter_20, COL_IVORY, rotulo, on_troca, (void *)(intptr_t)alvo);
    lv_obj_set_pos(b, x, y);
}

static void add_grid_btn(lv_obj_t *parent, int col, int row, const char *txt,
                         const lv_font_t *font, lv_event_cb_t cb)
{
    lv_obj_t *b = ui_button(parent, 208, 66, 14, COL_SURFACE, COL_DIVIDER, 1, font, COL_IVORY,
                            txt, cb, NULL);
    lv_obj_set_pos(b, col ? 248 : 24, 124 + 68 * row);
}

void settings_ui_open(void)
{
    if (s_panel) settings_ui_close();

#ifdef CONFIG_APP_TRABALHO
    const char *sub_uso = "Em uso: Trabalho";
#elif defined(CONFIG_APP_PROGRAMACAO)
    const char *sub_uso = "Em uso: Programação";
#else
    const char *sub_uso = "Ajustes da placa";
#endif
    s_panel = nova_tela("Configurações", sub_uso, NULL);

#ifdef CONFIG_APP_PROGRAMACAO
    add_grid_btn(s_panel, 0, 0, "Wi-Fi e Portal", &font_inter_24, on_wifi);
    add_grid_btn(s_panel, 1, 0, "Saúde", &font_inter_24, on_con);
    add_grid_btn(s_panel, 0, 1, "Habitat e Agentes", &font_inter_20, on_char);
    add_grid_btn(s_panel, 1, 1, "Som e Tela", &font_inter_24, on_av);
    add_grid_btn(s_panel, 0, 2, "Pareamento", &font_inter_24, on_pair);
    add_grid_btn(s_panel, 1, 2, "Sobre", &font_inter_24, on_sobre);

    add_troca_btn(s_panel, 24, 380, 208, 64, "Trabalho", TROCA_ALVO_TRABALHO);
    add_troca_btn(s_panel, 248, 380, 208, 64, "Pokémon", TROCA_ALVO_POKEMON);
#elif defined(CONFIG_APP_TRABALHO)
    static const struct {
        int x, y, w, h;
        const char *txt;
        const lv_font_t *font;
        lv_event_cb_t cb;
    } k_trabalho_btns[] = {
        {24, 132, 208, 92, "Wi-Fi e Portal", &font_inter_24, on_wifi},
        {248, 132, 208, 92, "Som, brilho e tela", &font_inter_20, on_av},
        {24, 240, 208, 92, "Armazenamento", &font_inter_20, on_sd},
        {248, 240, 208, 92, "Sobre", &font_inter_24, on_sobre},
    };
    for (unsigned i = 0; i < sizeof k_trabalho_btns / sizeof k_trabalho_btns[0]; i++) {
        lv_obj_t *b = ui_button(s_panel, k_trabalho_btns[i].w, k_trabalho_btns[i].h, 14, COL_SURFACE, COL_DIVIDER, 1,
                                k_trabalho_btns[i].font, COL_IVORY, k_trabalho_btns[i].txt, k_trabalho_btns[i].cb, NULL);
        lv_obj_set_pos(b, k_trabalho_btns[i].x, k_trabalho_btns[i].y);
    }

    add_troca_btn(s_panel, 24, 384, 208, 66, "Programação", TROCA_ALVO_PROGRAMACAO);
    add_troca_btn(s_panel, 248, 384, 208, 66, "Pokémon", TROCA_ALVO_POKEMON);
#else
    add_grid_btn(s_panel, 0, 0, "Wi-Fi e Portal", &font_inter_24, on_wifi);
    add_grid_btn(s_panel, 1, 0, "Conexões", &font_inter_24, on_con);
    add_grid_btn(s_panel, 0, 1, "Pareamento", &font_inter_24, on_pair);
    add_grid_btn(s_panel, 1, 1, "Personagem", &font_inter_24, on_char);
    add_grid_btn(s_panel, 0, 2, "Som, brilho e tela", &font_inter_20, on_av);
    add_grid_btn(s_panel, 1, 2, "Tarefas e Alarmes", &font_inter_20, on_tasks);
    add_grid_btn(s_panel, 0, 3, "Armazenamento", &font_inter_20, on_sd);
    add_grid_btn(s_panel, 1, 3, "Sobre", &font_inter_24, on_sobre);

    add_troca_btn(s_panel, 24, 402, 432, 58, "Trocar firmware", TROCA_ALVO_PADRAO);
#endif
    nav_push_back(settings_voltar);
}

void settings_ui_close(void)
{
    descanso_eco_ajustes_fechar();
    close_tela_panel();
#ifndef CONFIG_APP_PROGRAMACAO
    close_som_panel();
#endif
    close_av_panel();
    close_con_panel();
    close_sobre_panel();
    close_tema_panel();
    close_troca_panel();
    nav_pop_back(settings_voltar);
    if (s_panel) lv_obj_delete(s_panel);
    s_panel = NULL;
}

static void settings_voltar(void) { settings_ui_close(); }

bool settings_ui_is_open(void)
{
    return s_panel != NULL || s_av_panel != NULL || s_tela_panel != NULL ||
#ifndef CONFIG_APP_PROGRAMACAO
           s_som_panel != NULL || s_cat_panel != NULL ||
#endif
           s_con_panel != NULL ||
           s_sobre_panel != NULL || s_tema_panel != NULL || s_troca_panel != NULL;
}
