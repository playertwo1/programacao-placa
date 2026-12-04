#include "orbit_int.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <arpa/inet.h>
#include <lwip/sockets.h>
#include <sys/socket.h>
#endif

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
#include "persist.h"

static const char *TAG = "orbit";

static SemaphoreHandle_t s_lock;
static orbit_resumo_t s_resumo;
static bool s_tem;
static time_t s_recebido_em;
static int64_t s_recebido_us;
static char s_url[160], s_chave[96];
static char s_mdns_ip[16], s_mdns_ssid[33];
// Rede sem endereço do Orbit salvo: endereço achado pela placa (mDNS/broadcast), só para essa rede.
static char s_url_auto[64], s_auto_ssid[33];
// Achou o Orbit num IP novo: grava na rede atual assim que o Orbit responder por ele.
static char s_fixar_ssid[33];
static int s_ultimo_http;
static char s_erro_acao[48];
static int64_t s_erro_acao_us;

typedef struct {
    char ssid[33];
    char url[160];
} perfil_rede_t;
static perfil_rede_t s_perfis[ORBIT_PERFIS_REDE];

static orbit_tarefas_t *s_tarefas;
static bool s_tem_tarefas;
static time_t s_tarefas_em;
static int64_t s_tarefas_us;
static orbit_tarefa_envio_t s_envio;
// Uma consulta GET (ou paginação v2) iniciada antes de um POST confirmado pode trazer o estado antigo.
static uint32_t s_tarefas_revisao;
static orbit_agenda_t *s_agenda;
static bool s_tem_agenda;
static time_t s_agenda_em;
static int64_t s_agenda_us;
static orbit_mensagem_t *s_msg_fila;
static int s_msg_fila_n;
static bool s_tem_msg;
static time_t s_msg_em;
static int64_t s_msg_us;
static orbit_revisao_t *s_revisao;
static bool s_tem_revisao;
static time_t s_revisao_em;
static int64_t s_revisao_us;
static uint32_t s_versao;
static volatile bool s_sinc_agora;
static bool s_ao_vivo;

void orbit_garantir_lock(void)
{
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
}

void orbit_lock(void) { xSemaphoreTake(s_lock, portMAX_DELAY); }
void orbit_unlock(void) { xSemaphoreGive(s_lock); }
void orbit_bump_versao(void) { s_versao++; }

void *orbit_aloc(size_t n)
{
    void *p = heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : calloc(1, n);
}

void orbit_copiar_utf8(char *dst, size_t n, const char *src)
{
    if (!dst || !n) return;
    if (!src) { dst[0] = 0; return; }
    size_t k = strnlen(src, n - 1);
    if (k == n - 1 && src[k] && ((unsigned char)src[k] & 0xC0) == 0x80)
        while (k > 0 && ((unsigned char)src[k] & 0xC0) == 0x80) k--;
    memcpy(dst, src, k);
    dst[k] = 0;
}

const char *orbit_url_da_rede_locked(void)
{
    bool perfis = s_perfis[0].ssid[0] || s_perfis[1].ssid[0];
    if (!perfis && s_url[0]) return s_url;
    if (!net_connected()) return "";
    char ssid[33];
    net_ssid(ssid, sizeof ssid);
    for (size_t i = 0; i < ORBIT_PERFIS_REDE; i++)
        if (s_perfis[i].ssid[0] && !strcmp(s_perfis[i].ssid, ssid)) return s_perfis[i].url;
    if (s_url_auto[0] && !strcmp(s_auto_ssid, ssid)) return s_url_auto;
    return "";
}

static void aplicar_fallback_ip(const char *orig, const char *ip, char *out, size_t n)
{
    if (!ip || !ip[0] || strncmp(orig, "http://", 7) != 0) {
        snprintf(out, n, "%s", orig);
        return;
    }
    const char *host = orig + 7;
    const char *sufixo = host + strcspn(host, ":/?#");
    snprintf(out, n, "http://%s%s", ip, sufixo);
}

// O fallback descoberto em outro Wi-Fi nunca substitui o endereço desta rede.
static bool fallback_da_rede_locked(void)
{
    char ssid[33] = "";
    if (!s_mdns_ip[0] || !net_connected()) return false;
    net_ssid(ssid, sizeof ssid);
    return ssid[0] && !strcmp(ssid, s_mdns_ssid);
}

void orbit_acesso(char *base, size_t nb, char *chave, size_t nc)
{
    orbit_lock();
    const char *orig = orbit_url_da_rede_locked();
    if (orig[0] && fallback_da_rede_locked()) aplicar_fallback_ip(orig, s_mdns_ip, base, nb);
    else snprintf(base, nb, "%s", orig);
    snprintf(chave, nc, "%s", s_chave);
    orbit_unlock();
}

static void registrar_erro_acao(const char *msg)
{
    orbit_garantir_lock();
    orbit_lock();
    snprintf(s_erro_acao, sizeof s_erro_acao, "%s", msg ? msg : "");
    s_erro_acao_us = esp_timer_get_time();
    s_versao++;
    orbit_unlock();
}

bool orbit_acao_erro(char *dst, size_t n)
{
    orbit_garantir_lock();
    orbit_lock();
    bool ativo = s_erro_acao[0] && (esp_timer_get_time() - s_erro_acao_us) < 5000000LL;
    if (!ativo) s_erro_acao[0] = 0;
    if (dst && n) snprintf(dst, n, "%s", ativo ? s_erro_acao : "");
    orbit_unlock();
    return ativo;
}

void orbit_saude_obter(orbit_saude_t *saida)
{
    if (!saida) return;
    memset(saida, 0, sizeof *saida);
    orbit_garantir_lock();
    saida->conectado_wifi = net_connected();
    if (saida->conectado_wifi) net_ssid(saida->ssid, sizeof saida->ssid);
    orbit_lock();
    const char *orig = orbit_url_da_rede_locked();
    saida->configurado = (orig[0] != '\0');
    if (orig[0] && fallback_da_rede_locked()) aplicar_fallback_ip(orig, s_mdns_ip, saida->url, sizeof saida->url);
    else snprintf(saida->url, sizeof saida->url, "%s", orig);
    saida->ultimo_http = s_ultimo_http;
    saida->atualizado_em = s_tem ? s_recebido_em : 0;
    orbit_unlock();
}

// D12: bipe curto só quando "sem resposta" ou "atrasados" sobe em relação à leitura anterior.
static bool subiu(int antes, int agora)
{
    return antes != ORBIT_AUSENTE && agora != ORBIT_AUSENTE && agora > antes;
}

static void guardar_resumo(const orbit_resumo_t *r, bool persistir, const char *json)
{
    orbit_lock();
    bool bipar = s_tem && s_ao_vivo &&
                 (subiu(s_resumo.sem_resposta, r->sem_resposta) || subiu(s_resumo.atrasados, r->atrasados));
    s_ao_vivo = true;
    s_resumo = *r;
    s_tem = true;
    s_recebido_em = time(NULL);
    s_recebido_us = esp_timer_get_time();
    s_versao++;
    orbit_unlock();
    if (bipar) audio_beep();
    if (persistir && json) persist_save(ORBIT_CACHE_KEY, json);
}

orbit_estado_t orbit_obter(orbit_resumo_t *saida, time_t *recebido_em)
{
    orbit_garantir_lock();
    orbit_lock();
    orbit_estado_t e = ORBIT_NUNCA;
    if (s_tem) {
        if (saida) *saida = s_resumo;
        if (recebido_em) *recebido_em = s_recebido_em;
        int64_t idade_s = (esp_timer_get_time() - s_recebido_us) / 1000000;
        e = idade_s > ORBIT_VALIDADE_S ? ORBIT_DESATUALIZADO : ORBIT_ATUAL;
    }
    orbit_unlock();
    return e;
}

bool orbit_injetar(const char *json)
{
    orbit_garantir_lock();
    orbit_resumo_t r;
    if (!orbit_ler(json, &r)) return false;
    guardar_resumo(&r, false, NULL);
    return true;
}

void orbit_esquecer(void)
{
    orbit_garantir_lock();
    orbit_lock();
    s_tem = false;
    s_versao++;
    orbit_unlock();
}

orbit_tarefas_t *orbit_tarefas_novo(void) { return orbit_aloc(sizeof(orbit_tarefas_t)); }

static bool parse_hhmm(const char *hm, int *out_h, int *out_m)
{
    int h = 0, m = 0;
    if (!hm || strlen(hm) != 5 || sscanf(hm, "%d:%d", &h, &m) != 2 || h < 0 || h > 23 || m < 0 || m > 59)
        return false;
    *out_h = h;
    *out_m = m;
    return true;
}

static uint32_t fnv1a_31(const char *s)
{
    uint32_t h = 2166136261u;
    for (; s && *s; s++) { h ^= (unsigned char)*s; h *= 16777619u; }
    return (h & 0x7FFFFFFFu) | 1u;
}

// Sincroniza alarmTime do Orbit (Meu Dia e Agenda) com o despertador local sem duplicar.
static void sincronizar_alarmes_orbit(void)
{
    alarm_orbit_entry_t *entries = orbit_aloc(16 * sizeof *entries);
    if (!entries) return;
    int count = 0;
    orbit_lock();
    if (s_tem_tarefas && s_tarefas) {
        for (int i = 0; i < s_tarefas->n && count < 16; i++) {
            const orbit_tarefa_t *t = &s_tarefas->t[i];
            int h = 0, m = 0;
            if (t->feita || !t->id || !t->alarme[0] || !parse_hhmm(t->alarme, &h, &m)) continue;
            alarm_orbit_entry_t *e = &entries[count++];
            e->orbit_id = t->id;
            e->hour = h;
            e->min = m;
            orbit_copiar_utf8(e->label, sizeof e->label, t->titulo);
        }
    }
    if (s_tem_agenda && s_agenda) {
        for (int i = 0; i < s_agenda->n && count < 16; i++) {
            const orbit_agenda_item_t *a = &s_agenda->itens[i];
            int h = 0, m = 0;
            if (a->em[0] || !a->alarme[0] || !parse_hhmm(a->alarme, &h, &m)) continue;  // só hoje vira alarme
            uint32_t oid = (a->tipo == ORBIT_AGENDA_FOLLOWUP && a->id_tarefa > 0)
                               ? a->id_tarefa
                               : (0x80000000u | fnv1a_31(a->id_cal[0] ? a->id_cal : a->titulo));
            bool dup = false;
            for (int k = 0; k < count; k++) if (entries[k].orbit_id == oid) { dup = true; break; }
            if (dup) continue;
            alarm_orbit_entry_t *e = &entries[count++];
            e->orbit_id = oid;
            e->hour = h;
            e->min = m;
            orbit_copiar_utf8(e->label, sizeof e->label, a->titulo);
        }
    }
    orbit_unlock();
    alarms_sync_orbit(entries, count, time(NULL));
    free(entries);
}

// Cache em flash somente com tarefas próprias (cliente vazio): regra D73 proíbe texto/nome de cliente no disco.
static void salvar_cache_tarefas_proprias(const orbit_tarefas_t *r)
{
    if (!r) return;
    cJSON *root = cJSON_CreateObject();
    if (!root) return;
    cJSON_AddNumberToObject(root, "schema", 2);
    cJSON_AddStringToObject(root, "generatedAt", "2026-01-01T00:00:00Z");
    cJSON_AddStringToObject(root, "timezone", "America/Sao_Paulo");
    cJSON_AddStringToObject(root, "day", "2026-01-01");
    cJSON_AddNumberToObject(root, "offset", 0);
    cJSON_AddBoolToObject(root, "hasMore", false);
    cJSON *arr = cJSON_AddArrayToObject(root, "items");
    int cnt = 0;
    for (int i = 0; i < r->n && cnt < 20; i++) {
        const orbit_tarefa_t *t = &r->t[i];
        if (t->cliente[0] || !t->id || t->feita) continue;
        cJSON *it = cJSON_CreateObject();
        cJSON_AddNumberToObject(it, "id", (double)t->id);
        cJSON_AddStringToObject(it, "title", t->titulo);
        if (t->hora[0]) cJSON_AddStringToObject(it, "dueTime", t->hora);
        else cJSON_AddNullToObject(it, "dueTime");
        if (t->alarme[0]) cJSON_AddStringToObject(it, "alarmTime", t->alarme);
        else cJSON_AddNullToObject(it, "alarmTime");
        cJSON_AddBoolToObject(it, "overdue", t->atrasada);
        cJSON_AddBoolToObject(it, "done", false);
        cJSON_AddItemToArray(arr, it);
        cnt++;
    }
    cJSON_AddNumberToObject(root, "total", cnt);
    char *json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (json) {
        if (strlen(json) <= ORBIT_MAX_TAREFAS_BYTES) persist_save(ORBIT_CACHE_TAREFAS_KEY, json);
        cJSON_free(json);
    }
}

static void guardar_tarefas(const orbit_tarefas_t *r, bool persistir, const uint32_t *revisao)
{
    bool gravou = false;
    orbit_garantir_lock();
    orbit_lock();
    if (!revisao || *revisao == s_tarefas_revisao) {
        if (!s_tarefas) s_tarefas = orbit_tarefas_novo();
        if (s_tarefas) {
            *s_tarefas = *r;
            s_tem_tarefas = true;
            s_tarefas_em = time(NULL);
            s_tarefas_us = esp_timer_get_time();
            s_versao++;
            gravou = true;
        }
    }
    orbit_unlock();
    if (gravou) {
        sincronizar_alarmes_orbit();
        if (persistir) salvar_cache_tarefas_proprias(r);
    }
}

bool orbit_tarefas_injetar(const char *json)
{
    orbit_tarefas_t *r = orbit_tarefas_novo();
    if (!r) return false;
    bool ok = orbit_tarefas_ler(json, r);
    if (ok) guardar_tarefas(r, false, NULL);
    free(r);
    return ok;
}

orbit_estado_t orbit_tarefas_obter(orbit_tarefas_t *saida, time_t *recebido_em)
{
    orbit_garantir_lock();
    orbit_lock();
    bool tem = s_tem_tarefas && s_tarefas;
    if (tem && saida) *saida = *s_tarefas;
    if (tem && recebido_em) *recebido_em = s_tarefas_em;
    bool velho = tem && (esp_timer_get_time() - s_tarefas_us) > (int64_t)ORBIT_VALIDADE_S * 1000000;
    orbit_unlock();
    return !tem ? ORBIT_NUNCA : velho ? ORBIT_DESATUALIZADO : ORBIT_ATUAL;
}

orbit_agenda_t *orbit_agenda_novo(void) { return orbit_aloc(sizeof(orbit_agenda_t)); }

static void guardar_agenda(const orbit_agenda_t *ag)
{
    orbit_garantir_lock();
    orbit_lock();
    if (!s_agenda) s_agenda = orbit_agenda_novo();
    if (s_agenda) {
        *s_agenda = *ag;
        s_tem_agenda = true;
        s_agenda_em = time(NULL);
        s_agenda_us = esp_timer_get_time();
        s_versao++;
    }
    orbit_unlock();
    sincronizar_alarmes_orbit();
}

bool orbit_agenda_injetar(const char *json)
{
    orbit_agenda_t *ag = orbit_agenda_novo();
    if (!ag) return false;
    bool ok = orbit_agenda_ler(json, ag);
    if (ok) guardar_agenda(ag);
    free(ag);
    return ok;
}

orbit_estado_t orbit_agenda_obter(orbit_agenda_t *saida, time_t *recebido_em)
{
    orbit_garantir_lock();
    orbit_lock();
    bool tem = s_tem_agenda && s_agenda;
    if (tem && saida) *saida = *s_agenda;
    if (tem && recebido_em) *recebido_em = s_agenda_em;
    bool velho = tem && (esp_timer_get_time() - s_agenda_us) > (int64_t)ORBIT_VALIDADE_S * 1000000;
    orbit_unlock();
    return !tem ? ORBIT_NUNCA : velho ? ORBIT_DESATUALIZADO : ORBIT_ATUAL;
}

bool orbit_agenda_primeiro(orbit_agenda_item_t *saida, bool *cal_ok, int *total, time_t now)
{
    orbit_garantir_lock();
    char now_hhmm[6];
    struct tm tm_;
    localtime_r(&now, &tm_);
    snprintf(now_hhmm, sizeof now_hhmm, "%02d:%02d", tm_.tm_hour, tm_.tm_min);
    orbit_lock();
    bool tem = s_tem_agenda && s_agenda;
    if (cal_ok) *cal_ok = tem && s_agenda->calendario_ok;
    // v2 traz atrasados e próximos dias: aqui só contam os de hoje (`em` vazio).
    const orbit_agenda_item_t *primeiro = NULL, *proximo = NULL;
    int hoje = 0;
    for (int i = 0; tem && i < s_agenda->n; i++) {
        const orbit_agenda_item_t *a = &s_agenda->itens[i];
        if (a->em[0]) continue;
        hoje++;
        if (!primeiro) primeiro = a;
        if (!proximo && a->hora[0] && strcmp(a->hora, now_hhmm) >= 0) proximo = a;
    }
    if (total) *total = hoje;
    bool ok = primeiro != NULL;
    if (ok && saida) *saida = proximo ? *proximo : *primeiro;
    orbit_unlock();
    return ok;
}

static orbit_mensagem_t *msg_fila_get(void)  // com lock
{
    if (!s_msg_fila) s_msg_fila = orbit_aloc(ORBIT_MSG_FILA_MAX * sizeof *s_msg_fila);
    return s_msg_fila;
}

static void guardar_mensagens(const orbit_mensagem_t *items, int n, int sem_resposta, time_t gerado)
{
    orbit_garantir_lock();
    orbit_lock();
    orbit_mensagem_t *f = msg_fila_get();
    if (f) {
        memset(f, 0, ORBIT_MSG_FILA_MAX * sizeof *f);
        if (n > 0 && items) {
            int k = n > ORBIT_MSG_FILA_MAX ? ORBIT_MSG_FILA_MAX : n;
            memcpy(f, items, (size_t)k * sizeof *f);
            s_msg_fila_n = k;
        } else {
            f[0].tem = false;
            f[0].sem_resposta = sem_resposta;
            f[0].gerado = gerado;
            s_msg_fila_n = 0;
        }
        s_tem_msg = true;
        s_msg_em = time(NULL);
        s_msg_us = esp_timer_get_time();
        s_versao++;
    }
    orbit_unlock();
}

static void guardar_mensagem(const orbit_mensagem_t *m)
{
    guardar_mensagens(m, (m && m->tem) ? 1 : 0, m ? m->sem_resposta : 0, m ? m->gerado : 0);
}

int orbit_mensagens_qtd(void)
{
    orbit_garantir_lock();
    orbit_lock();
    int n = (s_tem_msg && s_msg_fila) ? s_msg_fila_n : 0;
    orbit_unlock();
    return n;
}

orbit_estado_t orbit_mensagem_obter_idx(int idx, orbit_mensagem_t *saida, time_t *recebido_em)
{
    orbit_garantir_lock();
    orbit_lock();
    bool tem = s_tem_msg && s_msg_fila;
    if (tem && saida) {
        if (idx >= 0 && idx < s_msg_fila_n) *saida = s_msg_fila[idx];
        else *saida = s_msg_fila[0];
    }
    if (tem && recebido_em) *recebido_em = s_msg_em;
    bool velho = tem && (esp_timer_get_time() - s_msg_us) > (int64_t)ORBIT_VALIDADE_S * 1000000;
    orbit_unlock();
    return !tem ? ORBIT_NUNCA : velho ? ORBIT_DESATUALIZADO : ORBIT_ATUAL;
}

orbit_estado_t orbit_mensagem_obter(orbit_mensagem_t *saida, time_t *recebido_em)
{
    return orbit_mensagem_obter_idx(0, saida, recebido_em);
}

bool orbit_mensagem_injetar(const char *json)
{
    orbit_mensagem_t m;
    if (!orbit_mensagem_ler(json, &m)) return false;
    guardar_mensagem(&m);
    return true;
}

bool orbit_mensagens_injetar(const char *json)
{
    orbit_mensagem_t *buf = orbit_aloc(ORBIT_MSG_FILA_MAX * sizeof *buf);
    if (!buf) return false;
    int n = 0, sem_resp = 0;
    time_t ger = 0;
    bool ok = orbit_mensagens_fila_ler(json, buf, ORBIT_MSG_FILA_MAX, &n, &sem_resp, &ger);
    if (ok) guardar_mensagens(buf, n, sem_resp, ger);
    free(buf);
    return ok;
}

uint32_t orbit_versao(void)
{
    orbit_garantir_lock();
    orbit_lock();
    uint32_t v = s_versao;
    orbit_unlock();
    return v;
}

orbit_revisao_t *orbit_revisao_novo(void) { return orbit_aloc(sizeof(orbit_revisao_t)); }

static void guardar_revisao(const orbit_revisao_t *rv)
{
    orbit_garantir_lock();
    orbit_lock();
    if (!s_revisao) s_revisao = orbit_revisao_novo();
    if (s_revisao) {
        *s_revisao = *rv;
        s_tem_revisao = true;
        s_revisao_em = time(NULL);
        s_revisao_us = esp_timer_get_time();
        s_versao++;
    }
    orbit_unlock();
}

bool orbit_revisao_injetar(const char *json)
{
    orbit_revisao_t *rv = orbit_revisao_novo();
    bool ok = rv && orbit_revisao_ler(json, rv);
    if (ok) guardar_revisao(rv);
    free(rv);
    return ok;
}

orbit_estado_t orbit_revisao_obter(orbit_revisao_t *saida, time_t *recebido_em)
{
    orbit_garantir_lock();
    orbit_lock();
    bool tem = s_tem_revisao && s_revisao;
    if (tem && saida) *saida = *s_revisao;
    if (tem && recebido_em) *recebido_em = s_revisao_em;
    bool velho = tem && (esp_timer_get_time() - s_revisao_us) > (int64_t)ORBIT_VALIDADE_S * 1000000;
    orbit_unlock();
    return !tem ? ORBIT_NUNCA : velho ? ORBIT_DESATUALIZADO : ORBIT_ATUAL;
}

typedef struct { char caminho[360]; char corpo[384]; } pedido_t;

static void enviar(void *arg)
{
    pedido_t *p = arg;
    char url[520], chave[96], base[160];
    orbit_acesso(base, sizeof base, chave, sizeof chave);
    if (!base[0]) {
        free(p);
        vTaskDelete(NULL);
        return;
    }
    snprintf(url, sizeof url, "%s%s", base, p->caminho);
    char *resp = NULL;
    int st = http_request_psram(url, HTTP_METHOD_POST, chave, "application/json", p->corpo, (int)strlen(p->corpo), 5000, &resp, 256);
    if (st == 200 || st == 201) {
        s_sinc_agora = true;
    } else {
        ESP_LOGW(TAG, "post %s falhou (http %d)", p->caminho, st);
        if (st == 409) {
            s_sinc_agora = true;
            registrar_erro_acao("Item já mudou no Orbit");
        } else {
            registrar_erro_acao("Falha ao salvar no Orbit");
        }
    }
    free(resp);
    free(p);
    vTaskDelete(NULL);
}

static void despachar_rota(const char *caminho, const char *corpo)
{
    orbit_lock();
    bool configurado = orbit_url_da_rede_locked()[0] != '\0';
    orbit_unlock();
    if (!configurado || !caminho || !corpo) return;
    pedido_t *p = orbit_aloc(sizeof *p);
    if (!p) return;
    snprintf(p->caminho, sizeof p->caminho, "%s", caminho);
    snprintf(p->corpo, sizeof p->corpo, "%s", corpo);
    if (xTaskCreate(enviar, "orbit_tx", 5120, p, 3, NULL) != pdPASS) free(p);
}

static int agenda_achar(const orbit_agenda_item_t *it)
{
    if (!s_agenda || !it) return -1;
    for (int i = 0; i < s_agenda->n; i++) {
        const orbit_agenda_item_t *a = &s_agenda->itens[i];
        if (a->tipo != it->tipo) continue;
        if (it->tipo == ORBIT_AGENDA_FOLLOWUP && it->id_tarefa && a->id_tarefa == it->id_tarefa) return i;
        if (it->tipo == ORBIT_AGENDA_CALENDAR && it->id_cal[0] && !strcmp(a->id_cal, it->id_cal)) return i;
        if (!strcmp(a->titulo, it->titulo) && !strcmp(a->hora, it->hora)) return i;
    }
    return -1;
}

static void agenda_remover_local(int idx)
{
    if (!s_agenda || idx < 0 || idx >= s_agenda->n) return;
    memmove(&s_agenda->itens[idx], &s_agenda->itens[idx + 1],
            (size_t)(s_agenda->n - idx - 1) * sizeof(orbit_agenda_item_t));
    s_agenda->n--;
    if (s_agenda->total > 0) s_agenda->total--;
}

static bool agenda_rota_item(const orbit_agenda_item_t *it, const char *acao, char *out, size_t n)
{
    if (!it || !acao) return false;
    if (it->tipo == ORBIT_AGENDA_FOLLOWUP && it->id_tarefa > 0) {
        snprintf(out, n, "/api/device/tasks/%u/%s", (unsigned)it->id_tarefa, acao);
        return true;
    }
    if (it->tipo == ORBIT_AGENDA_CALENDAR && it->id_cal[0]) {
        static const char pref[] = "/api/device/agenda/calendar/";
        size_t p = (size_t)snprintf(out, n, "%s", pref);
        if (p >= n) return false;
        for (const unsigned char *s = (const unsigned char *)it->id_cal; *s; s++) {
            unsigned char c = *s;
            bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                      c == '-' || c == '_' || c == '.' || c == '~';
            if (ok) {
                if (p + 1 >= n) return false;
                out[p++] = (char)c;
            } else {
                if (p + 3 >= n) return false;
                snprintf(out + p, n - p, "%%%02X", c);
                p += 3;
            }
        }
        int r = snprintf(out + p, n - p, "/%s", acao);
        return r > 0 && p + (size_t)r < n;
    }
    return false;
}

void orbit_agenda_concluir_item(const orbit_agenda_item_t *item)
{
    if (!item) return;
    orbit_garantir_lock();
    orbit_lock();
    agenda_remover_local(agenda_achar(item));
    if (item->tipo == ORBIT_AGENDA_FOLLOWUP && item->id_tarefa && s_tarefas) {
        for (int i = 0; i < s_tarefas->n; i++)
            if (s_tarefas->t[i].id == item->id_tarefa) s_tarefas->t[i].feita = true;
    }
    s_versao++;
    orbit_unlock();
    sincronizar_alarmes_orbit();
    char rota[360];
    if (agenda_rota_item(item, "done", rota, sizeof rota)) despachar_rota(rota, "{}");
}

void orbit_agenda_adiar_item(const orbit_agenda_item_t *item, bool amanha, const char *hhmm)
{
    if (!item) return;
    char corpo[64];
    if (amanha || !hhmm || !hhmm[0]) snprintf(corpo, sizeof corpo, "{\"preset\":\"tomorrow\"}");
    else snprintf(corpo, sizeof corpo, "{\"preset\":\"later_today\",\"time\":\"%.5s\"}", hhmm);
    orbit_garantir_lock();
    orbit_lock();
    int idx = agenda_achar(item);
    if (idx >= 0) {
        if (amanha) agenda_remover_local(idx);
        else {
            snprintf(s_agenda->itens[idx].hora, sizeof s_agenda->itens[idx].hora, "%.5s", hhmm);
            s_agenda->itens[idx].dia_todo = false;
        }
    }
    if (item->tipo == ORBIT_AGENDA_FOLLOWUP && item->id_tarefa && s_tarefas) {
        for (int i = 0; i < s_tarefas->n; i++) {
            if (s_tarefas->t[i].id != item->id_tarefa) continue;
            if (amanha) {
                memmove(&s_tarefas->t[i], &s_tarefas->t[i + 1],
                        (size_t)(s_tarefas->n - i - 1) * sizeof(orbit_tarefa_t));
                s_tarefas->n--;
                if (s_tarefas->total > 0) s_tarefas->total--;
            } else {
                snprintf(s_tarefas->t[i].hora, sizeof s_tarefas->t[i].hora, "%.5s", hhmm);
            }
            break;
        }
    }
    s_versao++;
    orbit_unlock();
    sincronizar_alarmes_orbit();
    char rota[360];
    if (agenda_rota_item(item, "snooze", rota, sizeof rota)) despachar_rota(rota, corpo);
}

void orbit_agenda_editar_item(const orbit_agenda_item_t *item, const char *titulo, const char *hora_hhmm,
                              bool alterar_hora, bool mover_amanha, const char *alarme_hhmm, bool alterar_alarme)
{
    if (!item) return;
    orbit_garantir_lock();
    orbit_lock();
    int idx = agenda_achar(item);
    if (idx >= 0) {
        if (mover_amanha) {
            agenda_remover_local(idx);
        } else {
            orbit_agenda_item_t *a = &s_agenda->itens[idx];
            if (titulo && titulo[0]) orbit_copiar_utf8(a->titulo, sizeof a->titulo, titulo);
            if (alterar_hora) {
                if (hora_hhmm && hora_hhmm[0]) {
                    snprintf(a->hora, sizeof a->hora, "%.5s", hora_hhmm);
                    a->dia_todo = false;
                } else {
                    a->hora[0] = 0;
                    a->dia_todo = (a->tipo == ORBIT_AGENDA_CALENDAR);
                }
            }
            if (alterar_alarme && (a->tipo == ORBIT_AGENDA_FOLLOWUP || a->tipo == ORBIT_AGENDA_CALENDAR)) {
                if (alarme_hhmm && alarme_hhmm[0]) snprintf(a->alarme, sizeof a->alarme, "%.5s", alarme_hhmm);
                else a->alarme[0] = 0;
            }
        }
    }
    if (item->tipo == ORBIT_AGENDA_FOLLOWUP && item->id_tarefa && s_tarefas) {
        for (int i = 0; i < s_tarefas->n; i++) {
            if (s_tarefas->t[i].id != item->id_tarefa) continue;
            if (mover_amanha) {
                memmove(&s_tarefas->t[i], &s_tarefas->t[i + 1],
                        (size_t)(s_tarefas->n - i - 1) * sizeof(orbit_tarefa_t));
                s_tarefas->n--;
                if (s_tarefas->total > 0) s_tarefas->total--;
            } else {
                if (titulo && titulo[0]) orbit_copiar_utf8(s_tarefas->t[i].titulo, sizeof s_tarefas->t[i].titulo, titulo);
                if (alterar_hora) snprintf(s_tarefas->t[i].hora, sizeof s_tarefas->t[i].hora, "%s", hora_hhmm ? hora_hhmm : "");
                if (alterar_alarme) snprintf(s_tarefas->t[i].alarme, sizeof s_tarefas->t[i].alarme, "%s", alarme_hhmm ? alarme_hhmm : "");
            }
            break;
        }
    }
    s_versao++;
    orbit_unlock();
    sincronizar_alarmes_orbit();

    char rota[360];
    if (!agenda_rota_item(item, "edit", rota, sizeof rota)) return;
    cJSON *obj = cJSON_CreateObject();
    if (!obj) return;
    if (titulo && titulo[0]) cJSON_AddStringToObject(obj, "title", titulo);
    if (alterar_hora) {
        if (hora_hhmm && hora_hhmm[0]) cJSON_AddStringToObject(obj, "time", hora_hhmm);
        else cJSON_AddNullToObject(obj, "time");
    }
    if (mover_amanha) cJSON_AddStringToObject(obj, "dueOn", "tomorrow");
    if (alterar_alarme && item->tipo == ORBIT_AGENDA_FOLLOWUP) {
        if (alarme_hhmm && alarme_hhmm[0]) cJSON_AddStringToObject(obj, "alarmTime", alarme_hhmm);
        else cJSON_AddNullToObject(obj, "alarmTime");
    }
    char *json = cJSON_PrintUnformatted(obj);
    cJSON_Delete(obj);
    if (json && strlen(json) < sizeof(((pedido_t *)0)->corpo) && strlen(json) > 2) despachar_rota(rota, json);
    cJSON_free(json);
}

typedef struct {
    uint32_t id;
    bool concluir;
    bool amanha;
    char hhmm[6];
    char corpo[48];
} tarefa_pedido_t;

orbit_tarefa_envio_t orbit_tarefa_envio(void)
{
    orbit_garantir_lock();
    orbit_lock();
    orbit_tarefa_envio_t estado = s_envio;
    orbit_unlock();
    return estado;
}

static void registrar_tarefa_envio(const tarefa_pedido_t *p, bool confirmado)
{
    orbit_garantir_lock();
    orbit_lock();
    if (confirmado && p) {
        ++s_tarefas_revisao;
        if (s_tarefas) {
            for (int i = 0; i < s_tarefas->n; i++) {
                if (s_tarefas->t[i].id != p->id) continue;
                if (p->concluir) {
                    s_tarefas->t[i].feita = true;
                } else if (p->amanha) {
                    memmove(&s_tarefas->t[i], &s_tarefas->t[i + 1],
                            (size_t)(s_tarefas->n - i - 1) * sizeof(orbit_tarefa_t));
                    s_tarefas->n--;
                    if (s_tarefas->total > 0) s_tarefas->total--;
                } else {
                    // snoozeFollowUp ("later_today") mantém dueOn = today com o novo horário e sem atraso.
                    snprintf(s_tarefas->t[i].hora, sizeof s_tarefas->t[i].hora, "%s", p->hhmm);
                    s_tarefas->t[i].atrasada = false;
                }
                break;
            }
        }
        if (s_agenda) {
            for (int i = 0; i < s_agenda->n; i++) {
                if (s_agenda->itens[i].tipo != ORBIT_AGENDA_FOLLOWUP || s_agenda->itens[i].id_tarefa != p->id) continue;
                if (p->concluir || p->amanha) agenda_remover_local(i);
                else {
                    snprintf(s_agenda->itens[i].hora, sizeof s_agenda->itens[i].hora, "%s", p->hhmm);
                    s_agenda->itens[i].dia_todo = false;
                }
                break;
            }
        }
    }
    s_envio = confirmado ? ORBIT_TAREFA_CONFIRMADA : ORBIT_TAREFA_NAO_CONFIRMADA;
    s_versao++;
    orbit_unlock();
    if (confirmado) sincronizar_alarmes_orbit();
}

static void enviar_tarefa(void *arg)
{
    tarefa_pedido_t *p = arg;
    char base[160], chave[96], url[224];
    orbit_acesso(base, sizeof base, chave, sizeof chave);
    const char *acao = p->concluir ? "done" : "snooze";
    snprintf(url, sizeof url, "%s/api/device/tasks/%u/%s", base, (unsigned)p->id, acao);
    char *resp = NULL;
    int st = base[0] ? http_request_psram(url, HTTP_METHOD_POST, chave, "application/json",
                                          p->corpo, (int)strlen(p->corpo), 5000, &resp, 256) : -1;
    bool ok = (st == 200 || st == 201);
    if (!ok) ESP_LOGW(TAG, "tarefa %u %s não confirmada (http %d)", (unsigned)p->id, acao, st);
    registrar_tarefa_envio(p, ok);
    if (ok || st == 409) s_sinc_agora = true;
    free(resp);
    free(p);
    vTaskDelete(NULL);
}

static void despachar_tarefa(uint32_t id, bool concluir, bool amanha, const char *hhmm, const char *corpo)
{
    orbit_garantir_lock();
    orbit_lock();
    if (s_envio == ORBIT_TAREFA_ENVIANDO) {
        orbit_unlock();
        return;
    }
    if (id == 0 || !orbit_url_da_rede_locked()[0]) {
        s_envio = ORBIT_TAREFA_NAO_CONFIRMADA;
        s_versao++;
        orbit_unlock();
        return;
    }
    s_envio = ORBIT_TAREFA_ENVIANDO;
    s_versao++;
    orbit_unlock();

    tarefa_pedido_t *p = orbit_aloc(sizeof *p);
    if (!p) {
        registrar_tarefa_envio(NULL, false);
        return;
    }
    p->id = id;
    p->concluir = concluir;
    p->amanha = amanha;
    if (hhmm && hhmm[0]) snprintf(p->hhmm, sizeof p->hhmm, "%.5s", hhmm);
    snprintf(p->corpo, sizeof p->corpo, "%s", corpo);
    if (xTaskCreate(enviar_tarefa, "orbit_tx", 5120, p, 3, NULL) != pdPASS) {
        registrar_tarefa_envio(p, false);
        free(p);
    }
}

void orbit_tarefa_concluir(uint32_t id)
{
    despachar_tarefa(id, true, false, NULL, "{}");
}

void orbit_tarefa_adiar(uint32_t id, bool amanha, const char *hhmm)
{
    bool ir_amanha = amanha || !hhmm || !hhmm[0];
    char corpo[48];
    if (ir_amanha) snprintf(corpo, sizeof corpo, "{\"preset\":\"tomorrow\"}");
    else snprintf(corpo, sizeof corpo, "{\"preset\":\"later_today\",\"time\":\"%.5s\"}", hhmm);
    despachar_tarefa(id, false, ir_amanha, ir_amanha ? NULL : hhmm, corpo);
}

void orbit_tarefa_criar(const char *titulo, const char *hora_hhmm, bool amanha, const char *alarme_hhmm)
{
    if (!titulo || !titulo[0]) return;
    orbit_garantir_lock();
    orbit_lock();
    if (!amanha && s_tarefas && s_tarefas->n < ORBIT_TAREFAS_MAX) {
        orbit_tarefa_t *t = &s_tarefas->t[s_tarefas->n++];
        memset(t, 0, sizeof *t);
        orbit_copiar_utf8(t->titulo, sizeof t->titulo, titulo);
        if (hora_hhmm && hora_hhmm[0]) snprintf(t->hora, sizeof t->hora, "%.5s", hora_hhmm);
        if (alarme_hhmm && alarme_hhmm[0]) snprintf(t->alarme, sizeof t->alarme, "%.5s", alarme_hhmm);
        s_tarefas->total++;
    }
    if (!amanha && s_agenda && s_agenda->n < ORBIT_AGENDA_MAX) {
        orbit_agenda_item_t *a = &s_agenda->itens[s_agenda->n++];
        memset(a, 0, sizeof *a);
        a->tipo = ORBIT_AGENDA_FOLLOWUP;
        orbit_copiar_utf8(a->titulo, sizeof a->titulo, titulo);
        if (hora_hhmm && hora_hhmm[0]) snprintf(a->hora, sizeof a->hora, "%.5s", hora_hhmm);
        if (alarme_hhmm && alarme_hhmm[0]) snprintf(a->alarme, sizeof a->alarme, "%.5s", alarme_hhmm);
        s_agenda->total++;
    }
    s_versao++;
    orbit_unlock();

    cJSON *obj = cJSON_CreateObject();
    if (!obj) return;
    cJSON_AddStringToObject(obj, "title", titulo);
    if (amanha) cJSON_AddStringToObject(obj, "dueOn", "tomorrow");
    if (hora_hhmm && hora_hhmm[0]) cJSON_AddStringToObject(obj, "time", hora_hhmm);
    if (alarme_hhmm && alarme_hhmm[0]) cJSON_AddStringToObject(obj, "alarmTime", alarme_hhmm);
    char *json = cJSON_PrintUnformatted(obj);
    cJSON_Delete(obj);
    if (json && strlen(json) < sizeof(((pedido_t *)0)->corpo)) despachar_rota("/api/device/tasks", json);
    cJSON_free(json);
}

void orbit_obter_url(char *saida, size_t n)
{
    orbit_garantir_lock();
    orbit_lock();
    snprintf(saida, n, "%s", s_url);
    orbit_unlock();
}

void orbit_definir_acesso(const char *url, const char *chave)
{
    orbit_garantir_lock();
    orbit_lock();
    if (url) snprintf(s_url, sizeof s_url, "%s", url);
    if (chave) snprintf(s_chave, sizeof s_chave, "%s", chave);
    s_mdns_ip[0] = 0;
    s_fixar_ssid[0] = 0;
    s_url_auto[0] = 0;
    orbit_unlock();
    nvs_handle_t h;
    if (nvs_open("orbit", NVS_READWRITE, &h) == ESP_OK) {
        if (url) nvs_set_str(h, "url", url);
        if (chave) nvs_set_str(h, "key", chave);
        nvs_commit(h);
        nvs_close(h);
    }
}

static bool gravar_perfil_locked(unsigned slot, const char *ssid, const char *url)
{
    perfil_rede_t perfis[ORBIT_PERFIS_REDE];
    memcpy(perfis, s_perfis, sizeof perfis);
    snprintf(perfis[slot].ssid, sizeof perfis[slot].ssid, "%s", ssid);
    snprintf(perfis[slot].url, sizeof perfis[slot].url, "%s", url);
    nvs_handle_t h;
    bool salvo = false;
    if (nvs_open("orbit", NVS_READWRITE, &h) == ESP_OK) {
        salvo = nvs_set_blob(h, "rede_v1", perfis, sizeof perfis) == ESP_OK &&
                nvs_commit(h) == ESP_OK;
        nvs_close(h);
    }
    if (salvo) {
        memcpy(s_perfis, perfis, sizeof s_perfis);
        s_mdns_ip[0] = 0;
    }
    return salvo;
}

bool orbit_definir_perfil_rede(unsigned slot, const char *ssid, const char *url)
{
    if (slot >= ORBIT_PERFIS_REDE || !ssid[0] ||
        strlen(ssid) >= sizeof s_perfis[0].ssid ||
        strlen(url) >= sizeof s_perfis[0].url ||
        strpbrk(url, " \t\r\n")) return false;
    const char *host = strncmp(url, "http://", 7) == 0 ? url + 7 :
                       strncmp(url, "https://", 8) == 0 ? url + 8 : "";
    if (!host[0] || strchr(host, '/') || strpbrk(host, "@?#")) return false;
    orbit_garantir_lock();
    orbit_lock();
    if (!strcmp(s_perfis[1 - slot].ssid, ssid)) {
        orbit_unlock();
        return false;
    }
    bool salvo = gravar_perfil_locked(slot, ssid, url);
    if (salvo) {
        s_fixar_ssid[0] = 0;
        s_url_auto[0] = 0;
    }
    orbit_unlock();
    return salvo;
}

void orbit_obter_perfil_rede(unsigned slot, char *ssid, size_t ns, char *url, size_t nu)
{
    orbit_garantir_lock();
    orbit_lock();
    snprintf(ssid, ns, "%s", slot < ORBIT_PERFIS_REDE ? s_perfis[slot].ssid : "");
    snprintf(url, nu, "%s", slot < ORBIT_PERFIS_REDE ? s_perfis[slot].url : "");
    orbit_unlock();
}

#ifndef _WIN32
static int mdns_pular_nome(const uint8_t *pkt, int len, int off)
{
    int jumps = 0;
    while (off < len) {
        uint8_t k = pkt[off];
        if (k == 0) return off + 1;
        if ((k & 0xC0) == 0xC0) return (off + 2 <= len) ? off + 2 : -1;
        if (++jumps > 16) return -1;
        off += 1 + k;
    }
    return -1;
}

static bool mdns_descobrir_orbit(char *ip_out, size_t ip_n)
{
    if (!ip_out || ip_n < 16) return false;
    int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (fd < 0) return false;
    struct timeval tv = {.tv_sec = 0, .tv_usec = 450000};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    uint8_t ttl = 255;
    setsockopt(fd, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof ttl);

    static const uint8_t query[] = {
        0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        8, 'o', 'r', 'b', 'i', 't', '-', 'p', 'c', 5, 'l', 'o', 'c', 'a', 'l', 0,
        0x00, 0x01, 0x80, 0x01
    };
    // Multicast (mDNS normal) e broadcast: roteadores com 2.4G e 5G separados costumam não repassar
    // multicast entre as bandas, mas repassam broadcast (o DHCP depende disso). O responder do
    // OrbitCompanion escuta a porta 5353 nos dois casos e responde direto para a placa (bit QU).
    int sim = 1;
    setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &sim, sizeof sim);
    struct sockaddr_in dst = {0};
    dst.sin_family = AF_INET;
    dst.sin_port = htons(5353);

    uint8_t buf[512];
    bool achou = false;
    for (int tentativa = 0; tentativa < 3 && !achou; tentativa++) {
        dst.sin_addr.s_addr = inet_addr("224.0.0.251");
        sendto(fd, query, sizeof query, 0, (struct sockaddr *)&dst, sizeof dst);
        dst.sin_addr.s_addr = htonl(INADDR_BROADCAST);
        sendto(fd, query, sizeof query, 0, (struct sockaddr *)&dst, sizeof dst);
        int64_t limite = esp_timer_get_time() + 700000LL;
        while (esp_timer_get_time() < limite && !achou) {
            int r = recvfrom(fd, buf, sizeof buf, 0, NULL, NULL);
            if (r < 12) break;
            if ((buf[2] & 0x80) == 0) continue;
            int qd = (buf[4] << 8) | buf[5];
            int an = (buf[6] << 8) | buf[7];
            int off = 12;
            for (int i = 0; i < qd && off > 0; i++) {
                off = mdns_pular_nome(buf, r, off);
                if (off > 0) off += 4;
            }
            for (int i = 0; i < an && off > 0 && off + 10 <= r; i++) {
                off = mdns_pular_nome(buf, r, off);
                if (off < 0 || off + 10 > r) break;
                uint16_t rtype = (uint16_t)((buf[off] << 8) | buf[off + 1]);
                uint16_t rdlen = (uint16_t)((buf[off + 8] << 8) | buf[off + 9]);
                off += 10;
                if (off + rdlen > r) break;
                if (rtype == 1 && rdlen == 4 && buf[off] != 127) {
                    snprintf(ip_out, ip_n, "%u.%u.%u.%u", buf[off], buf[off + 1], buf[off + 2], buf[off + 3]);
                    achou = true;
                    break;
                }
                off += rdlen;
            }
        }
    }
    close(fd);
    return achou;
}
#else
static bool mdns_descobrir_orbit(char *ip_out, size_t ip_n)
{
    (void)ip_out; (void)ip_n;
    return false;
}
#endif

static bool na_rede(const char *ssid)
{
    char atual[33] = "";
    if (!ssid[0] || !net_connected()) return false;
    net_ssid(atual, sizeof atual);
    return !strcmp(ssid, atual);
}

// Sem endereço nesta rede, procura na porta padrão; limita as buscas na mesma rede.
static bool procurar_orbit_sem_endereco(const char *ssid)
{
    static int64_t ultima_us;
    static char ultima_ssid[33];
    int64_t agora = esp_timer_get_time();
    if (!na_rede(ssid)) return false;
    if (ultima_us && !strcmp(ultima_ssid, ssid) && agora - ultima_us < 30000000LL) return false;
    ultima_us = agora;
    snprintf(ultima_ssid, sizeof ultima_ssid, "%s", ssid);
    char ip[16] = "";
    if (!mdns_descobrir_orbit(ip, sizeof ip) || !na_rede(ssid)) return false;
    orbit_lock();
    snprintf(s_url_auto, sizeof s_url_auto, "http://%s:%d", ip, ORBIT_PORTA_PADRAO);
    snprintf(s_auto_ssid, sizeof s_auto_ssid, "%s", ssid);
    snprintf(s_fixar_ssid, sizeof s_fixar_ssid, "%s", ssid);
    orbit_unlock();
    ESP_LOGI(TAG, "Orbit achado nesta rede: %s", ip);
    return true;
}

// Um resumo válido confirma o candidato, mas só na rede em que ele foi encontrado.
static void fixar_url_descoberta(const char *ssid, const char *url)
{
    if (!url[0] || !na_rede(ssid)) return;
    orbit_lock();
    if (strcmp(s_fixar_ssid, ssid) || !na_rede(ssid)) {
        orbit_unlock();
        return;
    }
    s_fixar_ssid[0] = 0;
    int slot = -1;
    for (int i = 0; i < ORBIT_PERFIS_REDE; i++)
        if (!strcmp(s_perfis[i].ssid, ssid)) slot = i;
    for (int i = 0; slot < 0 && i < ORBIT_PERFIS_REDE; i++)
        if (!s_perfis[i].ssid[0]) slot = i;
    // Só grava quando o endereço confirmado difere do perfil persistido.
    bool salvo = slot >= 0 && strcmp(s_perfis[slot].url, url) &&
                 gravar_perfil_locked((unsigned)slot, ssid, url);
    orbit_unlock();
    if (salvo) ESP_LOGI(TAG, "endereço do Orbit salvo para a rede atual: %s", url);
}

static bool revisao_mudou(uint32_t revisao)
{
    orbit_lock();
    bool mudou = revisao != s_tarefas_revisao;
    orbit_unlock();
    return mudou;
}

static void consultar_tarefas(const char *url, const char *chave, http_sess_t *sess, char *etag, size_t etag_n, bool *paginado)
{
    orbit_garantir_lock();
    orbit_lock();
    uint32_t revisao = s_tarefas_revisao;
    orbit_unlock();

    char rota[220];
    if (etag[0] && !*paginado) {
        snprintf(rota, sizeof rota, "%s/api/device/tasks?v=2&offset=0&limit=20", url);
        char *resp = NULL;
        char novo_etag[40] = "";
        int st = http_request_psram_ex(rota, HTTP_METHOD_GET, chave, NULL, NULL, 0, 8000,
                                       &resp, ORBIT_MAX_TAREFAS_BYTES + 1, etag, novo_etag, sizeof novo_etag, sess);
        if (st == 304) {
            orbit_lock();
            bool atual = (revisao == s_tarefas_revisao);
            if (s_tem_tarefas && atual) {
                s_tarefas_em = time(NULL);
                s_tarefas_us = esp_timer_get_time();
            }
            orbit_unlock();
            if (!atual) etag[0] = 0;
            free(resp);
            return;
        }
        orbit_tarefas_t *acc = orbit_tarefas_novo();
        bool mais = false;
        bool ok = acc && st == 200 && resp && orbit_tarefas_ler_pagina(resp, acc, &mais);
        free(resp);
        if (!ok) {
            etag[0] = 0;
            free(acc);
            return;
        }
        if (revisao_mudou(revisao)) {
            etag[0] = 0;
            free(acc);
            return;
        }
        if (!mais) {
            if (novo_etag[0]) snprintf(etag, etag_n, "%s", novo_etag);
            *paginado = false;
            guardar_tarefas(acc, true, &revisao);
            free(acc);
            return;
        }
        *paginado = true;
        etag[0] = 0;
        for (int pagina = 1; pagina < ORBIT_TAREFAS_MAX / 20 && mais; pagina++) {
            snprintf(rota, sizeof rota, "%s/api/device/tasks?v=2&offset=%d&limit=20", url, acc->n);
            resp = NULL;
            st = http_request_psram_ex(rota, HTTP_METHOD_GET, chave, NULL, NULL, 0, 8000,
                                       &resp, ORBIT_MAX_TAREFAS_BYTES + 1, NULL, NULL, 0, sess);
            ok = st == 200 && resp && orbit_tarefas_ler_pagina(resp, acc, &mais);
            free(resp);
            if (!ok) break;
            if (revisao_mudou(revisao)) {
                ok = false;
                break;
            }
        }
        if (ok) guardar_tarefas(acc, true, &revisao);
        free(acc);
        return;
    }

    orbit_tarefas_t *acc = orbit_tarefas_novo();
    if (!acc) return;
    bool ok = false;
    bool tem_segunda = false;
    char etag_p0[40] = "";
    for (int pagina = 0; pagina < ORBIT_TAREFAS_MAX / 20; pagina++) {
        snprintf(rota, sizeof rota, "%s/api/device/tasks?v=2&offset=%d&limit=20", url, acc->n);
        char *resp = NULL;
        char et[40] = "";
        int st = http_request_psram_ex(rota, HTTP_METHOD_GET, chave, NULL, NULL, 0, 8000,
                                       &resp, ORBIT_MAX_TAREFAS_BYTES + 1, NULL, et, sizeof et, sess);
        bool mais = false;
        ok = st == 200 && resp && orbit_tarefas_ler_pagina(resp, acc, &mais);
        free(resp);
        if (pagina == 0 && ok) {
            tem_segunda = mais;
            if (!mais && et[0]) snprintf(etag_p0, sizeof etag_p0, "%s", et);
        }
        if (revisao_mudou(revisao)) {
            ok = false;
            break;
        }
        if (!ok || !mais) break;
    }
    if (ok) {
        *paginado = tem_segunda;
        if (!tem_segunda && etag_p0[0]) snprintf(etag, etag_n, "%s", etag_p0);
        else etag[0] = 0;
        guardar_tarefas(acc, true, &revisao);
    } else {
        etag[0] = 0;
    }
    free(acc);
}

void orbit_revisao_decidir(const char *fonte, uint32_t id, orbit_rev_acao_t acao, const char *prazo)
{
    if (!fonte || !fonte[0] || strlen(fonte) >= 20 || id == 0) return;
    for (const char *c = fonte; *c; c++) {
        if (!((*c >= 'a' && *c <= 'z') || *c == '_')) return;
    }
    orbit_garantir_lock();
    orbit_lock();
    if (s_revisao) {
        for (int i = 0; i < s_revisao->n; i++) {
            orbit_rev_item_t *it = &s_revisao->itens[i];
            if (it->id != id || strcmp(it->fonte, fonte) != 0) continue;
            if (it->grupo >= ORBIT_REV_AGENDA && it->grupo <= ORBIT_REV_OUTRO && s_revisao->qtd[it->grupo] > 0) {
                s_revisao->qtd[it->grupo]--;
            }
            memmove(it, it + 1, (size_t)(s_revisao->n - i - 1) * sizeof *it);
            s_revisao->n--;
            if (s_revisao->total > 0) s_revisao->total--;
            s_versao++;
            break;
        }
    }
    orbit_unlock();
    static const char *const nomes[] = {"approve", "reject", "later"};
    char caminho[96], corpo[40] = "{}";
    snprintf(caminho, sizeof caminho, "/api/device/review/%s/%u/%s", fonte, (unsigned)id, nomes[acao]);
    bool prazo_ok = acao == ORBIT_REV_APROVAR && prazo && strlen(prazo) >= 5 && strlen(prazo) <= 10;
    for (const char *c = prazo_ok ? prazo : ""; *c; c++) {
        if (!((*c >= '0' && *c <= '9') || (*c >= 'a' && *c <= 'z') || *c == '-')) prazo_ok = false;
    }
    if (prazo_ok) snprintf(corpo, sizeof corpo, "{\"dueOn\":\"%s\"}", prazo);
    despachar_rota(caminho, corpo);
}

static void consultar_revisao(const char *url, const char *chave, http_sess_t *sess, char *etag, size_t etag_n)
{
    char rota[200], novo_etag[40] = "";
    snprintf(rota, sizeof rota, "%s/api/device/review", url);
    char *resp = NULL;
    int st = http_request_psram_ex(rota, HTTP_METHOD_GET, chave, NULL, NULL, 0, 8000,
                                   &resp, ORBIT_MAX_REVISAO_BYTES + 1, etag, novo_etag, sizeof novo_etag, sess);
    if (st == 304) {
        orbit_lock();
        if (s_tem_revisao) {
            s_revisao_em = time(NULL);
            s_revisao_us = esp_timer_get_time();
        }
        orbit_unlock();
        free(resp);
        return;
    }
    orbit_revisao_t *rv = orbit_revisao_novo();
    if (rv && st == 200 && resp && orbit_revisao_ler(resp, rv)) {
        if (novo_etag[0]) snprintf(etag, etag_n, "%s", novo_etag);
        guardar_revisao(rv);
    } else {
        etag[0] = 0;  // 404 = Orbit antigo sem a rota: a página Revisar fica "Indisponível"
    }
    free(resp);
    free(rv);
}

static void consultar_agenda(const char *url, const char *chave, http_sess_t *sess, char *etag, size_t etag_n)
{
    char rota[200], novo_etag[40] = "";
    snprintf(rota, sizeof rota, "%s/api/device/agenda?v=2", url);
    char *resp = NULL;
    int st = http_request_psram_ex(rota, HTTP_METHOD_GET, chave, NULL, NULL, 0, 8000,
                                   &resp, ORBIT_MAX_AGENDA_BYTES + 1, etag, novo_etag, sizeof novo_etag, sess);
    if (st == 304) {
        orbit_lock();
        if (s_tem_agenda) {
            s_agenda_em = time(NULL);
            s_agenda_us = esp_timer_get_time();
        }
        orbit_unlock();
        free(resp);
        return;
    }
    orbit_agenda_t *ag = orbit_agenda_novo();
    if (ag && st == 200 && resp && orbit_agenda_ler(resp, ag)) {
        if (novo_etag[0]) snprintf(etag, etag_n, "%s", novo_etag);
        guardar_agenda(ag);
    } else if (st != 200) {
        etag[0] = 0;
    }
    free(resp);
    free(ag);
}

static void consultar_mensagens(const char *url, const char *chave, http_sess_t *sess, char *etag, size_t etag_n)
{
    char rota[220], novo_etag[40] = "";
    snprintf(rota, sizeof rota, "%s/api/device/messages/queue?limit=%d", url, ORBIT_MSG_FILA_MAX);
    char *resp = NULL;
    int st = http_request_psram_ex(rota, HTTP_METHOD_GET, chave, NULL, NULL, 0, 8000,
                                   &resp, ORBIT_MAX_FILA_MSG_BYTES + 1, etag, novo_etag, sizeof novo_etag, sess);
    if (st == 304) {
        orbit_lock();
        if (s_tem_msg) {
            s_msg_em = time(NULL);
            s_msg_us = esp_timer_get_time();
        }
        orbit_unlock();
        free(resp);
        return;
    }
    if (st == 200 && resp) {
        orbit_mensagem_t *buf = orbit_aloc(ORBIT_MSG_FILA_MAX * sizeof *buf);
        int n = 0, sem_resp = 0;
        time_t ger = 0;
        if (buf && orbit_mensagens_fila_ler(resp, buf, ORBIT_MSG_FILA_MAX, &n, &sem_resp, &ger)) {
            if (novo_etag[0]) snprintf(etag, etag_n, "%s", novo_etag);
            guardar_mensagens(buf, n, sem_resp, ger);
            free(buf);
            free(resp);
            return;
        }
        free(buf);
    }
    free(resp);
    etag[0] = 0;

    if (st == 404) {
        snprintf(rota, sizeof rota, "%s/api/device/messages/last", url);
        resp = NULL;
        st = http_request_psram_ex(rota, HTTP_METHOD_GET, chave, NULL, NULL, 0, 8000,
                                   &resp, ORBIT_MAX_MENSAGEM_BYTES + 1, NULL, NULL, 0, sess);
        orbit_mensagem_t m;
        if (st == 200 && resp && orbit_mensagem_ler(resp, &m)) guardar_mensagem(&m);
        free(resp);
    }
}

static void tarefa(void *arg)
{
    (void)arg;
    http_sess_t *sess = http_sess_open();
    char etag_sum[40] = "", etag_tasks[40] = "", etag_ag[40] = "", etag_msg[40] = "", etag_rev[40] = "";
    char prev_url[160] = "", prev_ssid[33] = "";
    bool tasks_paginado = false;
    int falhas_rede = 0;
    int espera_s = 8;

    for (;;) {
        char url[160], chave[96], ssid[33] = "";
        if (net_connected()) net_ssid(ssid, sizeof ssid);
        orbit_acesso(url, sizeof url, chave, sizeof chave);
        if (!na_rede(ssid)) {
            espera_s = descanso_eco_ativo() ? 30 : 8;
            vTaskDelay(pdMS_TO_TICKS(2000));
            continue;
        }
        if (!url[0]) {
            if (chave[0] && procurar_orbit_sem_endereco(ssid)) continue;
            vTaskDelay(pdMS_TO_TICKS(5000));
            continue;
        }
        if (strcmp(prev_url, url) || strcmp(prev_ssid, ssid)) {
            snprintf(prev_ssid, sizeof prev_ssid, "%s", ssid);
            falhas_rede = 0;
            snprintf(prev_url, sizeof prev_url, "%s", url);
            etag_sum[0] = etag_tasks[0] = etag_ag[0] = etag_msg[0] = etag_rev[0] = 0;
            tasks_paginado = false;
        }
        char rota[200], novo_etag[40] = "";
        snprintf(rota, sizeof rota, "%s/api/device/summary?v=1.1", url);
        char *resp = NULL;
        int st = http_request_psram_ex(rota, HTTP_METHOD_GET, chave, NULL, NULL, 0, 8000,
                                       &resp, ORBIT_MAX_BYTES + 1, etag_sum, novo_etag, sizeof novo_etag, sess);
        if (!na_rede(ssid)) {
            free(resp);
            continue;
        }
        s_ultimo_http = st;
        if (st == 304) {
            orbit_lock();
            if (s_tem) {
                s_recebido_em = time(NULL);
                s_recebido_us = esp_timer_get_time();
            }
            orbit_unlock();
            falhas_rede = 0;
            espera_s = descanso_eco_ativo() ? 45 : 8;
        } else if (st == 200 && resp) {
            orbit_resumo_t r;
            if (orbit_ler(resp, &r)) {
                if (novo_etag[0]) snprintf(etag_sum, sizeof etag_sum, "%s", novo_etag);
                guardar_resumo(&r, true, resp);
                falhas_rede = 0;
                fixar_url_descoberta(ssid, url);
                espera_s = descanso_eco_ativo() ? 45 : 8;
            } else {
                etag_sum[0] = 0;
                ESP_LOGW(TAG, "consulta falhou (json inválido)");
                espera_s = descanso_eco_ativo() ? 60 : 12;
            }
        } else {
            etag_sum[0] = 0;
            ESP_LOGW(TAG, "consulta falhou (http %d)", st);
            espera_s = descanso_eco_ativo() ? 60 : 12;
            if (st <= 0 && !strncmp(url, "http://", 7)) {
                if (++falhas_rede == 1 || (falhas_rede % 3) == 0) {
                    char descoberto[16] = "";
                    bool achou = mdns_descobrir_orbit(descoberto, sizeof descoberto);
                    if (achou && na_rede(ssid)) {
                        orbit_lock();
                        char candidata[sizeof url];
                        aplicar_fallback_ip(url, descoberto, candidata, sizeof candidata);
                        if (strcmp(candidata, url)) {
                            snprintf(s_mdns_ip, sizeof s_mdns_ip, "%s", descoberto);
                            snprintf(s_mdns_ssid, sizeof s_mdns_ssid, "%s", ssid);
                            snprintf(s_fixar_ssid, sizeof s_fixar_ssid, "%s", ssid);
                        }
                        orbit_unlock();
                        ESP_LOGI(TAG, "mDNS orbit-pc.local -> %s", descoberto);
                    } else {
                        orbit_lock();
                        if (!strcmp(s_mdns_ssid, ssid)) s_mdns_ip[0] = 0;
                        if (!strcmp(s_fixar_ssid, ssid)) s_fixar_ssid[0] = 0;
                        orbit_unlock();
                    }
                }
            }
        }
        free(resp);
        if (st > 0) {
            consultar_tarefas(url, chave, sess, etag_tasks, sizeof etag_tasks, &tasks_paginado);
            consultar_agenda(url, chave, sess, etag_ag, sizeof etag_ag);
            consultar_mensagens(url, chave, sess, etag_msg, sizeof etag_msg);
            consultar_revisao(url, chave, sess, etag_rev, sizeof etag_rev);
        }
        for (int s = 0; s < espera_s; s++) {
            if (s_sinc_agora) {
                s_sinc_agora = false;
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    }
    http_sess_close(sess);
}

void orbit_sincronizar_agora(void) { s_sinc_agora = true; }

void orbit_iniciar(void)
{
    orbit_garantir_lock();
    descanso_eco_registrar_ao_acordar(orbit_sincronizar_agora);
    char *cache = persist_load(ORBIT_CACHE_KEY, ORBIT_MAX_BYTES + 1, NULL);
    orbit_resumo_t r;
    if (cache && orbit_ler(cache, &r)) {
        orbit_lock();
        s_resumo = r;
        s_tem = true;
        s_recebido_em = (time_t)r.gerado;
        s_recebido_us = esp_timer_get_time() - (int64_t)(ORBIT_VALIDADE_S + 1) * 1000000;
        orbit_unlock();
    }
    free(cache);

    char *ct = persist_load(ORBIT_CACHE_TAREFAS_KEY, ORBIT_MAX_TAREFAS_BYTES + 1, NULL);
    if (ct) {
        orbit_tarefas_t *tr = orbit_tarefas_novo();
        if (tr && orbit_tarefas_ler(ct, tr)) {
            orbit_lock();
            s_tarefas = tr;
            s_tem_tarefas = true;
            s_tarefas_em = time(NULL);
            s_tarefas_us = esp_timer_get_time() - (int64_t)(ORBIT_VALIDADE_S + 1) * 1000000;
            orbit_unlock();
        } else {
            free(tr);
        }
        free(ct);
    }

    nvs_handle_t h;
    if (nvs_open("orbit", NVS_READONLY, &h) == ESP_OK) {
        size_t n = sizeof s_url;
        nvs_get_str(h, "url", s_url, &n);
        n = sizeof s_chave;
        nvs_get_str(h, "key", s_chave, &n);
        perfil_rede_t perfis[ORBIT_PERFIS_REDE];
        n = sizeof perfis;
        if (nvs_get_blob(h, "rede_v1", perfis, &n) == ESP_OK && n == sizeof perfis) {
            for (size_t i = 0; i < ORBIT_PERFIS_REDE; i++) {
                perfis[i].ssid[sizeof perfis[i].ssid - 1] = '\0';
                perfis[i].url[sizeof perfis[i].url - 1] = '\0';
            }
            memcpy(s_perfis, perfis, sizeof s_perfis);
        }
        nvs_close(h);
    }
    xTaskCreate(tarefa, "orbit", 6144, NULL, 3, NULL);
}
