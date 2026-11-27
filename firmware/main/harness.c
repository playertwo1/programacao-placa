// Ferramentas de teste pela USB (ideia do esp-harness, D20):
// recebe comandos pela COM7 (!ping, !snap, !tap, !swipe) e mantém buffers/pilha na PSRAM.
#include "harness.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ai.h"
#include "audio.h"
#include "bsp/esp-bsp.h"
#include "driver/gpio.h"
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "fonts.h"
#include "memory.h"
#include "mochi_ui.h"
#include "tasks_ui.h"
#include "ui_state.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "mbedtls/base64.h"

#define SCREEN_W 480
#define SCREEN_H 480
#define PIXEL_CNT (SCREEN_W * SCREEN_H)

static const char *TAG = "harness";

static lv_display_t *s_disp;
static lv_display_flush_cb_t s_orig_flush;
static lv_indev_t *s_indev;
static uint16_t *volatile s_snap_buf;

static volatile int32_t s_tx, s_ty;
static volatile bool s_pressed;

static int clamp_int(int v, int lo, int hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static void usj_write_all(const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    while (len > 0) {
        size_t chunk = len > 256 ? 256 : len;
        int n = usb_serial_jtag_write_bytes(p, chunk, pdMS_TO_TICKS(1000));
        if (n <= 0) break;
        p += n;
        len -= (size_t)n;
    }
}

static void usj_printf(const char *fmt, ...)
{
    char buf[192];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n > 0) {
        size_t len = (size_t)n < sizeof(buf) ? (size_t)n : sizeof(buf) - 1;
        usj_write_all(buf, len);
        usb_serial_jtag_wait_tx_done(pdMS_TO_TICKS(200));
    }
}

static void harness_flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map)
{
    // Copia antes do flush original porque o bridge faz swap RGB565 in-place em px_map.
    uint16_t *dst_fb = s_snap_buf;
    if (dst_fb && area->x1 >= 0 && area->y1 >= 0 && area->x2 < SCREEN_W && area->y2 < SCREEN_H) {
        int32_t w = area->x2 - area->x1 + 1;
        const uint16_t *src = (const uint16_t *)px_map;
        for (int32_t y = area->y1; y <= area->y2; y++) {
            memcpy(&dst_fb[y * SCREEN_W + area->x1], src, (size_t)w * sizeof(uint16_t));
            src += w;
        }
    }
    if (s_orig_flush) s_orig_flush(disp, area, px_map);
}

static void indev_read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    (void)indev;
    data->point.x = s_tx;
    data->point.y = s_ty;
    data->state = s_pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

static void send_touch(int x, int y, bool pressed)
{
    s_tx = clamp_int(x, 0, SCREEN_W - 1);
    s_ty = clamp_int(y, 0, SCREEN_H - 1);
    s_pressed = pressed;
    bsp_display_lock(-1);
    lv_indev_read(s_indev);
    bsp_display_unlock();
}

static uint32_t fnv1a_32_u16le(const uint16_t *px, size_t count)
{
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < count; i++) {
        uint16_t v = px[i];
        h ^= (uint8_t)(v & 0xFF);
        h *= 16777619u;
        h ^= (uint8_t)(v >> 8);
        h *= 16777619u;
    }
    return h;
}

static size_t rle16_encode(const uint16_t *px, size_t count, uint8_t *out)
{
    size_t i = 0, o = 0;
    while (i < count) {
        if (i + 2 < count && px[i] == px[i + 1] && px[i] == px[i + 2]) {
            size_t run = 3;
            while (i + run < count && run < 128 && px[i + run] == px[i]) run++;
            out[o++] = (uint8_t)(0x80u | (run - 1));
            out[o++] = (uint8_t)(px[i] & 0xFF);
            out[o++] = (uint8_t)(px[i] >> 8);
            i += run;
        } else {
            size_t lit = 1;
            while (i + lit < count && lit < 128) {
                if (i + lit + 2 < count &&
                    px[i + lit] == px[i + lit + 1] &&
                    px[i + lit] == px[i + lit + 2]) {
                    break;
                }
                lit++;
            }
            out[o++] = (uint8_t)(lit - 1);
            for (size_t k = 0; k < lit; k++) {
                uint16_t v = px[i + k];
                out[o++] = (uint8_t)(v & 0xFF);
                out[o++] = (uint8_t)(v >> 8);
            }
            i += lit;
        }
    }
    return o;
}

static void cmd_snap(void)
{
    if (!s_disp || !s_orig_flush) {
        usj_printf("ERR no_disp\n");
        return;
    }
    uint16_t *raw = heap_caps_calloc(PIXEL_CNT, sizeof(uint16_t), MALLOC_CAP_SPIRAM);
    uint8_t *rle = heap_caps_malloc(PIXEL_CNT * 3, MALLOC_CAP_SPIRAM);
    if (!raw || !rle) {
        heap_caps_free(rle);
        heap_caps_free(raw);
        usj_printf("ERR no_psram\n");
        return;
    }

    bsp_display_lock(-1);
    s_snap_buf = raw;
    lv_obj_invalidate(lv_screen_active());
    if (lv_layer_top()) lv_obj_invalidate(lv_layer_top());
    lv_refr_now(s_disp);
    s_snap_buf = NULL;
    bsp_display_unlock();

    uint32_t fnv = fnv1a_32_u16le(raw, PIXEL_CNT);
    size_t rle_len = rle16_encode(raw, PIXEL_CNT, rle);

    esp_log_level_set("*", ESP_LOG_NONE);
    vTaskDelay(pdMS_TO_TICKS(10));

    usj_printf("\n!SNAP %d %d %u %08x\n", SCREEN_W, SCREEN_H, (unsigned)rle_len, (unsigned)fnv);
    char blk[240];
    size_t blk_len = 0;
    for (size_t off = 0; off < rle_len; off += 57) {
        size_t chunk = rle_len - off;
        if (chunk > 57) chunk = 57;
        unsigned char b64[80];
        size_t olen = 0;
        mbedtls_base64_encode(b64, sizeof(b64), &olen, &rle[off], chunk);
        b64[olen++] = '\n';
        if (blk_len + olen > sizeof(blk)) {
            usj_write_all(blk, blk_len);
            usb_serial_jtag_wait_tx_done(pdMS_TO_TICKS(500));
            vTaskDelay(pdMS_TO_TICKS(2));
            blk_len = 0;
        }
        memcpy(&blk[blk_len], b64, olen);
        blk_len += olen;
    }
    if (blk_len > 0) {
        usj_write_all(blk, blk_len);
        usb_serial_jtag_wait_tx_done(pdMS_TO_TICKS(500));
    }
    usj_printf("!ENDSNAP\n");
    usj_printf("OK snap rle=%u free_int=%u min_int=%u\n",
               (unsigned)rle_len,
               (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
               (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));

    esp_log_level_set("*", ESP_LOG_INFO);
    heap_caps_free(rle);
    heap_caps_free(raw);
}

static void handle_line(const char *line)
{
    if (strncmp(line, "!h ", 3) == 0) line += 3;
    else if (line[0] == '!') line += 1;
    else return;

    int x1, y1, x2, y2, ms;
    if (strcmp(line, "ping") == 0) {
        usj_printf("OK pong up_ms=%lld free_int=%u min_int=%u free_psram=%u\n",
                   (long long)(esp_timer_get_time() / 1000),
                   (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                   (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                   (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    } else if (strcmp(line, "snap") == 0) {
        cmd_snap();
    } else if (strcmp(line, "sd") == 0) {
        uint64_t total = 0, free_b = 0;
        bool mounted = (bsp_sdcard != NULL) &&
                       (esp_vfs_fat_info(BSP_SD_MOUNT_POINT, &total, &free_b) == ESP_OK);
        int rw = 0;
        if (mounted) {
            const char *p = BSP_SD_MOUNT_POINT "/.harness_tmp";
            FILE *f = fopen(p, "wb");
            if (f) {
                bool w_ok = fwrite("ok", 1, 2, f) == 2;
                fclose(f);
                char buf[2] = {0};
                f = w_ok ? fopen(p, "rb") : NULL;
                if (f) {
                    if (fread(buf, 1, 2, f) == 2 && memcmp(buf, "ok", 2) == 0) rw = 1;
                    fclose(f);
                }
                remove(p);
            }
        }
        usj_printf("OK sd mounted=%d rw=%d total_mb=%llu free_mb=%llu free_int=%u min_int=%u\n",
                   mounted ? 1 : 0, rw,
                   (unsigned long long)(total / (1024 * 1024)),
                   (unsigned long long)(free_b / (1024 * 1024)),
                   (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                   (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
    } else if (strcmp(line, "state") == 0) {
        usj_printf("OK state audio=%d ai=%d rec_ms=%d gpio18=%d tasks_pend=%d tasks_tot=%d mem_cnt=%d mem_busy=%d free_int=%u min_int=%u\n",
                   (int)audio_state(), (int)ai_state(), audio_record_ms(),
                   gpio_get_level(GPIO_NUM_18),
                   tasks_pending_count(), tasks_total_count(),
                   memory_count(), ai_memory_busy() ? 1 : 0,
                   (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                   (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
    } else if (strcmp(line, "tasks clear") == 0) {
        tasks_clear_all();
        usj_printf("OK tasks cleared\n");
    } else if (strcmp(line, "tasks") == 0) {
        char *buf = heap_caps_malloc(3072, MALLOC_CAP_SPIRAM);
        int tot = buf ? tasks_dump_lines(buf, 3072) : 0;
        if (buf && buf[0]) usj_write_all(buf, strlen(buf));
        free(buf);
        usj_printf("OK tasks total=%d pending=%d\n", tot, tasks_pending_count());
    } else if (strcmp(line, "memories clear") == 0) {
        memory_clear_all();
        usj_printf("OK memories cleared\n");
    } else if (strcmp(line, "memories test_prune") == 0) {
        memory_clear_all();
        for (int i = 1; i <= 14; i++) {
            char item[48];
            snprintf(item, sizeof(item), "Resumo sintético #%d para teste de poda.", i);
            memory_add(item);
        }
        char *buf = heap_caps_malloc(2048, MALLOC_CAP_SPIRAM);
        int cnt = memory_count();
        bool prune_ok = (cnt == MEMORY_MAX_ITEMS) && buf != NULL;
        if (prune_ok) {
            memory_dump_lines(buf, 2048);
            if (strstr(buf, "#1 ") || strstr(buf, "#2 ") || !strstr(buf, "#3 ") || !strstr(buf, "#14 ")) {
                prune_ok = false;
            }
        }
        free(buf);
        memory_clear_all();
        usj_printf("OK memories prune_ok=%d count=%d\n", prune_ok ? 1 : 0, cnt);
    } else if (strcmp(line, "memories") == 0) {
        char *buf = heap_caps_malloc(2048, MALLOC_CAP_SPIRAM);
        int cnt = buf ? memory_dump_lines(buf, 2048) : 0;
        if (buf && buf[0]) usj_write_all(buf, strlen(buf));
        free(buf);
        usj_printf("OK memories count=%d\n", cnt);
    } else if (strcmp(line, "timings") == 0) {
        ai_timing_t arr[16];
        int count = ai_timings_get(arr, 16);
        for (int i = 0; i < count; i++) {
            usj_printf("!TIMING %d %d %d %d %d\n",
                       arr[i].seq, arr[i].speech_ms, arr[i].trans_ms,
                       arr[i].first_ms, arr[i].total_ms);
        }
        usj_printf("OK timings count=%d\n", count);
    } else if (strncmp(line, "ask ", 4) == 0) {
        if (ai_ask_text(line + 4)) usj_printf("OK ask\n");
        else usj_printf("ERR busy_or_off\n");
    } else if (strcmp(line, "mochi off") == 0) {
        bsp_display_lock(-1);
        mochi_showcase_close();
        bsp_display_unlock();
        usj_printf("OK mochi off\n");
    } else if (sscanf(line, "mochi %d %d", &x1, &y1) >= 1) {
        int n = sscanf(line, "mochi %d %d", &x1, &y1);
        if (n < 2) y1 = 1;
        x1 = clamp_int(x1, 0, mochi_character_count() - 1);
        y1 = clamp_int(y1, 0, 3);
        bsp_display_lock(-1);
        if (!mochi_showcase_is_open()) {
            mochi_showcase_open(&font_inter_24, &font_inter_20);
        }
        mochi_showcase_set(x1, (mochi_face_state_t)y1);
        bsp_display_unlock();
        usj_printf("OK mochi %d %d %s\n", x1, y1, mochi_character_name(x1));
    } else if (strncmp(line, "ui ", 3) == 0) {
        const char *m = line + 3;
        if (strcmp(m, "tasks") == 0) {
            bsp_display_lock(-1);
            mochi_showcase_close();
            tasks_ui_open();
            bsp_display_unlock();
            usj_printf("OK ui tasks\n");
            return;
        }
        static const struct {
            const char *name;
            ui_preview_mode_t mode;
        } modes[] = {
            {"auto", UI_PREVIEW_NONE},
            {"idle", UI_PREVIEW_IDLE},
            {"listening", UI_PREVIEW_LISTENING},
            {"thinking", UI_PREVIEW_THINKING},
            {"speaking", UI_PREVIEW_SPEAKING},
            {"task_added", UI_PREVIEW_TASK_ADDED},
            {"err_wifi", UI_PREVIEW_ERR_WIFI},
            {"err_ai", UI_PREVIEW_ERR_AI},
            {"err_limit", UI_PREVIEW_ERR_LIMIT},
        };
        for (size_t i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
            if (strcmp(m, modes[i].name) == 0) {
                bsp_display_lock(-1);
                mochi_showcase_close();
                tasks_ui_close();
                ui_set_preview(modes[i].mode);
                bsp_display_unlock();
                usj_printf("OK ui %s\n", modes[i].name);
                return;
            }
        }
        usj_printf("ERR bad_ui_mode\n");
    } else if (sscanf(line, "tap %d %d %d", &x1, &y1, &ms) >= 2) {
        int n = sscanf(line, "tap %d %d %d", &x1, &y1, &ms);
        if (n < 3) ms = 80;
        ms = clamp_int(ms, 10, 35000);
        x1 = clamp_int(x1, 0, SCREEN_W - 1);
        y1 = clamp_int(y1, 0, SCREEN_H - 1);
        send_touch(x1, y1, true);
        vTaskDelay(pdMS_TO_TICKS(ms));
        send_touch(x1, y1, false);
        usj_printf("OK tap %d %d %d\n", x1, y1, ms);
    } else if (sscanf(line, "swipe %d %d %d %d %d", &x1, &y1, &x2, &y2, &ms) >= 4) {
        int n = sscanf(line, "swipe %d %d %d %d %d", &x1, &y1, &x2, &y2, &ms);
        if (n < 5) ms = 240;
        ms = clamp_int(ms, 40, 5000);
        x1 = clamp_int(x1, 0, SCREEN_W - 1);
        y1 = clamp_int(y1, 0, SCREEN_H - 1);
        x2 = clamp_int(x2, 0, SCREEN_W - 1);
        y2 = clamp_int(y2, 0, SCREEN_H - 1);
        int steps = ms / 20;
        if (steps < 2) steps = 2;
        for (int i = 0; i <= steps; i++) {
            int xi = x1 + ((x2 - x1) * i) / steps;
            int yi = y1 + ((y2 - y1) * i) / steps;
            send_touch(xi, yi, true);
            vTaskDelay(pdMS_TO_TICKS(20));
        }
        send_touch(x2, y2, false);
        usj_printf("OK swipe %d %d %d %d %d\n", x1, y1, x2, y2, ms);
    } else {
        usj_printf("ERR unknown_cmd\n");
    }
}

static void harness_task(void *arg)
{
    (void)arg;
    char line[128];
    size_t pos = 0;
    uint8_t rx[64];
    for (;;) {
        int n = usb_serial_jtag_read_bytes(rx, sizeof(rx), pdMS_TO_TICKS(100));
        for (int i = 0; i < n; i++) {
            char c = (char)rx[i];
            if (c == '\r' || c == '\n') {
                if (pos > 0) {
                    line[pos] = '\0';
                    handle_line(line);
                    pos = 0;
                }
            } else if (pos + 1 < sizeof(line)) {
                line[pos++] = c;
            }
        }
    }
}

void harness_start(lv_display_t *disp)
{
    if (!disp) return;
    s_disp = disp;

    usb_serial_jtag_driver_config_t cfg = {
        .tx_buffer_size = 512,
        .rx_buffer_size = 128,
    };
    esp_err_t err = usb_serial_jtag_driver_install(&cfg);
    if (err == ESP_OK) {
        usb_serial_jtag_vfs_use_driver();
    } else if (err != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "usb_serial_jtag falhou (%s)", esp_err_to_name(err));
        return;
    }

    bsp_display_lock(-1);
    s_orig_flush = lv_display_get_flush_cb(disp);
    lv_display_set_flush_cb(disp, harness_flush_cb);
    s_indev = lv_indev_create();
    lv_indev_set_type(s_indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_display(s_indev, disp);
    lv_indev_set_read_cb(s_indev, indev_read_cb);
    bsp_display_unlock();

    BaseType_t ok = xTaskCreateWithCaps(harness_task, "harness", 16384, NULL, 2, NULL,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (ok != pdPASS) {
        ESP_LOGE(TAG, "sem PSRAM para tarefa do harness");
        return;
    }
    ESP_LOGI(TAG, "ativo na USB: mem interna livre=%u min=%u",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
}
