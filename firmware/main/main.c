// Firmware base para a Waveshare ESP32-S3-Touch-AMOLED-2.16:
// tela redonda com relógio, estado do Wi-Fi, bateria e um botão para testar o toque.
#include <stdio.h>
#include <time.h>
#include "bsp/esp-bsp.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "lvgl.h"
#include "nvs_flash.h"
#include "battery.h"
#include "net.h"

static const char *TAG = "main";

static lv_obj_t *s_clock, *s_date, *s_wifi, *s_batt, *s_taps_label;
static int s_taps;
static bool s_has_pmu;

static void on_tap(lv_event_t *e)
{
    lv_label_set_text_fmt(s_taps_label, "Toques: %d", ++s_taps);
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

    char ip[16];
    net_ip(ip, sizeof(ip));
    if (!net_configured()) {
        lv_label_set_text(s_wifi, LV_SYMBOL_WIFI " sem rede configurada");
    } else if (ip[0]) {
        lv_label_set_text_fmt(s_wifi, LV_SYMBOL_WIFI " %s", ip);
    } else {
        lv_label_set_text(s_wifi, LV_SYMBOL_WIFI " conectando...");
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

    // A tela é redonda: tudo centralizado em coluna, longe das bordas.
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

    lv_obj_t *btn = lv_button_create(col);
    lv_obj_set_size(btn, 220, 64);
    lv_obj_set_style_radius(btn, 32, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x1E88E5), 0);
    lv_obj_add_event_cb(btn, on_tap, LV_EVENT_CLICKED, NULL);
    s_taps_label = label(btn, &lv_font_montserrat_20, lv_color_white());
    lv_label_set_text(s_taps_label, "Toque aqui");
    lv_obj_center(s_taps_label);

    refresh(NULL);
    lv_timer_create(refresh, 1000, NULL);
}

void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    bsp_display_start();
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

    net_start();

    bsp_display_lock(-1);
    build_ui();
    bsp_display_unlock();
}
