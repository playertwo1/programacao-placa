// Host unit tests for firmware/main/mqtt_link.c:
// single/multi-fragment reassembly, zero-length tombstones, bounds/sign validation,
// and PSRAM cleanup on MQTT_EVENT_DISCONNECTED and stop_client().
#define _POSIX_C_SOURCE 200809L

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_live_allocs = 0;

static void *test_malloc_tracked(size_t n)
{
    void *p = malloc(n);
    if (p) g_live_allocs++;
    return p;
}

static void test_free_tracked(void *p)
{
    if (p) {
        assert(g_live_allocs > 0);
        g_live_allocs--;
        free(p);
    }
}

void *heap_caps_malloc(size_t n, uint32_t caps)
{
    (void)caps;
    return test_malloc_tracked(n);
}

#define free(p) test_free_tracked(p)
#include "../main/mqtt_link.c"
#undef free

// ---- Stubs & spies ----

static int g_lumen_presenca_calls = 0;
static bool g_lumen_presenca_val = false;
static int g_task_delete_calls = 0;
static char g_task_deleted_id[64];
static int g_agenda_delete_calls = 0;
static char g_agenda_deleted_id[64];
static int g_hub_mqtt_calls = 0;
static char g_last_pc_payload[256];
static int g_stop_calls = 0;
static int g_destroy_calls = 0;
static int g_allocs_during_stop = -1;
static int g_allocs_during_destroy = -1;

esp_err_t nvs_open(const char *ns, nvs_open_mode_t mode, nvs_handle_t *out)
{
    (void)ns; (void)mode; (void)out;
    return ESP_FAIL;
}
esp_err_t nvs_get_str(nvs_handle_t h, const char *k, char *v, size_t *l)
{
    (void)h; (void)k; (void)v; (void)l;
    return ESP_FAIL;
}
esp_err_t nvs_set_str(nvs_handle_t h, const char *k, const char *v)
{
    (void)h; (void)k; (void)v;
    return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t h) { (void)h; return ESP_OK; }
void nvs_close(nvs_handle_t h) { (void)h; }

int64_t esp_timer_get_time(void) { return 1000000; }
void sim_log(char nivel, const char *tag, const char *fmt, ...) { (void)nivel; (void)tag; (void)fmt; }

SemaphoreHandle_t xSemaphoreCreateMutex(void) { return (SemaphoreHandle_t)(uintptr_t)1; }
BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t t) { (void)s; (void)t; return pdTRUE; }
BaseType_t xSemaphoreGive(SemaphoreHandle_t s) { (void)s; return pdTRUE; }
void vTaskDelay(TickType_t t) { (void)t; }
#undef xTaskCreateWithCaps
BaseType_t xTaskCreate(TaskFunction_t fn, const char *name, uint32_t stack,
                       void *param, UBaseType_t prio, TaskHandle_t *out)
{
    (void)fn; (void)name; (void)stack; (void)param; (void)prio; (void)out;
    return pdPASS;
}

esp_mqtt_client_handle_t esp_mqtt_client_init(const esp_mqtt_client_config_t *cfg)
{
    (void)cfg;
    return (esp_mqtt_client_handle_t)(uintptr_t)0x1234;
}
esp_err_t esp_mqtt_client_register_event(esp_mqtt_client_handle_t c, int32_t e,
                                         esp_event_handler_t h, void *arg)
{
    (void)c; (void)e; (void)h; (void)arg;
    return ESP_OK;
}
esp_err_t esp_mqtt_client_start(esp_mqtt_client_handle_t c) { (void)c; return ESP_OK; }
esp_err_t esp_mqtt_client_stop(esp_mqtt_client_handle_t c)
{
    (void)c;
    g_stop_calls++;
    g_allocs_during_stop = g_live_allocs;
    return ESP_OK;
}
esp_err_t esp_mqtt_client_destroy(esp_mqtt_client_handle_t c)
{
    (void)c;
    g_destroy_calls++;
    g_allocs_during_destroy = g_live_allocs;
    return ESP_OK;
}
esp_err_t esp_mqtt_client_reconnect(esp_mqtt_client_handle_t c) { (void)c; return ESP_OK; }
int esp_mqtt_client_publish(esp_mqtt_client_handle_t c, const char *t, const char *d,
                            int l, int q, int r)
{
    (void)c; (void)t; (void)d; (void)l; (void)q; (void)r;
    return 0;
}
int esp_mqtt_client_subscribe(esp_mqtt_client_handle_t c, const char *t, int q)
{
    (void)c; (void)t; (void)q;
    return 1;
}

bool sm_seal(const char *k, const char *f, const char *p, char *o, size_t c)
{
    (void)k; (void)f; (void)p; (void)o; (void)c;
    return false;
}
bool sm_open(const char *k, const char *env, char *plain, size_t cap, char *from, size_t fcap)
{
    (void)k;
    if (from && fcap) test_strlcpy(from, "lumen", fcap);
    test_strlcpy(plain, env, cap);
    return true;
}
void sm_hmac_hex(const char *k, const char *m, char out[65])
{
    (void)k; (void)m;
    memset(out, '0', 64);
    out[64] = '\0';
}

cJSON *cJSON_Parse(const char *v) { (void)v; return NULL; }
void cJSON_Delete(cJSON *i) { (void)i; }
cJSON *cJSON_CreateObject(void) { return NULL; }
cJSON *cJSON_GetObjectItem(const cJSON *o, const char *s) { (void)o; (void)s; return NULL; }
const char *cJSON_GetStringValue(const cJSON *i) { (void)i; return NULL; }
bool cJSON_IsBool(const cJSON *i) { (void)i; return false; }
bool cJSON_IsTrue(const cJSON *i) { (void)i; return false; }
bool cJSON_IsNumber(const cJSON *i) { (void)i; return false; }
cJSON *cJSON_AddStringToObject(cJSON *o, const char *n, const char *s) { (void)o; (void)n; (void)s; return NULL; }
cJSON *cJSON_AddNumberToObject(cJSON *o, const char *n, double d) { (void)o; (void)n; (void)d; return NULL; }
bool cJSON_AddItemToObject(cJSON *o, const char *s, cJSON *i) { (void)o; (void)s; (void)i; return false; }
char *cJSON_PrintUnformatted(const cJSON *i) { (void)i; return NULL; }

bool net_connected(void) { return true; }
void notif_ui_post(const char *a, const char *t, const char *b, bool s) { (void)a; (void)t; (void)b; (void)s; }
void tasks_clear_seen(void) {}
void tasks_mark_seen(const char *id) { (void)id; }
int tasks_prune_unseen(void) { return 0; }
bool tasks_delete_remote(const char *id)
{
    g_task_delete_calls++;
    test_strlcpy(g_task_deleted_id, id, sizeof(g_task_deleted_id));
    return true;
}
bool tasks_upsert_remote_full(const char *u, const char *t, const char *d, bool dn,
                              int64_t due, int rem, int rep, int64_t ua, bool cf)
{
    (void)u; (void)t; (void)d; (void)dn; (void)due; (void)rem; (void)rep; (void)ua; (void)cf;
    return true;
}
bool tasks_peek_tombstone(char *u, size_t l) { (void)u; (void)l; return false; }
void tasks_tombstone_done(const char *u) { (void)u; }
bool tasks_pop_unsynced_json(char *u, size_t ul, char *j, size_t jl) { (void)u; (void)ul; (void)j; (void)jl; return false; }
void tasks_mark_unsynced(const char *u) { (void)u; }
void tasks_mark_published(const char *u) { (void)u; }
int tasks_unsynced_count(bool mark_all) { (void)mark_all; return 0; }

bool agenda_delete_remote(const char *id)
{
    g_agenda_delete_calls++;
    test_strlcpy(g_agenda_deleted_id, id, sizeof(g_agenda_deleted_id));
    return true;
}
bool agenda_upsert_remote(const char *u, const char *t, const char *d, int64_t st, int64_t et,
                          int lm, const char *cal, const char *rec, int64_t un,
                          const int64_t *exd, int exn, int64_t ua)
{
    (void)u; (void)t; (void)d; (void)st; (void)et; (void)lm;
    (void)cal; (void)rec; (void)un; (void)exd; (void)exn; (void)ua;
    return true;
}
bool agenda_record_conflict(const char *id, const char *json, int64_t ua) { (void)id; (void)json; (void)ua; return true; }
bool agenda_peek_tombstone(char *u, size_t l) { (void)u; (void)l; return false; }
void agenda_tombstone_done(const char *u) { (void)u; }
bool agenda_pop_unsynced_json(char *u, size_t ul, char *j, size_t jl) { (void)u; (void)ul; (void)j; (void)jl; return false; }
void agenda_mark_unsynced(const char *u) { (void)u; }
void agenda_mark_published(const char *u) { (void)u; }
int agenda_unsynced_count(bool mark_all) { (void)mark_all; return 0; }

void hub_lumen_presenca(bool online)
{
    g_lumen_presenca_calls++;
    g_lumen_presenca_val = online;
}
void hub_lumen_presenca_reset(void) {}
void hub_mqtt_invalidar(void) {}
bool hub_mqtt_receber(hub_mqtt_dados_t *t, hub_mqtt_topico_t topico, const char *json,
                      int64_t agora_us, time_t agora)
{
    (void)t; (void)topico; (void)agora_us; (void)agora;
    g_hub_mqtt_calls++;
    test_strlcpy(g_last_pc_payload, json, sizeof(g_last_pc_payload));
    return true;
}
void hist_ag_init(const char *k) { (void)k; }
void hist_ag_trocar_chave(const char *k) { (void)k; }
bool hist_ag_receber(const char *k, const char *e) { (void)k; (void)e; return true; }
void hist_ag_presenca(bool on) { (void)on; }

// ---- Helpers ----

static void reset_test_state(void)
{
    reset_rx_buf();
    assert(g_live_allocs == 0);
    assert(s_rx_buf == NULL);
    assert(s_rx_cap == 0);
    test_strlcpy(s_room, "sala1", sizeof(s_room));
    test_strlcpy(s_key, "chave", sizeof(s_key));
    s_mtx = (SemaphoreHandle_t)(uintptr_t)1;
    s_publicacao = (SemaphoreHandle_t)(uintptr_t)1;
    s_client = NULL;
    s_rx = 0;
    g_lumen_presenca_calls = 0;
    g_lumen_presenca_val = false;
    g_task_delete_calls = 0;
    g_task_deleted_id[0] = '\0';
    g_agenda_delete_calls = 0;
    g_agenda_deleted_id[0] = '\0';
    g_hub_mqtt_calls = 0;
    g_last_pc_payload[0] = '\0';
    g_stop_calls = 0;
    g_destroy_calls = 0;
    g_allocs_during_stop = -1;
    g_allocs_during_destroy = -1;
}

static void start_partial_message(const char *topic, int total, const char *first_chunk)
{
    esp_mqtt_event_t ev = {
        .topic = (char *)topic,
        .topic_len = (int)strlen(topic),
        .data = (char *)first_chunk,
        .data_len = (int)strlen(first_chunk),
        .total_data_len = total,
        .current_data_offset = 0,
    };
    on_data(&ev);
    assert(s_rx_buf != NULL);
    assert(s_rx_cap == (size_t)total);
    assert(g_live_allocs == 1);
}

// ---- Tests ----

static void test_single_fragment_messages(void)
{
    reset_test_state();
    const char *topic = "sm/sala1/presenca/lumen";
    esp_mqtt_event_t ev = {
        .topic = (char *)topic,
        .topic_len = (int)strlen(topic),
        .data = "1",
        .data_len = 1,
        .total_data_len = 1,
        .current_data_offset = 0,
    };
    on_data(&ev);
    assert(g_lumen_presenca_calls == 1);
    assert(g_lumen_presenca_val == true);
    assert(s_rx_buf == NULL);
    assert(s_rx_cap == 0);
    assert(g_live_allocs == 0);

    const char *pc_topic = "sm/sala1/pc/uso";
    const char *payload = "{\"ok\":1}";
    esp_mqtt_event_t ev2 = {
        .topic = (char *)pc_topic,
        .topic_len = (int)strlen(pc_topic),
        .data = (char *)payload,
        .data_len = (int)strlen(payload),
        .total_data_len = (int)strlen(payload),
        .current_data_offset = 0,
    };
    on_data(&ev2);
    assert(g_hub_mqtt_calls == 1);
    assert(strcmp(g_last_pc_payload, payload) == 0);
    assert(s_rx == 1);
    assert(s_rx_buf == NULL);
    assert(s_rx_cap == 0);
    assert(g_live_allocs == 0);
}

static void test_multi_fragment_reassembly(void)
{
    reset_test_state();
    const char *topic = "sm/sala1/pc/uso";
    const char *full = "{\"part\":1,\"part2\":2}";
    int total = (int)strlen(full);

    esp_mqtt_event_t f1 = {
        .topic = (char *)topic,
        .topic_len = (int)strlen(topic),
        .data = (char *)full,
        .data_len = 6,
        .total_data_len = total,
        .current_data_offset = 0,
    };
    on_data(&f1);
    assert(g_hub_mqtt_calls == 0);
    assert(s_rx_buf != NULL);
    assert(s_rx_cap == (size_t)total);
    assert(g_live_allocs == 1);

    esp_mqtt_event_t f2 = {
        .topic = NULL,
        .topic_len = 0,
        .data = (char *)(full + 6),
        .data_len = 7,
        .total_data_len = total,
        .current_data_offset = 6,
    };
    on_data(&f2);
    assert(g_hub_mqtt_calls == 0);
    assert(s_rx_buf != NULL);

    esp_mqtt_event_t f3 = {
        .topic = NULL,
        .topic_len = 0,
        .data = (char *)(full + 13),
        .data_len = total - 13,
        .total_data_len = total,
        .current_data_offset = 13,
    };
    on_data(&f3);
    assert(g_hub_mqtt_calls == 1);
    assert(strcmp(g_last_pc_payload, full) == 0);
    assert(s_rx_buf == NULL);
    assert(s_rx_cap == 0);
    assert(g_live_allocs == 0);
}

static void test_zero_length_tombstones(void)
{
    reset_test_state();
    const char *t_topic = "sm/sala1/tarefas/t-42";
    esp_mqtt_event_t ev_t = {
        .topic = (char *)t_topic,
        .topic_len = (int)strlen(t_topic),
        .data = NULL,
        .data_len = 0,
        .total_data_len = 0,
        .current_data_offset = 0,
    };
    on_data(&ev_t);
    assert(g_task_delete_calls == 1);
    assert(strcmp(g_task_deleted_id, "t-42") == 0);
    assert(s_rx == 1);
    assert(s_rx_buf == NULL);
    assert(s_rx_cap == 0);
    assert(g_live_allocs == 0);

    const char *a_topic = "sm/sala1/agenda/ev-9";
    esp_mqtt_event_t ev_a = {
        .topic = (char *)a_topic,
        .topic_len = (int)strlen(a_topic),
        .data = "",
        .data_len = 0,
        .total_data_len = 0,
        .current_data_offset = 0,
    };
    on_data(&ev_a);
    assert(g_agenda_delete_calls == 1);
    assert(strcmp(g_agenda_deleted_id, "ev-9") == 0);
    assert(s_rx == 2);
    assert(s_rx_buf == NULL);
    assert(s_rx_cap == 0);
    assert(g_live_allocs == 0);
}

static void test_negative_and_oob_fragments_rejected(void)
{
    reset_test_state();

    // Negative topic_len, total_data_len, current_data_offset, data_len
    start_partial_message("sm/sala1/pc/uso", 20, "abcd");
    esp_mqtt_event_t neg_topic = { .topic = "sm/sala1/pc/uso", .topic_len = -1, .data = "x", .data_len = 1, .total_data_len = 20, .current_data_offset = 4 };
    on_data(&neg_topic);
    assert(s_rx_buf == NULL && s_rx_cap == 0 && g_live_allocs == 0);

    start_partial_message("sm/sala1/pc/uso", 20, "abcd");
    esp_mqtt_event_t neg_total = { .topic = NULL, .topic_len = 0, .data = "x", .data_len = 1, .total_data_len = -5, .current_data_offset = 4 };
    on_data(&neg_total);
    assert(s_rx_buf == NULL && s_rx_cap == 0 && g_live_allocs == 0);

    start_partial_message("sm/sala1/pc/uso", 20, "abcd");
    esp_mqtt_event_t neg_off = { .topic = NULL, .topic_len = 0, .data = "x", .data_len = 1, .total_data_len = 20, .current_data_offset = -1 };
    on_data(&neg_off);
    assert(s_rx_buf == NULL && s_rx_cap == 0 && g_live_allocs == 0);

    start_partial_message("sm/sala1/pc/uso", 20, "abcd");
    esp_mqtt_event_t neg_dlen = { .topic = NULL, .topic_len = 0, .data = "x", .data_len = -2, .total_data_len = 20, .current_data_offset = 4 };
    on_data(&neg_dlen);
    assert(s_rx_buf == NULL && s_rx_cap == 0 && g_live_allocs == 0);

    // Exceeds limite
    esp_mqtt_event_t too_big = {
        .topic = "sm/sala1/pc/uso",
        .topic_len = 15,
        .data = "x",
        .data_len = 1,
        .total_data_len = RX_MAX + 1,
        .current_data_offset = 0,
    };
    on_data(&too_big);
    assert(s_rx_buf == NULL && s_rx_cap == 0 && g_live_allocs == 0);

    // Single fragment where data_len > total_data_len
    esp_mqtt_event_t overflow_first = {
        .topic = "sm/sala1/pc/uso",
        .topic_len = 15,
        .data = "0123456789",
        .data_len = 10,
        .total_data_len = 4,
        .current_data_offset = 0,
    };
    on_data(&overflow_first);
    assert(s_rx_buf == NULL && s_rx_cap == 0 && g_live_allocs == 0);

    // Continuation offset > s_rx_cap
    start_partial_message("sm/sala1/pc/uso", 10, "abcd");
    esp_mqtt_event_t oob_off = { .data = "e", .data_len = 1, .total_data_len = 10, .current_data_offset = 11 };
    on_data(&oob_off);
    assert(s_rx_buf == NULL && s_rx_cap == 0 && g_live_allocs == 0);

    // Continuation offset + data_len > s_rx_cap
    start_partial_message("sm/sala1/pc/uso", 10, "abcd");
    esp_mqtt_event_t oob_len = { .data = "efghij", .data_len = 6, .total_data_len = 10, .current_data_offset = 6 };
    on_data(&oob_len);
    assert(s_rx_buf == NULL && s_rx_cap == 0 && g_live_allocs == 0);

    // Continuation with mismatched total_data_len
    start_partial_message("sm/sala1/pc/uso", 10, "abcd");
    esp_mqtt_event_t mismatch_total = { .data = "efghij", .data_len = 6, .total_data_len = 12, .current_data_offset = 4 };
    on_data(&mismatch_total);
    assert(s_rx_buf == NULL && s_rx_cap == 0 && g_live_allocs == 0);

    // NULL data with data_len > 0
    start_partial_message("sm/sala1/pc/uso", 10, "abcd");
    esp_mqtt_event_t null_data = { .data = NULL, .data_len = 6, .total_data_len = 10, .current_data_offset = 4 };
    on_data(&null_data);
    assert(s_rx_buf == NULL && s_rx_cap == 0 && g_live_allocs == 0);

    // NULL topic with topic_len > 0
    esp_mqtt_event_t null_topic = { .topic = NULL, .topic_len = 5, .data = "a", .data_len = 1, .total_data_len = 1, .current_data_offset = 0 };
    on_data(&null_topic);
    assert(s_rx_buf == NULL && s_rx_cap == 0 && g_live_allocs == 0);

    assert(g_hub_mqtt_calls == 0);
}

static void test_disconnect_and_stop_client_free_rx_buf(void)
{
    reset_test_state();
    start_partial_message("sm/sala1/pc/uso", 20, "abcd");

    esp_mqtt_event_t disc = { .event_id = MQTT_EVENT_DISCONNECTED };
    on_event(NULL, NULL, MQTT_EVENT_DISCONNECTED, &disc);
    assert(s_rx_buf == NULL);
    assert(s_rx_cap == 0);
    assert(g_live_allocs == 0);

    // Now test stop_client() frees s_rx_buf ONLY AFTER stop and destroy finish
    start_partial_message("sm/sala1/pc/uso", 20, "abcd");
    s_client = (esp_mqtt_client_handle_t)(uintptr_t)0xBEEF;
    stop_client();
    assert(g_stop_calls == 1);
    assert(g_destroy_calls == 1);
    assert(g_allocs_during_stop == 1);
    assert(g_allocs_during_destroy == 1);
    assert(s_rx_buf == NULL);
    assert(s_rx_cap == 0);
    assert(g_live_allocs == 0);
}

int main(void)
{
    test_single_fragment_messages();
    test_multi_fragment_reassembly();
    test_zero_length_tombstones();
    test_negative_and_oob_fragments_rejected();
    test_disconnect_and_stop_client_free_rx_buf();
    printf("test_mqtt_link: ALL PASSED\n");
    return 0;
}
