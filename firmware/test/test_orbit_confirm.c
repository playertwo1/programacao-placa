#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "alarms.h"
#include "audio.h"
#include "descanso_eco.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "http_util.h"
#include "net.h"
#include "nvs.h"
#include "orbit.h"
#include "persist.h"

// Mocks determinísticos de RTOS / rede / NVS / persist / áudio / alarmes / HTTP
struct sim_sem { int count; };
struct sim_nvs { int dummy; };
struct http_sess { int id; };

static int64_t g_now_us = 1000000;
static bool g_fail_task_create = false;
static int g_tasks_created = 0;

typedef struct {
    TaskFunction_t fn;
    void *arg;
    char name[32];
} spawned_task_t;

static spawned_task_t g_spawned[8];
static int g_spawned_n = 0;

void sim_log(char nivel, const char *tag, const char *fmt, ...)
{
    (void)nivel;
    (void)tag;
    (void)fmt;
}

int64_t esp_timer_get_time(void) { return g_now_us; }
TickType_t xTaskGetTickCount(void) { return (TickType_t)(g_now_us / 1000); }

void *heap_caps_calloc(size_t n, size_t sz, uint32_t caps)
{
    (void)caps;
    return calloc(n, sz);
}

SemaphoreHandle_t xSemaphoreCreateMutex(void)
{
    struct sim_sem *s = calloc(1, sizeof *s);
    assert(s);
    s->count = 1;
    return s;
}

BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t t)
{
    (void)t;
    assert(s && s->count == 1);
    s->count = 0;
    return pdTRUE;
}

BaseType_t xSemaphoreGive(SemaphoreHandle_t s)
{
    assert(s && s->count == 0);
    s->count = 1;
    return pdTRUE;
}

BaseType_t xTaskCreate(TaskFunction_t fn, const char *name, uint32_t stack, void *arg, UBaseType_t prio, TaskHandle_t *h)
{
    (void)stack;
    (void)prio;
    if (h) *h = NULL;
    if (g_fail_task_create) return pdFAIL;
    g_tasks_created++;
    assert(g_spawned_n < 8);
    g_spawned[g_spawned_n].fn = fn;
    g_spawned[g_spawned_n].arg = arg;
    snprintf(g_spawned[g_spawned_n].name, sizeof g_spawned[g_spawned_n].name, "%s", name);
    g_spawned_n++;
    return pdPASS;
}

static jmp_buf g_jmp;
static bool g_use_jmp = false;
static int g_max_poll_cycles = 0;
static int g_poll_cycles = 0;
static void (*g_on_poll_cycle)(int cycle) = NULL;

void vTaskDelay(TickType_t ticks)
{
    (void)ticks;
    if (g_use_jmp && g_max_poll_cycles > 0 && g_poll_cycles >= g_max_poll_cycles) {
        longjmp(g_jmp, 1);
    }
}

void vTaskDelete(TaskHandle_t h) { (void)h; }

void audio_beep(void) {}
bool net_connected(void) { return true; }
void net_ssid(char *buf, size_t len) { if (buf && len) buf[0] = 0; }
bool descanso_eco_ativo(void) { return false; }
void descanso_eco_registrar_ao_acordar(void (*cb)(void)) { (void)cb; }

static int g_alarms_sync_calls = 0;
static int g_alarms_last_count = -1;
static uint32_t g_alarms_last_ids[16];

void alarms_sync_orbit(const alarm_orbit_entry_t *entries, int count, time_t now)
{
    (void)now;
    g_alarms_sync_calls++;
    g_alarms_last_count = count;
    for (int i = 0; i < count && i < 16; i++) {
        g_alarms_last_ids[i] = entries[i].orbit_id;
    }
}

esp_err_t nvs_open(const char *ns, nvs_open_mode_t m, nvs_handle_t *h)
{
    (void)ns;
    (void)m;
    *h = NULL;
    return ESP_ERR_NVS_NOT_FOUND;
}
void nvs_close(nvs_handle_t h) { (void)h; }
esp_err_t nvs_commit(nvs_handle_t h) { (void)h; return ESP_OK; }
esp_err_t nvs_set_str(nvs_handle_t h, const char *k, const char *v) { (void)h; (void)k; (void)v; return ESP_OK; }
esp_err_t nvs_get_str(nvs_handle_t h, const char *k, char *out, size_t *len) { (void)h; (void)k; (void)out; (void)len; return ESP_ERR_NVS_NOT_FOUND; }
esp_err_t nvs_set_blob(nvs_handle_t h, const char *k, const void *v, size_t n) { (void)h; (void)k; (void)v; (void)n; return ESP_OK; }
esp_err_t nvs_get_blob(nvs_handle_t h, const char *k, void *out, size_t *len) { (void)h; (void)k; (void)out; (void)len; return ESP_ERR_NVS_NOT_FOUND; }

char *persist_load(const char *name, size_t max_len, const persist_legacy_t *legacy)
{
    (void)name;
    (void)max_len;
    (void)legacy;
    return NULL;
}
bool persist_save(const char *name, const char *json) { (void)name; (void)json; return true; }

static int g_post_calls = 0;
static int g_get_tasks_calls = 0;
static int g_next_post_status = 200;
static int g_next_tasks_status = 200;
static const char *g_next_tasks_body = NULL;
static const char *g_next_tasks_etag = NULL;
static char g_last_url[256];
static char g_last_body[256];
static char g_last_if_none_match[64];
static void (*g_on_get_tasks)(const char *url) = NULL;

static const char *TASKS_V2_PAGE0 =
    "{\"schema\":2,\"generatedAt\":\"2026-12-03T12:00:00Z\",\"timezone\":\"America/Sao_Paulo\","
    "\"day\":\"2026-12-03\",\"total\":21,\"offset\":0,\"hasMore\":true,\"items\":["
    "{\"id\":101,\"title\":\"Ligar cliente A\",\"client\":\"Studio Alfa\",\"dueTime\":\"09:00\",\"alarmTime\":null,\"overdue\":true,\"done\":false},"
    "{\"id\":102,\"title\":\"Enviar proposta B\",\"dueTime\":\"14:00\",\"alarmTime\":\"13:45\",\"overdue\":false,\"done\":false},"
    "{\"id\":103,\"title\":\"Item 3\",\"dueTime\":null,\"alarmTime\":null,\"overdue\":false,\"done\":false},"
    "{\"id\":104,\"title\":\"Item 4\",\"dueTime\":null,\"alarmTime\":null,\"overdue\":false,\"done\":false},"
    "{\"id\":105,\"title\":\"Item 5\",\"dueTime\":null,\"alarmTime\":null,\"overdue\":false,\"done\":false},"
    "{\"id\":106,\"title\":\"Item 6\",\"dueTime\":null,\"alarmTime\":null,\"overdue\":false,\"done\":false},"
    "{\"id\":107,\"title\":\"Item 7\",\"dueTime\":null,\"alarmTime\":null,\"overdue\":false,\"done\":false},"
    "{\"id\":108,\"title\":\"Item 8\",\"dueTime\":null,\"alarmTime\":null,\"overdue\":false,\"done\":false},"
    "{\"id\":109,\"title\":\"Item 9\",\"dueTime\":null,\"alarmTime\":null,\"overdue\":false,\"done\":false},"
    "{\"id\":110,\"title\":\"Item 10\",\"dueTime\":null,\"alarmTime\":null,\"overdue\":false,\"done\":false},"
    "{\"id\":111,\"title\":\"Item 11\",\"dueTime\":null,\"alarmTime\":null,\"overdue\":false,\"done\":false},"
    "{\"id\":112,\"title\":\"Item 12\",\"dueTime\":null,\"alarmTime\":null,\"overdue\":false,\"done\":false},"
    "{\"id\":113,\"title\":\"Item 13\",\"dueTime\":null,\"alarmTime\":null,\"overdue\":false,\"done\":false},"
    "{\"id\":114,\"title\":\"Item 14\",\"dueTime\":null,\"alarmTime\":null,\"overdue\":false,\"done\":false},"
    "{\"id\":115,\"title\":\"Item 15\",\"dueTime\":null,\"alarmTime\":null,\"overdue\":false,\"done\":false},"
    "{\"id\":116,\"title\":\"Item 16\",\"dueTime\":null,\"alarmTime\":null,\"overdue\":false,\"done\":false},"
    "{\"id\":117,\"title\":\"Item 17\",\"dueTime\":null,\"alarmTime\":null,\"overdue\":false,\"done\":false},"
    "{\"id\":118,\"title\":\"Item 18\",\"dueTime\":null,\"alarmTime\":null,\"overdue\":false,\"done\":false},"
    "{\"id\":119,\"title\":\"Item 19\",\"dueTime\":null,\"alarmTime\":null,\"overdue\":false,\"done\":false},"
    "{\"id\":120,\"title\":\"Item 20\",\"dueTime\":null,\"alarmTime\":null,\"overdue\":false,\"done\":false}"
    "]}";

static const char *TASKS_V2_PAGE1 =
    "{\"schema\":2,\"generatedAt\":\"2026-12-03T12:00:00Z\",\"timezone\":\"America/Sao_Paulo\","
    "\"day\":\"2026-12-03\",\"total\":21,\"offset\":20,\"hasMore\":false,\"items\":["
    "{\"id\":121,\"title\":\"Item 21\",\"dueTime\":null,\"alarmTime\":null,\"overdue\":false,\"done\":false}"
    "]}";

static const char *TASKS_V2_SINGLE =
    "{\"schema\":2,\"generatedAt\":\"2026-12-03T12:00:00Z\",\"timezone\":\"America/Sao_Paulo\","
    "\"day\":\"2026-12-03\",\"total\":2,\"offset\":0,\"hasMore\":false,\"items\":["
    "{\"id\":101,\"title\":\"Ligar cliente A\",\"client\":\"Studio Alfa\",\"dueTime\":\"09:00\",\"alarmTime\":null,\"overdue\":true,\"done\":false},"
    "{\"id\":102,\"title\":\"Enviar proposta B\",\"dueTime\":\"14:00\",\"alarmTime\":\"13:45\",\"overdue\":false,\"done\":false}"
    "]}";

static const char *TASKS_V2_SINGLE_101_DONE =
    "{\"schema\":2,\"generatedAt\":\"2026-12-03T12:00:00Z\",\"timezone\":\"America/Sao_Paulo\","
    "\"day\":\"2026-12-03\",\"total\":2,\"offset\":0,\"hasMore\":false,\"items\":["
    "{\"id\":101,\"title\":\"Ligar cliente A\",\"client\":\"Studio Alfa\",\"dueTime\":\"09:00\",\"alarmTime\":null,\"overdue\":true,\"done\":true},"
    "{\"id\":102,\"title\":\"Enviar proposta B\",\"dueTime\":\"14:00\",\"alarmTime\":\"13:45\",\"overdue\":false,\"done\":false}"
    "]}";

static const char *MSG_QUEUE_JSON =
    "{\"schema\":1,\"generatedAt\":\"2026-12-03T12:00:00Z\",\"awaitingReply\":2,\"items\":["
    "{\"ref\":\"0123456789abcdef\",\"name\":\"Maria\",\"text\":\"Oi!\",\"waitingMin\":12},"
    "{\"ref\":\"fedcba9876543210\",\"name\":\"Joao\",\"text\":\"Tudo bem?\",\"waitingMin\":5}"
    "]}";

static const char *SUMMARY_JSON =
    "{\"schema\":1,\"generatedAt\":\"2026-12-03T12:00:00Z\",\"timezone\":\"America/Sao_Paulo\","
    "\"followups\":{\"pendingToday\":2,\"overdue\":1,\"nextTimedReturnAt\":null},"
    "\"radar\":{\"critical\":0,\"warning\":0,\"watch\":0}}";

http_sess_t *http_sess_open(void)
{
    return calloc(1, sizeof(struct http_sess));
}

void http_sess_close(http_sess_t *sess)
{
    free(sess);
}

int http_request_psram_ex(const char *url, esp_http_client_method_t method,
                          const char *bearer, const char *ctype,
                          const char *body, int body_len,
                          int timeout_ms, char **out_buf, size_t max_buf,
                          const char *if_none_match, char *out_etag, size_t out_etag_n,
                          http_sess_t *sess)
{
    (void)bearer;
    (void)ctype;
    (void)body_len;
    (void)timeout_ms;
    (void)max_buf;
    (void)sess;
    if (out_etag && out_etag_n) out_etag[0] = '\0';
    snprintf(g_last_url, sizeof g_last_url, "%s", url);
    if (body) snprintf(g_last_body, sizeof g_last_body, "%s", body);
    else g_last_body[0] = 0;

    if (method == HTTP_METHOD_POST) {
        g_post_calls++;
        if (out_buf) *out_buf = strdup("{\"ok\":true}");
        return g_next_post_status;
    }
    if (strstr(url, "/api/device/summary")) {
        g_poll_cycles++;
        if (g_use_jmp && g_max_poll_cycles > 0 && g_poll_cycles > g_max_poll_cycles) {
            longjmp(g_jmp, 1);
        }
        if (g_on_poll_cycle) g_on_poll_cycle(g_poll_cycles);
        if (out_buf) *out_buf = strdup(SUMMARY_JSON);
        return 200;
    }
    if (strstr(url, "/api/device/tasks")) {
        g_get_tasks_calls++;
        if (if_none_match) snprintf(g_last_if_none_match, sizeof g_last_if_none_match, "%s", if_none_match);
        else g_last_if_none_match[0] = '\0';
        if (g_on_get_tasks) g_on_get_tasks(url);
        if (g_next_tasks_status == 304) {
            if (out_buf) *out_buf = NULL;
            return 304;
        }
        if (out_etag && out_etag_n && g_next_tasks_etag) {
            snprintf(out_etag, out_etag_n, "%s", g_next_tasks_etag);
        }
        if (out_buf) {
            const char *src = g_next_tasks_body
                                  ? g_next_tasks_body
                                  : (strstr(url, "offset=20") ? TASKS_V2_PAGE1 : TASKS_V2_PAGE0);
            *out_buf = strdup(src);
        }
        return g_next_tasks_status;
    }
    if (strstr(url, "/api/device/agenda") || strstr(url, "/api/device/messages/")) {
        if (out_buf) *out_buf = strdup("{}");
        return 404;
    }
    if (out_buf) *out_buf = NULL;
    return 404;
}

int http_request_psram(const char *url, esp_http_client_method_t method,
                       const char *bearer, const char *ctype,
                       const char *body, int body_len,
                       int timeout_ms, char **out_buf, size_t max_buf)
{
    return http_request_psram_ex(url, method, bearer, ctype, body, body_len, timeout_ms,
                                 out_buf, max_buf, NULL, NULL, 0, NULL);
}

static void run_last_tx(void)
{
    assert(g_spawned_n > 0);
    spawned_task_t t = g_spawned[--g_spawned_n];
    t.fn(t.arg);
}

static void confirm_post_on_page1(const char *url)
{
    if (!strstr(url, "offset=20")) return;
    g_on_get_tasks = NULL;
    g_next_post_status = 200;
    orbit_tarefa_concluir(101);
    assert(orbit_tarefa_envio() == ORBIT_TAREFA_ENVIANDO);
    run_last_tx();
    assert(orbit_tarefa_envio() == ORBIT_TAREFA_CONFIRMADA);
}

static void confirm_post_on_page0(const char *url)
{
    if (!strstr(url, "offset=0")) return;
    g_on_get_tasks = NULL;
    g_next_post_status = 200;
    orbit_tarefa_concluir(101);
    assert(orbit_tarefa_envio() == ORBIT_TAREFA_ENVIANDO);
    run_last_tx();
    assert(orbit_tarefa_envio() == ORBIT_TAREFA_CONFIRMADA);
}

static void confirm_post_201_during_304(const char *url)
{
    (void)url;
    g_on_get_tasks = NULL;
    g_next_post_status = 201;
    orbit_tarefa_concluir(101);
    assert(orbit_tarefa_envio() == ORBIT_TAREFA_ENVIANDO);
    run_last_tx();
    assert(orbit_tarefa_envio() == ORBIT_TAREFA_CONFIRMADA);
}

static void assert_no_if_none_match(const char *url)
{
    (void)url;
    assert(g_last_if_none_match[0] == '\0');
}

static void assert_etag_v2_sent(const char *url)
{
    (void)url;
    assert(strcmp(g_last_if_none_match, "\"etag-v2\"") == 0);
}

static void on_etag_cycle(int cycle)
{
    if (cycle == 1) {
        g_next_tasks_status = 200;
        g_next_tasks_body = TASKS_V2_SINGLE;
        g_next_tasks_etag = "\"etag-v1\"";
        g_on_get_tasks = NULL;
    } else if (cycle == 2) {
        // Simula GET com If-None-Match="etag-v1" enquanto um POST 201 confirma 101 feita e o GET recebe 304 antigo.
        assert(orbit_tarefas_obter(NULL, NULL) != ORBIT_NUNCA);
        g_next_tasks_status = 304;
        g_next_tasks_body = NULL;
        g_next_tasks_etag = NULL;
        g_on_get_tasks = confirm_post_201_during_304;
    } else if (cycle == 3) {
        // Após 304 com revisão alterada, ETag deve ter sido limpo; GET volta a 200 com estado atualizado.
        g_next_tasks_status = 200;
        g_next_tasks_body = TASKS_V2_SINGLE_101_DONE;
        g_next_tasks_etag = "\"etag-v2\"";
        g_on_get_tasks = assert_no_if_none_match;
    } else if (cycle == 4) {
        // Próximo GET envia If-None-Match="etag-v2" e recebe 304 normal sem reverter nada.
        g_next_tasks_status = 304;
        g_next_tasks_body = NULL;
        g_next_tasks_etag = NULL;
        g_on_get_tasks = assert_etag_v2_sent;
    }
}

int main(void)
{
    orbit_tarefas_t *ot = orbit_tarefas_novo();
    assert(ot != NULL);

    // 1. Ausência de URL: falha imediata, sem criar tarefa nem sincronizar alarmes
    assert(orbit_tarefas_injetar(TASKS_V2_SINGLE));
    int syncs_init = g_alarms_sync_calls;
    assert(orbit_tarefa_envio() == ORBIT_TAREFA_SEM_ACAO);
    orbit_tarefa_concluir(101);
    assert(orbit_tarefa_envio() == ORBIT_TAREFA_NAO_CONFIRMADA);
    assert(g_tasks_created == 0);
    assert(g_alarms_sync_calls == syncs_init);
    assert(orbit_tarefas_obter(ot, NULL) == ORBIT_ATUAL);
    assert(ot->n == 2 && ot->t[0].feita == false);
    printf("OK 1: ausencia de URL\n");

    // Configurar URL
    orbit_definir_acesso("http://127.0.0.1:8790", "orbd_test");

    // 2. Falha ao criar tarefa (xTaskCreate falha)
    g_fail_task_create = true;
    orbit_tarefa_concluir(101);
    assert(orbit_tarefa_envio() == ORBIT_TAREFA_NAO_CONFIRMADA);
    assert(g_alarms_sync_calls == syncs_init);
    assert(orbit_tarefas_obter(ot, NULL) == ORBIT_ATUAL);
    assert(ot->t[0].feita == false);
    g_fail_task_create = false;
    printf("OK 2: falha ao criar tarefa\n");

    // 3. Ação pendente + toque repetido + timeout (-1) sem retry em dobro
    g_next_post_status = -1;
    orbit_tarefa_concluir(101);
    assert(orbit_tarefa_envio() == ORBIT_TAREFA_ENVIANDO);
    assert(g_spawned_n == 1);
    assert(g_alarms_sync_calls == syncs_init);
    assert(orbit_tarefas_obter(ot, NULL) == ORBIT_ATUAL);
    assert(ot->t[0].feita == false);
    // Toque repetido durante envio
    orbit_tarefa_concluir(101);
    orbit_tarefa_adiar(102, true, NULL);
    assert(g_spawned_n == 1);
    // Executa envio -> timeout: exatamente 1 POST, sem fila de reenvio automático
    run_last_tx();
    assert(g_post_calls == 1);
    assert(g_spawned_n == 0);
    assert(g_alarms_sync_calls == syncs_init);
    assert(orbit_tarefa_envio() == ORBIT_TAREFA_NAO_CONFIRMADA);
    assert(orbit_tarefas_obter(ot, NULL) == ORBIT_ATUAL);
    assert(ot->n == 2 && ot->t[0].feita == false);
    printf("OK 3: acao pendente, toque repetido e timeout sem reenvio automatico\n");

    // 4. HTTP 503 -> não confirmada, lista mantida, sem retry
    g_next_post_status = 503;
    orbit_tarefa_concluir(101);
    assert(orbit_tarefa_envio() == ORBIT_TAREFA_ENVIANDO);
    run_last_tx();
    assert(g_post_calls == 2);
    assert(g_spawned_n == 0);
    assert(g_alarms_sync_calls == syncs_init);
    assert(orbit_tarefa_envio() == ORBIT_TAREFA_NAO_CONFIRMADA);
    assert(orbit_tarefas_obter(ot, NULL) == ORBIT_ATUAL);
    assert(ot->n == 2 && ot->t[0].feita == false);
    printf("OK 4: HTTP 503\n");

    // 5a. Concluir com HTTP 200 -> confirmada, marcada feita e alarmes sincronizados
    g_next_post_status = 200;
    uint32_t v0 = orbit_versao();
    orbit_tarefa_concluir(102);
    assert(orbit_versao() > v0);
    run_last_tx();
    assert(strcmp(g_last_url, "http://127.0.0.1:8790/api/device/tasks/102/done") == 0);
    assert(strcmp(g_last_body, "{}") == 0);
    assert(orbit_tarefa_envio() == ORBIT_TAREFA_CONFIRMADA);
    assert(g_alarms_sync_calls == syncs_init + 1);
    assert(g_alarms_last_count == 0); // 102 tinha alarme 13:45, agora concluida sai dos alarmes
    assert(orbit_tarefas_obter(ot, NULL) == ORBIT_ATUAL);
    assert(ot->n == 2 && ot->t[1].id == 102 && ot->t[1].feita == true);

    // 5b. Concluir com HTTP 201 -> também aceito como sucesso confirmado
    g_next_post_status = 201;
    orbit_tarefa_concluir(101);
    run_last_tx();
    assert(orbit_tarefa_envio() == ORBIT_TAREFA_CONFIRMADA);
    assert(orbit_tarefas_obter(ot, NULL) == ORBIT_ATUAL);
    assert(ot->t[0].id == 101 && ot->t[0].feita == true);
    printf("OK 5: Concluir HTTP 200 e HTTP 201\n");

    // 6a. Adiar later_today com HTTP 200 -> confirmada, mantém tarefa em Meu Dia com novo horário e atrasada=false
    assert(orbit_tarefas_injetar(TASKS_V2_SINGLE));
    g_next_post_status = 200;
    orbit_tarefa_adiar(101, false, "16:30");
    run_last_tx();
    assert(strcmp(g_last_url, "http://127.0.0.1:8790/api/device/tasks/101/snooze") == 0);
    assert(strcmp(g_last_body, "{\"preset\":\"later_today\",\"time\":\"16:30\"}") == 0);
    assert(orbit_tarefa_envio() == ORBIT_TAREFA_CONFIRMADA);
    assert(orbit_tarefas_obter(ot, NULL) == ORBIT_ATUAL);
    assert(ot->n == 2 && ot->total == 2 && ot->t[0].id == 101);
    assert(strcmp(ot->t[0].hora, "16:30") == 0);
    assert(ot->t[0].atrasada == false);

    // 6b. Adiar tomorrow com HTTP 201 -> confirmada e removida de Meu Dia
    g_next_post_status = 201;
    orbit_tarefa_adiar(101, true, NULL);
    run_last_tx();
    assert(strcmp(g_last_body, "{\"preset\":\"tomorrow\"}") == 0);
    assert(orbit_tarefa_envio() == ORBIT_TAREFA_CONFIRMADA);
    assert(orbit_tarefas_obter(ot, NULL) == ORBIT_ATUAL);
    assert(ot->n == 1 && ot->total == 1 && ot->t[0].id == 102);
    printf("OK 6: Adiar HTTP 200/201 (later_today mantem com novo horario e tomorrow remove)\n");

    // 7a. GET v2 paginado iniciado antes de POST confirmado na página 1 não reverte mudança
    assert(orbit_tarefas_injetar(TASKS_V2_SINGLE));
    g_spawned_n = 0;
    g_get_tasks_calls = 0;
    g_next_tasks_status = 200;
    g_next_tasks_body = NULL;
    g_next_tasks_etag = NULL;
    orbit_iniciar();
    assert(g_spawned_n == 1);
    spawned_task_t poll_task = g_spawned[--g_spawned_n];
    g_on_get_tasks = confirm_post_on_page1;
    g_poll_cycles = 0;
    g_max_poll_cycles = 1;
    g_on_poll_cycle = NULL;
    g_use_jmp = true;
    if (setjmp(g_jmp) == 0) {
        poll_task.fn(poll_task.arg);
    }
    g_use_jmp = false;
    assert(g_get_tasks_calls == 2);
    assert(orbit_tarefas_obter(ot, NULL) == ORBIT_ATUAL);
    assert(ot->n == 2 && ot->t[0].id == 101 && ot->t[0].feita == true);

    // 7b. GET v2 paginado interrompido quando POST é confirmado na página 0
    assert(orbit_tarefas_injetar(TASKS_V2_SINGLE));
    g_get_tasks_calls = 0;
    g_on_get_tasks = confirm_post_on_page0;
    g_poll_cycles = 0;
    g_max_poll_cycles = 1;
    g_use_jmp = true;
    if (setjmp(g_jmp) == 0) {
        poll_task.fn(poll_task.arg);
    }
    g_use_jmp = false;
    assert(g_get_tasks_calls == 1);
    assert(orbit_tarefas_obter(ot, NULL) == ORBIT_ATUAL);
    assert(ot->n == 2 && ot->t[0].id == 101 && ot->t[0].feita == true);
    printf("OK 7: GET antigo (v2 paginado) nao reverte mudanca\n");

    // 8. ETag / 304 não reverte tarefa confirmada (201), limpa ETag obsoleto e mantém estado em 304 normal
    g_get_tasks_calls = 0;
    g_poll_cycles = 0;
    g_max_poll_cycles = 4;
    g_on_poll_cycle = on_etag_cycle;
    g_use_jmp = true;
    if (setjmp(g_jmp) == 0) {
        poll_task.fn(poll_task.arg);
    }
    g_use_jmp = false;
    g_on_poll_cycle = NULL;
    assert(g_get_tasks_calls == 4);
    assert(strcmp(g_last_if_none_match, "\"etag-v2\"") == 0);
    assert(orbit_tarefas_obter(ot, NULL) == ORBIT_ATUAL);
    assert(ot->n == 2 && ot->t[0].id == 101 && ot->t[0].feita == true);
    printf("OK 8: ETag/304 nao reverte confirmacao 201 e invalida ETag obsoleto\n");

    // 9. Fila de mensagens (9b8c8c9) coexistindo sem gerar envio extra de tarefas
    int posts_antes = g_post_calls;
    assert(orbit_mensagens_injetar(MSG_QUEUE_JSON));
    assert(orbit_mensagens_qtd() == 2);
    assert(g_post_calls == posts_antes);
    printf("OK 9: fila de mensagens do 9b8c8c9 intacta e sem POST extra\n");

    free(ot);
    printf("ALL C CORE CHECKS PASSED\n");
    return 0;
}
