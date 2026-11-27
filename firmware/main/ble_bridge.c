// Ponte Bluetooth LE (NimBLE periférico) para o aplicativo Segunda Mente (V7):
// pareamento por codigo de 6 digitos + chave HMAC, sincronizacao bidirecional de tarefas
// sem duplicacao, notificacoes do celular na placa e configuracao sem recompilar.
#include "ble_bridge.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "audio.h"
#include "cJSON.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "fonts.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "host/ble_hs.h"
#include "host/ble_uuid.h"
#include "host/util/util.h"
#include "hub.h"
#include "lvgl.h"
#include "psa/crypto.h"
#include "mochi_ui.h"
#include "net.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "nvs.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include "tasks_ui.h"
#include "weather.h"

#define NVS_NS      "ble_pair"
#define NVS_KEY     "key"
#define RX_BUF_MAX  1024

static const char *TAG = "ble_bridge";

// Service: 6e400001-b5a3-f393-e0a9-e50e24dcca9e
static const ble_uuid128_t s_svc_uuid = BLE_UUID128_INIT(
    0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0,
    0x93, 0xf3, 0xa3, 0xb5, 0x01, 0x00, 0x40, 0x6e);
static const ble_uuid128_t s_rx_uuid = BLE_UUID128_INIT(
    0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0,
    0x93, 0xf3, 0xa3, 0xb5, 0x02, 0x00, 0x40, 0x6e);
static const ble_uuid128_t s_tx_uuid = BLE_UUID128_INIT(
    0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0,
    0x93, 0xf3, 0xa3, 0xb5, 0x03, 0x00, 0x40, 0x6e);

static uint8_t s_own_addr_type = 0;
static uint16_t s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
static uint16_t s_tx_handle = 0;
static volatile bool s_adv_active = false;
static volatile bool s_paused_for_ap = false;
static volatile bool s_open_pair_req = false;
static volatile bool s_open_notif_req = false;

static EXT_RAM_BSS_ATTR char s_ble_key[65];
static EXT_RAM_BSS_ATTR char s_notif_app[32];
static EXT_RAM_BSS_ATTR char s_notif_title[64];
static EXT_RAM_BSS_ATTR char s_notif_body[160];
static SemaphoreHandle_t s_lock = NULL;
static esp_timer_handle_t s_save_timer = NULL;
static lv_obj_t *s_notif_panel = NULL;

static void start_advertising(void);
static int gap_event_cb(struct ble_gap_event *event, void *arg);

static void on_save_timer(void *arg)
{
    (void)arg;
    char k[65];
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(k, s_ble_key, sizeof(k));
    xSemaphoreGive(s_lock);

    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_str(h, NVS_KEY, k);
        nvs_commit(h);
        nvs_close(h);
    }
}

static void schedule_save(void)
{
    if (s_save_timer) {
        (void)esp_timer_stop(s_save_timer);
        esp_timer_start_once(s_save_timer, 80000);
    }
}

static bool const_eq(const char *a, const char *b)
{
    if (!a || !b) return false;
    size_t la = strlen(a), lb = strlen(b);
    if (la != lb || la == 0) return false;
    uint8_t diff = 0;
    for (size_t i = 0; i < la; i++) diff |= (uint8_t)(a[i] ^ b[i]);
    return diff == 0;
}

static void hmac_sha256_hex(const char *key, const char *msg, char *out_hex, size_t cap)
{
    uint8_t mac[32] = {0};
    size_t mac_len = 0;
    if (psa_crypto_init() == PSA_SUCCESS) {
        psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
        psa_set_key_type(&attr, PSA_KEY_TYPE_HMAC);
        psa_set_key_bits(&attr, strlen(key) * 8);
        psa_set_key_algorithm(&attr, PSA_ALG_HMAC(PSA_ALG_SHA_256));
        psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_SIGN_MESSAGE);
        mbedtls_svc_key_id_t kid = MBEDTLS_SVC_KEY_ID_INIT;
        if (psa_import_key(&attr, (const uint8_t *)key, strlen(key), &kid) == PSA_SUCCESS) {
            (void)psa_mac_compute(kid, PSA_ALG_HMAC(PSA_ALG_SHA_256),
                                  (const uint8_t *)msg, strlen(msg),
                                  mac, sizeof(mac), &mac_len);
            psa_destroy_key(kid);
        }
    }
    static const char hex[] = "0123456789abcdef";
    size_t o = 0;
    for (int i = 0; i < 32 && o + 3 <= cap; i++) {
        out_hex[o++] = hex[mac[i] >> 4];
        out_hex[o++] = hex[mac[i] & 0x0F];
    }
    if (cap) out_hex[o] = '\0';
}

static bool verify_paired_auth(const cJSON *j, const char *type_str)
{
    char k[65];
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(k, s_ble_key, sizeof(k));
    xSemaphoreGive(s_lock);
    if (!k[0]) return false;

    const char *supplied_key = cJSON_GetStringValue(cJSON_GetObjectItem(j, "key"));
    if (supplied_key && const_eq(supplied_key, k)) return true;

    const char *supplied_hmac = cJSON_GetStringValue(cJSON_GetObjectItem(j, "hmac"));
    if (supplied_hmac && type_str) {
        char expected[65];
        hmac_sha256_hex(k, type_str, expected, sizeof(expected));
        if (const_eq(supplied_hmac, expected)) return true;
    }
    return false;
}

static bool allowed_notif_app(const char *app)
{
    if (!app || !app[0]) return false;
    static const char *const k_apps[] = {"whatsapp", "call", "ligacao", "msg", "alert", "calendar"};
    for (size_t i = 0; i < sizeof(k_apps) / sizeof(k_apps[0]); i++) {
        if (strcasecmp(app, k_apps[i]) == 0) return true;
    }
    return false;
}

bool ble_bridge_process_json(const char *json, char *reply, size_t rlen)
{
    if (!json || !json[0] || !reply || rlen < 32) return false;
    cJSON *j = cJSON_Parse(json);
    if (!j || !cJSON_IsObject(j)) {
        cJSON_Delete(j);
        snprintf(reply, rlen, "{\"ok\":false,\"erro\":\"json_invalido\"}\n");
        return false;
    }
    const char *tp = cJSON_GetStringValue(cJSON_GetObjectItem(j, "type"));
    if (!tp || !tp[0]) {
        cJSON_Delete(j);
        snprintf(reply, rlen, "{\"ok\":false,\"erro\":\"sem_type\"}\n");
        return false;
    }

    bool ok = false;
    if (strcmp(tp, "pair_start") == 0) {
        s_open_pair_req = true;
        snprintf(reply, rlen, "{\"type\":\"pair_code\",\"ok\":true}\n");
        ok = true;
    } else if (strcmp(tp, "pair_confirm") == 0) {
        const char *code = cJSON_GetStringValue(cJSON_GetObjectItem(j, "code"));
        if (code && const_eq(code, hub_pair_code())) {
            static const char hex[] = "0123456789abcdef";
            uint8_t raw[32];
            esp_fill_random(raw, sizeof(raw));
            xSemaphoreTake(s_lock, portMAX_DELAY);
            for (int i = 0; i < 32; i++) {
                s_ble_key[i * 2] = hex[raw[i] >> 4];
                s_ble_key[i * 2 + 1] = hex[raw[i] & 0x0F];
            }
            s_ble_key[64] = '\0';
            xSemaphoreGive(s_lock);
            schedule_save();
            hub_regen_pair_code();
            snprintf(reply, rlen, "{\"type\":\"pair_ok\",\"ok\":true,\"key\":\"%s\"}\n", s_ble_key);
            ok = true;
        } else {
            snprintf(reply, rlen, "{\"type\":\"pair_ok\",\"ok\":false,\"erro\":\"codigo_invalido\"}\n");
        }
    } else if (strcmp(tp, "revoke") == 0) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_ble_key[0] = '\0';
        xSemaphoreGive(s_lock);
        schedule_save();
        snprintf(reply, rlen, "{\"type\":\"revoke\",\"ok\":true}\n");
        ok = true;
    } else if (!verify_paired_auth(j, tp)) {
        snprintf(reply, rlen, "{\"type\":\"%s\",\"ok\":false,\"erro\":\"nao_autorizado\"}\n", tp);
    } else if (strcmp(tp, "task_sync") == 0) {
        cJSON *envs = cJSON_GetObjectItem(j, "envelopes");
        if (cJSON_IsArray(envs)) {
            int n = cJSON_GetArraySize(envs);
            for (int i = 0; i < n; i++) {
                cJSON *e = cJSON_GetArrayItem(envs, i);
                const char *eid = cJSON_GetStringValue(cJSON_GetObjectItem(e, "entity_id"));
                cJSON *pl = cJSON_GetObjectItem(e, "payload");
                const char *txt = pl ? cJSON_GetStringValue(cJSON_GetObjectItem(pl, "text")) : NULL;
                bool done = pl && cJSON_IsTrue(cJSON_GetObjectItem(pl, "done"));
                cJSON *due = pl ? cJSON_GetObjectItem(pl, "due_ts") : NULL;
                int64_t due_ts = cJSON_IsNumber(due) ? (int64_t)due->valuedouble : 0;
                if (txt && txt[0]) tasks_upsert_remote(eid, txt, done, due_ts, TASK_SYNC_BLE);
            }
        }
        char *out_arr = heap_caps_malloc(2048, MALLOC_CAP_SPIRAM);
        if (out_arr) {
            tasks_collect_sync_json(TASK_SYNC_BLE, out_arr, 2048, 8, false);
            cJSON *sent = cJSON_Parse(out_arr);
            int sn = cJSON_GetArraySize(sent);
            for (int i = 0; i < sn; i++) {
                const char *eid = cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetArrayItem(sent, i), "entity_id"));
                if (eid) tasks_mark_synced(eid, TASK_SYNC_BLE);
            }
            cJSON_Delete(sent);
            snprintf(reply, rlen, "{\"type\":\"task_sync\",\"ok\":true,\"envelopes\":%s}\n", out_arr);
            free(out_arr);
            ok = true;
        } else {
            snprintf(reply, rlen, "{\"type\":\"task_sync\",\"ok\":false}\n");
        }
    } else if (strcmp(tp, "notif") == 0) {
        const char *app = cJSON_GetStringValue(cJSON_GetObjectItem(j, "app"));
        const char *title = cJSON_GetStringValue(cJSON_GetObjectItem(j, "title"));
        const char *body = cJSON_GetStringValue(cJSON_GetObjectItem(j, "body"));
        bool silent = cJSON_IsTrue(cJSON_GetObjectItem(j, "silent"));
        if (allowed_notif_app(app)) {
            xSemaphoreTake(s_lock, portMAX_DELAY);
            strlcpy(s_notif_app, app, sizeof(s_notif_app));
            strlcpy(s_notif_title, title ? title : "Notificação", sizeof(s_notif_title));
            strlcpy(s_notif_body, body ? body : "", sizeof(s_notif_body));
            xSemaphoreGive(s_lock);
            s_open_notif_req = true;
            if (!silent) audio_chime();
            snprintf(reply, rlen, "{\"type\":\"notif\",\"ok\":true}\n");
            ok = true;
        } else {
            snprintf(reply, rlen, "{\"type\":\"notif\",\"ok\":false,\"erro\":\"app_filtrado\"}\n");
        }
    } else if (strcmp(tp, "config") == 0) {
        const char *ssid = cJSON_GetStringValue(cJSON_GetObjectItem(j, "ssid"));
        const char *pass = cJSON_GetStringValue(cJSON_GetObjectItem(j, "pass"));
        const char *city = cJSON_GetStringValue(cJSON_GetObjectItem(j, "city"));
        cJSON *cidx = cJSON_GetObjectItem(j, "char_idx");
        if (city && city[0]) weather_request_city(city);
        if (cJSON_IsNumber(cidx) && cidx->valueint >= 0 && cidx->valueint < mochi_character_count()) {
            mochi_set_character(cidx->valueint);
        }
        if (ssid && ssid[0]) net_connect_new(ssid, pass ? pass : "");
        snprintf(reply, rlen, "{\"type\":\"config\",\"ok\":true}\n");
        ok = true;
    } else {
        snprintf(reply, rlen, "{\"ok\":false,\"erro\":\"comando_desconhecido\"}\n");
    }

    cJSON_Delete(j);
    return ok;
}

static void notify_reply(const char *reply)
{
    if (s_conn_handle == BLE_HS_CONN_HANDLE_NONE || s_tx_handle == 0 || !reply || !reply[0]) return;
    struct os_mbuf *om = ble_hs_mbuf_from_flat(reply, (uint16_t)strlen(reply));
    if (om) ble_gatts_notify_custom(s_conn_handle, s_tx_handle, om);
}

static int gatt_access_cb(uint16_t conn_handle, uint16_t attr_handle,
                          struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn_handle; (void)attr_handle; (void)arg;
    if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
        uint16_t om_len = OS_MBUF_PKTLEN(ctxt->om);
        if (om_len == 0 || om_len >= RX_BUF_MAX) return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        char *buf = heap_caps_malloc(RX_BUF_MAX, MALLOC_CAP_SPIRAM);
        char *rep = heap_caps_malloc(2560, MALLOC_CAP_SPIRAM);
        if (!buf || !rep) { free(buf); free(rep); return BLE_ATT_ERR_INSUFFICIENT_RES; }
        uint16_t len = 0;
        int rc = ble_hs_mbuf_to_flat(ctxt->om, buf, RX_BUF_MAX - 1, &len);
        if (rc == 0) {
            buf[len] = '\0';
            ble_bridge_process_json(buf, rep, 2560);
            notify_reply(rep);
        }
        free(buf);
        free(rep);
        return 0;
    }
    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        const char *st = ble_bridge_is_paired() ? "{\"ok\":true,\"paired\":true}" : "{\"ok\":true,\"paired\":false}";
        os_mbuf_append(ctxt->om, st, (uint16_t)strlen(st));
        return 0;
    }
    return BLE_ATT_ERR_UNLIKELY;
}

static const struct ble_gatt_svc_def s_gatt_svcs[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &s_svc_uuid.u,
        .characteristics = (struct ble_gatt_chr_def[]) {
            {
                .uuid = &s_rx_uuid.u,
                .access_cb = gatt_access_cb,
                .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP,
            },
            {
                .uuid = &s_tx_uuid.u,
                .access_cb = gatt_access_cb,
                .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY,
                .val_handle = &s_tx_handle,
            },
            {0},
        },
    },
    {0},
};

static void start_advertising(void)
{
    if (s_paused_for_ap) return;

    struct ble_hs_adv_fields fields;
    memset(&fields, 0, sizeof(fields));
    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    const char *name = ble_svc_gap_device_name();
    fields.name = (const uint8_t *)name;
    fields.name_len = (uint8_t)strlen(name);
    fields.name_is_complete = 1;
    if (ble_gap_adv_set_fields(&fields) != 0) {
        ESP_LOGW(TAG, "falha ble_gap_adv_set_fields");
        return;
    }

    // UUID 128 bits vai no scan response para caber nos 31 bytes do ADV principal.
    struct ble_hs_adv_fields rsp;
    memset(&rsp, 0, sizeof(rsp));
    rsp.uuids128 = &s_svc_uuid;
    rsp.num_uuids128 = 1;
    rsp.uuids128_is_complete = 1;
    (void)ble_gap_adv_rsp_set_fields(&rsp);

    struct ble_gap_adv_params adv_params;
    memset(&adv_params, 0, sizeof(adv_params));
    adv_params.conn_mode = BLE_GAP_CONN_MODE_UND;
    adv_params.disc_mode = BLE_GAP_DISC_MODE_GEN;
    // Intervalos explícitos e 3 canais evitam HCI_ERR_INV_HCI_CMD_PARMS em coexistência Wi-Fi.
    adv_params.itvl_min = BLE_GAP_ADV_FAST_INTERVAL2_MIN;
    adv_params.itvl_max = BLE_GAP_ADV_FAST_INTERVAL2_MAX;
    adv_params.channel_map = 7;
    int rc = ble_gap_adv_start(s_own_addr_type, NULL, BLE_HS_FOREVER,
                               &adv_params, gap_event_cb, NULL);
    s_adv_active = (rc == 0);
    if (rc != 0) ESP_LOGW(TAG, "ble_gap_adv_start rc=%d", rc);
}

static int gap_event_cb(struct ble_gap_event *event, void *arg)
{
    (void)arg;
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status == 0) {
            s_conn_handle = event->connect.conn_handle;
            s_adv_active = false;
        } else {
            s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
            start_advertising();
        }
        return 0;
    case BLE_GAP_EVENT_DISCONNECT:
        s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
        start_advertising();
        return 0;
    case BLE_GAP_EVENT_ADV_COMPLETE:
        s_adv_active = false;
        if (!s_paused_for_ap) start_advertising();
        return 0;
    default:
        return 0;
    }
}

static void on_sync(void)
{
    if (ble_hs_id_infer_auto(0, &s_own_addr_type) == 0) {
        start_advertising();
    }
}

static void on_reset(int reason)
{
    ESP_LOGW(TAG, "NimBLE reset reason=%d", reason);
    s_adv_active = false;
}

static void ble_host_task(void *param)
{
    (void)param;
    nimble_port_run();
    nimble_port_freertos_deinit();
}

void ble_bridge_start(void)
{
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    if (!s_save_timer) {
        const esp_timer_create_args_t args = {
            .callback = on_save_timer,
            .arg = NULL,
            .dispatch_method = ESP_TIMER_TASK,
            .name = "ble_save",
            .skip_unhandled_events = false,
        };
        esp_timer_create(&args, &s_save_timer);
    }

    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        size_t l = sizeof(s_ble_key);
        nvs_get_str(h, NVS_KEY, s_ble_key, &l);
        nvs_close(h);
    }
    if (!s_notif_app[0]) {
        strlcpy(s_notif_app, "whatsapp", sizeof(s_notif_app));
        strlcpy(s_notif_title, "Segunda Mente", sizeof(s_notif_title));
        strlcpy(s_notif_body, "Nenhuma notificação recente.", sizeof(s_notif_body));
    }

    esp_err_t err = nimble_port_init();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "nimble_port_init falhou (%s)", esp_err_to_name(err));
        return;
    }
    ble_hs_cfg.reset_cb = on_reset;
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.sm_bonding = 0;

    ble_svc_gap_init();
    ble_svc_gatt_init();
    ble_svc_gap_device_name_set("SegundaMente-Placa");
    ble_gatts_count_cfg(s_gatt_svcs);
    ble_gatts_add_svcs(s_gatt_svcs);

    nimble_port_freertos_init(ble_host_task);
    ESP_LOGI(TAG, "NimBLE iniciado (pareado=%d)", ble_bridge_is_paired() ? 1 : 0);
}

void ble_bridge_pause_for_ap(bool pause)
{
    s_paused_for_ap = pause;
    if (pause) {
        if (s_adv_active) {
            ble_gap_adv_stop();
            s_adv_active = false;
        }
    } else if (!s_adv_active && s_conn_handle == BLE_HS_CONN_HANDLE_NONE) {
        start_advertising();
    }
}

bool ble_bridge_is_advertising(void) { return s_adv_active; }

bool ble_bridge_is_paired(void)
{
    if (!s_lock) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool ok = s_ble_key[0] != '\0';
    xSemaphoreGive(s_lock);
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

static void on_notif_close(lv_event_t *e) { (void)e; ble_notif_ui_close(); }

void ble_notif_ui_open(void)
{
    if (s_notif_panel) ble_notif_ui_close();
    char app[32], title[64], body[160];
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(app, s_notif_app, sizeof(app));
    strlcpy(title, s_notif_title, sizeof(title));
    strlcpy(body, s_notif_body, sizeof(body));
    xSemaphoreGive(s_lock);

    s_notif_panel = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_notif_panel);
    lv_obj_set_size(s_notif_panel, 480, 480);
    lv_obj_set_style_bg_color(s_notif_panel, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_notif_panel, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_notif_panel, 2, 0);
    lv_obj_set_style_border_color(s_notif_panel, lv_color_hex(0xE99A3D), 0);
    lv_obj_add_flag(s_notif_panel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_notif_panel, LV_OBJ_FLAG_SCROLLABLE);

    char hdr[48];
    snprintf(hdr, sizeof(hdr), LV_SYMBOL_BELL " Celular · %s", app);
    make_lbl(s_notif_panel, &font_inter_20, 0xE99A3D, hdr);
    lv_obj_set_pos(lv_obj_get_child(s_notif_panel, 0), 28, 28);

    lv_obj_t *tl = make_lbl(s_notif_panel, &font_inter_36, 0xF3EEE6, title);
    lv_obj_set_width(tl, 424);
    lv_label_set_long_mode(tl, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_pos(tl, 28, 78);

    lv_obj_t *card = lv_obj_create(s_notif_panel);
    lv_obj_remove_style_all(card);
    lv_obj_set_size(card, 424, 210);
    lv_obj_set_pos(card, 28, 152);
    lv_obj_set_style_radius(card, 20, 0);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x1C1B19), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(card, 20, 0);

    lv_obj_t *bl = make_lbl(card, &font_inter_24, 0xF3EEE6, body);
    lv_obj_set_width(bl, 384);
    lv_label_set_long_mode(bl, LV_LABEL_LONG_MODE_WRAP);

    lv_obj_t *btn = lv_button_create(s_notif_panel);
    lv_obj_set_size(btn, 220, 66);
    lv_obj_align(btn, LV_ALIGN_BOTTOM_MID, 0, -28);
    lv_obj_set_style_radius(btn, 20, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0xE99A3D), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_add_event_cb(btn, on_notif_close, LV_EVENT_CLICKED, NULL);
    lv_obj_t *okl = make_lbl(btn, &font_inter_20, 0x000000, "Dispensar");
    lv_obj_center(okl);
}

void ble_notif_ui_close(void)
{
    if (s_notif_panel) lv_obj_delete(s_notif_panel);
    s_notif_panel = NULL;
}

bool ble_notif_ui_is_open(void) { return s_notif_panel != NULL; }

void ble_notif_set_preview(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(s_notif_app, "whatsapp", sizeof(s_notif_app));
    strlcpy(s_notif_title, "Rafael", sizeof(s_notif_title));
    strlcpy(s_notif_body, "Me avisa quando chegar em casa!", sizeof(s_notif_body));
    xSemaphoreGive(s_lock);
    ble_notif_ui_open();
}

void ble_bridge_tick_lvgl(void)
{
    if (s_open_pair_req) {
        s_open_pair_req = false;
        hub_pair_ui_open();
    }
    if (s_open_notif_req) {
        s_open_notif_req = false;
        ble_notif_ui_open();
    }
}

bool ble_bridge_run_self_test(char *report, size_t len)
{
    char prev_key[65];
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(prev_key, s_ble_key, sizeof(prev_key));
    xSemaphoreGive(s_lock);

    bool adv_ok = s_adv_active || (s_conn_handle != BLE_HS_CONN_HANDLE_NONE);
    char *rep = heap_caps_malloc(2560, MALLOC_CAP_SPIRAM);
    if (!rep) {
        snprintf(report, len, "ERR no_psram");
        return false;
    }

    bool bad_code_rejected = !ble_bridge_process_json("{\"type\":\"pair_confirm\",\"code\":\"000000\"}", rep, 2560);

    char msg[256];
    snprintf(msg, sizeof(msg), "{\"type\":\"pair_confirm\",\"code\":\"%s\"}", hub_pair_code());
    bool pair_ok = ble_bridge_process_json(msg, rep, 2560) && ble_bridge_is_paired();

    bool auth_rejected = !ble_bridge_process_json("{\"type\":\"task_sync\",\"hmac\":\"deadbeef\"}", rep, 2560);

    char mac[65];
    hmac_sha256_hex(s_ble_key, "task_sync", mac, sizeof(mac));
    int before_tot = tasks_total_count();
    char *sync_req = heap_caps_malloc(512, MALLOC_CAP_SPIRAM);
    bool dedup_ok = false;
    if (sync_req) {
        char uid[32];
        snprintf(uid, sizeof(uid), "ble-%08lx", (unsigned long)esp_random());
        snprintf(sync_req, 512,
                 "{\"type\":\"task_sync\",\"hmac\":\"%s\",\"envelopes\":[{\"entity_id\":\"%s\","
                 "\"payload\":{\"text\":\"Tarefa via BLE\",\"done\":false,\"due_ts\":0}}]}", mac, uid);
        bool s1 = ble_bridge_process_json(sync_req, rep, 2560);
        int mid_tot = tasks_total_count();
        bool s2 = ble_bridge_process_json(sync_req, rep, 2560);
        int after_tot = tasks_total_count();
        dedup_ok = s1 && s2 && (mid_tot == before_tot + 1) && (after_tot == mid_tot);
        free(sync_req);
    }
    char unused_m[64];
    tasks_complete_match("Tarefa via BLE", unused_m, sizeof(unused_m));
    if (before_tot == 0) tasks_clear_all();

    hmac_sha256_hex(s_ble_key, "notif", mac, sizeof(mac));
    snprintf(msg, sizeof(msg),
             "{\"type\":\"notif\",\"hmac\":\"%s\",\"app\":\"whatsapp\",\"title\":\"Teste BLE\","
             "\"body\":\"Mensagem sincronizada\",\"silent\":true}", mac);
    bool notif_ok = ble_bridge_process_json(msg, rep, 2560);
    s_open_notif_req = false;

    hmac_sha256_hex(s_ble_key, "config", mac, sizeof(mac));
    snprintf(msg, sizeof(msg),
             "{\"type\":\"config\",\"hmac\":\"%s\",\"city\":\"S\\u00e3o Fid\\u00e9lis\"}", mac);
    bool cfg_ok = ble_bridge_process_json(msg, rep, 2560);
    free(rep);

    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(s_ble_key, prev_key, sizeof(s_ble_key));
    xSemaphoreGive(s_lock);
    schedule_save();

    snprintf(report, len,
             "adv=%d bad_code=%d pair=%d auth_rej=%d dedup=%d notif=%d cfg=%d",
             adv_ok ? 1 : 0, bad_code_rejected ? 1 : 0, pair_ok ? 1 : 0,
             auth_rejected ? 1 : 0, dedup_ok ? 1 : 0, notif_ok ? 1 : 0, cfg_ok ? 1 : 0);
    return adv_ok && bad_code_rejected && pair_ok && auth_rejected && dedup_ok && notif_ok && cfg_ok;
}
