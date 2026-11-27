// Espelho opcional de tarefas, memorias, alarmes e conversas no cartao SD (V11.3)
// e tela de estado 480x480 estilo Segunda Mente (14-sem-cartao.png).
// Nunca formata o cartao automaticamente e mantem a NVS da flash como fonte segura.
#include "sdcard_store.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "bsp/esp-bsp.h"
#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "fonts.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "lvgl.h"

#define SD_DIR BSP_SD_MOUNT_POINT "/assistente"

static const char *TAG = "sd_store";

static bool s_mounted = false;
static esp_err_t s_mount_err = ESP_ERR_NOT_FOUND;
static SemaphoreHandle_t s_lock = NULL;
static lv_obj_t *s_panel = NULL;

static void ensure_lock(void)
{
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
}

void sdcard_store_set_mounted(bool mounted, esp_err_t mount_err)
{
    ensure_lock();
    s_mounted = mounted && (bsp_sdcard != NULL);
    s_mount_err = mount_err;
}

bool sdcard_is_mounted(void)
{
    if (!s_mounted || bsp_sdcard == NULL) return false;
    uint64_t tot = 0, fr = 0;
    return esp_vfs_fat_info(BSP_SD_MOUNT_POINT, &tot, &fr) == ESP_OK;
}

static bool valid_name(const char *name)
{
    if (!name || !name[0]) return false;
    for (const char *p = name; *p; p++) {
        char c = *p;
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) {
            return false;
        }
    }
    return strlen(name) <= 24;
}

static void ensure_dir(void)
{
    if (mkdir(SD_DIR, 0775) != 0 && errno != EEXIST) {
        ESP_LOGW(TAG, "mkdir %s falhou: errno=%d", SD_DIR, errno);
    }
}

bool sdcard_store_save_json(const char *name, const char *json)
{
    if (!sdcard_is_mounted() || !valid_name(name) || !json) return false;
    ensure_lock();
    if (!s_lock) return false;

    char tmp[96], dst[96];
    snprintf(tmp, sizeof(tmp), SD_DIR "/%s.tmp", name);
    snprintf(dst, sizeof(dst), SD_DIR "/%s.json", name);

    xSemaphoreTake(s_lock, portMAX_DELAY);
    ensure_dir();
    bool ok = false;
    FILE *f = fopen(tmp, "wb");
    if (f) {
        size_t len = strlen(json);
        ok = (fwrite(json, 1, len, f) == len);
        if (fclose(f) != 0) ok = false;
        if (ok) {
            remove(dst);
            if (rename(tmp, dst) != 0) ok = false;
        } else {
            remove(tmp);
        }
    }
    xSemaphoreGive(s_lock);
    return ok;
}

bool sdcard_store_load_json(const char *name, char *buf, size_t cap)
{
    if (!sdcard_is_mounted() || !valid_name(name) || !buf || cap < 2) return false;
    ensure_lock();
    if (!s_lock) return false;

    char path[96];
    snprintf(path, sizeof(path), SD_DIR "/%s.json", name);

    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool ok = false;
    FILE *f = fopen(path, "rb");
    if (f) {
        size_t n = fread(buf, 1, cap - 1, f);
        buf[n] = '\0';
        ok = (n > 1);
        fclose(f);
    }
    xSemaphoreGive(s_lock);
    return ok;
}

bool sdcard_store_append_turn(const char *persona, const char *heard, const char *answer)
{
    if (!sdcard_is_mounted() || !heard || !heard[0]) return false;
    ensure_lock();
    if (!s_lock) return false;

    cJSON *obj = cJSON_CreateObject();
    if (!obj) return false;
    cJSON_AddNumberToObject(obj, "ts", (double)time(NULL));
    cJSON_AddStringToObject(obj, "persona", persona ? persona : "");
    cJSON_AddStringToObject(obj, "heard", heard);
    cJSON_AddStringToObject(obj, "answer", answer ? answer : "");
    char *line = cJSON_PrintUnformatted(obj);
    cJSON_Delete(obj);
    if (!line) return false;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    ensure_dir();
    bool ok = false;
    FILE *f = fopen(SD_DIR "/conversas.jsonl", "ab");
    if (f) {
        size_t len = strlen(line);
        ok = (fwrite(line, 1, len, f) == len && fwrite("\n", 1, 1, f) == 1);
        fclose(f);
    }
    xSemaphoreGive(s_lock);
    free(line);
    return ok;
}

static lv_obj_t *make_lbl(lv_obj_t *parent, const lv_font_t *font, uint32_t hex, const char *txt)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(hex), 0);
    lv_label_set_text(l, txt);
    return l;
}

static void on_back(lv_event_t *e)
{
    (void)e;
    sdcard_ui_close();
}

void sdcard_ui_open(void)
{
    if (s_panel) return;

    s_panel = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_panel);
    lv_obj_set_size(s_panel, 480, 480);
    lv_obj_set_style_bg_color(s_panel, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_panel, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_panel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_panel, LV_OBJ_FLAG_SCROLLABLE);

    bool mounted = sdcard_is_mounted();
    make_lbl(s_panel, &font_inter_36, 0xF3EEE6, mounted ? "Cartão SD" : "Sem cartão SD");
    // Alinha o titulo no topo com margem padrao.
    lv_obj_t *title = lv_obj_get_child(s_panel, 0);
    lv_obj_set_pos(title, 28, 22);

    lv_obj_t *back = lv_button_create(s_panel);
    lv_obj_set_size(back, 116, 52);
    lv_obj_align(back, LV_ALIGN_TOP_RIGHT, -20, 20);
    lv_obj_set_style_bg_color(back, lv_color_hex(0x1C1B19), 0);
    lv_obj_set_style_bg_opa(back, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(back, 1, 0);
    lv_obj_set_style_border_color(back, lv_color_hex(0x33312E), 0);
    lv_obj_set_style_radius(back, 26, 0);
    lv_obj_set_style_shadow_width(back, 0, 0);
    lv_obj_add_event_cb(back, on_back, LV_EVENT_CLICKED, NULL);
    lv_obj_t *bl = make_lbl(back, &font_inter_20, 0xE99A3D, "Voltar");
    lv_obj_center(bl);

    lv_obj_t *card = lv_obj_create(s_panel);
    lv_obj_remove_style_all(card);
    lv_obj_set_size(card, 424, 240);
    lv_obj_set_pos(card, 28, 102);
    lv_obj_set_style_radius(card, 20, 0);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x1C1B19), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(mounted ? 0xE99A3D : 0x33312E), 0);
    lv_obj_set_style_pad_all(card, 22, 0);

    char msg[256];
    if (mounted) {
        uint64_t tot = 0, free_b = 0;
        esp_vfs_fat_info(BSP_SD_MOUNT_POINT, &tot, &free_b);
        snprintf(msg, sizeof(msg),
                 "Montado em %s\n%llu MB livres de %llu MB\n\nEspelho ativo:\ntasks.json · memory.json\nalarms.json · conversas.jsonl",
                 BSP_SD_MOUNT_POINT,
                 (unsigned long long)(free_b / (1024 * 1024)),
                 (unsigned long long)(tot / (1024 * 1024)));
        make_lbl(card, &font_inter_20, 0xE99A3D, LV_SYMBOL_SD_CARD " Cartão pronto");
    } else {
        snprintf(msg, sizeof(msg),
                 "Não montado (%s).\nPossível cartão em exFAT ou ausente.\n\nO assistente segue funcionando normalmente pela memória interna (NVS).",
                 esp_err_to_name(s_mount_err));
        make_lbl(card, &font_inter_20, 0xAAA6A0, LV_SYMBOL_SD_CARD " Cartão indisponível");
    }

    lv_obj_t *body = make_lbl(card, &font_inter_20, 0xF3EEE6, msg);
    lv_obj_set_width(body, 380);
    lv_label_set_long_mode(body, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_pos(body, 0, 38);

    lv_obj_t *foot = make_lbl(s_panel, &font_inter_20, 0xAAA6A0,
                              mounted ? "Dados salvos também na NVS da placa."
                                      : "Formatação FAT32 depende da sua confirmação.");
    lv_obj_set_width(foot, 424);
    lv_label_set_long_mode(foot, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(foot, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(foot, LV_ALIGN_BOTTOM_MID, 0, -28);
}

void sdcard_ui_close(void)
{
    if (s_panel) lv_obj_delete(s_panel);
    s_panel = NULL;
}

bool sdcard_ui_is_open(void)
{
    return s_panel != NULL;
}
