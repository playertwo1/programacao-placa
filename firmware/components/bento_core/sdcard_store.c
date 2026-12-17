// Detecção, espelho opcional em FAT32 e formatação segura sob confirmação do cartão SD (V11).
// Nunca formata o cartão automaticamente no boot; a NVS da flash permanece como fallback seguro.
#include "ui_common.h"
#include "sdcard_store.h"
#include "util.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "bsp/esp-bsp.h"
#include "cJSON.h"
#include "driver/sdmmc_host.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "fonts.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "nav.h"
#include "sdmmc_cmd.h"

#define SD_DIR BSP_SD_MOUNT_POINT "/assistente"

static const char *TAG = "sd_store";

static bool s_mounted = false;
static bool s_present = false;
static esp_err_t s_mount_err = ESP_ERR_NOT_FOUND;
static char s_fs_type[16] = "Ausente";
static char s_card_name[16] = "";
static uint64_t s_cap_mb = 0;

static SemaphoreHandle_t s_lock = NULL;
static lv_obj_t *s_panel = NULL;
static lv_obj_t *s_back_btn = NULL;
static lv_obj_t *s_fmt_btn = NULL;
static lv_obj_t *s_fmt_lbl = NULL;
static lv_obj_t *s_fmt_foot = NULL;
static lv_timer_t *s_fmt_timer = NULL;
static int64_t s_fmt_hold_start_us = 0;
static bool s_fmt_running = false;
static bool s_nav_bloqueado = false;  // nav_block(true) ativo durante a formatação
static sdmmc_card_t *s_raw_card = NULL;
static sdmmc_host_t s_raw_host;
static bool s_raw_host_open = false;

static void ensure_lock(void)
{
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
}

void sdcard_raw_close(void)
{
    if (s_raw_host_open) {
        if (s_raw_host.deinit) s_raw_host.deinit();
        s_raw_host_open = false;
    }
    free(s_raw_card);
    s_raw_card = NULL;
}

static sdmmc_host_t make_sd_host(void)
{
    sdmmc_host_t h = SDMMC_HOST_DEFAULT();
    // Clock conservador de 10 MHz evita timeouts 0x107 em leitura contínua 1-bit.
    h.max_freq_khz = 10000;
    return h;
}

static sdmmc_slot_config_t make_slot_cfg(void)
{
    sdmmc_slot_config_t cfg = {
        .clk = BSP_SD_CLK,
        .cmd = BSP_SD_CMD,
        .d0 = BSP_SD_D0,
        .d1 = GPIO_NUM_NC,
        .d2 = GPIO_NUM_NC,
        .d3 = GPIO_NUM_NC,
        .d4 = GPIO_NUM_NC,
        .d5 = GPIO_NUM_NC,
        .d6 = GPIO_NUM_NC,
        .d7 = GPIO_NUM_NC,
        .cd = SDMMC_SLOT_NO_CD,
        .wp = SDMMC_SLOT_NO_WP,
        .width = 1,
        .flags = SDMMC_SLOT_FLAG_INTERNAL_PULLUP,
    };
    return cfg;
}

static void copy_cid_name(const char *raw_name, char *out, size_t len)
{
    size_t o = 0;
    for (size_t i = 0; i < 5 && o + 1 < len && raw_name[i]; i++) {
        unsigned char c = (unsigned char)raw_name[i];
        if (isprint(c) && !isspace(c)) out[o++] = (char)c;
    }
    out[o] = '\0';
    if (!out[0]) strlcpy(out, "microSD", len);
}

static void detect_vbr_fs(const uint8_t *sec, char *fs, size_t len)
{
    if (memcmp(sec + 3, "EXFAT   ", 8) == 0) strlcpy(fs, "exFAT", len);
    else if (memcmp(sec + 3, "NTFS    ", 8) == 0) strlcpy(fs, "NTFS", len);
    else if (memcmp(sec + 82, "FAT32   ", 8) == 0) strlcpy(fs, "FAT32?", len);
    else if (memcmp(sec + 54, "FAT16   ", 8) == 0 || memcmp(sec + 54, "FAT12   ", 8) == 0) strlcpy(fs, "FAT16", len);
}

static void probe_raw_card_readonly(void)
{
    sdcard_raw_close();
    sdmmc_host_t host = make_sd_host();
    sdmmc_slot_config_t slot_cfg = make_slot_cfg();
    sdmmc_card_t *card = heap_caps_malloc(sizeof(sdmmc_card_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!card) return;
    memset(card, 0, sizeof(*card));

    bool host_inited = false;
    bool found = false;
    char fs[16] = "Ausente";
    char name[16] = "";
    uint64_t cap_mb = 0;

    if (host.init && host.init() == ESP_OK) {
        host_inited = true;
        if (sdmmc_host_init_slot(host.slot, &slot_cfg) == ESP_OK &&
            sdmmc_card_init(&host, card) == ESP_OK) {
            found = true;
            copy_cid_name(card->cid.name, name, sizeof(name));
            cap_mb = ((uint64_t)card->csd.capacity * (uint64_t)card->csd.sector_size) / (1024ULL * 1024ULL);
            strlcpy(fs, "Não-FAT32", sizeof(fs));

            uint8_t *sec = heap_caps_malloc(512, MALLOC_CAP_DMA);
            if (sec && sdmmc_read_sectors(card, sec, 0, 1) == ESP_OK) {
                detect_vbr_fs(sec, fs, sizeof(fs));
                if (strcmp(fs, "Não-FAT32") == 0 && sec[510] == 0x55 && sec[511] == 0xAA) {
                    uint8_t ptype = sec[0x1BE + 4];
                    if (ptype == 0xEE) {
                        strlcpy(fs, "GPT", sizeof(fs));
                    } else if (ptype == 0x07 || ptype == 0x0B || ptype == 0x0C || ptype == 0x06 || ptype == 0x0E) {
                        uint32_t lba = (uint32_t)sec[0x1C6] |
                                       ((uint32_t)sec[0x1C7] << 8) |
                                       ((uint32_t)sec[0x1C8] << 16) |
                                       ((uint32_t)sec[0x1C9] << 24);
                        if (lba > 0 && sdmmc_read_sectors(card, sec, lba, 1) == ESP_OK) {
                            detect_vbr_fs(sec, fs, sizeof(fs));
                        }
                    }
                }
            }
            free(sec);
        }
    }
    if (host_inited && host.deinit) host.deinit();
    free(card);

    ensure_lock();
    if (s_lock) xSemaphoreTake(s_lock, portMAX_DELAY);
    s_present = found;
    strlcpy(s_fs_type, fs, sizeof(s_fs_type));
    strlcpy(s_card_name, name, sizeof(s_card_name));
    s_cap_mb = cap_mb;
    if (s_lock) xSemaphoreGive(s_lock);

    if (found) {
        ESP_LOGW(TAG, "cartão físico detectado: %s (%llu MB) formato=%s", name,
                 (unsigned long long)cap_mb, fs);
    }
}

bool sdcard_raw_read_sectors(uint32_t lba, uint32_t count, uint8_t *dst_dma)
{
    if (!dst_dma || count == 0 || count > 32) return false;
    ensure_lock();
    if (s_lock) xSemaphoreTake(s_lock, portMAX_DELAY);

    bool ok = false;
    for (int attempt = 0; attempt < 3 && !ok; attempt++) {
        sdmmc_card_t *card = (s_mounted && bsp_sdcard) ? bsp_sdcard : s_raw_card;
        if (!card) {
            s_raw_host = make_sd_host();
            sdmmc_slot_config_t slot_cfg = make_slot_cfg();
            s_raw_card = heap_caps_malloc(sizeof(sdmmc_card_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
            if (s_raw_card) {
                memset(s_raw_card, 0, sizeof(*s_raw_card));
                if (s_raw_host.init && s_raw_host.init() == ESP_OK) {
                    s_raw_host_open = true;
                    if (sdmmc_host_init_slot(s_raw_host.slot, &slot_cfg) == ESP_OK &&
                        sdmmc_card_init(&s_raw_host, s_raw_card) == ESP_OK) {
                        card = s_raw_card;
                    }
                }
            }
            if (!card) sdcard_raw_close();
        }
        if (card) {
            ok = (sdmmc_read_sectors(card, dst_dma, lba, count) == ESP_OK);
            if (!ok && card == s_raw_card) {
                sdcard_raw_close();
                vTaskDelay(pdMS_TO_TICKS(15));
            }
        }
    }
    if (s_lock) xSemaphoreGive(s_lock);
    return ok;
}

static bool mount_internal(bool format_on_fail)
{
    sdcard_raw_close();
    sdmmc_host_t host = make_sd_host();
    sdmmc_slot_config_t slot_cfg = make_slot_cfg();
    const esp_vfs_fat_sdmmc_mount_config_t mount_cfg = {
        .format_if_mount_failed = format_on_fail,
        .max_files = 5,
        .allocation_unit_size = 32 * 1024,
    };

    esp_err_t err = esp_vfs_fat_sdmmc_mount(BSP_SD_MOUNT_POINT, &host, &slot_cfg, &mount_cfg, &bsp_sdcard);
    ensure_lock();
    if (s_lock) xSemaphoreTake(s_lock, portMAX_DELAY);
    s_mount_err = err;
    if (err == ESP_OK && bsp_sdcard != NULL) {
        s_mounted = true;
        s_present = true;
        strlcpy(s_fs_type, "FAT32", sizeof(s_fs_type));
        copy_cid_name(bsp_sdcard->cid.name, s_card_name, sizeof(s_card_name));
        s_cap_mb = ((uint64_t)bsp_sdcard->csd.capacity * (uint64_t)bsp_sdcard->csd.sector_size) / (1024ULL * 1024ULL);
        if (s_lock) xSemaphoreGive(s_lock);
        return true;
    }

    s_mounted = false;
    bsp_sdcard = NULL;
    if (s_lock) xSemaphoreGive(s_lock);
    return false;
}

bool sdcard_store_init(void)
{
    ensure_lock();
    if (mount_internal(false)) return true;
    probe_raw_card_readonly();
    return false;
}

bool sdcard_store_rescan(void)
{
    ensure_lock();
    if (s_mounted && bsp_sdcard != NULL) {
        uint64_t tot = 0, fr = 0;
        if (esp_vfs_fat_info(BSP_SD_MOUNT_POINT, &tot, &fr) == ESP_OK) return true;
        esp_vfs_fat_sdcard_unmount(BSP_SD_MOUNT_POINT, bsp_sdcard);
        bsp_sdcard = NULL;
        s_mounted = false;
    }
    return sdcard_store_init();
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

typedef struct {
    SemaphoreHandle_t done;
    bool ok;
} fmt_job_t;

static void fmt_internal_task(void *arg)
{
    fmt_job_t *job = (fmt_job_t *)arg;
    bool ok = mount_internal(true);
    if (ok) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        ensure_dir();
        xSemaphoreGive(s_lock);
        ESP_LOGI(TAG, "cartão formatado e montado em FAT32");
    } else {
        probe_raw_card_readonly();
    }
    job->ok = ok;
    xSemaphoreGive(job->done);
    vTaskDelete(NULL);
}

bool sdcard_format_fat32(void)
{
    ensure_lock();
    sdcard_raw_close();
    if (s_mounted && bsp_sdcard != NULL) {
        esp_vfs_fat_sdcard_unmount(BSP_SD_MOUNT_POINT, bsp_sdcard);
        bsp_sdcard = NULL;
        s_mounted = false;
    }
    ESP_LOGW(TAG, "formatando cartão microSD em FAT32 por confirmação do usuário...");
    fmt_job_t job = { .done = xSemaphoreCreateBinary(), .ok = false };
    if (!job.done) return false;
    // Stack interna para f_fdisk/f_mkfs mesmo quando chamado por tasks com pilha em PSRAM.
    if (xTaskCreate(fmt_internal_task, "sd_fmt_io", 6144, &job, 5, NULL) == pdPASS) {
        xSemaphoreTake(job.done, portMAX_DELAY);
    }
    vSemaphoreDelete(job.done);
    return job.ok;
}

bool sdcard_is_present(void) { return s_present; }
bool sdcard_is_mounted(void) { return s_mounted && (bsp_sdcard != NULL); }
bool sdcard_ocupado(void) { return s_fmt_running || s_raw_host_open; }

void sdcard_fechar_para_reinicio(void)
{
    sdcard_raw_close();
    ensure_lock();
    if (s_lock) xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_mounted && bsp_sdcard != NULL) {
        esp_vfs_fat_sdcard_unmount(BSP_SD_MOUNT_POINT, bsp_sdcard);
        bsp_sdcard = NULL;
        s_mounted = false;
    }
    if (s_lock) xSemaphoreGive(s_lock);
}

const char *sdcard_status_short(void)
{
    if (sdcard_is_mounted()) return "SD";
    if (s_present) {
        if (strcmp(s_fs_type, "exFAT") == 0) return "SD exFAT";
        return "SD !";
    }
    return "Sem SD";
}

void sdcard_get_probe_info(char *fs_out, size_t fs_len, char *name_out, size_t name_len, uint64_t *cap_mb_out)
{
    ensure_lock();
    if (s_lock) xSemaphoreTake(s_lock, portMAX_DELAY);
    if (fs_out && fs_len) strlcpy(fs_out, s_fs_type, fs_len);
    if (name_out && name_len) strlcpy(name_out, s_card_name, name_len);
    if (cap_mb_out) *cap_mb_out = s_cap_mb;
    if (s_lock) xSemaphoreGive(s_lock);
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
    struct stat st;
    if (stat(SD_DIR "/conversas.jsonl", &st) == 0 && st.st_size > 1024 * 1024) {
        // rotaciona: guarda so um arquivo antigo
        remove(SD_DIR "/conversas.jsonl.1");
        rename(SD_DIR "/conversas.jsonl", SD_DIR "/conversas.jsonl.1");
    }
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

int sdcard_store_search_turns(const char *query, char *out, size_t out_len)
{
    if (!out || out_len == 0) return 0;
    out[0] = '\0';
    if (!sdcard_is_mounted() || !query || !query[0]) return 0;
    ensure_lock();
    if (!s_lock) return 0;

    char qcopy[96];
    strlcpy(qcopy, query, sizeof(qcopy));
    const char *toks[4];
    int ntok = 0;
    char *tok = strtok(qcopy, " \t\r\n,.;:?!");
    while (tok && ntok < 4) {
        if (strlen(tok) >= 2) toks[ntok++] = tok;
        tok = strtok(NULL, " \t\r\n,.;:?!");
    }
    if (ntok == 0) return 0;

    enum { K_LINE = 640, K_TOP = 4 };
    char *line = heap_caps_malloc(K_LINE, MALLOC_CAP_SPIRAM);
    char (*hits)[K_LINE] = heap_caps_malloc(K_TOP * K_LINE, MALLOC_CAP_SPIRAM);
    int scores[K_TOP] = {0};
    int count = 0;
    if (!line || !hits) {
        free(line);
        free(hits);
        return 0;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    // o arquivo rotacionado (.1, mais antigo) primeiro: em empate fica o turno mais novo
    static const char *const arqs[] = {SD_DIR "/conversas.jsonl.1", SD_DIR "/conversas.jsonl"};
    for (int a = 0; a < 2; a++) {
    FILE *f = fopen(arqs[a], "rb");
    if (f) {
        while (fgets(line, K_LINE, f)) {
            int sc = 0;
            for (int t = 0; t < ntok; t++) {
                if (str_contains_ci(line, toks[t])) sc++;
            }
            if (sc == 0) continue;
            if (count < K_TOP) {
                strlcpy(hits[count], line, K_LINE);
                scores[count] = sc;
                count++;
            } else {
                // Substitui o item com menor score (ou o mais antigo em empate).
                int rep = 0;
                for (int i = 1; i < K_TOP; i++) {
                    if (scores[i] < scores[rep]) rep = i;
                }
                if (sc >= scores[rep]) {
                    memmove(hits[rep], hits[rep + 1], (size_t)(K_TOP - 1 - rep) * K_LINE);
                    memmove(&scores[rep], &scores[rep + 1], (size_t)(K_TOP - 1 - rep) * sizeof(int));
                    strlcpy(hits[K_TOP - 1], line, K_LINE);
                    scores[K_TOP - 1] = sc;
                }
            }
        }
        fclose(f);
    }
    }
    xSemaphoreGive(s_lock);

    size_t pos = 0;
    int formatted = 0;
    for (int i = 0; i < count && pos + 16 < out_len; i++) {
        cJSON *j = cJSON_Parse(hits[i]);
        if (!j) continue;
        const char *h = cJSON_GetStringValue(cJSON_GetObjectItem(j, "heard"));
        const char *a = cJSON_GetStringValue(cJSON_GetObjectItem(j, "answer"));
        if (h && h[0]) {
            int n = snprintf(out + pos, out_len - pos, "- U: %.90s | A: %.110s\n",
                             h, a ? a : "");
            if (n > 0 && (size_t)n < out_len - pos) {
                pos += (size_t)n;
                formatted++;
            }
        }
        cJSON_Delete(j);
    }
    free(line);
    free(hits);
    return formatted;
}

static void sd_voltar(void);

static void stop_fmt_timer(void)
{
    if (s_fmt_timer) {
        lv_timer_delete(s_fmt_timer);
        s_fmt_timer = NULL;
    }
    s_fmt_hold_start_us = 0;
}

// Voltar pelo gesto da navegação; bloqueado durante a formatação.
static void sd_voltar(void)
{
    if (s_fmt_running) {
        nav_push_back(sd_voltar);
        return;
    }
    sdcard_ui_close();
}

static void format_task_fn(void *arg)
{
    (void)arg;
    sdcard_format_fat32();
    s_fmt_running = false;
    // bsp_display_lock() devolve o esp_err_t do adapter convertido em bool
    // (sucesso vira false); com ele o unlock era pulado e a tela congelava.
    if (esp_lv_adapter_lock(2000) == ESP_OK) {
        if (s_panel) {
            sdcard_ui_close();
            sdcard_ui_open();
        }
        esp_lv_adapter_unlock();
    }
    vTaskDelete(NULL);
}

static void set_back_btn_enabled(bool enabled)
{
    if (!s_back_btn) return;
    if (enabled) {
        lv_obj_remove_state(s_back_btn, LV_STATE_DISABLED);
        lv_obj_add_flag(s_back_btn, LV_OBJ_FLAG_CLICKABLE);
    } else {
        lv_obj_add_state(s_back_btn, LV_STATE_DISABLED);
        lv_obj_remove_flag(s_back_btn, LV_OBJ_FLAG_CLICKABLE);
    }
    lv_obj_t *lbl = lv_obj_get_child(s_back_btn, 0);
    if (lbl) lv_obj_set_style_text_color(lbl, lv_color_hex(enabled ? COL_IVORY : COL_MUTED), 0);
}

static void on_fmt_tick(lv_timer_t *t)
{
    (void)t;
    if (!s_fmt_hold_start_us || s_fmt_running) return;
    if (esp_timer_get_time() - s_fmt_hold_start_us >= 2000000LL) {
        stop_fmt_timer();
        s_fmt_running = true;
        set_back_btn_enabled(false);
        if (!s_nav_bloqueado) {
            nav_block(true);
            s_nav_bloqueado = true;
        }
        if (s_fmt_lbl) lv_label_set_text(s_fmt_lbl, "Formatando FAT32...");
        if (s_fmt_foot) lv_label_set_text(s_fmt_foot, "Aguarde alguns segundos...");
        if (xTaskCreate(format_task_fn, "sd_fmt", 4096, NULL, 4, NULL) != pdPASS) {
            s_fmt_running = false;
            set_back_btn_enabled(true);
            if (s_fmt_lbl) lv_label_set_text(s_fmt_lbl, "Segure 2 s · Formatar FAT32");
            if (s_fmt_foot) lv_label_set_text(s_fmt_foot, "Falha ao iniciar formatação.");
            if (s_nav_bloqueado) {
                nav_block(false);
                s_nav_bloqueado = false;
            }
        }
    }
}

static void on_fmt_press(lv_event_t *e)
{
    (void)e;
    if (s_fmt_running) return;
    s_fmt_hold_start_us = esp_timer_get_time();
    if (!s_fmt_timer) s_fmt_timer = lv_timer_create(on_fmt_tick, 100, NULL);
    if (s_fmt_lbl) lv_label_set_text(s_fmt_lbl, "Segurando...");
}

static void on_fmt_release(lv_event_t *e)
{
    (void)e;
    if (s_fmt_running || !s_fmt_hold_start_us) return;
    stop_fmt_timer();
    if (s_fmt_lbl) lv_label_set_text(s_fmt_lbl, "Segure 2 s · Formatar FAT32");
    if (s_fmt_foot) lv_label_set_text(s_fmt_foot, "Segure o botão por 2 segundos.");
}

// Número com uma casa decimal e vírgula (pt-BR) em GB, ou MB abaixo de 1 GB.
static void fmt_tamanho(char *out, size_t n, uint64_t mb)
{
    if (mb >= 1024) snprintf(out, n, "%.1f GB", mb / 1024.0);
    else snprintf(out, n, "%llu MB", (unsigned long long)mb);
    for (char *c = out; *c; c++) if (*c == '.') *c = ',';
}

static void sd_linha(int y, const char *titulo, uint32_t cor, const char *detalhe, lv_obj_t **det_out)
{
    lv_obj_set_pos(ui_label(s_panel, &font_inter_24, cor, titulo), 24, y);
    lv_obj_t *d = ui_label(s_panel, &font_inter_20, COL_MUTED, detalhe);
    lv_obj_set_pos(d, 24, y + 30);
    lv_obj_set_width(d, 432);
    lv_label_set_long_mode(d, LV_LABEL_LONG_MODE_WRAP);
    ui_divider(s_panel, 24, y + 70, 432);
    if (det_out) *det_out = d;
}

void sdcard_ui_open(void)
{
    if (s_panel) return;
    if (!sdcard_is_mounted() && !s_fmt_running) sdcard_store_rescan();

    bool mounted = sdcard_is_mounted();
    bool present = sdcard_is_present();
    char fs[16], cname[16];
    uint64_t cap_mb = 0;
    sdcard_get_probe_info(fs, sizeof(fs), cname, sizeof(cname), &cap_mb);

    s_panel = ui_panel_fullscreen(lv_layer_top());
    lv_obj_add_flag(s_panel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_panel, LV_OBJ_FLAG_SCROLLABLE);

    ui_header(s_panel, "Cartão SD",
              mounted ? "Montado · Leitura e escrita"
                      : (present ? "Detectado · Não montado" : "Sem cartão"),
              COL_MUTED, true);
    s_back_btn = lv_obj_get_child(s_panel, 0);

    char l1[48], l2[64];
    s_fmt_foot = NULL;
    if (mounted) {
        uint64_t tot = 0, free_b = 0;
        esp_vfs_fat_info(BSP_SD_MOUNT_POINT, &tot, &free_b);
        char t1[24], t2[24];
        fmt_tamanho(t1, sizeof(t1), free_b / (1024 * 1024));
        fmt_tamanho(t2, sizeof(t2), cap_mb ? cap_mb : tot / (1024 * 1024));
        snprintf(l1, sizeof(l1), "%s livres", t1);
        snprintf(l2, sizeof(l2), "%s de capacidade", t2);
        sd_linha(134, l1, COL_IVORY, l2, NULL);
        sd_linha(214, "Espelho ativo", COL_IVORY, "Dados também na memória da placa", &s_fmt_foot);
    } else if (present) {
        snprintf(l1, sizeof(l1), "Formato atual: %s", fs);
        sd_linha(134, l1, COL_IVORY, "O assistente precisa de FAT32", NULL);
        sd_linha(214, "Formatar apaga o cartão", COL_RED, "Segure o botão por 2 segundos.", &s_fmt_foot);
    } else {
        sd_linha(134, "Sem cartão", COL_IVORY, "Tarefas locais continuam disponíveis", NULL);
        sd_linha(214, "Slot vazio", COL_IVORY, "Insira um microSD e reabra esta tela.", &s_fmt_foot);
    }

    if (present && !mounted) {
        s_fmt_btn = lv_button_create(s_panel);
        lv_obj_set_size(s_fmt_btn, 432, 80);
        lv_obj_set_pos(s_fmt_btn, 24, 376);
        lv_obj_set_style_radius(s_fmt_btn, 14, 0);
        lv_obj_set_style_bg_color(s_fmt_btn, lv_color_hex(COL_SURFACE), 0);
        lv_obj_set_style_bg_opa(s_fmt_btn, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(s_fmt_btn, 1, 0);
        lv_obj_set_style_border_color(s_fmt_btn, lv_color_hex(COL_RED), 0);
        lv_obj_set_style_shadow_width(s_fmt_btn, 0, 0);
        lv_obj_add_event_cb(s_fmt_btn, on_fmt_press, LV_EVENT_PRESSED, NULL);
        lv_obj_add_event_cb(s_fmt_btn, on_fmt_release, LV_EVENT_RELEASED, NULL);
        lv_obj_add_event_cb(s_fmt_btn, on_fmt_release, LV_EVENT_PRESS_LOST, NULL);
        s_fmt_lbl = ui_label(s_fmt_btn, &font_inter_24, COL_RED, "Segure 2 s · Formatar FAT32");
        lv_obj_center(s_fmt_lbl);
    } else {
        s_fmt_btn = NULL;
        s_fmt_lbl = NULL;
    }
    nav_push_back(sd_voltar);
    // Reaberta após a formatação: a tela segue bloqueada até o cartão ser remontado.
    if (s_fmt_running) {
        set_back_btn_enabled(false);
        if (!s_nav_bloqueado) {
            nav_block(true);
            s_nav_bloqueado = true;
        }
    }
}

void sdcard_ui_close(void)
{
    stop_fmt_timer();
    nav_pop_back(sd_voltar);
    if (s_nav_bloqueado) {
        nav_block(false);
        s_nav_bloqueado = false;
    }
    if (s_panel) lv_obj_delete(s_panel);
    s_panel = NULL;
    s_back_btn = NULL;
    s_fmt_btn = NULL;
    s_fmt_lbl = NULL;
    s_fmt_foot = NULL;
}

bool sdcard_ui_is_open(void)
{
    return s_panel != NULL;
}
