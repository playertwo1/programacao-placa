// Ferramentas de teste pela USB (ideia do esp-harness, D20):
// recebe comandos pela COM7 (!ping, !snap, !tap, !swipe) e mantém buffers/pilha na PSRAM.
#include "ui_common.h"
#include "harness.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if !defined(CONFIG_APP_TRABALHO) && !defined(CONFIG_APP_PROGRAMACAO)
#include "ai.h"
#include "agenda_ui.h"
#endif
#include "alarms.h"
#include "audio.h"
#include "notif_ui.h"
#include "bsp/esp-bsp.h"
#include "driver/gpio.h"
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "esp_private/periph_ctrl.h"
#include "hal/usb_serial_jtag_ll.h"
#include "soc/rtc_cntl_struct.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "nvs.h"
#include <dirent.h>
#include <sys/stat.h>
#include "extras.h"
#include "fonts.h"
#ifndef CONFIG_APP_TRABALHO
#include "hub.h"
#include "historico_agentes.h"
#include "mqtt_link.h"
#endif
#include "nav.h"
#include "crypto_box.h"
#include "memory.h"
#include "bento_ui.h"
#include "net.h"
#ifndef CONFIG_APP_PROGRAMACAO
#include "orbit.h"
#endif
#include "portal.h"
#include "sdcard_store.h"
#include "settings_ui.h"
#include "tasks_ui.h"
#include "ui_state.h"
#include "weather.h"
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
    int zero_tries = 0;
    while (len > 0) {
        size_t chunk = len > 2048 ? 2048 : len;
        int n = usb_serial_jtag_write_bytes(p, chunk, pdMS_TO_TICKS(1000));
        if (n < 0) break;
        if (n == 0) {
            if (++zero_tries >= 10) break;
            vTaskDelay(pdMS_TO_TICKS(2));
            continue;
        }
        zero_tries = 0;
        p += n;
        len -= (size_t)n;
    }
}

static volatile int s_rec_test_samples = -1, s_rec_test_pre, s_rec_test_rate = 1;

static void rec_test_cb(const int16_t *pcm, int samples, int rate)
{
    (void)pcm;
    s_rec_test_pre = audio_preroll_samples();
    s_rec_test_rate = rate > 0 ? rate : 1;
    s_rec_test_samples = samples;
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

static uint32_t fnv1a_32_bytes(const uint8_t *p, size_t len)
{
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < len; i++) {
        h ^= p[i];
        h *= 16777619u;
    }
    return h;
}

static void stream_b64_bytes(const uint8_t *data, size_t len)
{
    char blk[240];
    size_t blk_len = 0;
    for (size_t off = 0; off < len; off += 57) {
        size_t chunk = len - off;
        if (chunk > 57) chunk = 57;
        unsigned char b64[80];
        size_t olen = 0;
        mbedtls_base64_encode(b64, sizeof(b64), &olen, &data[off], chunk);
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

    // Com timeout: se a tela travou, o harness responde em vez de travar junto.
    if (esp_lv_adapter_lock(3000) != ESP_OK) {
        heap_caps_free(rle);
        heap_caps_free(raw);
        usj_printf("ERR lvgl_busy\n");
        return;
    }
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
    stream_b64_bytes(rle, rle_len);
    usj_printf("!ENDSNAP\n");
    usj_printf("OK snap rle=%u free_int=%u min_int=%u\n",
               (unsigned)rle_len,
               (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
               (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));

    esp_log_level_set("*", ESP_LOG_INFO);
    heap_caps_free(rle);
    heap_caps_free(raw);
}

static void fechar_telas_de_previa(void)
{
    ui_close_all_overlays();
#ifndef CONFIG_APP_TRABALHO
    hub_preview_agentes(0);
#endif
    settings_ui_close();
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
    } else if (strncmp(line, "toque raw", 9) == 0) {
        char d[200];
        settings_touch_raw(d, sizeof d, line[9] == ' ' ? atoi(line + 10) : 0);
        usj_printf("OK toque raw %s\n", d);
    } else if (strcmp(line, "toque") == 0) {
        char d[256];
        settings_touch_diag(d, sizeof d);
        usj_printf("OK toque %s\n", d);
    } else if (strcmp(line, "lock") == 0) {
        int64_t t0 = esp_timer_get_time();
        if (esp_lv_adapter_lock(3000) == ESP_OK) {
            esp_lv_adapter_unlock();
            usj_printf("OK lock free wait_ms=%lld\n", (long long)((esp_timer_get_time() - t0) / 1000));
        } else {
            usj_printf("ERR lock_busy\n");
        }
    } else if (strcmp(line, "lock hold") == 0) {
        // Teste do vigia da tela: segura a trava e nunca solta.
        esp_lv_adapter_lock(-1);
        usj_printf("OK lock hold\n");
        for (;;) vTaskDelay(portMAX_DELAY);
    } else if (strncmp(line, "sd bin ", 7) == 0) {
        unsigned long lba = 0;
        unsigned cnt = 0;
        if (sscanf(line + 7, "%lu %u", &lba, &cnt) != 2 || cnt == 0 || cnt > 256) {
            usj_printf("ERR sd bin args\n");
            return;
        }
        size_t total_bytes = (size_t)cnt * 512u;
        uint8_t *big = heap_caps_malloc(total_bytes, MALLOC_CAP_SPIRAM);
        uint8_t *dma = heap_caps_malloc(32u * 512u, MALLOC_CAP_DMA);
        if (!big || !dma) {
            free(dma);
            heap_caps_free(big);
            usj_printf("ERR no_mem\n");
            return;
        }
        bool ok = true;
        for (unsigned done = 0; done < cnt; done += 32) {
            unsigned step = cnt - done;
            if (step > 32) step = 32;
            if (!sdcard_raw_read_sectors((uint32_t)(lba + done), step, dma)) {
                ok = false;
                break;
            }
            memcpy(big + (size_t)done * 512u, dma, (size_t)step * 512u);
        }
        free(dma);
        if (!ok) {
            heap_caps_free(big);
            usj_printf("ERR sd bin\n");
            return;
        }
        uint32_t fnv = fnv1a_32_bytes(big, total_bytes);
        esp_log_level_set("*", ESP_LOG_NONE);
        vTaskDelay(pdMS_TO_TICKS(2));
        usj_printf("\n!SDBIN %lu %u %08x\n", lba, (unsigned)total_bytes, (unsigned)fnv);
        usj_write_all(big, total_bytes);
        usb_serial_jtag_wait_tx_done(pdMS_TO_TICKS(1000));
        usj_printf("\nOK sd bin\n");
        esp_log_level_set("*", ESP_LOG_INFO);
        heap_caps_free(big);
    } else if (strncmp(line, "sd read ", 8) == 0) {
        unsigned long lba = 0;
        unsigned cnt = 0;
        if (sscanf(line + 8, "%lu %u", &lba, &cnt) != 2 || cnt == 0 || cnt > 32) {
            usj_printf("ERR sd read args\n");
            return;
        }
        size_t bytes = (size_t)cnt * 512u;
        uint8_t *buf = heap_caps_malloc(bytes, MALLOC_CAP_DMA);
        if (!buf) {
            usj_printf("ERR no_dma\n");
            return;
        }
        if (!sdcard_raw_read_sectors((uint32_t)lba, (uint32_t)cnt, buf)) {
            free(buf);
            usj_printf("ERR sd read\n");
            return;
        }
        uint32_t fnv = fnv1a_32_bytes(buf, bytes);
        esp_log_level_set("*", ESP_LOG_NONE);
        vTaskDelay(pdMS_TO_TICKS(5));
        usj_printf("\n!SDSEC %lu %u %08x\n", lba, (unsigned)bytes, (unsigned)fnv);
        stream_b64_bytes(buf, bytes);
        usj_printf("!ENDSDSEC\n");
        usj_printf("OK sd read\n");
        esp_log_level_set("*", ESP_LOG_INFO);
        free(buf);
    } else if (strcmp(line, "sd format") == 0) {
        bool ok = sdcard_format_fat32();
        uint64_t total = 0, free_b = 0;
        if (ok) esp_vfs_fat_info(BSP_SD_MOUNT_POINT, &total, &free_b);
        if (ok) {
            usj_printf("OK sd format mounted=1 total_mb=%llu free_mb=%llu\n",
                       (unsigned long long)(total / (1024 * 1024)),
                       (unsigned long long)(free_b / (1024 * 1024)));
        } else {
            usj_printf("ERR sd format\n");
        }
    } else if (strcmp(line, "sd") == 0 || strcmp(line, "sd rescan") == 0) {
        if (!sdcard_is_mounted()) sdcard_store_rescan();
        uint64_t total = 0, free_b = 0, cap_mb = 0;
        char fs[16], cname[16];
        sdcard_get_probe_info(fs, sizeof(fs), cname, sizeof(cname), &cap_mb);
        bool mounted = sdcard_is_mounted() &&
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
        usj_printf("OK sd present=%d mounted=%d fs=%s name=%s cap_mb=%llu rw=%d total_mb=%llu free_mb=%llu free_int=%u min_int=%u\n",
                   sdcard_is_present() ? 1 : 0, mounted ? 1 : 0, fs, cname[0] ? cname : "-",
                   (unsigned long long)cap_mb, rw,
                   (unsigned long long)(total / (1024 * 1024)),
                   (unsigned long long)(free_b / (1024 * 1024)),
                   (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                   (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
    } else if (strcmp(line, "state") == 0) {
#if !defined(CONFIG_APP_TRABALHO) && !defined(CONFIG_APP_PROGRAMACAO)
        int ai_st = (int)ai_state();
        int mem_busy = ai_memory_busy() ? 1 : 0;
#else
        int ai_st = 0, mem_busy = 0;
#endif
        usj_printf("OK state audio=%d ai=%d rec_ms=%d gpio18=%d tasks_pend=%d tasks_tot=%d mem_cnt=%d mem_busy=%d alert=%d free_int=%u min_int=%u\n",
                   (int)audio_state(), ai_st, audio_record_ms(),
                   gpio_get_level(GPIO_NUM_18),
                   tasks_pending_count(), tasks_total_count(),
                   memory_count(), mem_busy,
                   ui_alert_active() ? 1 : 0,
                   (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                   (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
    } else if (strcmp(line, "persist") == 0) {
        DIR *d = opendir("/data");
        int nfiles = 0;
        if (d) {
            struct dirent *de;
            while ((de = readdir(d)) != NULL) {
                char path[300];
                struct stat st;
                snprintf(path, sizeof(path), "/data/%s", de->d_name);
                if (stat(path, &st) == 0) {
                    usj_printf("file %s %ld\n", de->d_name, (long)st.st_size);
                    nfiles++;
                }
            }
            closedir(d);
        }
        uint64_t ftotal = 0, ffree = 0;
        esp_vfs_fat_info("/data", &ftotal, &ffree);
        nvs_stats_t ns = {0};
        esp_err_t ne = nvs_get_stats(NULL, &ns);
        usj_printf("OK persist files=%d fat_free_kb=%llu fat_total_kb=%llu nvs_used=%u nvs_free=%u nvs_total=%u nvs_err=%d\n",
                   nfiles, (unsigned long long)(ffree / 1024), (unsigned long long)(ftotal / 1024),
                   (unsigned)ns.used_entries, (unsigned)ns.free_entries, (unsigned)ns.total_entries, (int)ne);
    } else if (strcmp(line, "alarms clear") == 0) {
        alarms_clear_all();
        usj_printf("OK alarms cleared\n");
    } else if (strcmp(line, "alarms") == 0) {
        char *buf = heap_caps_malloc(2048, MALLOC_CAP_SPIRAM);
        int cnt = buf ? alarms_dump_lines(buf, 2048) : 0;
        if (buf && buf[0]) usj_write_all(buf, strlen(buf));
        free(buf);
        usj_printf("OK alarms count=%d\n", cnt);
    } else if (strcmp(line, "weather") == 0) {
        char sum[128] = "";
        weather_summary_idle(sum, sizeof(sum));
        usj_printf("OK weather %s\n", sum);
    } else if (strcmp(line, "portal test") == 0) {
        bool started = portal_start(true);
        int get_st = -1, status_st = -1, bad_code_st = -1, bad_url_st = -1, post_st = -1;
        bool has_brand = false, has_8737 = false, has_groups = false;
        bool status_ok = false, bad_code_ok = false, bad_url_ok = false, save_ok = false;
        if (started) {
            esp_http_client_config_t gcfg = {.url = "http://127.0.0.1/", .timeout_ms = 4000};
            esp_http_client_handle_t c = esp_http_client_init(&gcfg);
            if (c) esp_http_client_set_header(c, "Host", "192.168.4.1");
            if (c && esp_http_client_open(c, 0) == ESP_OK && esp_http_client_fetch_headers(c) >= 0) {
                get_st = esp_http_client_get_status_code(c);
                char *buf = heap_caps_malloc(12288, MALLOC_CAP_SPIRAM);
                if (buf) {
                    int total = 0, r;
                    while (total < 12287 && (r = esp_http_client_read(c, buf + total, 12287 - total)) > 0) {
                        total += r;
                    }
                    buf[total] = '\0';
                    has_brand = strstr(buf, "Programação Placa") != NULL;
                    has_8737 = strstr(buf, ":8737") != NULL;
                    has_groups = strstr(buf, "Essencial (Wi-Fi e PC)") != NULL &&
                                 strstr(buf, "Integrações opcionais") != NULL;
                    free(buf);
                }
            }
            if (c) esp_http_client_cleanup(c);

            esp_http_client_config_t scfg = {.url = "http://127.0.0.1/status", .timeout_ms = 4000};
            c = esp_http_client_init(&scfg);
            if (c) {
                esp_http_client_set_header(c, "Host", "192.168.4.1");
                esp_http_client_set_header(c, "Accept", "application/json");
                if (esp_http_client_open(c, 0) == ESP_OK && esp_http_client_fetch_headers(c) >= 0) {
                    status_st = esp_http_client_get_status_code(c);
                    char sbuf[256] = {0};
                    int n = esp_http_client_read(c, sbuf, sizeof(sbuf) - 1);
                    if (n > 0) {
                        sbuf[n] = '\0';
                        status_ok = strstr(sbuf, "\"state\"") != NULL &&
                                    strstr(sbuf, "\"ssid\"") != NULL &&
                                    strstr(sbuf, "\"ip\"") != NULL &&
                                    strstr(sbuf, "\"bridge_mode\"") != NULL;
                    }
                }
                esp_http_client_cleanup(c);
            }

            esp_http_client_config_t pcfg = {.url = "http://127.0.0.1/save", .method = HTTP_METHOD_POST, .timeout_ms = 4000};
            const char *wrong_code = strcmp(portal_code(), "000000") == 0 ? "000001" : "000000";
            char bad_code_body[64];
            snprintf(bad_code_body, sizeof(bad_code_body), "ssid=&pass=&code=%s", wrong_code);
            c = esp_http_client_init(&pcfg);
            if (c) {
                esp_http_client_set_header(c, "Content-Type", "application/x-www-form-urlencoded");
                esp_http_client_set_header(c, "Host", "192.168.4.1");
                esp_http_client_set_header(c, "Accept", "application/json");
                if (esp_http_client_open(c, strlen(bad_code_body)) == ESP_OK &&
                    esp_http_client_write(c, bad_code_body, strlen(bad_code_body)) == (int)strlen(bad_code_body) &&
                    esp_http_client_fetch_headers(c) >= 0) {
                    bad_code_st = esp_http_client_get_status_code(c);
                    char rbuf[384] = {0};
                    int n = esp_http_client_read(c, rbuf, sizeof(rbuf) - 1);
                    if (n > 0) {
                        rbuf[n] = '\0';
                        bad_code_ok = bad_code_st == 403 && strstr(rbuf, "remaining_attempts") != NULL;
                    }
                }
                esp_http_client_cleanup(c);
            }

            char bad_url_body[128];
            snprintf(bad_url_body, sizeof(bad_url_body),
                     "ssid=&pass=&bridge_url=http%%3A%%2F%%2Fexample.com&code=%s", portal_code());
            c = esp_http_client_init(&pcfg);
            if (c) {
                esp_http_client_set_header(c, "Content-Type", "application/x-www-form-urlencoded");
                esp_http_client_set_header(c, "Host", "192.168.4.1");
                esp_http_client_set_header(c, "Accept", "application/json");
                if (esp_http_client_open(c, strlen(bad_url_body)) == ESP_OK &&
                    esp_http_client_write(c, bad_url_body, strlen(bad_url_body)) == (int)strlen(bad_url_body) &&
                    esp_http_client_fetch_headers(c) >= 0) {
                    bad_url_st = esp_http_client_get_status_code(c);
                    char rbuf[384] = {0};
                    int n = esp_http_client_read(c, rbuf, sizeof(rbuf) - 1);
                    if (n > 0) {
                        rbuf[n] = '\0';
                        bad_url_ok = bad_url_st == 400 && strstr(rbuf, "bridge_url") != NULL;
                    }
                }
                esp_http_client_cleanup(c);
            }

#ifndef CONFIG_APP_TRABALHO
            char prev_u[128] = {0}, prev_b[128] = {0}, prev_r[128] = {0};
            hub_get_urls(prev_u, sizeof(prev_u), prev_b, sizeof(prev_b), prev_r, sizeof(prev_r));
            char pbody[224];
            snprintf(pbody, sizeof(pbody),
                     "ssid=&pass=&usage_url=http%%3A%%2F%%2F192.168.1.10%%3A8737%%2Fapi%%2Ftokens"
                     "&bridge_url=http%%3A%%2F%%2F192.168.1.10%%3A8737&code=%s",
                     portal_code());
#else
            char pbody[96];
            snprintf(pbody, sizeof(pbody), "ssid=&pass=&code=%s", portal_code());
#endif
            c = esp_http_client_init(&pcfg);
            if (c) {
                esp_http_client_set_header(c, "Content-Type", "application/x-www-form-urlencoded");
                esp_http_client_set_header(c, "Host", "192.168.4.1");
                esp_http_client_set_header(c, "Accept", "application/json");
                if (esp_http_client_open(c, strlen(pbody)) == ESP_OK &&
                    esp_http_client_write(c, pbody, strlen(pbody)) == (int)strlen(pbody) &&
                    esp_http_client_fetch_headers(c) >= 0) {
                    post_st = esp_http_client_get_status_code(c);
#ifndef CONFIG_APP_TRABALHO
                    char cur_u[128] = {0}, cur_b[128] = {0}, cur_r[128] = {0};
                    hub_get_urls(cur_u, sizeof(cur_u), cur_b, sizeof(cur_b), cur_r, sizeof(cur_r));
                    save_ok = post_st == 200 &&
                              strcmp(cur_u, "http://192.168.1.10:8737/api/tokens") == 0 &&
                              strcmp(cur_b, "http://192.168.1.10:8737") == 0;
#else
                    save_ok = post_st == 200;
#endif
                }
                esp_http_client_cleanup(c);
            }
#ifndef CONFIG_APP_TRABALHO
            hub_set_urls(prev_u, prev_b, prev_r, NULL);
#endif
            portal_stop();
        }
        usj_printf("OK portal test started=%d get=%d brand=%d p8737=%d groups=%d status=%d status_ok=%d "
                   "bad_code=%d bad_code_ok=%d bad_url=%d bad_url_ok=%d post=%d save_ok=%d min_int=%u\n",
                   started ? 1 : 0, get_st, has_brand ? 1 : 0, has_8737 ? 1 : 0, has_groups ? 1 : 0,
                   status_st, status_ok ? 1 : 0, bad_code_st, bad_code_ok ? 1 : 0,
                   bad_url_st, bad_url_ok ? 1 : 0, post_st, save_ok ? 1 : 0,
                   (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
    } else if (strcmp(line, "portal on") == 0) {
        bool ok = portal_start(true);
        char ip[16] = "";
        net_ip(ip, sizeof(ip));
        usj_printf("OK portal on=%d ap=%d ip=%s\n", ok ? 1 : 0, net_ap_active() ? 1 : 0, ip[0] ? ip : "none");
    } else if (strcmp(line, "portal off") == 0) {
        portal_stop();
        usj_printf("OK portal off\n");
#ifndef CONFIG_APP_TRABALHO
    } else if (strcmp(line, "mqtt") == 0) {
        mqtt_link_status_t st;
        mqtt_link_status(&st);
        char rm[16] = "";
        mqtt_link_room(rm, sizeof(rm));
        usj_printf("OK mqtt connected=%d broker=%s room=%s rx=%u tx=%u err=%s unsynced=%d tombstones=%d\n",
                   st.connected ? 1 : 0, st.host[0] ? st.host : "none", rm, (unsigned)st.rx, (unsigned)st.tx,
                   st.last_error[0] ? st.last_error : "none", tasks_unsynced_count(false), tasks_tombstone_count());
    } else if (strncmp(line, "mqtt set ", 9) == 0) {
        char uri[128] = "", user[64] = "", pass[96] = "";
        int n = sscanf(line + 9, "%127s %63s %95s", uri, user, pass);
        if (n < 1) {
            usj_printf("ERR mqtt_set_args (mqtt set <uri> <user> <pass>)\n");
        } else {
            mqtt_link_set_broker(uri, user, pass);
            usj_printf("OK mqtt set uri=%s user=%s\n", uri, user);
        }
    } else if (strcmp(line, "mqtt pair") == 0) {
        // Só no perfil de teste: entrega pela USB o mesmo código do QR, para o PC sem câmera.
        char *pj = heap_caps_malloc(512, MALLOC_CAP_SPIRAM);
        if (pj && mqtt_link_get_pair_json(pj, 512)) {
            usj_write_all("OK mqtt pair ", 13);
            usj_write_all(pj, strlen(pj));
            usj_write_all("\n", 1);
            usb_serial_jtag_wait_tx_done(pdMS_TO_TICKS(200));
            memset(pj, 0, 512);
        } else {
            usj_printf("ERR mqtt pair\n");
        }
        free(pj);
    } else if (strcmp(line, "mqtt selftest") == 0) {
        char key[72];
        mqtt_link_key(key, sizeof(key));
        const char *task_json = "{\"contract_version\":1,\"entity_type\":\"todo\",\"entity_id\":\"selftest-1\","
                                "\"updated_at\":2000000000,\"payload\":{\"text\":\"Teste\",\"done\":false}}";
        const char *notif_json = "{\"app\":\"whatsapp\",\"title\":\"Oi\",\"body\":\"Teste\",\"silent\":false}";
        char *env = heap_caps_malloc(1024, MALLOC_CAP_SPIRAM);
        char *out = heap_caps_malloc(512, MALLOC_CAP_SPIRAM);
        char from[16] = "";
        if (!env || !out) {
            usj_printf("FAIL mqtt selftest sem memoria\n");
        } else {
            bool ok1 = sm_seal(key, "celular", task_json, env, 1024) &&
                       sm_open(key, env, out, 512, from, sizeof(from)) &&
                       strcmp(out, task_json) == 0 && strcmp(from, "celular") == 0;
            usj_printf("%s seal/open tarefa\n", ok1 ? "OK" : "FAIL");
            bool ok2 = sm_seal(key, "celular", notif_json, env, 1024) &&
                       sm_open(key, env, out, 512, NULL, 0) && strcmp(out, notif_json) == 0;
            usj_printf("%s seal/open notif\n", ok2 ? "OK" : "FAIL");
            bool ok3 = sm_seal(key, "celular", notif_json, env, 1024) &&
                       !sm_open("chave-errada", env, out, 512, NULL, 0);
            usj_printf("%s chave errada rejeitada\n", ok3 ? "OK" : "FAIL");
            bool ok4 = sm_seal(key, "celular", notif_json, env, 1024);
            char *p = ok4 ? strstr(env, "celular") : NULL;
            if (p) memcpy(p, "lumen__", 7);  // mesmo tamanho: so o from muda
            usj_printf("%s from adulterado rejeitado (FAIL esperado na abertura)\n",
                       (p && !sm_open(key, env, out, 512, NULL, 0)) ? "OK" : "FAIL");
            char h1[65], h2[65];
            sm_hmac_hex(key, "voice", h1);
            sm_hmac_hex(key, "voice", h2);
            usj_printf("%s hmac %s\n", (strlen(h1) == 64 && strcmp(h1, h2) == 0) ? "OK" : "FAIL", "estavel");
            unsigned vetores = mqtt_link_testar_hmac_pedido();
            usj_printf("%s hmac pedido\n", vetores & 1 ? "OK" : "FAIL");
            usj_printf("%s hmac panico\n", vetores & 2 ? "OK" : "FAIL");
            // LWW em tarefa temporaria: remoto mais novo vence, empate/velho mantem o local.
            const char *uid = "selftest-lww";
            tasks_upsert_remote_full(uid, "lww base", NULL, false, 0, -1, -1, 1000, false);
            bool a = !tasks_upsert_remote_full(uid, "lww velho", NULL, false, 0, -1, -1, 900, false);
            bool b = !tasks_upsert_remote_full(uid, "lww empate", NULL, false, 0, -1, -1, 1000, false);
            bool c = tasks_upsert_remote_full(uid, "lww novo", NULL, true, 0, -1, -1, 1100, false);
            usj_printf("%s lww velho=%d empate=%d novo=%d\n", (a && b && c) ? "OK" : "FAIL", a, b, c);
            bool d = tasks_delete_remote(uid) && !tasks_delete_remote(uid);
            usj_printf("%s apagar remoto sem tombstone (tomb=%d)\n",
                       (d && tasks_tombstone_count() == 0) ? "OK" : "FAIL", tasks_tombstone_count());
        }
        free(env);
        free(out);
        static const char *const casos[] = {
            "status", "pedido", "pedido vazio", "uso", "max-tracker",
            "outra chave rejeitada", "from adulterado rejeitado", "troca de fonte 5 s / 20 s",
        };
        unsigned pc = mqtt_link_testar_pc();
        for (unsigned i = 0; i < sizeof(casos) / sizeof(casos[0]); i++)
            usj_printf("%s P5 %s\n", pc & (1U << i) ? "OK" : "FAIL", casos[i]);
        usj_printf("%s mqtt selftest fim\n", pc == 255 ? "OK" : "FAIL");
    } else if (strcmp(line, "hub status") == 0) {
        char u[128] = "", b[128] = "", r[128] = "";
        hub_get_urls(u, sizeof(u), b, sizeof(b), r, sizeof(r));
        usj_printf("OK hub b_url=%s u_url=%s r_url=%s mode=%s\n",
                   b[0] ? b : "none", u[0] ? u : "none", r[0] ? r : "none", hub_bridge_mode_label());
    } else if (strncmp(line, "hub set ", 8) == 0) {
        const char *args = line + 8;
        char b[128] = "", u[160] = "";
        const char *sp = strchr(args, ' ');
        if (sp) {
            size_t bl = (size_t)(sp - args);
            if (bl >= sizeof(b)) bl = sizeof(b) - 1;
            memcpy(b, args, bl);
            b[bl] = '\0';
            strlcpy(u, sp + 1, sizeof(u));
        } else {
            strlcpy(b, args, sizeof(b));
            snprintf(u, sizeof(u), "%s/api/tokens", b);
        }
        hub_set_urls(u, b, NULL, NULL);
        usj_printf("OK hub set b_url=%s u_url=%s\n", b, u);
    } else if (strncmp(line, "hub relay ", 10) == 0) {
        const char *args = line + 10;
        const char *sp = strchr(args, ' ');
        if (!sp || !sp[1]) {
            usj_printf("ERR hub_relay_args\n");
        } else {
            char r_url[128] = "";
            size_t ul = (size_t)(sp - args);
            if (ul >= sizeof(r_url)) ul = sizeof(r_url) - 1;
            memcpy(r_url, args, ul);
            r_url[ul] = '\0';
            hub_set_urls(NULL, NULL, r_url, sp + 1);
            usj_printf("OK hub relay r_url=%s\n", r_url);
        }
#endif
#ifndef CONFIG_APP_PROGRAMACAO
    } else if (strncmp(line, "orbit set ", 10) == 0) {
        // "orbit set URL CHAVE": fixa o endereço e a chave do Orbit. A chave não é impressa.
        const char *args = line + 10;
        const char *sp = strchr(args, ' ');
        char url[160] = "", chave[96] = "";
        if (!sp || sp == args) {
            usj_printf("ERR orbit_set_args\n");
        } else {
            size_t n = (size_t)(sp - args);
            if (n >= sizeof(url)) n = sizeof(url) - 1;
            memcpy(url, args, n);
            url[n] = 0;
            strlcpy(chave, sp + 1, sizeof(chave));
            orbit_definir_acesso(url, chave[0] ? chave : NULL);
            usj_printf("OK orbit set url=%s (chave omitida)\n", url);
        }
    } else if (strncmp(line, "orbit rede ", 11) == 0) {
        // "orbit rede SLOT SSID<TAB>URL": configura o endereço sem pedir a chave do Orbit.
        const char *args = line + 11;
        const char *sep = strchr(args, '\t');
        char ssid[33];
        if ((args[0] != '1' && args[0] != '2') || args[1] != ' ' || !sep ||
            sep <= args + 2 || (size_t)(sep - (args + 2)) >= sizeof ssid) {
            usj_printf("ERR orbit_rede_args\n");
        } else {
            size_t n = (size_t)(sep - (args + 2));
            memcpy(ssid, args + 2, n);
            ssid[n] = '\0';
            if (orbit_definir_perfil_rede((unsigned)(args[0] - '1'), ssid, sep + 1))
                usj_printf("OK orbit rede %c\n", args[0]);
            else
                usj_printf("ERR orbit_rede_save\n");
        }
    } else if (strcmp(line, "orbit redes") == 0) {
        for (unsigned i = 0; i < ORBIT_PERFIS_REDE; i++) {
            char ssid[33], url[160];
            orbit_obter_perfil_rede(i, ssid, sizeof ssid, url, sizeof url);
            usj_printf("OK orbit rede %u\t%s\t%s\n", i + 1, ssid, url);
        }
    } else if (strcmp(line, "orbit url") == 0) {
        char url[160];
        orbit_obter_url(url, sizeof(url));
        usj_printf("OK orbit url=%s\n", url);
#endif
    } else if (strncmp(line, "wifi set ", 9) == 0) {
        // "wifi set SSID<TAB>SENHA": cadastra e conecta. A senha nunca é impressa nem registrada no log.
        const char *args = line + 9;
        const char *tab = strchr(args, '\t');
        char ssid[33] = "", senha[65] = "";
        if (!tab || tab == args) {
            usj_printf("ERR wifi_set_args\n");
        } else {
            size_t n = (size_t)(tab - args);
            if (n >= sizeof(ssid)) n = sizeof(ssid) - 1;
            memcpy(ssid, args, n);
            ssid[n] = '\0';
            strlcpy(senha, tab + 1, sizeof(senha));
            net_connect_new(ssid, senha);
            usj_printf("OK wifi set ssid=%s (senha omitida)\n", ssid);
        }
#ifndef CONFIG_APP_TRABALHO
    } else if (strcmp(line, "hub test") == 0) {
        char rep[256] = "";
        bool ok = hub_run_self_test(rep, sizeof(rep));
        usj_printf("%s hub test %s min_int=%u\n", ok ? "OK" : "ERR", rep,
                   (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
#endif
    } else if (strcmp(line, "extras test") == 0) {
        char *w = heap_caps_calloc(1, 512, MALLOC_CAP_SPIRAM);
        char hrep[160] = "";
        bool wok = w && extras_web_search("Brasil", w, 512);
        bool hok = extras_home_control("ligar", "Luz da sala", hrep, sizeof(hrep));
        int prev_c = bento_get_character();
        bento_set_character(1);
        bool cok = (bento_get_character() == 1);
        bento_set_character(prev_c);
        usj_printf("%s extras test web=%d home=%d char=%d web_len=%d min_int=%u\n",
                   (wok && hok && cok) ? "OK" : "ERR",
                   wok ? 1 : 0, hok ? 1 : 0, cok ? 1 : 0,
                   w ? (int)strlen(w) : 0,
                   (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
        free(w);
    } else if (strncmp(line, "remind_past ", 12) == 0) {
        time_t now = time(NULL);
        bool ok = (now > 1700000000) && tasks_add_timed(line + 12, (int64_t)now - 300);
        if (ok) usj_printf("OK remind_past\n");
        else usj_printf("ERR no_time_or_full\n");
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
#if !defined(CONFIG_APP_TRABALHO) && !defined(CONFIG_APP_PROGRAMACAO)
    } else if (strcmp(line, "timings") == 0) {
        ai_timing_t arr[16];
        int count = ai_timings_get(arr, 16);
        for (int i = 0; i < count; i++) {
            usj_printf("!TIMING %d %d %d %d %d\n",
                       arr[i].seq, arr[i].speech_ms, arr[i].trans_ms,
                       arr[i].first_ms, arr[i].total_ms);
        }
        usj_printf("OK timings count=%d\n", count);
#endif
    } else if (strcmp(line, "rec test") == 0) {
        // Grava 1 s sem enviar à IA e confere o pré-roll (~500 ms antes do início).
        s_rec_test_samples = -1;
        if (!audio_record_start(rec_test_cb)) {
            usj_printf("ERR busy\n");
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
        audio_record_stop();
        for (int i = 0; i < 40 && s_rec_test_samples < 0; i++) vTaskDelay(pdMS_TO_TICKS(50));
        if (s_rec_test_samples < 0) {
            usj_printf("ERR timeout\n");
            return;
        }
        usj_printf("OK rec total_ms=%d preroll_ms=%d held_ms=%d\n",
                   s_rec_test_samples * 1000 / s_rec_test_rate,
                   s_rec_test_pre * 1000 / s_rec_test_rate,
                   (s_rec_test_samples - s_rec_test_pre) * 1000 / s_rec_test_rate);
    } else if (strncmp(line, "tts_get ", 8) == 0) {
        // Baixa um WAV pela rede local direto para o cartão (sem passar áudio pela USB serial).
        const char *url = line + 8;
        const char *dst = BSP_SD_MOUNT_POINT "/tts_test.wav";
        if (!net_connected()) {
            usj_printf("ERR tts_get wifi_off\n");
            return;
        }
        if (!sdcard_is_mounted()) sdcard_store_rescan();
        if (!sdcard_is_mounted()) {
            usj_printf("ERR tts_get sd_off\n");
            return;
        }
        int64_t t0 = esp_timer_get_time();
        esp_http_client_config_t cfg = {.url = url, .timeout_ms = 10000, .buffer_size = 4096};
        esp_http_client_handle_t c = esp_http_client_init(&cfg);
        // Buffer interno com DMA: o SDMMC grava direto, sem picar em setores pela PSRAM.
        uint8_t *buf = heap_caps_malloc(4096, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        FILE *f = NULL;
        int st = -1, total = 0;
        long clen = -1;
        bool ok = false;
        if (c && buf && esp_http_client_open(c, 0) == ESP_OK) {
            clen = esp_http_client_fetch_headers(c);
            st = esp_http_client_get_status_code(c);
            if (st == 200) f = fopen(dst, "wb");
            if (f) {
                ok = true;
                uint32_t h = 2166136261u;
                for (;;) {
                    int n = esp_http_client_read(c, (char *)buf, 4096);
                    if (n < 0) { ok = false; break; }
                    if (n == 0) {
                        if (esp_http_client_is_complete_data_received(c)) break;
                        ok = false;
                        break;
                    }
                    for (int i = 0; i < n; i++) { h ^= buf[i]; h *= 16777619u; }
                    if (fwrite(buf, 1, (size_t)n, f) != (size_t)n) { ok = false; break; }
                    total += n;
                }
                if (fclose(f) != 0) ok = false;
                if (clen > 0 && total != clen) ok = false;
                if (ok) {
                    usj_printf("OK tts_get bytes=%d fnv=%08x ms=%d\n", total, (unsigned)h,
                               (int)((esp_timer_get_time() - t0) / 1000));
                }
            }
        }
        if (c) {
            esp_http_client_close(c);
            esp_http_client_cleanup(c);
        }
        heap_caps_free(buf);
        if (!ok) usj_printf("ERR tts_get status=%d len=%ld got=%d\n", st, clen, total);
    } else if (strncmp(line, "play_wav", 8) == 0) {
        const char *path = line[8] == ' ' ? line + 9 : BSP_SD_MOUNT_POINT "/tts_test.wav";
        if (audio_play_wav_file(path)) usj_printf("OK play_wav %s\n", path);
        else usj_printf("ERR play_wav busy\n");
    } else if (strcmp(line, "beep") == 0) {
        audio_beep();
        usj_printf("OK beep vol=%d\n", audio_get_volume());
    } else if (strcmp(line, "chime") == 0) {
        audio_chime();
        usj_printf("OK chime vol=%d\n", audio_get_volume());
    } else if (strncmp(line, "vol", 3) == 0 && (line[3] == '\0' || line[3] == ' ')) {
        if (line[3] == ' ') audio_set_volume(atoi(line + 4));
        usj_printf("OK vol=%d\n", audio_get_volume());
#if !defined(CONFIG_APP_TRABALHO) && !defined(CONFIG_APP_PROGRAMACAO)
    } else if (strncmp(line, "ask ", 4) == 0) {
        if (ai_ask_text(line + 4)) usj_printf("OK ask\n");
        else usj_printf("ERR busy_or_off\n");
#endif
    } else if (sscanf(line, "play_pcm %d %d", &x1, &y1) == 2 && x1 > 0 && x1 <= 1200000 && y1 >= 8000 && y1 <= 48000) {
        uint8_t *buf = heap_caps_malloc((size_t)x1, MALLOC_CAP_SPIRAM);
        if (!buf) {
            usj_printf("ERR oom\n");
            return;
        }
        usj_printf("READY\n");
        int got = 0;
        int64_t deadline = esp_timer_get_time() + 15000000LL;
        while (got < x1 && esp_timer_get_time() < deadline) {
            int rem = x1 - got;
            int n = usb_serial_jtag_read_bytes(buf + got, rem > 1024 ? 1024 : rem, pdMS_TO_TICKS(100));
            if (n > 0) got += n;
        }
        bool ok = (got == x1) && audio_play_pcm16((const int16_t *)buf, got / 2, y1);
        free(buf);
        if (ok) usj_printf("OK play_pcm %d %d\n", got, y1);
        else usj_printf("ERR play_pcm got=%d\n", got);
    } else if (strncmp(line, "sd put ", 7) == 0) {
        char rel[96] = "";
        int sz = 0;
        if (sscanf(line + 7, "%95s %d", rel, &sz) != 2 || sz <= 0 || sz > 2097152 || strstr(rel, "..")) {
            usj_printf("ERR sd_put_args\n");
            return;
        }
        uint8_t *buf = heap_caps_malloc((size_t)sz, MALLOC_CAP_SPIRAM);
        if (!buf) { usj_printf("ERR oom\n"); return; }
        usj_printf("READY\n");
        int got = 0;
        int64_t deadline = esp_timer_get_time() + 45000000LL;
        while (got < sz && esp_timer_get_time() < deadline) {
            int rem = sz - got;
            int n = usb_serial_jtag_read_bytes(buf + got, rem > 4096 ? 4096 : rem, pdMS_TO_TICKS(50));
            if (n > 0) got += n;
        }
        bool ok = false;
        char dst[128];
        snprintf(dst, sizeof dst, "%s/%s", BSP_SD_MOUNT_POINT, rel[0] == '/' ? rel + 1 : rel);
        if (got == sz) {
            char dir[128];
            strlcpy(dir, dst, sizeof dir);
            for (char *p = dir + strlen(BSP_SD_MOUNT_POINT) + 1; *p; p++) {
                if (*p == '/') { *p = '\0'; mkdir(dir, 0775); *p = '/'; }
            }
            FILE *f = fopen(dst, "wb");
            if (f) {
                ok = (fwrite(buf, 1, (size_t)sz, f) == (size_t)sz);
                if (fclose(f) != 0) ok = false;
            }
        }
        free(buf);
        if (ok) usj_printf("OK sd put %s %d\n", dst, got);
        else usj_printf("ERR sd put got=%d sz=%d\n", got, sz);
    } else if (strcmp(line, "bento off") == 0) {
        bsp_display_lock(-1);
        bento_showcase_close();
        bsp_display_unlock();
        usj_printf("OK bento off\n");
    } else if (sscanf(line, "bento %d %d", &x1, &y1) >= 1) {
        int n = sscanf(line, "bento %d %d", &x1, &y1);
        if (n < 2) y1 = 1;
        x1 = clamp_int(x1, 0, bento_character_count() - 1);
        y1 = clamp_int(y1, 0, 3);
        bsp_display_lock(-1);
        if (!bento_showcase_is_open()) {
            bento_showcase_open(&font_inter_24, &font_inter_20);
        }
        bento_showcase_set(x1, (bento_face_state_t)y1);
        bsp_display_unlock();
        usj_printf("OK bento %d %d %s\n", x1, y1, bento_character_name(x1));
#ifndef CONFIG_APP_TRABALHO
    } else if (!strcmp(line, "agent_history selftest")) {
        usj_printf(hist_ag_teste() ? "OK agent_history selftest\n" : "FAIL agent_history selftest\n");
#endif
    } else if (strncmp(line, "ui ", 3) == 0) {
        const char *m = line + 3;
#ifndef CONFIG_APP_TRABALHO
        if (!strcmp(m, "agent_history_preview")) {
            bsp_display_lock(-1);
            fechar_telas_de_previa();
            ui_set_preview(UI_PREVIEW_IDLE);
            nav_goto(NAV_AGENTES);
            hist_ag_previa();
            bsp_display_unlock();
            usj_printf("OK ui agent_history_preview\n");
            return;
        }
        if (strncmp(m, "agent ", 6) == 0) {
            // ui agent <claude|codex|antigravity> <modelo>|<esforço>
            char buf[96];
            strlcpy(buf, m + 6, sizeof(buf));
            char *modelo = strchr(buf, ' ');
            char *esforco = modelo ? strchr(modelo, '|') : NULL;
            if (!esforco) { usj_printf("ERR ui agent args\n"); return; }
            *modelo++ = '\0';
            *esforco++ = '\0';
            bsp_display_lock(-1);
            hub_preview_agente(!strcmp(buf, "codex") ? 1 : !strcmp(buf, "antigravity") ? 2 : 0, modelo, esforco);
            ui_set_preview(UI_PREVIEW_IDLE);
            bsp_display_unlock();
            usj_printf("OK ui agent\n");
            return;
        }
#endif
        if (strncmp(m, "page ", 5) == 0) {
            // ui page <0-5>: Uso, Agentes, Descanso, Tarefas, Alarmes, Agenda (navegacao v2)
            int pg = atoi(m + 5);
            if (pg < 0 || pg >= NAV_PAGINAS) { usj_printf("ERR ui page\n"); return; }
            bsp_display_lock(-1);
            fechar_telas_de_previa();
            ui_set_preview(UI_PREVIEW_IDLE);
            nav_goto((nav_page_t)pg);
            bsp_display_unlock();
            usj_printf("OK ui page %d\n", pg);
            return;
        }
        if (strcmp(m, "tasks") == 0) {
#ifdef CONFIG_APP_PROGRAMACAO
            usj_printf("ERR unavailable\n");
#else
            bsp_display_lock(-1);
            fechar_telas_de_previa();
            tasks_ui_open();
            bsp_display_unlock();
            usj_printf("OK ui tasks\n");
#endif
            return;
        }
        if (strcmp(m, "alarms") == 0) {
#ifdef CONFIG_APP_PROGRAMACAO
            usj_printf("ERR unavailable\n");
#else
            bsp_display_lock(-1);
            fechar_telas_de_previa();
            alarms_ui_open();
            bsp_display_unlock();
            usj_printf("OK ui alarms\n");
#endif
            return;
        }
#ifndef CONFIG_APP_TRABALHO
        if (!strcmp(m, "agents_preview") || !strcmp(m, "agents_multi_preview") ||
            !strcmp(m, "agents_chat_preview") || !strcmp(m, "agents_usage_preview")) {
            bsp_display_lock(-1);
            fechar_telas_de_previa();
            hub_preview_agentes(!strcmp(m, "agents_multi_preview") ? 2 : 1);
            ui_set_preview(!strcmp(m, "agents_chat_preview") ? UI_PREVIEW_SPEAKING : UI_PREVIEW_IDLE);
            if (!strcmp(m, "agents_usage_preview")) hub_usage_ui_open();
            bsp_display_unlock();
            usj_printf("OK ui %s\n", m);
            return;
        }
        if (!strcmp(m, "usage_forecast_preview")) {
            bsp_display_lock(-1);
            fechar_telas_de_previa();
            bool ok = hub_usage_ui_preview_ritmo();
            bsp_display_unlock();
            usj_printf(ok ? "OK ui usage_forecast_preview\n" : "ERR ui usage_forecast_preview\n");
            return;
        }
#endif
        if (strcmp(m, "sd_info") == 0 || strcmp(m, "usage") == 0 || strcmp(m, "history") == 0 ||
            strcmp(m, "needs_you_question") == 0 || strcmp(m, "needs_you_permission") == 0 ||
            strcmp(m, "needs_you_private") == 0 || strcmp(m, "needs_you_pc_only") == 0 ||
            strcmp(m, "agentes") == 0 || strcmp(m, "agenda") == 0 || strcmp(m, "agent_turn") == 0 || strcmp(m, "agent_approve") == 0 ||
            strcmp(m, "pair") == 0 || strcmp(m, "notif") == 0 ||
            strcmp(m, "settings") == 0 || strcmp(m, "saude") == 0) {
            bsp_display_lock(-1);
            fechar_telas_de_previa();
            if (strcmp(m, "sd_info") == 0) sdcard_ui_open();
#ifndef CONFIG_APP_TRABALHO
            else if (strcmp(m, "usage") == 0) hub_usage_ui_open();
            else if (strcmp(m, "history") == 0) {
                if (!hub_history_preview()) { usj_printf("ERR history\n"); bsp_display_unlock(); return; }
            }
            else if (strcmp(m, "needs_you_question") == 0) hub_needs_you_preview(0);
            else if (strcmp(m, "needs_you_permission") == 0) hub_needs_you_preview(1);
            else if (strcmp(m, "needs_you_pc_only") == 0) hub_needs_you_preview(2);
            else if (strcmp(m, "needs_you_private") == 0) hub_needs_you_preview(3);
            else if (strcmp(m, "agentes") == 0) hub_agentes_ui_open();
            else if (strcmp(m, "agent_turn") == 0) hub_agent_ui_preview(false, false);
            else if (strcmp(m, "agent_approve") == 0) hub_agent_ui_preview(true, true);
            else if (strcmp(m, "pair") == 0) hub_pair_ui_open();
#endif
#if !defined(CONFIG_APP_TRABALHO) && !defined(CONFIG_APP_PROGRAMACAO)
            else if (strcmp(m, "agenda") == 0) agenda_ui_open();
#endif
            else if (strcmp(m, "notif") == 0) notif_ui_set_preview();
            else if (strcmp(m, "settings") == 0) settings_ui_open();
            else if (strcmp(m, "saude") == 0) settings_conexoes_open();
            else { bsp_display_unlock(); usj_printf("ERR unavailable\n"); return; }
            bsp_display_unlock();
            usj_printf("OK ui %s\n", m);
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
            {"reminder", UI_PREVIEW_REMINDER},
            {"err_wifi", UI_PREVIEW_ERR_WIFI},
            {"err_ai", UI_PREVIEW_ERR_AI},
            {"err_limit", UI_PREVIEW_ERR_LIMIT},
        };
        for (size_t i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
            if (strcmp(m, modes[i].name) == 0) {
                bsp_display_lock(-1);
                fechar_telas_de_previa();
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
    char line[224];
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

    // Limpa interrupções residuais (ex.: BUS_RESET 0x200 / SOF) mantidas após RTC_SW_CPU_RST.
    // Só reseta o bloco USJ se veio de USB-OTG (ex.: TamaPoke), desligando o pad por 50 ms para reenumerar.
    uint32_t stale_ena = 0;
    bool otg_phy = (RTCCNTL.usb_conf.sw_hw_usb_phy_sel != 0 && RTCCNTL.usb_conf.sw_usb_phy_sel != 0);
    if (otg_phy) {
        usb_serial_jtag_ll_phy_enable_pad(false);
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    PERIPH_RCC_ATOMIC() {
        usb_serial_jtag_ll_enable_bus_clock(true);
        stale_ena = usb_serial_jtag_ll_get_intr_ena_status();
        if (otg_phy) {
            usb_serial_jtag_ll_reset_register();
        }
    }
    usb_serial_jtag_ll_disable_intr_mask(USB_SERIAL_JTAG_LL_INTR_MASK);
    usb_serial_jtag_ll_clr_intsts_mask(USB_SERIAL_JTAG_LL_INTR_MASK);
    while (usb_serial_jtag_ll_rxfifo_data_available()) {
        uint8_t descartar[64];
        if (!usb_serial_jtag_ll_read_rxfifo(descartar, sizeof(descartar))) break;
    }
    if (otg_phy || stale_ena != 0) {
        ESP_LOGW(TAG, "USB-Serial-JTAG limpo antes de instalar (int_ena=0x%lx otg_phy=%d)",
                 (unsigned long)stale_ena, (int)otg_phy);
    }

    usb_serial_jtag_driver_config_t cfg = {
        .tx_buffer_size = 8192,
        .rx_buffer_size = 4096,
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
    nav_init(s_indev);  // gestos da navegacao v2 tambem pelo touch virtual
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
