#include "orbit.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "http_util.h"
#include "nvs.h"
#include "persist.h"
#include "sdkconfig.h"

static const char *TAG = "orbit";

#define MAX_BYTES 1024
#define MAX_CONTAGEM 9999
#define CACHE "cache-orbit"

static SemaphoreHandle_t s_lock;
static orbit_resumo_t s_resumo;
static bool s_tem;
static time_t s_recebido_em;
static int64_t s_recebido_us;
static char s_url[160], s_chave[96];

// ---------- leitura estrita do contrato ----------

static bool dentro(const cJSON *obj, const char *const *permitidos)
{
    for (const cJSON *c = obj->child; c; c = c->next) {
        bool achou = false;
        for (const char *const *p = permitidos; *p; p++) achou |= c->string && !strcmp(c->string, *p);
        if (!achou) return false;
    }
    return true;
}

static bool contagem(const cJSON *grupo, const char *campo, int *saida)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(grupo, campo);
    if (!v) { *saida = ORBIT_AUSENTE; return true; }
    if (!cJSON_IsNumber(v)) return false;
    double d = v->valuedouble;
    if (d < 0 || d > MAX_CONTAGEM || d != (double)(int)d) return false;
    *saida = (int)d;
    return true;
}

// ISO 8601 UTC "AAAA-MM-DDTHH:MM:SSZ" -> time_t. false se o formato não bater.
static bool horario_z(const char *s, time_t *saida)
{
    int a, me, d, h, mi, se;
    if (!s || strlen(s) != 20 || s[19] != 'Z' || s[10] != 'T') return false;
    if (sscanf(s, "%4d-%2d-%2dT%2d:%2d:%2dZ", &a, &me, &d, &h, &mi, &se) != 6) return false;
    if (me < 1 || me > 12 || d < 1 || d > 31 || h > 23 || mi > 59 || se > 60) return false;
    // dias desde 1970 (algoritmo de Howard Hinnant)
    int ano = a - (me <= 2);
    int era = (ano >= 0 ? ano : ano - 399) / 400;
    unsigned yoe = (unsigned)(ano - era * 400);
    unsigned doy = (unsigned)((153 * (me + (me > 2 ? -3 : 9)) + 2) / 5 + d - 1);
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    long long dias = (long long)era * 146097 + (long long)doe - 719468;
    *saida = (time_t)(dias * 86400 + h * 3600 + mi * 60 + se);
    return true;
}

// Campo de horário: ausente = não informado; null = informado, sem horário.
static bool horario_campo(const cJSON *obj, const char *campo, time_t *t, bool *ok)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(obj, campo);
    *t = 0; *ok = false;
    if (!v) return true;
    if (cJSON_IsNull(v)) { *ok = true; return true; }
    if (!cJSON_IsString(v) || !horario_z(v->valuestring, t)) return false;
    *ok = true;
    return true;
}

bool orbit_ler(const char *json, orbit_resumo_t *r)
{
    if (!json || strlen(json) > MAX_BYTES) return false;
    cJSON *j = cJSON_Parse(json);
    bool ok = false;
    if (!cJSON_IsObject(j)) goto fim;
    static const char *const raiz[] = {"schema", "generatedAt", "timezone", "nextAppointmentAt", "followups",
                                       "conversations", "drafts", "radar", "health", NULL};
    if (!dentro(j, raiz)) goto fim;
    const cJSON *schema = cJSON_GetObjectItemCaseSensitive(j, "schema");
    if (!cJSON_IsNumber(schema) || schema->valuedouble != 1) goto fim;
    const cJSON *tz = cJSON_GetObjectItemCaseSensitive(j, "timezone");
    if (!cJSON_IsString(tz) || strlen(tz->valuestring) > 40) goto fim;

    *r = (orbit_resumo_t){0};
    const cJSON *g = cJSON_GetObjectItemCaseSensitive(j, "generatedAt");
    if (!cJSON_IsString(g) || !horario_z(g->valuestring, &r->gerado)) goto fim;
    r->pend_hoje = r->atrasados = r->sem_resposta = r->rascunhos = ORBIT_AUSENTE;
    r->radar_critico = r->radar_atencao = r->radar_observar = ORBIT_AUSENTE;
    r->automacoes_falhas = r->envios_falhas = ORBIT_AUSENTE;
    if (!horario_campo(j, "nextAppointmentAt", &r->prox_compromisso, &r->prox_compromisso_ok)) goto fim;

    const cJSON *gp;
    if ((gp = cJSON_GetObjectItemCaseSensitive(j, "followups"))) {
        static const char *const p[] = {"pendingToday", "overdue", "nextTimedReturnAt", NULL};
        if (!cJSON_IsObject(gp) || !dentro(gp, p) || !contagem(gp, "pendingToday", &r->pend_hoje) ||
            !contagem(gp, "overdue", &r->atrasados) ||
            !horario_campo(gp, "nextTimedReturnAt", &r->prox_retorno, &r->prox_retorno_ok)) goto fim;
    }
    if ((gp = cJSON_GetObjectItemCaseSensitive(j, "conversations"))) {
        static const char *const p[] = {"awaitingReply", NULL};
        if (!cJSON_IsObject(gp) || !dentro(gp, p) || !contagem(gp, "awaitingReply", &r->sem_resposta)) goto fim;
    }
    if ((gp = cJSON_GetObjectItemCaseSensitive(j, "drafts"))) {
        static const char *const p[] = {"awaitingApproval", NULL};
        if (!cJSON_IsObject(gp) || !dentro(gp, p) || !contagem(gp, "awaitingApproval", &r->rascunhos)) goto fim;
    }
    if ((gp = cJSON_GetObjectItemCaseSensitive(j, "radar"))) {
        static const char *const p[] = {"critical", "warning", "watch", NULL};
        if (!cJSON_IsObject(gp) || !dentro(gp, p) || !contagem(gp, "critical", &r->radar_critico) ||
            !contagem(gp, "warning", &r->radar_atencao) || !contagem(gp, "watch", &r->radar_observar)) goto fim;
    }
    if ((gp = cJSON_GetObjectItemCaseSensitive(j, "health"))) {
        static const char *const p[] = {"automationsFailed", "scheduledSendsFailed", NULL};
        if (!cJSON_IsObject(gp) || !dentro(gp, p) || !contagem(gp, "automationsFailed", &r->automacoes_falhas) ||
            !contagem(gp, "scheduledSendsFailed", &r->envios_falhas)) goto fim;
    }
    ok = true;
fim:
    cJSON_Delete(j);
    return ok;
}

// ---------- estado e cache ----------

static void guardar(const orbit_resumo_t *r, bool persistir, const char *json)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_resumo = *r;
    s_tem = true;
    s_recebido_em = time(NULL);
    s_recebido_us = esp_timer_get_time();
    xSemaphoreGive(s_lock);
    if (persistir && json) persist_save(CACHE, json);
}

static void garantir_lock(void)
{
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
}

orbit_estado_t orbit_obter(orbit_resumo_t *saida, time_t *recebido_em)
{
    garantir_lock();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    orbit_estado_t e = ORBIT_NUNCA;
    if (s_tem) {
        if (saida) *saida = s_resumo;
        if (recebido_em) *recebido_em = s_recebido_em;
        int64_t idade_s = (esp_timer_get_time() - s_recebido_us) / 1000000;
        e = idade_s > ORBIT_VALIDADE_S ? ORBIT_DESATUALIZADO : ORBIT_ATUAL;
    }
    xSemaphoreGive(s_lock);
    return e;
}

bool orbit_injetar(const char *json)
{
    garantir_lock();
    orbit_resumo_t r;
    if (!orbit_ler(json, &r)) return false;
    guardar(&r, false, NULL);
    return true;
}

void orbit_esquecer(void)
{
    garantir_lock();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_tem = false;
    xSemaphoreGive(s_lock);
}

// ---------- consulta pela rede local ----------

void orbit_definir_acesso(const char *url, const char *chave)
{
    garantir_lock();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (url) snprintf(s_url, sizeof s_url, "%s", url);
    if (chave) snprintf(s_chave, sizeof s_chave, "%s", chave);
    xSemaphoreGive(s_lock);
    nvs_handle_t h;
    if (nvs_open("orbit", NVS_READWRITE, &h) == ESP_OK) {
        if (url) nvs_set_str(h, "url", url);
        if (chave) nvs_set_str(h, "key", chave);
        nvs_commit(h);
        nvs_close(h);
    }
}

static void tarefa(void *arg)
{
    (void)arg;
    int espera_s = 45;
    for (;;) {
        char url[160], chave[96];
        xSemaphoreTake(s_lock, portMAX_DELAY);
        snprintf(url, sizeof url, "%s", s_url);
        snprintf(chave, sizeof chave, "%s", s_chave);
        xSemaphoreGive(s_lock);
        if (!url[0]) {
            vTaskDelay(pdMS_TO_TICKS(5000));
            continue;
        }
        char *resp = NULL;
        int st = http_request_psram(url, HTTP_METHOD_GET, chave, NULL, NULL, 0, 2500, &resp, MAX_BYTES + 1);
        orbit_resumo_t r;
        if (st == 200 && resp && orbit_ler(resp, &r)) {
            guardar(&r, true, resp);
            espera_s = 45;
        } else {
            // Falha ou payload recusado: o último resumo continua valendo até envelhecer; nada vira zero.
            ESP_LOGW(TAG, "consulta falhou (http %d)", st);
            espera_s = espera_s < 120 ? espera_s * 2 : 120;
        }
        free(resp);
        vTaskDelay(pdMS_TO_TICKS(espera_s * 1000));
    }
}

void orbit_iniciar(void)
{
    garantir_lock();
    char *cache = persist_load(CACHE, MAX_BYTES + 1, NULL);
    orbit_resumo_t r;
    if (cache && orbit_ler(cache, &r)) {
        // O cache mostra "Desatualizado" até a primeira consulta bem-sucedida.
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_resumo = r;
        s_tem = true;
        s_recebido_em = (time_t)r.gerado;
        s_recebido_us = esp_timer_get_time() - (int64_t)(ORBIT_VALIDADE_S + 1) * 1000000;
        xSemaphoreGive(s_lock);
    }
    free(cache);
    nvs_handle_t h;
    if (nvs_open("orbit", NVS_READONLY, &h) == ESP_OK) {
        size_t n = sizeof s_url;
        nvs_get_str(h, "url", s_url, &n);
        n = sizeof s_chave;
        nvs_get_str(h, "key", s_chave, &n);
        nvs_close(h);
    }
    xTaskCreate(tarefa, "orbit", 6144, NULL, 3, NULL);
}
