// Firmware base para a Waveshare ESP32-S3-Touch-AMOLED-2.16:
// tela quadrada com relógio, estado do Wi-Fi, bateria e um botão para testar o toque.
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "ai.h"
#include "bsp/esp-bsp.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "lvgl.h"
#include "nvs_flash.h"
#include "audio.h"
#include "battery.h"
#include "harness.h"
#include "net.h"
#include "wifi_ui.h"

static const char *TAG = "main";

static lv_obj_t *s_clock, *s_date, *s_wifi, *s_batt, *s_meter, *s_rec_label;
static bool s_has_pmu, s_has_audio, s_has_ai;

static void on_wifi(lv_event_t *e) { wifi_ui_open(); }

static void on_recorded(const int16_t *pcm, int samples, int rate) { ai_ask(pcm, samples, rate); }

static void on_ask(lv_event_t *e)
{
    // Sem assistente configurado, o botão volta a ser o teste de gravar e tocar.
    if (s_has_ai) audio_record(on_recorded);
    else audio_record_and_play();
}

// A fonte Montserrat embutida no LVGL não tem acentos (V1 troca a fonte):
// por enquanto troca as letras acentuadas do português pela letra sem acento.
static void strip_accents(char *s)
{
    // Segundo byte UTF-8 depois de 0xC3 -> letra sem acento (minúsculas e maiúsculas).
    static const char from[] = "\xa0\xa1\xa2\xa3\xa4" "\xa7" "\xa8\xa9\xaa\xab" "\xac\xad\xae\xaf" "\xb1"
                               "\xb2\xb3\xb4\xb5\xb6" "\xb9\xba\xbb\xbc"
                               "\x80\x81\x82\x83\x84" "\x87" "\x88\x89\x8a\x8b" "\x8c\x8d\x8e\x8f" "\x91"
                               "\x92\x93\x94\x95\x96" "\x99\x9a\x9b\x9c";
    static const char to[] = "aaaaa" "c" "eeee" "iiii" "n" "ooooo" "uuuu"
                             "AAAAA" "C" "EEEE" "IIII" "N" "OOOOO" "UUUU";
    _Static_assert(sizeof(from) == sizeof(to), "tabelas de acento desalinhadas");
    char *w = s;
    for (const char *r = s; *r; r++) {
        if ((unsigned char)r[0] == 0xC3 && r[1]) {
            const char *p = strchr(from, r[1]);
            *w++ = p ? to[p - from] : '?';
            r++;
        } else if ((unsigned char)r[0] >= 0x80) {
            // outro caractere fora do ASCII: pula os bytes de continuação
            if (((unsigned char)r[0] & 0xC0) == 0xC0) *w++ = ' ';
        } else {
            *w++ = *r;
        }
    }
    *w = '\0';
}

static void refresh_audio(lv_timer_t *t)
{
    static ai_state_t last = AI_OFF;
    if (!s_has_audio) {
        lv_label_set_text(s_rec_label, LV_SYMBOL_WARNING " audio indisponivel");
        return;
    }
    lv_bar_set_value(s_meter, audio_level(), LV_ANIM_OFF);
    ai_state_t st = ai_state();
    if (st != last && (st == AI_DONE || st == AI_ERROR)) audio_beep();  // D17: bipe ao responder
    last = st;

    static EXT_RAM_BSS_ATTR char heard[512], answer[2048], text[2700];
    if (audio_state() == AUDIO_RECORDING) {
        lv_label_set_text_fmt(s_rec_label, LV_SYMBOL_AUDIO " Ouvindo... %d.%d s",
                              audio_record_ms() / 1000, (audio_record_ms() % 1000) / 100);
        return;
    }
    switch (st) {
    case AI_TRANSCRIBING:
        lv_label_set_text(s_rec_label, "Transcrevendo...");
        break;
    case AI_THINKING:
    case AI_DONE:
    case AI_ERROR:
        ai_texts(heard, sizeof(heard), answer, sizeof(answer));
        snprintf(text, sizeof(text), "\"%s\"\n%s", heard,
                 answer[0] ? answer : (st == AI_THINKING ? "Pensando..." : ""));
        strip_accents(text);
        lv_label_set_text(s_rec_label, text);
        break;
    default:
        if (audio_state() == AUDIO_PLAYING) lv_label_set_text(s_rec_label, LV_SYMBOL_PLAY " Tocando...");
        else lv_label_set_text(s_rec_label, s_has_ai ? "Toque em Perguntar e fale" : LV_SYMBOL_AUDIO " Fale perto da placa");
    }
}

static void refresh(lv_timer_t *t)
{
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    if (net_time_synced()) {
        // A fonte Montserrat embutida no LVGL não tem acentos: textos da tela sem acento.
        static const char *dias[] = {"dom", "seg", "ter", "qua", "qui", "sex", "sab"};
        lv_label_set_text_fmt(s_clock, "%02d:%02d", tm.tm_hour, tm.tm_min);
        lv_label_set_text_fmt(s_date, "%s, %02d/%02d/%04d", dias[tm.tm_wday], tm.tm_mday,
                              tm.tm_mon + 1, tm.tm_year + 1900);
    } else {
        lv_label_set_text(s_clock, "--:--");
        lv_label_set_text(s_date, "aguardando hora da internet");
    }

    char ip[16], ssid[33];
    net_ip(ip, sizeof(ip));
    net_ssid(ssid, sizeof(ssid));
    if (net_new_state() == NET_NEW_FAILED && !ip[0]) {
        lv_label_set_text(s_wifi, LV_SYMBOL_WARNING " senha errada ou rede longe");
    } else if (ip[0]) {
        lv_label_set_text_fmt(s_wifi, LV_SYMBOL_WIFI " %s", ssid);
    } else if (ssid[0]) {
        lv_label_set_text_fmt(s_wifi, LV_SYMBOL_WIFI " conectando a %s...", ssid);
    } else if (!net_configured()) {
        lv_label_set_text(s_wifi, LV_SYMBOL_WIFI " sem rede: toque em Wi-Fi");
    } else {
        lv_label_set_text(s_wifi, LV_SYMBOL_WIFI " procurando rede conhecida...");
    }

    battery_status_t b;
    if (!s_has_pmu || battery_read(&b) != ESP_OK) {
        lv_label_set_text(s_batt, LV_SYMBOL_WARNING " PMU sem resposta");
    } else if (!b.battery_present) {
        lv_label_set_text(s_batt, LV_SYMBOL_USB " sem bateria");
    } else {
        const char *icon = b.charging ? LV_SYMBOL_CHARGE
                         : b.percent > 75 ? LV_SYMBOL_BATTERY_FULL
                         : b.percent > 50 ? LV_SYMBOL_BATTERY_3
                         : b.percent > 25 ? LV_SYMBOL_BATTERY_2
                         : b.percent > 10 ? LV_SYMBOL_BATTERY_1
                                          : LV_SYMBOL_BATTERY_EMPTY;
        lv_label_set_text_fmt(s_batt, "%s %d%%  %d.%02d V", icon, b.percent,
                              b.voltage_mv / 1000, (b.voltage_mv % 1000) / 10);
    }
}

static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, lv_color_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, color, 0);
    return l;
}

static void build_ui(void)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, lv_color_black(), 0);  // preto = pixel apagado no AMOLED
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    // Tela quadrada 480x480: tudo centralizado em coluna.
    lv_obj_t *col = lv_obj_create(scr);
    lv_obj_remove_style_all(col);
    lv_obj_set_size(col, 360, 400);
    lv_obj_center(col);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(col, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(col, 14, 0);

    lv_color_t dim = lv_color_hex(0x9AA0A6);
    s_batt = label(col, &lv_font_montserrat_20, dim);
    s_clock = label(col, &lv_font_montserrat_48, lv_color_white());
    lv_obj_set_style_transform_scale(s_clock, 384, 0);  // 1,5x
    lv_obj_set_style_transform_pivot_x(s_clock, LV_PCT(50), 0);
    lv_obj_set_style_transform_pivot_y(s_clock, LV_PCT(50), 0);
    lv_obj_set_style_pad_ver(s_clock, 14, 0);
    s_date = label(col, &lv_font_montserrat_20, dim);
    s_wifi = label(col, &lv_font_montserrat_20, dim);

    // Medidor de volume do microfone
    s_meter = lv_bar_create(col);
    lv_obj_set_size(s_meter, 300, 14);
    lv_bar_set_range(s_meter, 0, 100);
    lv_obj_set_style_bg_color(s_meter, lv_color_hex(0x2A2A2A), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_meter, lv_color_hex(0x43A047), LV_PART_INDICATOR);
    s_rec_label = label(col, &lv_font_montserrat_20, dim);
    lv_obj_set_width(s_rec_label, 330);
    lv_label_set_long_mode(s_rec_label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(s_rec_label, LV_TEXT_ALIGN_CENTER, 0);

    // Dois botões lado a lado
    lv_obj_t *row = lv_obj_create(col);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, 340, 60);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    static const struct { const char *text; uint32_t color; lv_event_cb_t cb; } btns[] = {
        {LV_SYMBOL_WIFI " Wi-Fi", 0xAAA6A0, on_wifi},
        {LV_SYMBOL_AUDIO " Perguntar", 0xE99A3D, on_ask},
    };
    for (int i = 0; i < 2; i++) {
        lv_obj_t *btn = lv_button_create(row);
        lv_obj_set_size(btn, 160, 56);
        lv_obj_set_style_radius(btn, 28, 0);
        lv_obj_set_style_bg_color(btn, lv_color_hex(btns[i].color), 0);
        lv_obj_add_event_cb(btn, btns[i].cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t *l = label(btn, &lv_font_montserrat_20, lv_color_white());
        lv_label_set_text(l, btns[i].text);
        lv_obj_center(l);
    }

    refresh(NULL);
    lv_timer_create(refresh, 1000, NULL);
    lv_timer_create(refresh_audio, 150, NULL);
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

void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    lv_display_t *disp = bsp_display_start();
    if (disp) use_internal_draw_buffers(disp);
    bsp_display_brightness_set(80);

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

    esp_err_t sd_err = bsp_sdcard_mount();
    if (sd_err == ESP_OK) {
        uint64_t total = 0, free_b = 0;
        esp_vfs_fat_info(BSP_SD_MOUNT_POINT, &total, &free_b);
        ESP_LOGI(TAG, "cartão SD montado em %s: %llu MB livres de %llu MB",
                 BSP_SD_MOUNT_POINT,
                 (unsigned long long)(free_b / (1024 * 1024)),
                 (unsigned long long)(total / (1024 * 1024)));
    } else {
        ESP_LOGW(TAG, "cartão SD não montado (%s)", esp_err_to_name(sd_err));
    }

    net_start();
    s_has_ai = ai_start();

    bsp_display_lock(-1);
    build_ui();
    bsp_display_unlock();

    harness_start(disp);
}
