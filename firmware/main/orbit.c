#include "orbit.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "audio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "http_util.h"
#include "net.h"
#include "nvs.h"
#include "persist.h"
#include "sdkconfig.h"

static const char *TAG = "orbit";

#define MAX_BYTES 1024
#define MAX_CONTAGEM 9999
#define MAX_ESPERA_MIN 129600  // v1.1: 90 dias
#define CACHE "cache-orbit"

static SemaphoreHandle_t s_lock;
static orbit_resumo_t s_resumo;
static bool s_tem;
static time_t s_recebido_em;
static int64_t s_recebido_us;
static char s_url[160], s_chave[96];  // s_url é a base: as rotas /api/device/* saem dela
static orbit_tarefas_t s_tarefas;
static bool s_tem_tarefas;
static time_t s_tarefas_em;
static int64_t s_tarefas_us;
#define MAX_TAREFAS_BYTES 2560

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

static bool contagem_ate(const cJSON *grupo, const char *campo, int *saida, int max)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(grupo, campo);
    if (!v) { *saida = ORBIT_AUSENTE; return true; }
    if (!cJSON_IsNumber(v)) return false;
    double d = v->valuedouble;
    if (d < 0 || d > max || d != (double)(int)d) return false;
    *saida = (int)d;
    return true;
}

static bool contagem(const cJSON *grupo, const char *campo, int *saida)
{
    return contagem_ate(grupo, campo, saida, MAX_CONTAGEM);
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

bool orbit_horario_z(const char *s, time_t *saida) { return horario_z(s, saida); }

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
    r->espera_max_min = r->espera_ate1h = r->espera_1a4h = r->espera_mais4h = ORBIT_AUSENTE;
    if (!horario_campo(j, "nextAppointmentAt", &r->prox_compromisso, &r->prox_compromisso_ok)) goto fim;

    const cJSON *gp;
    if ((gp = cJSON_GetObjectItemCaseSensitive(j, "followups"))) {
        static const char *const p[] = {"pendingToday", "overdue", "nextTimedReturnAt", NULL};
        if (!cJSON_IsObject(gp) || !dentro(gp, p) || !contagem(gp, "pendingToday", &r->pend_hoje) ||
            !contagem(gp, "overdue", &r->atrasados) ||
            !horario_campo(gp, "nextTimedReturnAt", &r->prox_retorno, &r->prox_retorno_ok)) goto fim;
    }
    if ((gp = cJSON_GetObjectItemCaseSensitive(j, "conversations"))) {
        // v1.1 acrescenta a espera; v1 sem esses campos continua valendo (ficam ORBIT_AUSENTE).
        static const char *const p[] = {"awaitingReply", "oldestWaitingMin", "waitingUnder1h", "waiting1to4h",
                                        "waitingOver4h", NULL};
        if (!cJSON_IsObject(gp) || !dentro(gp, p) || !contagem(gp, "awaitingReply", &r->sem_resposta) ||
            !contagem_ate(gp, "oldestWaitingMin", &r->espera_max_min, MAX_ESPERA_MIN) ||
            !contagem(gp, "waitingUnder1h", &r->espera_ate1h) || !contagem(gp, "waiting1to4h", &r->espera_1a4h) ||
            !contagem(gp, "waitingOver4h", &r->espera_mais4h)) goto fim;
        // As três faixas vêm juntas e somam awaitingReply; senão o payload inteiro é recusado.
        int faixas = (r->espera_ate1h != ORBIT_AUSENTE) + (r->espera_1a4h != ORBIT_AUSENTE) +
                     (r->espera_mais4h != ORBIT_AUSENTE);
        if (faixas != 0 && faixas != 3) goto fim;
        if (faixas == 3 && (r->sem_resposta == ORBIT_AUSENTE ||
                            r->espera_ate1h + r->espera_1a4h + r->espera_mais4h != r->sem_resposta)) goto fim;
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

static bool s_ao_vivo;  // já chegou uma leitura de verdade nesta execução (o cache do boot não conta)

// D12: bipe curto só quando "sem resposta" ou "atrasados" sobe em relação à leitura anterior.
static bool subiu(int antes, int agora)
{
    return antes != ORBIT_AUSENTE && agora != ORBIT_AUSENTE && agora > antes;
}

static void guardar(const orbit_resumo_t *r, bool persistir, const char *json)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool bipar = s_tem && s_ao_vivo &&
                 (subiu(s_resumo.sem_resposta, r->sem_resposta) || subiu(s_resumo.atrasados, r->atrasados));
    s_ao_vivo = true;
    s_resumo = *r;
    s_tem = true;
    s_recebido_em = time(NULL);
    s_recebido_us = esp_timer_get_time();
    xSemaphoreGive(s_lock);
    if (bipar) audio_beep();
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

// ---------- tarefas (orbit.tasks v1) ----------

static void copiar_hora(char *dst, const cJSON *v)
{
    dst[0] = 0;
    if (cJSON_IsString(v) && v->valuestring && strlen(v->valuestring) == 5 && v->valuestring[2] == ':') {
        memcpy(dst, v->valuestring, 5);
        dst[5] = 0;
    }
}

bool orbit_tarefas_ler(const char *json, orbit_tarefas_t *saida)
{
    if (!json || strlen(json) > MAX_TAREFAS_BYTES) return false;
    cJSON *raiz = cJSON_Parse(json);
    if (!raiz) return false;
    static const char *const raiz_ok[] = {"schema", "generatedAt", "timezone", "day", "clientTasksOpen", "items", "truncated", NULL};
    static const char *const item_ok[] = {"id", "title", "dueTime", "alarmTime", "overdue", "done", NULL};
    bool ok = cJSON_IsObject(raiz) && dentro(raiz, raiz_ok);
    const cJSON *sch = ok ? cJSON_GetObjectItemCaseSensitive(raiz, "schema") : NULL;
    ok = ok && cJSON_IsNumber(sch) && sch->valuedouble == 1;
    const cJSON *itens = ok ? cJSON_GetObjectItemCaseSensitive(raiz, "items") : NULL;
    ok = ok && cJSON_IsArray(itens) && cJSON_GetArraySize(itens) <= ORBIT_TAREFAS_MAX;
    orbit_tarefas_t r = {0};
    if (ok) ok = contagem(raiz, "clientTasksOpen", &r.com_cliente) && r.com_cliente != ORBIT_AUSENTE;
    if (ok) {
        const cJSON *it;
        cJSON_ArrayForEach(it, itens) {
            const cJSON *id = cJSON_GetObjectItemCaseSensitive(it, "id");
            const cJSON *ti = cJSON_GetObjectItemCaseSensitive(it, "title");
            const cJSON *od = cJSON_GetObjectItemCaseSensitive(it, "overdue");
            const cJSON *dn = cJSON_GetObjectItemCaseSensitive(it, "done");
            if (!cJSON_IsObject(it) || !dentro(it, item_ok) || !cJSON_IsNumber(id) || id->valuedouble < 1 ||
                !cJSON_IsString(ti) || !cJSON_IsBool(od) || !cJSON_IsBool(dn)) { ok = false; break; }
            orbit_tarefa_t *t = &r.t[r.n++];
            t->id = (uint32_t)id->valuedouble;
            snprintf(t->titulo, sizeof t->titulo, "%s", ti->valuestring);
            copiar_hora(t->hora, cJSON_GetObjectItemCaseSensitive(it, "dueTime"));
            copiar_hora(t->alarme, cJSON_GetObjectItemCaseSensitive(it, "alarmTime"));
            t->atrasada = cJSON_IsTrue(od);
            t->feita = cJSON_IsTrue(dn);
        }
    }
    cJSON_Delete(raiz);
    if (ok && saida) *saida = r;
    return ok;
}

static void guardar_tarefas(const orbit_tarefas_t *r)
{
    garantir_lock();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_tarefas = *r;
    s_tem_tarefas = true;
    s_tarefas_em = time(NULL);
    s_tarefas_us = esp_timer_get_time();
    xSemaphoreGive(s_lock);
}

bool orbit_tarefas_injetar(const char *json)
{
    orbit_tarefas_t r;
    if (!orbit_tarefas_ler(json, &r)) return false;
    guardar_tarefas(&r);
    return true;
}

orbit_estado_t orbit_tarefas_obter(orbit_tarefas_t *saida, time_t *recebido_em)
{
    garantir_lock();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool tem = s_tem_tarefas;
    if (tem && saida) *saida = s_tarefas;
    if (tem && recebido_em) *recebido_em = s_tarefas_em;
    bool velho = tem && (esp_timer_get_time() - s_tarefas_us) > (int64_t)ORBIT_VALIDADE_S * 1000000;
    xSemaphoreGive(s_lock);
    return !tem ? ORBIT_NUNCA : velho ? ORBIT_DESATUALIZADO : ORBIT_ATUAL;
}

typedef struct { uint32_t id; char acao[8]; char corpo[48]; } pedido_t;

static void enviar(void *arg)
{
    pedido_t *p = arg;
    char url[220], chave[96], base[160];
    xSemaphoreTake(s_lock, portMAX_DELAY);
    snprintf(base, sizeof base, "%s", s_url);
    snprintf(chave, sizeof chave, "%s", s_chave);
    xSemaphoreGive(s_lock);
    snprintf(url, sizeof url, "%s/api/device/tasks/%u/%s", base, (unsigned)p->id, p->acao);
    char *resp = NULL;
    int st = http_request_psram(url, HTTP_METHOD_POST, chave, "application/json", p->corpo, (int)strlen(p->corpo), 3000, &resp, 256);
    if (st != 200) ESP_LOGW(TAG, "tarefa %u %s falhou (http %d)", (unsigned)p->id, p->acao, st);
    free(resp);
    free(p);
    vTaskDelete(NULL);
}

static void despachar(uint32_t id, const char *acao, const char *corpo)
{
    if (!s_url[0]) return;
    pedido_t *p = calloc(1, sizeof *p);
    if (!p) return;
    p->id = id;
    snprintf(p->acao, sizeof p->acao, "%s", acao);
    snprintf(p->corpo, sizeof p->corpo, "%s", corpo);
    if (xTaskCreate(enviar, "orbit_tx", 5120, p, 3, NULL) != pdPASS) free(p);
}

void orbit_tarefa_concluir(uint32_t id)
{
    garantir_lock();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_tarefas.n; i++)
        if (s_tarefas.t[i].id == id) s_tarefas.t[i].feita = true;
    xSemaphoreGive(s_lock);
    despachar(id, "done", "{}");
}

void orbit_tarefa_adiar(uint32_t id, bool amanha, const char *hhmm)
{
    char corpo[48];
    if (amanha || !hhmm) snprintf(corpo, sizeof corpo, "{\"preset\":\"tomorrow\"}");
    else snprintf(corpo, sizeof corpo, "{\"preset\":\"later_today\",\"time\":\"%.5s\"}", hhmm);
    garantir_lock();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_tarefas.n; i++)
        if (s_tarefas.t[i].id == id) {  // some da lista até o Orbit confirmar
            memmove(&s_tarefas.t[i], &s_tarefas.t[i + 1], (size_t)(s_tarefas.n - i - 1) * sizeof(orbit_tarefa_t));
            s_tarefas.n--;
            break;
        }
    xSemaphoreGive(s_lock);
    despachar(id, "snooze", corpo);
}

void orbit_obter_url(char *saida, size_t n)
{
    garantir_lock();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    snprintf(saida, n, "%s", s_url);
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
        if (!net_connected()) {  // sem rede não há o que consultar: espera subir e tenta logo, sem recuo
            espera_s = 45;
            vTaskDelay(pdMS_TO_TICKS(2000));
            continue;
        }
        char rota[200];
        snprintf(rota, sizeof rota, "%s/api/device/summary?v=1.1", url);
        char *resp = NULL;
        int st = http_request_psram(rota, HTTP_METHOD_GET, chave, NULL, NULL, 0, 8000, &resp, MAX_BYTES + 1);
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
        resp = NULL;
        snprintf(rota, sizeof rota, "%s/api/device/tasks", url);
        st = http_request_psram(rota, HTTP_METHOD_GET, chave, NULL, NULL, 0, 8000, &resp, MAX_TAREFAS_BYTES + 1);
        orbit_tarefas_t tr;
        if (st == 200 && resp && orbit_tarefas_ler(resp, &tr)) guardar_tarefas(&tr);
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
