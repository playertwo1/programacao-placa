#include "orbit.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "audio.h"
#include "esp_heap_caps.h"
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
static orbit_tarefas_t *s_tarefas;  // PSRAM: 40 tarefas não cabem na RAM interna estática
static bool s_tem_tarefas;
static time_t s_tarefas_em;
static int64_t s_tarefas_us;
static orbit_mensagem_t s_msg;
static bool s_tem_msg;
static time_t s_msg_em;
static int64_t s_msg_us;
static uint32_t s_versao;
#define MAX_TAREFAS_BYTES 6144  // uma página v2 de 20 tarefas com acentos
#define MAX_MENSAGEM_BYTES 1536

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
    s_versao++;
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
    s_versao++;
    xSemaphoreGive(s_lock);
}

// ---------- tarefas (orbit.tasks v1 e v2) ----------

static void *aloc(size_t n)
{
    void *p = heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : calloc(1, n);
}

orbit_tarefas_t *orbit_tarefas_novo(void) { return aloc(sizeof(orbit_tarefas_t)); }

// Copia sem partir um caractere UTF-8 ao meio.
static void copiar_utf8(char *dst, size_t n, const char *src)
{
    size_t k = strnlen(src, n - 1);
    if (k == n - 1 && src[k] && ((unsigned char)src[k] & 0xC0) == 0x80)
        while (k > 0 && ((unsigned char)src[k] & 0xC0) == 0x80) k--;
    memcpy(dst, src, k);
    dst[k] = 0;
}

static void copiar_hora(char *dst, const cJSON *v)
{
    dst[0] = 0;
    if (cJSON_IsString(v) && v->valuestring && strlen(v->valuestring) == 5 && v->valuestring[2] == ':') {
        memcpy(dst, v->valuestring, 5);
        dst[5] = 0;
    }
}

bool orbit_tarefas_ler_pagina(const char *json, orbit_tarefas_t *acc, bool *tem_mais)
{
    if (tem_mais) *tem_mais = false;
    if (!json || !acc || strlen(json) > MAX_TAREFAS_BYTES) return false;
    cJSON *raiz = cJSON_Parse(json);
    if (!raiz) return false;
    static const char *const raiz_v1[] = {"schema", "generatedAt", "timezone", "day", "clientTasksOpen", "items", "truncated", NULL};
    static const char *const raiz_v2[] = {"schema", "generatedAt", "timezone", "day", "total", "offset", "hasMore", "items", NULL};
    static const char *const item_v1[] = {"id", "title", "dueTime", "alarmTime", "overdue", "done", NULL};
    static const char *const item_v2[] = {"id", "title", "client", "dueTime", "alarmTime", "overdue", "done", NULL};
    bool ok = cJSON_IsObject(raiz);
    const cJSON *sch = ok ? cJSON_GetObjectItemCaseSensitive(raiz, "schema") : NULL;
    int versao = ok && cJSON_IsNumber(sch) ? (int)sch->valuedouble : 0;
    ok = ok && (versao == 1 || versao == 2) && sch->valuedouble == versao;
    ok = ok && dentro(raiz, versao == 2 ? raiz_v2 : raiz_v1);
    const cJSON *itens = ok ? cJSON_GetObjectItemCaseSensitive(raiz, "items") : NULL;
    int max_pagina = versao == 2 ? 20 : 12;
    ok = ok && cJSON_IsArray(itens) && cJSON_GetArraySize(itens) <= max_pagina;
    bool mais = false;
    int total = 0, com_cliente = 0;
    if (ok && versao == 1) {
        // v1 é sempre a lista inteira: começa do zero.
        ok = acc->n == 0 && contagem(raiz, "clientTasksOpen", &com_cliente) && com_cliente != ORBIT_AUSENTE;
    } else if (ok) {
        int offset = 0;
        const cJSON *hm = cJSON_GetObjectItemCaseSensitive(raiz, "hasMore");
        ok = contagem(raiz, "total", &total) && total != ORBIT_AUSENTE && contagem(raiz, "offset", &offset) &&
             offset == acc->n && cJSON_IsBool(hm) && acc->n + cJSON_GetArraySize(itens) <= ORBIT_TAREFAS_MAX;
        mais = ok && cJSON_IsTrue(hm);
    }
    int n0 = acc->n;
    if (ok) {
        const cJSON *it;
        cJSON_ArrayForEach(it, itens) {
            const cJSON *id = cJSON_GetObjectItemCaseSensitive(it, "id");
            const cJSON *ti = cJSON_GetObjectItemCaseSensitive(it, "title");
            const cJSON *cl = cJSON_GetObjectItemCaseSensitive(it, "client");
            const cJSON *od = cJSON_GetObjectItemCaseSensitive(it, "overdue");
            const cJSON *dn = cJSON_GetObjectItemCaseSensitive(it, "done");
            if (!cJSON_IsObject(it) || !dentro(it, versao == 2 ? item_v2 : item_v1) || !cJSON_IsNumber(id) ||
                id->valuedouble < 1 || !cJSON_IsString(ti) || (cl && !cJSON_IsString(cl)) || !cJSON_IsBool(od) ||
                !cJSON_IsBool(dn)) { ok = false; break; }
            orbit_tarefa_t *t = &acc->t[acc->n++];
            memset(t, 0, sizeof *t);
            t->id = (uint32_t)id->valuedouble;
            copiar_utf8(t->titulo, sizeof t->titulo, ti->valuestring);
            if (cl) copiar_utf8(t->cliente, sizeof t->cliente, cl->valuestring);
            copiar_hora(t->hora, cJSON_GetObjectItemCaseSensitive(it, "dueTime"));
            copiar_hora(t->alarme, cJSON_GetObjectItemCaseSensitive(it, "alarmTime"));
            t->atrasada = cJSON_IsTrue(od);
            t->feita = cJSON_IsTrue(dn);
        }
    }
    cJSON_Delete(raiz);
    if (!ok) {
        acc->n = n0;  // página recusada não deixa lixo na lista
        return false;
    }
    acc->v2 = versao == 2;
    acc->total = versao == 2 ? total : acc->n;
    if (versao == 1) acc->com_cliente = com_cliente;
    if (tem_mais) *tem_mais = mais;
    return true;
}

bool orbit_tarefas_ler(const char *json, orbit_tarefas_t *saida)
{
    if (!saida) return false;
    memset(saida, 0, sizeof *saida);
    return orbit_tarefas_ler_pagina(json, saida, NULL);
}

static void guardar_tarefas(const orbit_tarefas_t *r)
{
    garantir_lock();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (!s_tarefas) s_tarefas = orbit_tarefas_novo();
    if (s_tarefas) {
        *s_tarefas = *r;
        s_tem_tarefas = true;
        s_tarefas_em = time(NULL);
        s_tarefas_us = esp_timer_get_time();
        s_versao++;
    }
    xSemaphoreGive(s_lock);
}

bool orbit_tarefas_injetar(const char *json)
{
    orbit_tarefas_t *r = orbit_tarefas_novo();
    if (!r) return false;
    bool ok = orbit_tarefas_ler(json, r);
    if (ok) guardar_tarefas(r);
    free(r);
    return ok;
}

orbit_estado_t orbit_tarefas_obter(orbit_tarefas_t *saida, time_t *recebido_em)
{
    garantir_lock();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool tem = s_tem_tarefas && s_tarefas;
    if (tem && saida) *saida = *s_tarefas;
    if (tem && recebido_em) *recebido_em = s_tarefas_em;
    bool velho = tem && (esp_timer_get_time() - s_tarefas_us) > (int64_t)ORBIT_VALIDADE_S * 1000000;
    xSemaphoreGive(s_lock);
    return !tem ? ORBIT_NUNCA : velho ? ORBIT_DESATUALIZADO : ORBIT_ATUAL;
}

uint32_t orbit_versao(void)
{
    garantir_lock();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    uint32_t v = s_versao;
    xSemaphoreGive(s_lock);
    return v;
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
    if (s_tarefas)
        for (int i = 0; i < s_tarefas->n; i++)
            if (s_tarefas->t[i].id == id) s_tarefas->t[i].feita = true;
    s_versao++;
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
    if (s_tarefas)
        for (int i = 0; i < s_tarefas->n; i++)
            if (s_tarefas->t[i].id == id) {  // some da lista até o Orbit confirmar
                memmove(&s_tarefas->t[i], &s_tarefas->t[i + 1], (size_t)(s_tarefas->n - i - 1) * sizeof(orbit_tarefa_t));
                s_tarefas->n--;
                if (s_tarefas->total > 0) s_tarefas->total--;
                break;
            }
    s_versao++;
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

// ---------- última mensagem sem resposta (orbit.message v1) ----------

static bool texto_obrigatorio(const cJSON *obj, const char *campo, size_t max_bytes, char *dst, size_t n)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(obj, campo);
    if (!cJSON_IsString(v) || !v->valuestring || strlen(v->valuestring) > max_bytes) return false;
    copiar_utf8(dst, n, v->valuestring);
    return true;
}

bool orbit_mensagem_ler(const char *json, orbit_mensagem_t *saida)
{
    if (!json || strlen(json) > MAX_MENSAGEM_BYTES) return false;
    cJSON *j = cJSON_Parse(json);
    bool ok = false;
    orbit_mensagem_t m = {0};
    if (!cJSON_IsObject(j)) goto fim;
    static const char *const raiz[] = {"schema", "generatedAt", "awaitingReply", "last", NULL};
    static const char *const ult[] = {"ref", "name", "text", "waitingMin", NULL};
    if (!dentro(j, raiz)) goto fim;
    const cJSON *sch = cJSON_GetObjectItemCaseSensitive(j, "schema");
    const cJSON *g = cJSON_GetObjectItemCaseSensitive(j, "generatedAt");
    if (!cJSON_IsNumber(sch) || sch->valuedouble != 1 || !cJSON_IsString(g) || !horario_z(g->valuestring, &m.gerado)) goto fim;
    if (!contagem(j, "awaitingReply", &m.sem_resposta) || m.sem_resposta == ORBIT_AUSENTE) goto fim;
    const cJSON *l = cJSON_GetObjectItemCaseSensitive(j, "last");
    if (!l) goto fim;  // obrigatório: null quando não há conversa esperando
    if (!cJSON_IsNull(l)) {
        if (!cJSON_IsObject(l) || !dentro(l, ult)) goto fim;
        char ref[24];
        if (!texto_obrigatorio(l, "ref", 16, ref, sizeof ref) || strlen(ref) != 16) goto fim;
        for (int i = 0; i < 16; i++)
            if (!((ref[i] >= '0' && ref[i] <= '9') || (ref[i] >= 'a' && ref[i] <= 'f'))) goto fim;
        memcpy(m.ref, ref, 17);
        if (!texto_obrigatorio(l, "name", 100, m.nome, sizeof m.nome) ||
            !texto_obrigatorio(l, "text", 580, m.texto, sizeof m.texto) ||
            !contagem_ate(l, "waitingMin", &m.espera_min, MAX_ESPERA_MIN) || m.espera_min == ORBIT_AUSENTE) goto fim;
        m.tem = true;
    }
    ok = true;
fim:
    cJSON_Delete(j);
    if (ok && saida) *saida = m;
    return ok;
}

static void guardar_mensagem(const orbit_mensagem_t *m)
{
    garantir_lock();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_msg = *m;
    s_tem_msg = true;
    s_msg_em = time(NULL);
    s_msg_us = esp_timer_get_time();
    s_versao++;
    xSemaphoreGive(s_lock);
}

orbit_estado_t orbit_mensagem_obter(orbit_mensagem_t *saida, time_t *recebido_em)
{
    garantir_lock();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool tem = s_tem_msg;
    if (tem && saida) *saida = s_msg;
    if (tem && recebido_em) *recebido_em = s_msg_em;
    bool velho = tem && (esp_timer_get_time() - s_msg_us) > (int64_t)ORBIT_VALIDADE_S * 1000000;
    xSemaphoreGive(s_lock);
    return !tem ? ORBIT_NUNCA : velho ? ORBIT_DESATUALIZADO : ORBIT_ATUAL;
}

bool orbit_mensagem_injetar(const char *json)
{
    orbit_mensagem_t m;
    if (!orbit_mensagem_ler(json, &m)) return false;
    guardar_mensagem(&m);
    return true;
}

// ---------- responder pela placa ----------

typedef struct {
    orbit_resp_estado_t estado;
    uint32_t geracao;  // muda a cada geração/cancelamento: tarefas antigas percebem e saem
    char ref[17], job[17];
    char erro[8];
    char texto[ORBIT_RESP_TEXTO_MAX];
} resp_t;
static resp_t *s_resp;

static resp_t *resp_get(void)  // com o lock
{
    if (!s_resp) s_resp = aloc(sizeof *s_resp);
    return s_resp;
}

static void resp_mudar(orbit_resp_estado_t e, const char *erro)  // com o lock
{
    s_resp->estado = e;
    snprintf(s_resp->erro, sizeof s_resp->erro, "%s", erro ? erro : "");
    s_versao++;
}

static void acesso(char *base, size_t nb, char *chave, size_t nc)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    snprintf(base, nb, "%s", s_url);
    snprintf(chave, nc, "%s", s_chave);
    xSemaphoreGive(s_lock);
}

// SHA-256 mínimo (FIPS 180-4), sem depender de mbedtls: o mesmo código roda na placa e no simulador.
static uint32_t rotd(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
static void sha256_bloco(uint32_t h[8], const uint8_t *p)
{
    static const uint32_t K[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
        0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
    uint32_t w[64];
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = rotd(w[i - 15], 7) ^ rotd(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotd(w[i - 2], 17) ^ rotd(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], cc = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = hh + (rotd(e, 6) ^ rotd(e, 11) ^ rotd(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
        uint32_t t2 = (rotd(a, 2) ^ rotd(a, 13) ^ rotd(a, 22)) + ((a & b) ^ (a & cc) ^ (b & cc));
        hh = g; g = f; f = e; e = d + t1; d = cc; cc = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += cc; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

void orbit_resp_sha(const char *texto, char *sha17)
{
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    const uint8_t *m = (const uint8_t *)(texto ? texto : "");
    size_t n = strlen((const char *)m), i = 0;
    for (; i + 64 <= n; i += 64) sha256_bloco(h, m + i);
    uint8_t fim[128] = {0};
    size_t resto = n - i;
    memcpy(fim, m + i, resto);
    fim[resto] = 0x80;
    size_t total = resto + 1 + 8 <= 64 ? 64 : 128;
    uint64_t bits = (uint64_t)n * 8;
    for (int k = 0; k < 8; k++) fim[total - 1 - k] = (uint8_t)(bits >> (8 * k));
    sha256_bloco(h, fim);
    if (total == 128) sha256_bloco(h, fim + 64);
    snprintf(sha17, 17, "%08x%08x", (unsigned)h[0], (unsigned)h[1]);
}

// Lê a resposta de .../draft. Devolve o estado textual em `estado` e preenche job/texto/erro.
static bool resp_ler_json(const char *json, char *estado, size_t ne, char *job, char *erro, char *texto, size_t nt)
{
    cJSON *j = cJSON_Parse(json);
    if (!cJSON_IsObject(j)) { cJSON_Delete(j); return false; }
    const cJSON *st = cJSON_GetObjectItemCaseSensitive(j, "state");
    const cJSON *jb = cJSON_GetObjectItemCaseSensitive(j, "job");
    const cJSON *er = cJSON_GetObjectItemCaseSensitive(j, "error");
    const cJSON *tx = cJSON_GetObjectItemCaseSensitive(j, "text");
    bool ok = cJSON_IsString(st) && st->valuestring;
    if (ok) snprintf(estado, ne, "%s", st->valuestring);
    if (ok && cJSON_IsString(jb) && jb->valuestring && strlen(jb->valuestring) == 16) snprintf(job, 17, "%s", jb->valuestring);
    if (ok && cJSON_IsString(er) && er->valuestring) snprintf(erro, 8, "%s", er->valuestring);
    if (ok && cJSON_IsString(tx) && tx->valuestring && strlen(tx->valuestring) < nt) snprintf(texto, nt, "%s", tx->valuestring);
    cJSON_Delete(j);
    return ok;
}

static void resp_gerar_tarefa(void *arg)
{
    uint32_t geracao = (uint32_t)(uintptr_t)arg;
    char base[160], chave[96], ref[17], url[240];
    acesso(base, sizeof base, chave, sizeof chave);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    snprintf(ref, sizeof ref, "%s", s_resp->ref);
    xSemaphoreGive(s_lock);
    snprintf(url, sizeof url, "%s/api/device/messages/%s/draft", base, ref);
    char estado[12] = "", job[17] = "", erro[8] = "";
    char *texto = aloc(ORBIT_RESP_TEXTO_MAX);
    char *resp = NULL;
    int st = http_request_psram(url, HTTP_METHOD_POST, chave, "application/json", "{}", 2, 5000, &resp, 512);
    bool ok = texto && (st == 202 || st == 200);
    if (ok && resp) ok = resp_ler_json(resp, estado, sizeof estado, job, erro, texto, ORBIT_RESP_TEXTO_MAX);
    free(resp);
    resp = NULL;
    const char *falha = NULL;
    if (!ok || !texto) falha = st == 429 ? "ocupado" : st == 404 ? "mudou" : "rede";
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool vigente = s_resp->geracao == geracao;
    if (vigente && job[0]) snprintf(s_resp->job, sizeof s_resp->job, "%s", job);
    if (vigente && falha) resp_mudar(ORBIT_RESP_FALHOU, falha);
    xSemaphoreGive(s_lock);
    // O rascunho é gerado em segundo plano no Orbit: pergunta a cada 2 s, no máximo ~100 s.
    for (int i = 0; vigente && !falha && i < 50; i++) {
        if (!strcmp(estado, "ready") || !strcmp(estado, "failed") || !strcmp(estado, "sent") ||
            !strcmp(estado, "uncertain") || !strcmp(estado, "sending")) break;
        vTaskDelay(pdMS_TO_TICKS(2000));
        xSemaphoreTake(s_lock, portMAX_DELAY);
        vigente = s_resp->geracao == geracao;
        xSemaphoreGive(s_lock);
        if (!vigente) break;
        estado[0] = 0;
        st = http_request_psram(url, HTTP_METHOD_GET, chave, NULL, NULL, 0, 5000, &resp, ORBIT_RESP_TEXTO_MAX + 512);
        if (st == 200 && resp) resp_ler_json(resp, estado, sizeof estado, job, erro, texto, ORBIT_RESP_TEXTO_MAX);
        else if (st == 404) { snprintf(estado, sizeof estado, "failed"); snprintf(erro, sizeof erro, "mudou"); }
        free(resp);
        resp = NULL;
    }
    if (vigente) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (s_resp->geracao == geracao && s_resp->estado == ORBIT_RESP_GERANDO) {
            if (!strcmp(estado, "ready") && texto && texto[0]) {
                snprintf(s_resp->texto, sizeof s_resp->texto, "%s", texto);
                snprintf(s_resp->job, sizeof s_resp->job, "%s", job);
                resp_mudar(ORBIT_RESP_PRONTA, NULL);
            } else if (!strcmp(estado, "sent")) resp_mudar(ORBIT_RESP_ENVIADO, NULL);
            else if (!strcmp(estado, "uncertain") || !strcmp(estado, "sending")) resp_mudar(ORBIT_RESP_INCERTO, NULL);
            else resp_mudar(ORBIT_RESP_FALHOU, !strcmp(estado, "failed") && erro[0] ? erro : "tempo");
        }
        xSemaphoreGive(s_lock);
    }
    free(texto);
    vTaskDelete(NULL);
}

bool orbit_resp_gerar(const char *ref)
{
    if (!ref || strlen(ref) != 16) return false;
    garantir_lock();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    resp_t *r = resp_get();
    bool pode = r && s_url[0] && r->estado != ORBIT_RESP_GERANDO && r->estado != ORBIT_RESP_ENVIANDO;
    uint32_t geracao = 0;
    if (pode) {
        r->geracao++;
        geracao = r->geracao;
        snprintf(r->ref, sizeof r->ref, "%s", ref);
        r->job[0] = 0;
        r->texto[0] = 0;
        resp_mudar(ORBIT_RESP_GERANDO, NULL);
    }
    xSemaphoreGive(s_lock);
    if (!pode) return false;
    if (xTaskCreate(resp_gerar_tarefa, "orbit_rg", 6144, (void *)(uintptr_t)geracao, 3, NULL) != pdPASS) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        resp_mudar(ORBIT_RESP_FALHOU, "rede");
        xSemaphoreGive(s_lock);
        return false;
    }
    return true;
}

static void resp_enviar_tarefa(void *arg)
{
    uint32_t geracao = (uint32_t)(uintptr_t)arg;
    char base[160], chave[96], url[240], corpo[80], sha[17];
    acesso(base, sizeof base, chave, sizeof chave);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    snprintf(url, sizeof url, "%s/api/device/messages/%s/send", base, s_resp->ref);
    orbit_resp_sha(s_resp->texto, sha);  // o que está na tela é o que o Orbit confere antes de enviar
    snprintf(corpo, sizeof corpo, "{\"job\":\"%s\",\"sha\":\"%s\"}", s_resp->job, sha);
    xSemaphoreGive(s_lock);
    char *resp = NULL;
    // Uma única tentativa, sem repetição automática. O envio pode levar até ~45 s na ponte.
    int st = http_request_psram(url, HTTP_METHOD_POST, chave, "application/json", corpo, (int)strlen(corpo), 70000, &resp, 512);
    // "Enviado" só com `sent:true`. Sem resposta (rede, tempo) o pedido pode ter chegado: incerto.
    orbit_resp_estado_t novo = ORBIT_RESP_INCERTO;
    if (st > 0 && resp) {
        cJSON *j = cJSON_Parse(resp);
        if (cJSON_IsObject(j)) {
            const cJSON *sent = cJSON_GetObjectItemCaseSensitive(j, "sent");
            const cJSON *inc = cJSON_GetObjectItemCaseSensitive(j, "uncertain");
            if (st == 200 && cJSON_IsTrue(sent)) novo = ORBIT_RESP_ENVIADO;
            else if (cJSON_IsTrue(inc)) novo = ORBIT_RESP_INCERTO;
            else if (cJSON_IsFalse(sent)) novo = ORBIT_RESP_NAO_ENVIADO;
        }
        cJSON_Delete(j);
    }
    free(resp);
    if (novo != ORBIT_RESP_ENVIADO) ESP_LOGW(TAG, "resposta: envio sem confirmação (http %d, estado %d)", st, (int)novo);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_resp->geracao == geracao && s_resp->estado == ORBIT_RESP_ENVIANDO) resp_mudar(novo, NULL);
    xSemaphoreGive(s_lock);
    vTaskDelete(NULL);
}

bool orbit_resp_enviar(void)
{
    garantir_lock();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    resp_t *r = resp_get();
    bool pode = r && (r->estado == ORBIT_RESP_PRONTA || r->estado == ORBIT_RESP_NAO_ENVIADO) && r->job[0] && s_url[0];
    uint32_t geracao = 0;
    if (pode) {
        geracao = r->geracao;
        resp_mudar(ORBIT_RESP_ENVIANDO, NULL);  // um segundo toque aqui já não passa
    }
    xSemaphoreGive(s_lock);
    if (!pode) return false;
    if (xTaskCreate(resp_enviar_tarefa, "orbit_rs", 5120, (void *)(uintptr_t)geracao, 3, NULL) != pdPASS) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        resp_mudar(ORBIT_RESP_NAO_ENVIADO, NULL);
        xSemaphoreGive(s_lock);
        return false;
    }
    return true;
}

void orbit_resp_cancelar(void)
{
    garantir_lock();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    resp_t *r = resp_get();
    if (r && r->estado != ORBIT_RESP_ENVIANDO) {
        r->geracao++;
        r->texto[0] = 0;
        r->job[0] = 0;
        resp_mudar(ORBIT_RESP_NENHUMA, NULL);
    }
    xSemaphoreGive(s_lock);
}

orbit_resp_estado_t orbit_resp_estado(char *erro, size_t erro_n)
{
    garantir_lock();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    resp_t *r = resp_get();
    orbit_resp_estado_t e = r ? r->estado : ORBIT_RESP_NENHUMA;
    if (erro && erro_n) snprintf(erro, erro_n, "%s", r ? r->erro : "");
    xSemaphoreGive(s_lock);
    return e;
}

size_t orbit_resp_texto(char *dst, size_t n)
{
    garantir_lock();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    resp_t *r = resp_get();
    if (r && n) snprintf(dst, n, "%s", r->texto); else if (n) dst[0] = 0;
    size_t k = n ? strlen(dst) : 0;
    xSemaphoreGive(s_lock);
    return k;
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

// Busca as páginas de tarefas (v2); um Orbit antigo responde v1 e o leitor aceita.
static void consultar_tarefas(const char *url, const char *chave)
{
    orbit_tarefas_t *acc = orbit_tarefas_novo();
    if (!acc) return;
    char rota[220];
    bool ok = false;
    for (int pagina = 0; pagina < ORBIT_TAREFAS_MAX / 20; pagina++) {
        snprintf(rota, sizeof rota, "%s/api/device/tasks?v=2&offset=%d&limit=20", url, acc->n);
        char *resp = NULL;
        int st = http_request_psram(rota, HTTP_METHOD_GET, chave, NULL, NULL, 0, 8000, &resp, MAX_TAREFAS_BYTES + 1);
        bool mais = false;
        ok = st == 200 && resp && orbit_tarefas_ler_pagina(resp, acc, &mais);
        free(resp);
        if (!ok || !mais) break;
    }
    if (ok) guardar_tarefas(acc);
    free(acc);
}

static void consultar_mensagem(const char *url, const char *chave)
{
    char rota[200];
    snprintf(rota, sizeof rota, "%s/api/device/messages/last", url);
    char *resp = NULL;
    int st = http_request_psram(rota, HTTP_METHOD_GET, chave, NULL, NULL, 0, 8000, &resp, MAX_MENSAGEM_BYTES + 1);
    orbit_mensagem_t m;
    // 503 (ponte fora) ou payload recusado: a última mensagem continua até envelhecer; nunca vira "nenhuma".
    if (st == 200 && resp && orbit_mensagem_ler(resp, &m)) guardar_mensagem(&m);
    free(resp);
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
        consultar_tarefas(url, chave);
        consultar_mensagem(url, chave);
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
