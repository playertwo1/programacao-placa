// Ponte MQTT da placa (protocolo em docs/roadmap/mqtt/PROTOCOLO.md):
// presenca com LWT, tarefas, agenda (um topico retido por item, LWW por updated_at) e notificacoes.
#include "mqtt_link.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "agenda_ui.h"
#include "cJSON.h"
#include "crypto_box.h"
#include "esp_attr.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mqtt_client.h"
#include "hub.h"
#include "historico_agentes.h"
#include "net.h"
#include "notif_ui.h"
#include "nvs.h"
#include "sdkconfig.h"
#include "tasks_ui.h"

#define NVS_NS     "mqtt"
#define RX_MAX     8192
#define RX_HIST_MAX (24 * 1024)  // JSON de até 16 KiB, base64 e envelope
#define SETTLE_US  3000000LL  // espera os retidos chegarem antes de publicar o estado local

static const char *TAG = "mqtt";

static EXT_RAM_BSS_ATTR char s_uri[128];
static EXT_RAM_BSS_ATTR char s_user[64];
static EXT_RAM_BSS_ATTR char s_pass[96];
static char s_room[16];
static char s_key[72];
static char s_err[48];

static SemaphoreHandle_t s_mtx;
static EXT_RAM_BSS_ATTR SemaphoreHandle_t s_publicacao;

static const char *const s_topicos_pc[HUB_MQTT_TOTAL] = {
    [HUB_MQTT_STATUS] = "pc/agentes/status",
    [HUB_MQTT_PEDIDO] = "pc/agentes/pedido",
    [HUB_MQTT_USO] = "pc/uso",
    [HUB_MQTT_HISTORICO] = "pc/max-tracker",
};
static esp_mqtt_client_handle_t s_client;
static volatile bool s_connected;
static volatile bool s_restart;
static volatile bool s_suback_ok;  // SUBACK aceito nesta conexao
static volatile bool s_pruned;
static int s_sub_id;
static volatile int64_t s_conn_us;
static volatile int64_t s_start_us;  // partida do cliente (base do backoff se nunca houve DISCONNECTED)
static volatile int64_t s_disc_us;  // ultima queda/falha de conexao (backoff da reconexao)
static volatile int s_fails;        // quedas seguidas sem conectar
static volatile uint32_t s_rx, s_tx;
static bool s_started;

// Remontagem de mensagens fragmentadas pelo esp-mqtt.
static EXT_RAM_BSS_ATTR char s_rx_topic[128];
static char *s_rx_buf;
static size_t s_rx_cap;

static void reset_rx_buf(void)
{
    free(s_rx_buf);
    s_rx_buf = NULL;
    s_rx_cap = 0;
}

static void nvs_put(const char *k, const char *v)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_str(h, k, v);
        nvs_commit(h);
        nvs_close(h);
    }
}

static void gen_key_locked(void)
{
    uint8_t r[32];
    esp_fill_random(r, sizeof(r));
    for (int i = 0; i < 32; i++) sprintf(s_key + i * 2, "%02x", r[i]);
}

static void load_config(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        size_t l = sizeof(s_uri);  nvs_get_str(h, "uri", s_uri, &l);
        l = sizeof(s_user);        nvs_get_str(h, "user", s_user, &l);
        l = sizeof(s_pass);        nvs_get_str(h, "pass", s_pass, &l);
        l = sizeof(s_room);        nvs_get_str(h, "room", s_room, &l);
        l = sizeof(s_key);         nvs_get_str(h, "key", s_key, &l);
        nvs_close(h);
    }
    if (!s_uri[0]) {
        strlcpy(s_uri, CONFIG_MQTT_BROKER_URI, sizeof(s_uri));
        strlcpy(s_user, CONFIG_MQTT_USER, sizeof(s_user));
        strlcpy(s_pass, CONFIG_MQTT_PASS, sizeof(s_pass));
    }
    if (!s_room[0]) {
        for (int i = 0; i < 12; i++) s_room[i] = "abcdefghijklmnopqrstuvwxyz0123456789"[esp_random() % 36];
        s_room[12] = '\0';
        nvs_put("room", s_room);
    }
    if (strlen(s_key) != 64) {
        gen_key_locked();
        nvs_put("key", s_key);
    }
}

// ---------- recebimento ----------

static void on_task_msg(const char *topic_id, const char *key, const char *payload, size_t len)
{
    char *plain = heap_caps_malloc(len + 1, MALLOC_CAP_SPIRAM);
    if (!plain) return;
    char from[16] = "";
    if (!sm_open(key, payload, plain, len + 1, from, sizeof(from))) {
        snprintf(s_err, sizeof(s_err), "decifra falhou (chave?)");
    } else if (strcmp(from, "placa") != 0) {
        cJSON *j = cJSON_Parse(plain);
        cJSON *pl = j ? cJSON_GetObjectItem(j, "payload") : NULL;
        const char *eid = j ? cJSON_GetStringValue(cJSON_GetObjectItem(j, "entity_id")) : NULL;
        const char *txt = pl ? cJSON_GetStringValue(cJSON_GetObjectItem(pl, "text")) : NULL;
        const char *desc = pl ? cJSON_GetStringValue(cJSON_GetObjectItem(pl, "description")) : NULL;
        cJSON *due = pl ? cJSON_GetObjectItem(pl, "due_ts") : NULL;
        cJSON *rem = pl ? cJSON_GetObjectItem(pl, "reminder") : NULL;
        cJSON *rep = pl ? cJSON_GetObjectItem(pl, "repeat") : NULL;
        cJSON *ua = j ? cJSON_GetObjectItem(j, "updated_at") : NULL;
        const char *uid = (eid && eid[0]) ? eid : topic_id;
        if (txt && txt[0] && strlen(uid) < 40) {
            // Campo ausente = o outro produto nao conhece: mantem o valor local (-1)
            int lembrete = cJSON_IsBool(rem) ? cJSON_IsTrue(rem) : -1;
            int repeticao = (cJSON_IsNumber(rep) && rep->valueint >= TASK_REC_NONE && rep->valueint <= TASK_REC_MONTHLY)
                                ? rep->valueint : -1;
            tasks_upsert_remote_full(uid, txt, desc, cJSON_IsTrue(cJSON_GetObjectItem(pl, "done")),
                                     cJSON_IsNumber(due) ? (int64_t)due->valuedouble : 0, lembrete, repeticao,
                                     cJSON_IsNumber(ua) ? (int64_t)ua->valuedouble : 0,
                                     cJSON_IsTrue(cJSON_GetObjectItem(pl, "conflict")));
            s_rx++;
        }
        cJSON_Delete(j);
    }
    free(plain);
}

static void on_agenda_msg(const char *topic_id, const char *key, const char *payload, size_t len)
{
    char *plain = heap_caps_malloc(len + 1, MALLOC_CAP_SPIRAM);
    if (!plain) return;
    char from[16] = "";
    if (!sm_open(key, payload, plain, len + 1, from, sizeof(from))) {
        snprintf(s_err, sizeof(s_err), "decifra falhou (agenda)");
    } else if (strcmp(from, "placa") != 0) {
        cJSON *j = cJSON_Parse(plain);
        cJSON *pl = j ? cJSON_GetObjectItem(j, "payload") : NULL;
        const char *eid = j ? cJSON_GetStringValue(cJSON_GetObjectItem(j, "entity_id")) : NULL;
        const char *uid = (eid && eid[0]) ? eid : topic_id;

        if (pl && uid && strlen(uid) < 40) {
            const char *title = cJSON_GetStringValue(cJSON_GetObjectItem(pl, "title"));
            const char *desc = cJSON_GetStringValue(cJSON_GetObjectItem(pl, "description"));
            const char *cal = cJSON_GetStringValue(cJSON_GetObjectItem(pl, "calendar_id"));
            const char *rec = cJSON_GetStringValue(cJSON_GetObjectItem(pl, "recurrence"));
            cJSON *st = cJSON_GetObjectItem(pl, "start_ts");
            cJSON *et = cJSON_GetObjectItem(pl, "end_ts");
            cJSON *lm = cJSON_GetObjectItem(pl, "lead_time_min");
            cJSON *un = cJSON_GetObjectItem(pl, "until_ts");
            cJSON *ua = j ? cJSON_GetObjectItem(j, "updated_at") : NULL;
            int64_t exd[AGENDA_EXDATE_MAX];
            int exn = 0;
            const cJSON *x;
            cJSON_ArrayForEach(x, cJSON_GetObjectItem(pl, "exdates")) {
                if (exn < AGENDA_EXDATE_MAX && cJSON_IsNumber(x) && x->valuedouble > 0) exd[exn++] = (int64_t)x->valuedouble;
            }

            if (title && title[0]) {
                agenda_upsert_remote(uid, title, desc ? desc : "",
                                     cJSON_IsNumber(st) ? (int64_t)st->valuedouble : 0,
                                     cJSON_IsNumber(et) ? (int64_t)et->valuedouble : 0,
                                     cJSON_IsNumber(lm) ? lm->valueint : AGENDA_LEAD_KEEP,
                                     cal ? cal : "principal",
                                     rec ? rec : "",
                                     cJSON_IsNumber(un) ? (int64_t)un->valuedouble : 0,
                                     exd, exn,
                                     cJSON_IsNumber(ua) ? (int64_t)ua->valuedouble : 0);
                s_rx++;
            }
        }
        cJSON_Delete(j);
    }
    free(plain);
}

static void on_conflict_msg(const char *key, const char *payload, size_t len)
{
    char *plain = heap_caps_malloc(len + 1, MALLOC_CAP_SPIRAM);
    if (!plain) return;
    char from[16] = "";
    // A placa ignora o proprio aviso de conflito (ela tambem assina este topico)
    if (sm_open(key, payload, plain, len + 1, from, sizeof(from)) && strcmp(from, "placa") != 0) {
        cJSON *j = cJSON_Parse(plain);
        if (j) {
            const char *etype = cJSON_GetStringValue(cJSON_GetObjectItem(j, "entity_type"));
            const char *eid = cJSON_GetStringValue(cJSON_GetObjectItem(j, "entity_id"));
            cJSON *ua = cJSON_GetObjectItem(j, "updated_at");
            int64_t updated_at = cJSON_IsNumber(ua) ? (int64_t)ua->valuedouble : 0;

            if (etype && eid && !strcmp(etype, "calendar_event")) {
                agenda_record_conflict(eid, plain, updated_at);
                s_rx++;
            }
            cJSON_Delete(j);
        }
    }
    free(plain);
}

static void on_notif_msg(const char *key, const char *payload, size_t len)
{
    char *plain = heap_caps_malloc(len + 1, MALLOC_CAP_SPIRAM);
    if (!plain) return;
    if (sm_open(key, payload, plain, len + 1, NULL, 0)) {
        cJSON *j = cJSON_Parse(plain);
        if (j) {
            const char *app = cJSON_GetStringValue(cJSON_GetObjectItem(j, "app"));
            const char *ti = cJSON_GetStringValue(cJSON_GetObjectItem(j, "title"));
            const char *bo = cJSON_GetStringValue(cJSON_GetObjectItem(j, "body"));
            notif_ui_post(app ? app : "", ti ? ti : "", bo ? bo : "",
                          cJSON_IsTrue(cJSON_GetObjectItem(j, "silent")));
            s_rx++;
            cJSON_Delete(j);
        }
    }
    free(plain);
}

static bool tratar_pc(const char *sub, const char *chave, const char *payload, size_t len,
                      hub_mqtt_dados_t *teste, int64_t agora_us, time_t agora)
{
    for (hub_mqtt_topico_t i = 0; i < HUB_MQTT_TOTAL; i++) {
        if (strcmp(sub, s_topicos_pc[i])) continue;
        if (!len) return i == HUB_MQTT_PEDIDO && hub_mqtt_receber(teste, i, "", agora_us, agora);
        char *json = heap_caps_malloc(len + 1, MALLOC_CAP_SPIRAM);
        if (!json) return false;
        char origem[16];
        bool ok = sm_open(chave, payload, json, len + 1, origem, sizeof(origem)) &&
                  !strcmp(origem, "lumen") &&
                  hub_mqtt_receber(teste, i, json, agora_us, agora);
        free(json);
        return ok;
    }
    return false;
}

#ifdef CONFIG_APP_DEV_TOOLS
static bool injetar_pc(hub_mqtt_dados_t *dados, hub_mqtt_topico_t topico, const char *json,
                       int64_t agora_us, time_t agora, unsigned alteracao)
{
    const char *chave = "chave-fixa-do-autoteste";
    const char *sub = s_topicos_pc[topico];
    if (!json[0]) return tratar_pc(sub, chave, "", 0, dados, agora_us, agora);
    size_t cap = strlen(json) * 2 + 200;
    char *env = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM);
    if (!env) return false;
    // Sela como outro remetente e troca o campo para o esperado pelo tratador.
    bool ok = sm_seal(alteracao == 1 ? "outra-chave" : chave,
                      alteracao == 2 ? "placa" : "lumen", json, env, cap);
    if (ok && alteracao == 2) memcpy(strstr(env, "\"placa\"") + 1, "lumen", 5);
    ok = ok && tratar_pc(sub, chave, env, strlen(env), dados, agora_us, agora);
    free(env);
    return ok;
}
#endif

#ifdef CONFIG_APP_DEV_TOOLS
unsigned mqtt_link_testar_pc(void)
{
    return hub_mqtt_testar(injetar_pc);
}
#endif

static void handle_msg(const char *topic, const char *payload, size_t len)
{
    char key[72], prefix[32];
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    strlcpy(key, s_key, sizeof(key));
    snprintf(prefix, sizeof(prefix), "sm/%s/", s_room);
    xSemaphoreGive(s_mtx);
    size_t pl = strlen(prefix);
    if (strncmp(topic, prefix, pl) != 0) return;
    const char *sub = topic + pl;
    if (strncmp(sub, "tarefas/", 8) == 0) {
        if (len > 0) tasks_mark_seen(sub + 8);  // inclui o eco da nossa propria retida
        if (len == 0) {
            if (tasks_delete_remote(sub + 8)) s_rx++;  // sem tombstone: nao devolve o eco
        } else {
            on_task_msg(sub + 8, key, payload, len);
        }
    } else if (strncmp(sub, "agenda/", 7) == 0) {
        if (len == 0) {
            if (agenda_delete_remote(sub + 7)) s_rx++;
        } else {
            on_agenda_msg(sub + 7, key, payload, len);
        }
    } else if (strcmp(sub, "revisao/conflito") == 0 && len > 0) {
        on_conflict_msg(key, payload, len);
    } else if (strcmp(sub, "presenca/lumen") == 0) {
        // sem cifra; retida, LWT "0"; vazio ou outro valor = desconhecido
        if (len > 0 && payload[0] == '1') {
            hub_lumen_presenca(true);
            hist_ag_presenca(true);
        }
        else if (len > 0 && payload[0] == '0') {
            hub_lumen_presenca(false);
            hist_ag_presenca(false);
        }
        else hub_lumen_presenca_reset();
    } else if (strcmp(sub, "notif") == 0 && len > 0) {
        on_notif_msg(key, payload, len);
    } else if (!strcmp(sub, HIST_AG_TOPIC)) {
        if (len && hist_ag_receber(key, payload)) s_rx++;
    } else if (tratar_pc(sub, key, payload, len, NULL, esp_timer_get_time(), time(NULL))) {
        s_rx++;
    }
}

static void on_data(esp_mqtt_event_handle_t ev)
{
    if (!ev) return;
    if (ev->topic_len < 0 || ev->total_data_len < 0 ||
        ev->current_data_offset < 0 || ev->data_len < 0) {
        reset_rx_buf();
        return;
    }
    if (ev->current_data_offset == 0) {
        reset_rx_buf();
        if (ev->topic_len > 0 && !ev->topic) return;
        size_t tl = (size_t)ev->topic_len < sizeof(s_rx_topic) - 1 ? (size_t)ev->topic_len : sizeof(s_rx_topic) - 1;
        if (tl > 0) memcpy(s_rx_topic, ev->topic, tl);
        s_rx_topic[tl] = '\0';
        const char *sub = strrchr(s_rx_topic, '/');
        int limite = RX_MAX;
        if (sub && !strcmp(sub, "/max-tracker")) limite = RX_HIST_MAX;
        else if (sub && !strcmp(sub, "/historico-24h")) limite = HIST_AG_ENVELOPE_MAX;
        if (ev->total_data_len > limite) return;
        size_t total = (size_t)ev->total_data_len;
        s_rx_buf = heap_caps_malloc(total + 1, MALLOC_CAP_SPIRAM);
        if (!s_rx_buf) return;
        s_rx_cap = total;
    }
    if (!s_rx_buf) return;
    if ((size_t)ev->total_data_len != s_rx_cap) {
        reset_rx_buf();
        return;
    }
    size_t off = (size_t)ev->current_data_offset;
    size_t dlen = (size_t)ev->data_len;
    if (off > s_rx_cap || dlen > s_rx_cap - off) {
        reset_rx_buf();
        return;
    }
    if (dlen > 0) {
        if (!ev->data) {
            reset_rx_buf();
            return;
        }
        memcpy(s_rx_buf + off, ev->data, dlen);
    }
    if (off + dlen >= s_rx_cap) {
        s_rx_buf[s_rx_cap] = '\0';
        handle_msg(s_rx_topic, s_rx_buf, s_rx_cap);
        reset_rx_buf();
    }
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg; (void)base;
    esp_mqtt_event_handle_t ev = data;
    char t[64], room[16];
    switch ((esp_mqtt_event_id_t)id) {
    case MQTT_EVENT_CONNECTED:
        xSemaphoreTake(s_mtx, portMAX_DELAY);
        strlcpy(room, s_room, sizeof(room));
        xSemaphoreGive(s_mtx);
        snprintf(t, sizeof(t), "sm/%s/presenca/placa", room);
        esp_mqtt_client_publish(ev->client, t, "1", 1, 1, 1);
        snprintf(t, sizeof(t), "sm/%s/tarefas/+", room);
        s_sub_id = esp_mqtt_client_subscribe(ev->client, t, 1);
        snprintf(t, sizeof(t), "sm/%s/agenda/+", room);
        esp_mqtt_client_subscribe(ev->client, t, 1);
        snprintf(t, sizeof(t), "sm/%s/revisao/conflito", room);
        esp_mqtt_client_subscribe(ev->client, t, 1);
        snprintf(t, sizeof(t), "sm/%s/notif", room);
        esp_mqtt_client_subscribe(ev->client, t, 1);
        snprintf(t, sizeof(t), "sm/%s/presenca/lumen", room);
        esp_mqtt_client_subscribe(ev->client, t, 1);
        for (int i = 0; i < HUB_MQTT_TOTAL; i++) {
            snprintf(t, sizeof(t), "sm/%s/%s", room, s_topicos_pc[i]);
            esp_mqtt_client_subscribe(ev->client, t, 1);
        }
        snprintf(t, sizeof(t), "sm/%s/%s", room, HIST_AG_TOPIC);
        esp_mqtt_client_subscribe(ev->client, t, 1);
        tasks_clear_seen();
        s_suback_ok = false;
        s_pruned = false;
        s_fails = 0;
        s_conn_us = esp_timer_get_time();
        s_connected = true;
        s_err[0] = '\0';
        ESP_LOGI(TAG, "conectado");
        break;
    case MQTT_EVENT_SUBSCRIBED:
        if (ev->msg_id == s_sub_id && ev->data_len > 0 && (uint8_t)ev->data[0] < 0x80) s_suback_ok = true;
        break;
    case MQTT_EVENT_DISCONNECTED:
        s_connected = false;
        reset_rx_buf();
        hist_ag_presenca(false);
        hub_mqtt_invalidar();
        hub_lumen_presenca_reset();
        s_disc_us = esp_timer_get_time();
        if (s_fails < 20) s_fails++;
        break;
    case MQTT_EVENT_DATA:
        on_data(ev);
        break;
    case MQTT_EVENT_ERROR:
        if (ev->error_handle) {
            if (ev->error_handle->error_type == MQTT_ERROR_TYPE_CONNECTION_REFUSED)
                snprintf(s_err, sizeof(s_err), "broker recusou (%d)", (int)ev->error_handle->connect_return_code);
            else if (ev->error_handle->error_type == MQTT_ERROR_TYPE_TCP_TRANSPORT)
                snprintf(s_err, sizeof(s_err), "rede/TLS 0x%x", (unsigned)ev->error_handle->esp_tls_last_esp_err);
        }
        break;
    default:
        break;
    }
}

// ---------- cliente e envio ----------

static void stop_client(void)
{
    xSemaphoreTake(s_publicacao, portMAX_DELAY);
    esp_mqtt_client_handle_t cliente = s_client;
    s_client = NULL;
    s_connected = false;
    xSemaphoreGive(s_publicacao);
    if (cliente) {
        esp_mqtt_client_stop(cliente);
        esp_mqtt_client_destroy(cliente);
    }
    reset_rx_buf();
    s_connected = false;
    hub_mqtt_invalidar();
    hub_lumen_presenca_reset();
    s_fails = 0;
}

static void start_client(void)
{
    char room[16], user[64], pass[96], uri[128], lwt[48], cid[32];
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    strlcpy(room, s_room, sizeof(room));
    strlcpy(user, s_user, sizeof(user));
    strlcpy(pass, s_pass, sizeof(pass));
    strlcpy(uri, s_uri, sizeof(uri));
    xSemaphoreGive(s_mtx);
    snprintf(lwt, sizeof(lwt), "sm/%s/presenca/placa", room);
    snprintf(cid, sizeof(cid), "placa-%s", room);

    esp_mqtt_client_config_t cfg = {
        .broker.address.uri = uri,
        .broker.verification.crt_bundle_attach = esp_crt_bundle_attach,
        .credentials.username = user[0] ? user : NULL,
        .credentials.client_id = cid,
        .credentials.authentication.password = pass[0] ? pass : NULL,
        .session.keepalive = 60,
        .session.protocol_ver = MQTT_PROTOCOL_V_3_1_1,
        .session.last_will = { .topic = lwt, .msg = "0", .msg_len = 1, .qos = 1, .retain = 1 },
        .buffer.size = 4096,
        .buffer.out_size = 4096,
        .task.stack_size = 6144,
        .network.timeout_ms = 10000,
        .network.reconnect_timeout_ms = 10000,
        .network.disable_auto_reconnect = true,  // o link_task reconecta com backoff
    };
    s_fails = 0;
    s_disc_us = 0;
    s_start_us = esp_timer_get_time();
    xSemaphoreTake(s_publicacao, portMAX_DELAY);
    s_client = esp_mqtt_client_init(&cfg);  // copia as strings
    xSemaphoreGive(s_publicacao);
    if (!s_client) return;
    esp_mqtt_client_register_event(s_client, ESP_EVENT_ANY_ID, on_event, NULL);
    if (esp_mqtt_client_start(s_client) != ESP_OK) {
        stop_client();
    }
}

bool mqtt_link_publish_sealed(const char *subtopic, const char *plain_json, bool retain)
{
    if (!s_publicacao || !s_connected || !subtopic || !plain_json) return false;
    char key[72], topic[96];
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    strlcpy(key, s_key, sizeof(key));
    snprintf(topic, sizeof(topic), "sm/%s/%s", s_room, subtopic);
    xSemaphoreGive(s_mtx);
    size_t cap = strlen(plain_json) * 2 + 200;
    char *env = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM);
    if (!env) return false;
    bool ok = sm_seal(key, "placa", plain_json, env, cap);
    if (ok) {
        xSemaphoreTake(s_publicacao, portMAX_DELAY);
        ok = s_client && s_connected &&
             esp_mqtt_client_publish(s_client, topic, env, 0, 1, retain ? 1 : 0) >= 0;
        xSemaphoreGive(s_publicacao);
    }
    free(env);
    if (ok) s_tx++;
    return ok;
}

bool mqtt_link_publish_conflict(const char *entity_type, const char *entity_id, const char *conflict_json)
{
    if (!entity_type || !entity_id) return false;
    cJSON *root = cJSON_CreateObject();
    cJSON_AddNumberToObject(root, "contract_version", 1);
    cJSON_AddStringToObject(root, "entity_type", entity_type);
    cJSON_AddStringToObject(root, "entity_id", entity_id);
    cJSON_AddStringToObject(root, "origin_role", "esp32");
    cJSON_AddNumberToObject(root, "updated_at", (double)time(NULL));
    cJSON_AddStringToObject(root, "notice", "Revisar no Segunda Mente ou Lumen");
    if (conflict_json && conflict_json[0]) {
        cJSON *cj = cJSON_Parse(conflict_json);
        if (cj) cJSON_AddItemToObject(root, "conflict_data", cj);
    }
    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!out) return false;
    bool ok = mqtt_link_publish_sealed("revisao/conflito", out, false);
    free(out);
    return ok;
}

static void pump_tx(void)
{
    char uid[40], sub[64], json[1024];

    // 1. Manutencao de Tarefas
    if (!s_pruned && s_suback_ok) {  // janela das retidas fechou com a conexao de pe
        s_pruned = true;
        int p = tasks_prune_unseen();
        if (p) ESP_LOGI(TAG, "%d tarefa(s) apagada(s) em outro aparelho", p);
    }
    for (int n = 0; n < 4 && tasks_peek_tombstone(uid, sizeof(uid)); n++) {
        char room[16], topic[96];
        xSemaphoreTake(s_mtx, portMAX_DELAY);
        strlcpy(room, s_room, sizeof(room));
        xSemaphoreGive(s_mtx);
        snprintf(topic, sizeof(topic), "sm/%s/tarefas/%s", room, uid);
        if (esp_mqtt_client_publish(s_client, topic, "", 0, 1, 1) < 0) break;
        s_tx++;
        tasks_tombstone_done(uid);
    }
    for (int n = 0; n < 4 && tasks_pop_unsynced_json(uid, sizeof(uid), json, sizeof(json)); n++) {
        snprintf(sub, sizeof(sub), "tarefas/%s", uid);
        if (!mqtt_link_publish_sealed(sub, json, true)) {
            tasks_mark_unsynced(uid);
            break;
        }
        tasks_mark_published(uid);
    }

    // 2. Manutencao de Agenda (Fila Offline Idempotente)
    for (int n = 0; n < 4 && agenda_peek_tombstone(uid, sizeof(uid)); n++) {
        char room[16], topic[96];
        xSemaphoreTake(s_mtx, portMAX_DELAY);
        strlcpy(room, s_room, sizeof(room));
        xSemaphoreGive(s_mtx);
        snprintf(topic, sizeof(topic), "sm/%s/agenda/%s", room, uid);
        if (esp_mqtt_client_publish(s_client, topic, "", 0, 1, 1) < 0) break;
        s_tx++;
        agenda_tombstone_done(uid);
    }
    for (int n = 0; n < 4 && agenda_pop_unsynced_json(uid, sizeof(uid), json, sizeof(json)); n++) {
        snprintf(sub, sizeof(sub), "agenda/%s", uid);
        if (!mqtt_link_publish_sealed(sub, json, true)) {
            agenda_mark_unsynced(uid);
            break;
        }
        agenda_mark_published(uid);
    }
}

static void link_task(void *arg)
{
    (void)arg;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        if (s_restart) {
            s_restart = false;
            stop_client();
        }
        if (!s_uri[0]) continue;
        if (!s_client) {
            if (net_connected()) start_client();
            continue;
        }
        if (s_connected && esp_timer_get_time() - s_conn_us > SETTLE_US) pump_tx();
        int64_t base_us = s_disc_us ? s_disc_us : s_start_us;  // sem DISCONNECTED conta da partida
        if (!s_connected && base_us && net_connected()) {
            // 5, 10, 20, 40, 80 e 120 s entre tentativas
            int64_t espera = 5000000LL << (s_fails > 1 ? (s_fails > 6 ? 5 : s_fails - 1) : 0);
            if (espera > 120000000LL) espera = 120000000LL;
            if (esp_timer_get_time() - base_us >= espera) {
                s_disc_us = esp_timer_get_time();  // reconect so e aceito em WAIT_RECONNECT; senao tenta de novo
                esp_mqtt_client_reconnect(s_client);
            }
        }
    }
}

void mqtt_link_start(void)
{
    if (s_started) return;
    s_mtx = xSemaphoreCreateMutex();
    s_publicacao = xSemaphoreCreateMutex();
    load_config();
    hist_ag_init(s_key);
    s_started = true;
    if (xTaskCreateWithCaps(link_task, "mqtt_link", 6144, NULL, 3, NULL,
                            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        ESP_LOGW(TAG, "sem PSRAM para tarefa mqtt");
    }
}

// ---------- API ----------

bool mqtt_link_connected(void) { return s_connected; }
bool mqtt_link_has_broker(void) { return s_uri[0] != '\0'; }

void mqtt_link_status(mqtt_link_status_t *o)
{
    memset(o, 0, sizeof(*o));
    o->connected = s_connected;
    o->has_broker = s_uri[0] != '\0';
    const char *h = strstr(s_uri, "://");
    h = h ? h + 3 : s_uri;
    const char *at = strchr(h, '@');
    if (at) h = at + 1;
    size_t n = strcspn(h, ":/");
    if (n >= sizeof(o->host)) n = sizeof(o->host) - 1;
    memcpy(o->host, h, n);
    o->rx = s_rx;
    o->tx = s_tx;
    strlcpy(o->last_error, s_err, sizeof(o->last_error));
}

const char *mqtt_link_state_text(void)
{
    if (!s_uri[0]) return "Sem broker configurado";
    if (s_connected) return "Conectado";
    return s_err[0] ? s_err : "Conectando...";
}

void mqtt_link_room(char *buf, size_t len)
{
    if (!buf || !len) return;
    buf[0] = '\0';
    if (!s_mtx) return;
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    strlcpy(buf, s_room, len);
    xSemaphoreGive(s_mtx);
}

void mqtt_link_key(char *buf, size_t len)
{
    if (!buf || !len) return;
    buf[0] = '\0';
    if (!s_mtx) return;
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    strlcpy(buf, s_key, len);
    xSemaphoreGive(s_mtx);
}

bool mqtt_link_get_pair_json(char *buf, size_t len)
{
    if (!buf || !len) return false;
    buf[0] = '\0';
    if (!s_mtx) return false;
    cJSON *j = cJSON_CreateObject();
    if (!j) return false;
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    cJSON_AddStringToObject(j, "t", "sm-mqtt");
    cJSON_AddNumberToObject(j, "v", 1);
    cJSON_AddStringToObject(j, "uri", s_uri);
    cJSON_AddStringToObject(j, "u", s_user);
    cJSON_AddStringToObject(j, "p", s_pass);
    cJSON_AddStringToObject(j, "sala", s_room);
    cJSON_AddStringToObject(j, "k", s_key);
    xSemaphoreGive(s_mtx);
    char *out = cJSON_PrintUnformatted(j);
    cJSON_Delete(j);
    bool ok = out && strlen(out) < len;
    if (ok) strlcpy(buf, out, len);
    free(out);
    return ok;
}

void mqtt_link_revoke(void)
{
    if (!s_mtx) return;
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    gen_key_locked();
    nvs_put("key", s_key);
    hist_ag_trocar_chave(s_key);
    xSemaphoreGive(s_mtx);
    hub_mqtt_invalidar();
    tasks_unsynced_count(true);  // o laco de envio republica tudo com a chave nova
    agenda_unsynced_count(true);
    ESP_LOGI(TAG, "chave da sala renovada");
}

void mqtt_link_set_broker(const char *uri, const char *user, const char *pass)
{
    if (!s_mtx) return;
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    if (uri) { strlcpy(s_uri, uri, sizeof(s_uri)); nvs_put("uri", s_uri); }
    if (user) { strlcpy(s_user, user, sizeof(s_user)); nvs_put("user", s_user); }
    if (pass && pass[0]) { strlcpy(s_pass, pass, sizeof(s_pass)); nvs_put("pass", s_pass); }
    s_err[0] = '\0';
    xSemaphoreGive(s_mtx);
    s_restart = true;
}

void mqtt_link_get_broker(char *uri, size_t ulen, char *user, size_t nlen)
{
    if (uri && ulen) uri[0] = '\0';
    if (user && nlen) user[0] = '\0';
    if (!s_mtx) return;
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    if (uri && ulen) strlcpy(uri, s_uri, ulen);
    if (user && nlen) strlcpy(user, s_user, nlen);
    xSemaphoreGive(s_mtx);
}

bool mqtt_link_has_pass(void)
{
    if (!s_mtx) return false;
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    bool has = s_pass[0] != '\0';
    xSemaphoreGive(s_mtx);
    return has;
}

#ifdef CONFIG_APP_DEV_TOOLS
unsigned mqtt_link_testar_hmac_pedido(void)
{
    const char *chave = "sala-teste-0123456789abcdef";
    char hmac[65];
    sm_hmac_hex(chave, "v2|claude|0123456789abcdef0123456789abcdef|"
                "4fbdd5c99cef1cade65275db18604ee0d507b553fb36449836bb41c023d46c5b|approve|1800000000", hmac);
    unsigned resultado = strcmp(hmac, "96d4e9778cb63332edea0d9501beb0217d57680eed346d270cd31856d18fe0b5") == 0;
    sm_hmac_hex(chave, "panic|deny|1800000000", hmac);
    if (!strcmp(hmac, "238d10d1c0aa7760b690d1b5bb4de4fae910779f583465aaa8fa82886bbd43c6")) resultado |= 2;
    return resultado;
}
#endif
