#include "alarms.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "fonts.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "lvgl.h"
#include "nvs.h"
#include "sdcard_store.h"

#define MAX_ALARMS 12
#define NVS_NS     "alarms"
#define NVS_KEY    "list"

typedef struct {
    uint32_t id;
    int hour;
    int min;
    uint8_t days_mask;
    bool enabled;
    int64_t last_key;
    char label[64];
} alarm_item_t;

static const char *TAG = "alarms";

static EXT_RAM_BSS_ATTR alarm_item_t s_alarms[MAX_ALARMS];
static int s_count = 0;
static uint32_t s_next_id = 1;
static SemaphoreHandle_t s_lock;
static esp_timer_handle_t s_save_timer;

static lv_obj_t *s_panel = NULL;
static lv_obj_t *s_list = NULL;

static int s_new_hour = 7;
static int s_new_min = 0;
static uint8_t s_new_days = 0;
static lv_obj_t *s_hour_lbl = NULL;
static lv_obj_t *s_min_lbl = NULL;
static lv_obj_t *s_repeat_lbl = NULL;
static lv_obj_t *s_day_btns[7] = {NULL};

static void format_repeat(uint8_t days_mask, char *out, size_t len)
{
    if (!out || len == 0) return;
    uint8_t m = days_mask & 0x7F;
    if (m == 0) {
        strlcpy(out, "Uma vez", len);
        return;
    }
    if (m == 0x7F) {
        strlcpy(out, "Todos os dias", len);
        return;
    }
    if (m == 0x3E) {
        strlcpy(out, "Seg a Sex", len);
        return;
    }
    if (m == 0x41) {
        strlcpy(out, "Fim de semana", len);
        return;
    }

    static const char *const k_days[7] = {"Dom", "Seg", "Ter", "Qua", "Qui", "Sex", "Sab"};
    size_t pos = 0;
    out[0] = '\0';
    for (int d = 0; d < 7; d++) {
        if (!(m & (1u << d))) continue;
        int n = snprintf(out + pos, len - pos, "%s%s", pos ? " " : "", k_days[d]);
        if (n <= 0 || (size_t)n >= len - pos) break;
        pos += (size_t)n;
    }
}

static void on_save_timer(void *arg)
{
    (void)arg;
    cJSON *root = cJSON_CreateObject();
    if (!root) return;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    cJSON_AddNumberToObject(root, "next", (double)s_next_id);
    cJSON *arr = cJSON_AddArrayToObject(root, "items");
    for (int i = 0; i < s_count; i++) {
        cJSON *it = cJSON_CreateObject();
        cJSON_AddNumberToObject(it, "i", (double)s_alarms[i].id);
        cJSON_AddNumberToObject(it, "h", s_alarms[i].hour);
        cJSON_AddNumberToObject(it, "m", s_alarms[i].min);
        cJSON_AddNumberToObject(it, "d", s_alarms[i].days_mask);
        cJSON_AddNumberToObject(it, "e", s_alarms[i].enabled ? 1 : 0);
        cJSON_AddNumberToObject(it, "k", (double)s_alarms[i].last_key);
        cJSON_AddStringToObject(it, "l", s_alarms[i].label);
        cJSON_AddItemToArray(arr, it);
    }
    xSemaphoreGive(s_lock);

    char *json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!json) return;

    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_str(h, NVS_KEY, json);
        nvs_commit(h);
        nvs_close(h);
    }
    sdcard_store_save_json("alarms", json);
    free(json);
}

static void schedule_save(void)
{
    if (s_save_timer) {
        (void)esp_timer_stop(s_save_timer);
        esp_timer_start_once(s_save_timer, 80000);
    }
}

void alarms_init(void)
{
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    if (!s_save_timer) {
        const esp_timer_create_args_t args = {
            .callback = on_save_timer,
            .arg = NULL,
            .dispatch_method = ESP_TIMER_TASK,
            .name = "alarms_save",
            .skip_unhandled_events = false,
        };
        esp_timer_create(&args, &s_save_timer);
    }

    s_count = 0;
    s_next_id = 1;

    char *json = NULL;
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        size_t len = 0;
        if (nvs_get_str(h, NVS_KEY, NULL, &len) == ESP_OK && len > 1 && len < 8192) {
            json = heap_caps_malloc(len, MALLOC_CAP_SPIRAM);
            if (json && nvs_get_str(h, NVS_KEY, json, &len) != ESP_OK) {
                free(json);
                json = NULL;
            }
        }
        nvs_close(h);
    }
    if (!json) {
        char *sd = heap_caps_malloc(8192, MALLOC_CAP_SPIRAM);
        if (sd && sdcard_store_load_json("alarms", sd, 8192)) json = sd;
        else free(sd);
    }
    if (json) {
        cJSON *root = cJSON_Parse(json);
        if (root) {
            cJSON *nxt = cJSON_GetObjectItem(root, "next");
            if (cJSON_IsNumber(nxt) && nxt->valuedouble >= 1) {
                s_next_id = (uint32_t)nxt->valuedouble;
            }
            cJSON *arr = cJSON_GetObjectItem(root, "items");
            if (cJSON_IsArray(arr)) {
                int n = cJSON_GetArraySize(arr);
                for (int i = 0; i < n && s_count < MAX_ALARMS; i++) {
                    cJSON *it = cJSON_GetArrayItem(arr, i);
                    cJSON *hr = cJSON_GetObjectItem(it, "h");
                    cJSON *mn = cJSON_GetObjectItem(it, "m");
                    if (!cJSON_IsNumber(hr) || !cJSON_IsNumber(mn)) continue;
                    int hour = hr->valueint;
                    int min = mn->valueint;
                    if (hour < 0 || hour > 23 || min < 0 || min > 59) continue;

                    cJSON *id = cJSON_GetObjectItem(it, "i");
                    cJSON *dm = cJSON_GetObjectItem(it, "d");
                    cJSON *en = cJSON_GetObjectItem(it, "e");
                    cJSON *lk = cJSON_GetObjectItem(it, "k");
                    const char *lbl = cJSON_GetStringValue(cJSON_GetObjectItem(it, "l"));

                    uint32_t aid = (cJSON_IsNumber(id) && id->valuedouble >= 1)
                                       ? (uint32_t)id->valuedouble
                                       : s_next_id++;
                    if (aid >= s_next_id) s_next_id = aid + 1;

                    s_alarms[s_count].id = aid;
                    s_alarms[s_count].hour = hour;
                    s_alarms[s_count].min = min;
                    s_alarms[s_count].days_mask = cJSON_IsNumber(dm) ? (uint8_t)(dm->valueint & 0x7F) : 0;
                    s_alarms[s_count].enabled = !cJSON_IsNumber(en) || en->valueint != 0;
                    s_alarms[s_count].last_key = cJSON_IsNumber(lk) ? (int64_t)lk->valuedouble : -1;
                    strlcpy(s_alarms[s_count].label, (lbl && lbl[0]) ? lbl : "Alarme",
                            sizeof(s_alarms[s_count].label));
                    s_count++;
                }
            }
            cJSON_Delete(root);
        }
        free(json);
    }
    ESP_LOGI(TAG, "alarmes carregados: %d", s_count);
}

bool alarms_add(int hour, int min, uint8_t days_mask, const char *label)
{
    if (!s_lock) return false;
    if (hour < 0 || hour > 23 || min < 0 || min > 59) return false;

    const char *clean = label;
    if (clean) {
        while (*clean == ' ' || *clean == '\t' || *clean == '\r' || *clean == '\n') clean++;
    }
    if (!clean || !clean[0]) clean = "Alarme";

    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_count >= MAX_ALARMS) {
        xSemaphoreGive(s_lock);
        return false;
    }
    s_alarms[s_count].id = s_next_id++;
    s_alarms[s_count].hour = hour;
    s_alarms[s_count].min = min;
    s_alarms[s_count].days_mask = days_mask & 0x7F;
    s_alarms[s_count].enabled = true;
    s_alarms[s_count].last_key = -1;
    strlcpy(s_alarms[s_count].label, clean, sizeof(s_alarms[s_count].label));
    s_count++;
    xSemaphoreGive(s_lock);

    schedule_save();
    return true;
}

static void normalize_pt(const char *in, char *out, size_t out_sz)
{
    size_t j = 0;
    bool prev_sp = true;
    for (size_t i = 0; in[i] && j + 1 < out_sz; i++) {
        unsigned char c = (unsigned char)in[i];
        char ch = 0;
        if (c == 0xC3 && in[i + 1]) {
            unsigned char n = (unsigned char)in[++i];
            if ((n >= 0xA0 && n <= 0xA5) || (n >= 0x80 && n <= 0x85)) ch = 'a';
            else if (n == 0xA7 || n == 0x87) ch = 'c';
            else if ((n >= 0xA8 && n <= 0xAB) || (n >= 0x88 && n <= 0x8B)) ch = 'e';
            else if ((n >= 0xAC && n <= 0xAF) || (n >= 0x8C && n <= 0x8F)) ch = 'i';
            else if ((n >= 0xB2 && n <= 0xB6) || (n >= 0x92 && n <= 0x96)) ch = 'o';
            else if ((n >= 0xB9 && n <= 0xBC) || (n >= 0x99 && n <= 0x9C)) ch = 'u';
        } else if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            if (!prev_sp) {
                out[j++] = ' ';
                prev_sp = true;
            }
            continue;
        } else {
            ch = (char)tolower(c);
        }
        if (ch) {
            out[j++] = ch;
            prev_sp = false;
        }
    }
    if (j > 0 && out[j - 1] == ' ') j--;
    out[j] = '\0';
}

static bool is_digits_only(const char *s)
{
    if (!s || !*s) return false;
    for (; *s; s++) {
        if (*s < '0' || *s > '9') return false;
    }
    return true;
}

bool alarms_remove_match(const char *query)
{
    if (!query || !query[0] || !s_lock) return false;

    char qnorm[64];
    normalize_pt(query, qnorm, sizeof(qnorm));
    if (!qnorm[0]) return false;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    int hit = -1;
    if (is_digits_only(qnorm)) {
        int idx = atoi(qnorm) - 1;
        if (idx >= 0 && idx < s_count) hit = idx;
    }
    if (hit < 0) {
        char lnorm[64];
        char hhmm[8];
        for (int i = 0; i < s_count; i++) {
            normalize_pt(s_alarms[i].label, lnorm, sizeof(lnorm));
            snprintf(hhmm, sizeof(hhmm), "%02d:%02d", s_alarms[i].hour, s_alarms[i].min);
            if (strstr(lnorm, qnorm) != NULL || strstr(hhmm, qnorm) != NULL) {
                hit = i;
                break;
            }
        }
    }
    if (hit >= 0) {
        if (hit < s_count - 1) {
            memmove(&s_alarms[hit], &s_alarms[hit + 1],
                    (size_t)(s_count - 1 - hit) * sizeof(alarm_item_t));
        }
        s_count--;
    }
    xSemaphoreGive(s_lock);

    if (hit >= 0) schedule_save();
    return hit >= 0;
}

int alarms_count(void)
{
    if (!s_lock) return s_count;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int c = s_count;
    xSemaphoreGive(s_lock);
    return c;
}

void alarms_format_for_prompt(char *buf, size_t len)
{
    if (!buf || len == 0) return;
    buf[0] = '\0';
    if (!s_lock) return;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_count == 0) {
        strlcpy(buf, "Nenhum alarme cadastrado.", len);
        xSemaphoreGive(s_lock);
        return;
    }
    size_t pos = 0;
    for (int i = 0; i < s_count && pos + 24 < len; i++) {
        char rep[40];
        format_repeat(s_alarms[i].days_mask, rep, sizeof(rep));
        int n = snprintf(buf + pos, len - pos, "%s%d. %02d:%02d (%s, %s) - %s",
                         pos ? "\n" : "", i + 1,
                         s_alarms[i].hour, s_alarms[i].min,
                         rep, s_alarms[i].enabled ? "ativo" : "desativado",
                         s_alarms[i].label);
        if (n <= 0 || (size_t)n >= len - pos) break;
        pos += (size_t)n;
    }
    xSemaphoreGive(s_lock);
}

int alarms_dump_lines(char *buf, size_t len)
{
    if (!buf || len == 0) return 0;
    buf[0] = '\0';
    if (!s_lock) return 0;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    size_t pos = 0;
    for (int i = 0; i < s_count && pos + 16 < len; i++) {
        int n = snprintf(buf + pos, len - pos, "!ALARM %lu %02d:%02d mask=0x%02x en=%d %s\n",
                         (unsigned long)s_alarms[i].id,
                         s_alarms[i].hour,
                         s_alarms[i].min,
                         (unsigned)s_alarms[i].days_mask,
                         s_alarms[i].enabled ? 1 : 0,
                         s_alarms[i].label);
        if (n <= 0 || (size_t)n >= len - pos) break;
        pos += (size_t)n;
    }
    int tot = s_count;
    xSemaphoreGive(s_lock);
    return tot;
}

void alarms_clear_all(void)
{
    if (!s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_count = 0;
    s_next_id = 1;
    xSemaphoreGive(s_lock);
    schedule_save();
}

bool alarms_poll_due(time_t now, uint32_t *out_id, char *out_label, size_t len,
                     char *out_repeat, size_t rep_len)
{
    if (out_id) *out_id = 0;
    if (out_label && len > 0) out_label[0] = '\0';
    if (out_repeat && rep_len > 0) out_repeat[0] = '\0';
    if (now <= 1700000000 || !s_lock) return false;

    struct tm tm;
    localtime_r(&now, &tm);
    int64_t cur_key = (int64_t)(tm.tm_year + 1900) * 1000000LL
                      + (int64_t)tm.tm_yday * 1440LL
                      + (int64_t)tm.tm_hour * 60LL
                      + (int64_t)tm.tm_min;

    bool fired = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_count; i++) {
        alarm_item_t *a = &s_alarms[i];
        if (!a->enabled) continue;
        if (a->hour != tm.tm_hour || a->min != tm.tm_min) continue;
        if (a->days_mask != 0 && !(a->days_mask & (1u << tm.tm_wday))) continue;
        if (a->last_key == cur_key) continue;

        a->last_key = cur_key;
        if (out_id) *out_id = a->id;
        if (out_label && len > 0) strlcpy(out_label, a->label, len);
        if (out_repeat && rep_len > 0) format_repeat(a->days_mask, out_repeat, rep_len);
        fired = true;
        break;
    }
    xSemaphoreGive(s_lock);

    if (fired) schedule_save();
    return fired;
}

bool alarms_complete_id(uint32_t id)
{
    if (!s_lock) return false;
    bool found = false;
    bool changed = false;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_count; i++) {
        if (s_alarms[i].id == id) {
            found = true;
            if (s_alarms[i].days_mask == 0 && s_alarms[i].enabled) {
                s_alarms[i].enabled = false;
                changed = true;
            }
            break;
        }
    }
    xSemaphoreGive(s_lock);

    if (changed) schedule_save();
    return found;
}

// ---------- UI LVGL 9 ----------

static void build_list_view(void);
static void build_create_view(void);

static lv_obj_t *make_label(lv_obj_t *parent, const lv_font_t *font, uint32_t hex, const char *text)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(hex), 0);
    lv_label_set_text(l, text);
    return l;
}

static lv_obj_t *make_pill_btn(lv_obj_t *parent, int w, int h, uint32_t bg_hex,
                               uint32_t border_hex, int border_w,
                               const char *text, const lv_font_t *font, uint32_t txt_hex,
                               lv_event_cb_t cb, void *user_data)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, w, h);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg_hex), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(b, border_w, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(border_hex), 0);
    lv_obj_set_style_border_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(b, h / 2, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user_data);
    lv_obj_t *lbl = make_label(b, font, txt_hex, text);
    lv_obj_center(lbl);
    return b;
}

static void apply_toggle_style(lv_obj_t *btn, lv_obj_t *time_lbl, bool enabled)
{
    lv_obj_t *lbl = lv_obj_get_child(btn, 0);
    if (enabled) {
        lv_obj_set_style_bg_color(btn, lv_color_hex(0xE99A3D), 0);
        lv_obj_set_style_border_width(btn, 0, 0);
        lv_label_set_text(lbl, "On");
        lv_obj_set_style_text_color(lbl, lv_color_black(), 0);
        if (time_lbl) lv_obj_set_style_text_color(time_lbl, lv_color_hex(0xF3EEE6), 0);
    } else {
        lv_obj_set_style_bg_color(btn, lv_color_hex(0x1C1B19), 0);
        lv_obj_set_style_border_width(btn, 1, 0);
        lv_obj_set_style_border_color(btn, lv_color_hex(0x33312E), 0);
        lv_label_set_text(lbl, "Off");
        lv_obj_set_style_text_color(lbl, lv_color_hex(0xAAA6A0), 0);
        if (time_lbl) lv_obj_set_style_text_color(time_lbl, lv_color_hex(0xAAA6A0), 0);
    }
}

static void on_back(lv_event_t *e)
{
    (void)e;
    alarms_ui_close();
}

static void on_new_btn(lv_event_t *e)
{
    (void)e;
    s_new_hour = 7;
    s_new_min = 0;
    s_new_days = 0;
    build_create_view();
}

static void on_toggle_btn(lv_event_t *e)
{
    uint32_t id = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    bool found = false;
    bool en_now = false;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_count; i++) {
        if (s_alarms[i].id == id) {
            s_alarms[i].enabled = !s_alarms[i].enabled;
            en_now = s_alarms[i].enabled;
            found = true;
            break;
        }
    }
    xSemaphoreGive(s_lock);
    if (!found) return;

    schedule_save();
    lv_obj_t *btn = lv_event_get_current_target(e);
    lv_obj_t *row = lv_obj_get_parent(btn);
    lv_obj_t *info_col = lv_obj_get_child(row, 0);
    lv_obj_t *time_lbl = info_col ? lv_obj_get_child(info_col, 0) : NULL;
    apply_toggle_style(btn, time_lbl, en_now);
}

static void on_remove_btn(lv_event_t *e)
{
    uint32_t id = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    bool removed = false;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_count; i++) {
        if (s_alarms[i].id == id) {
            if (i < s_count - 1) {
                memmove(&s_alarms[i], &s_alarms[i + 1],
                        (size_t)(s_count - 1 - i) * sizeof(alarm_item_t));
            }
            s_count--;
            removed = true;
            break;
        }
    }
    xSemaphoreGive(s_lock);

    if (removed) schedule_save();
    build_list_view();
}

static void build_list_view(void)
{
    if (!s_panel) return;
    lv_obj_clean(s_panel);
    s_list = NULL;
    s_hour_lbl = s_min_lbl = s_repeat_lbl = NULL;
    for (int d = 0; d < 7; d++) s_day_btns[d] = NULL;

    lv_obj_t *title = make_label(s_panel, &font_inter_36, 0xF3EEE6, "Alarmes");
    lv_obj_set_pos(title, 24, 24);

    lv_obj_t *btn_new = make_pill_btn(s_panel, 116, 52, 0xE99A3D, 0xE99A3D, 0,
                                      "+ Novo", &font_inter_20, 0x000000, on_new_btn, NULL);
    lv_obj_align(btn_new, LV_ALIGN_TOP_RIGHT, -148, 20);

    lv_obj_t *btn_back = make_pill_btn(s_panel, 116, 52, 0x1C1B19, 0x33312E, 1,
                                       "Voltar", &font_inter_20, 0xE99A3D, on_back, NULL);
    lv_obj_align(btn_back, LV_ALIGN_TOP_RIGHT, -20, 20);

    s_list = lv_obj_create(s_panel);
    lv_obj_remove_style_all(s_list);
    lv_obj_set_size(s_list, 440, 368);
    lv_obj_set_pos(s_list, 20, 96);
    lv_obj_set_scroll_dir(s_list, LV_DIR_VER);
    lv_obj_set_flex_flow(s_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_list, 0, 0);

    xSemaphoreTake(s_lock, portMAX_DELAY);
    int n = s_count;
    if (n == 0) {
        xSemaphoreGive(s_lock);
        lv_obj_set_flex_align(s_list, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_t *e1 = make_label(s_list, &font_inter_24, 0xF3EEE6, "Nenhum alarme");
        lv_obj_set_style_pad_bottom(e1, 8, 0);
        make_label(s_list, &font_inter_20, 0xAAA6A0, "Toque em + Novo para criar");
        return;
    }

    for (int i = 0; i < n; i++) {
        uint32_t id = s_alarms[i].id;
        int hour = s_alarms[i].hour;
        int min = s_alarms[i].min;
        uint8_t mask = s_alarms[i].days_mask;
        bool en = s_alarms[i].enabled;
        char lbl_copy[64];
        strlcpy(lbl_copy, s_alarms[i].label, sizeof(lbl_copy));
        xSemaphoreGive(s_lock);

        char time_str[8];
        snprintf(time_str, sizeof(time_str), "%02d:%02d", hour, min);
        char rep[40];
        format_repeat(mask, rep, sizeof(rep));
        char meta_str[112];
        snprintf(meta_str, sizeof(meta_str), "%s - %s", lbl_copy, rep);

        lv_obj_t *row = lv_obj_create(s_list);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, 436, LV_SIZE_CONTENT);
        lv_obj_set_style_min_height(row, 84, 0);
        lv_obj_set_style_pad_top(row, 12, 0);
        lv_obj_set_style_pad_bottom(row, 12, 0);
        lv_obj_set_style_pad_left(row, 4, 0);
        lv_obj_set_style_pad_right(row, 4, 0);
        lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(row, 1, LV_PART_MAIN);
        lv_obj_set_style_border_color(row, lv_color_hex(0x33312E), LV_PART_MAIN);
        lv_obj_set_style_border_opa(row, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_border_side(row, LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(row, 10, 0);
        lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *info = lv_obj_create(row);
        lv_obj_remove_style_all(info);
        lv_obj_set_size(info, 286, LV_SIZE_CONTENT);
        lv_obj_set_flex_grow(info, 1);
        lv_obj_set_flex_flow(info, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(info, 2, 0);
        lv_obj_remove_flag(info, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *time_lbl = make_label(info, &font_inter_36, en ? 0xF3EEE6 : 0xAAA6A0, time_str);
        lv_obj_t *meta_lbl = make_label(info, &font_inter_20, 0xAAA6A0, meta_str);
        lv_obj_set_width(meta_lbl, 282);
        lv_label_set_long_mode(meta_lbl, LV_LABEL_LONG_MODE_WRAP);

        lv_obj_t *tgl = make_pill_btn(row, 68, 42, 0x1C1B19, 0x33312E, 1,
                                      en ? "On" : "Off", &font_inter_20, 0xAAA6A0,
                                      on_toggle_btn, (void *)(uintptr_t)id);
        apply_toggle_style(tgl, time_lbl, en);

        make_pill_btn(row, 42, 42, 0x1C1B19, 0x33312E, 1,
                      "X", &font_inter_20, 0xAAA6A0,
                      on_remove_btn, (void *)(uintptr_t)id);

        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
    xSemaphoreGive(s_lock);
}

static void refresh_create_ui(void)
{
    if (s_hour_lbl) {
        char buf[4];
        snprintf(buf, sizeof(buf), "%02d", s_new_hour);
        lv_label_set_text(s_hour_lbl, buf);
    }
    if (s_min_lbl) {
        char buf[4];
        snprintf(buf, sizeof(buf), "%02d", s_new_min);
        lv_label_set_text(s_min_lbl, buf);
    }
    if (s_repeat_lbl) {
        char rep[40];
        format_repeat(s_new_days, rep, sizeof(rep));
        lv_label_set_text(s_repeat_lbl, rep);
    }
    for (int d = 0; d < 7; d++) {
        if (!s_day_btns[d]) continue;
        bool active = (s_new_days & (1u << d)) != 0;
        lv_obj_t *lbl = lv_obj_get_child(s_day_btns[d], 0);
        if (active) {
            lv_obj_set_style_bg_color(s_day_btns[d], lv_color_hex(0xE99A3D), 0);
            lv_obj_set_style_border_color(s_day_btns[d], lv_color_hex(0xE99A3D), 0);
            lv_obj_set_style_text_color(lbl, lv_color_black(), 0);
        } else {
            lv_obj_set_style_bg_color(s_day_btns[d], lv_color_hex(0x1C1B19), 0);
            lv_obj_set_style_border_color(s_day_btns[d], lv_color_hex(0x33312E), 0);
            lv_obj_set_style_text_color(lbl, lv_color_hex(0xF3EEE6), 0);
        }
    }
}

static void on_hour_delta(lv_event_t *e)
{
    int delta = (int)(intptr_t)lv_event_get_user_data(e);
    s_new_hour = (s_new_hour + delta + 24) % 24;
    refresh_create_ui();
}

static void on_min_delta(lv_event_t *e)
{
    int delta = (int)(intptr_t)lv_event_get_user_data(e);
    s_new_min = (s_new_min + delta + 60) % 60;
    refresh_create_ui();
}

static void on_day_pill(lv_event_t *e)
{
    int d = (int)(intptr_t)lv_event_get_user_data(e);
    if (d >= 0 && d < 7) {
        s_new_days ^= (uint8_t)(1u << d);
        refresh_create_ui();
    }
}

static void on_create_cancel(lv_event_t *e)
{
    (void)e;
    build_list_view();
}

static void on_create_save(lv_event_t *e)
{
    (void)e;
    alarms_add(s_new_hour, s_new_min, s_new_days, "Alarme");
    build_list_view();
}

static void build_create_view(void)
{
    if (!s_panel) return;
    lv_obj_clean(s_panel);
    s_list = NULL;

    lv_obj_t *title = make_label(s_panel, &font_inter_36, 0xF3EEE6, "Novo alarme");
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 22);

    // Steppers Hora / Minuto
    lv_obj_t *h_plus = make_pill_btn(s_panel, 68, 48, 0x1C1B19, 0x33312E, 1,
                                     "+", &font_inter_24, 0xF3EEE6, on_hour_delta, (void *)(intptr_t)1);
    lv_obj_align(h_plus, LV_ALIGN_TOP_MID, -76, 82);

    s_hour_lbl = make_label(s_panel, &font_inter_36, 0xF3EEE6, "07");
    lv_obj_align(s_hour_lbl, LV_ALIGN_TOP_MID, -76, 140);

    lv_obj_t *h_minus = make_pill_btn(s_panel, 68, 48, 0x1C1B19, 0x33312E, 1,
                                      "-", &font_inter_24, 0xF3EEE6, on_hour_delta, (void *)(intptr_t)-1);
    lv_obj_align(h_minus, LV_ALIGN_TOP_MID, -76, 192);

    lv_obj_t *colon = make_label(s_panel, &font_inter_36, 0xAAA6A0, ":");
    lv_obj_align(colon, LV_ALIGN_TOP_MID, 0, 140);

    lv_obj_t *m_plus = make_pill_btn(s_panel, 68, 48, 0x1C1B19, 0x33312E, 1,
                                     "+", &font_inter_24, 0xF3EEE6, on_min_delta, (void *)(intptr_t)1);
    lv_obj_align(m_plus, LV_ALIGN_TOP_MID, 76, 82);

    s_min_lbl = make_label(s_panel, &font_inter_36, 0xF3EEE6, "00");
    lv_obj_align(s_min_lbl, LV_ALIGN_TOP_MID, 76, 140);

    lv_obj_t *m_minus = make_pill_btn(s_panel, 68, 48, 0x1C1B19, 0x33312E, 1,
                                      "-", &font_inter_24, 0xF3EEE6, on_min_delta, (void *)(intptr_t)-1);
    lv_obj_align(m_minus, LV_ALIGN_TOP_MID, 76, 192);

    // Resumo de repeticao + 7 pilulas D S T Q Q S S
    s_repeat_lbl = make_label(s_panel, &font_inter_20, 0xAAA6A0, "Uma vez");
    lv_obj_align(s_repeat_lbl, LV_ALIGN_TOP_MID, 0, 258);

    lv_obj_t *days_row = lv_obj_create(s_panel);
    lv_obj_remove_style_all(days_row);
    lv_obj_set_size(days_row, 432, 58);
    lv_obj_align(days_row, LV_ALIGN_TOP_MID, 0, 294);
    lv_obj_set_flex_flow(days_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(days_row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(days_row, 8, 0);
    lv_obj_remove_flag(days_row, LV_OBJ_FLAG_SCROLLABLE);

    static const char *const k_letters[7] = {"D", "S", "T", "Q", "Q", "S", "S"};
    for (int d = 0; d < 7; d++) {
        s_day_btns[d] = make_pill_btn(days_row, 54, 54, 0x1C1B19, 0x33312E, 1,
                                      k_letters[d], &font_inter_20, 0xF3EEE6,
                                      on_day_pill, (void *)(intptr_t)d);
    }

    // Cancelar / Salvar
    lv_obj_t *btn_cancel = make_pill_btn(s_panel, 180, 56, 0x1C1B19, 0x33312E, 1,
                                         "Cancelar", &font_inter_24, 0xF3EEE6,
                                         on_create_cancel, NULL);
    lv_obj_align(btn_cancel, LV_ALIGN_BOTTOM_LEFT, 36, -24);

    lv_obj_t *btn_save = make_pill_btn(s_panel, 180, 56, 0xE99A3D, 0xE99A3D, 0,
                                       "Salvar", &font_inter_24, 0x000000,
                                       on_create_save, NULL);
    lv_obj_align(btn_save, LV_ALIGN_BOTTOM_RIGHT, -36, -24);

    refresh_create_ui();
}

void alarms_ui_open(void)
{
    if (s_panel) return;

    s_panel = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_panel);
    lv_obj_set_size(s_panel, 480, 480);
    lv_obj_set_style_bg_color(s_panel, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_panel, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_panel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_panel, LV_OBJ_FLAG_SCROLLABLE);

    build_list_view();
}

void alarms_ui_close(void)
{
    if (s_panel) lv_obj_delete(s_panel);
    s_panel = NULL;
    s_list = NULL;
    s_hour_lbl = s_min_lbl = s_repeat_lbl = NULL;
    for (int d = 0; d < 7; d++) s_day_btns[d] = NULL;
}

bool alarms_ui_is_open(void)
{
    return s_panel != NULL;
}
