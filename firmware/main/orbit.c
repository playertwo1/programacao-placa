#include "orbit_int.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

static const char *TAG = "orbit";

static SemaphoreHandle_t s_lock;
static orbit_resumo_t s_resumo;
static bool s_tem;
static time_t s_recebido_em;
static int64_t s_recebido_us;
static char s_url[160], s_chave[96];

typedef struct {
    char ssid[33];
    char url[160];
} perfil_rede_t;
static perfil_rede_t s_perfis[ORBIT_PERFIS_REDE];

static orbit_tarefas_t *s_tarefas;
static bool s_tem_tarefas;
static time_t s_tarefas_em;
static int64_t s_tarefas_us;
static orbit_agenda_t *s_agenda;
static bool s_tem_agenda;
static time_t s_agenda_em;
static int64_t s_agenda_us;
static orbit_mensagem_t s_msg;
static bool s_tem_msg;
static time_t s_msg_em;
static int64_t s_msg_us;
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
    if (!s_perfis[0].ssid[0] && !s_perfis[1].ssid[0]) return s_url;
    if (!net_connected()) return "";
    char ssid[33];
    net_ssid(ssid, sizeof ssid);
    for (size_t i = 0; i < ORBIT_PERFIS_REDE; i++)
        if (s_perfis[i].ssid[0] && !strcmp(s_perfis[i].ssid, ssid)) return s_perfis[i].url;
    return "";
}

void orbit_acesso(char *base, size_t nb, char *chave, size_t nc)
{
    orbit_lock();
    snprintf(base, nb, "%s", orbit_url_da_rede_locked());
    snprintf(chave, nc, "%s", s_chave);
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

static void guardar_tarefas(const orbit_tarefas_t *r)
{
    orbit_garantir_lock();
    orbit_lock();
    if (!s_tarefas) s_tarefas = orbit_tarefas_novo();
    if (s_tarefas) {
        *s_tarefas = *r;
        s_tem_tarefas = true;
        s_tarefas_em = time(NULL);
        s_tarefas_us = esp_timer_get_time();
        s_versao++;
    }
    orbit_unlock();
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

static void guardar_mensagem(const orbit_mensagem_t *m)
{
    orbit_garantir_lock();
    orbit_lock();
    s_msg = *m;
    s_tem_msg = true;
    s_msg_em = time(NULL);
    s_msg_us = esp_timer_get_time();
    s_versao++;
    orbit_unlock();
}

orbit_estado_t orbit_mensagem_obter(orbit_mensagem_t *saida, time_t *recebido_em)
{
    orbit_garantir_lock();
    orbit_lock();
    bool tem = s_tem_msg;
    if (tem && saida) *saida = s_msg;
    if (tem && recebido_em) *recebido_em = s_msg_em;
    bool velho = tem && (esp_timer_get_time() - s_msg_us) > (int64_t)ORBIT_VALIDADE_S * 1000000;
    orbit_unlock();
    return !tem ? ORBIT_NUNCA : velho ? ORBIT_DESATUALIZADO : ORBIT_ATUAL;
}

bool orbit_mensagem_injetar(const char *json)
{
    orbit_mensagem_t m;
    if (!orbit_mensagem_ler(json, &m)) return false;
    guardar_mensagem(&m);
    return true;
}

uint32_t orbit_versao(void)
{
    orbit_garantir_lock();
    orbit_lock();
    uint32_t v = s_versao;
    orbit_unlock();
    return v;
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
    if (st != 200) ESP_LOGW(TAG, "post %s falhou (http %d)", p->caminho, st);
    else if (!strcmp(p->caminho, "/api/device/tasks")) s_sinc_agora = true;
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

static void despachar(uint32_t id, const char *acao, const char *corpo)
{
    if (id == 0) return;
    char caminho[64];
    snprintf(caminho, sizeof caminho, "/api/device/tasks/%u/%s", (unsigned)id, acao);
    despachar_rota(caminho, corpo);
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

void orbit_tarefa_concluir(uint32_t id)
{
    orbit_garantir_lock();
    orbit_lock();
    if (s_tarefas)
        for (int i = 0; i < s_tarefas->n; i++)
            if (s_tarefas->t[i].id == id) s_tarefas->t[i].feita = true;
    s_versao++;
    orbit_unlock();
    despachar(id, "done", "{}");
}

void orbit_tarefa_adiar(uint32_t id, bool amanha, const char *hhmm)
{
    char corpo[48];
    if (amanha || !hhmm) snprintf(corpo, sizeof corpo, "{\"preset\":\"tomorrow\"}");
    else snprintf(corpo, sizeof corpo, "{\"preset\":\"later_today\",\"time\":\"%.5s\"}", hhmm);
    orbit_garantir_lock();
    orbit_lock();
    if (s_tarefas)
        for (int i = 0; i < s_tarefas->n; i++)
            if (s_tarefas->t[i].id == id) {
                memmove(&s_tarefas->t[i], &s_tarefas->t[i + 1], (size_t)(s_tarefas->n - i - 1) * sizeof(orbit_tarefa_t));
                s_tarefas->n--;
                if (s_tarefas->total > 0) s_tarefas->total--;
                break;
            }
    s_versao++;
    orbit_unlock();
    despachar(id, "snooze", corpo);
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
    orbit_unlock();
    nvs_handle_t h;
    if (nvs_open("orbit", NVS_READWRITE, &h) == ESP_OK) {
        if (url) nvs_set_str(h, "url", url);
        if (chave) nvs_set_str(h, "key", chave);
        nvs_commit(h);
        nvs_close(h);
    }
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
    if (salvo) memcpy(s_perfis, perfis, sizeof s_perfis);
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

static void consultar_tarefas(const char *url, const char *chave)
{
    orbit_tarefas_t *acc = orbit_tarefas_novo();
    if (!acc) return;
    char rota[220];
    bool ok = false;
    for (int pagina = 0; pagina < ORBIT_TAREFAS_MAX / 20; pagina++) {
        snprintf(rota, sizeof rota, "%s/api/device/tasks?v=2&offset=%d&limit=20", url, acc->n);
        char *resp = NULL;
        int st = http_request_psram(rota, HTTP_METHOD_GET, chave, NULL, NULL, 0, 8000, &resp, ORBIT_MAX_TAREFAS_BYTES + 1);
        bool mais = false;
        ok = st == 200 && resp && orbit_tarefas_ler_pagina(resp, acc, &mais);
        free(resp);
        if (!ok || !mais) break;
    }
    if (ok) guardar_tarefas(acc);
    free(acc);
}

static void consultar_agenda(const char *url, const char *chave)
{
    orbit_agenda_t *ag = orbit_agenda_novo();
    if (!ag) return;
    char rota[200];
    snprintf(rota, sizeof rota, "%s/api/device/agenda", url);
    char *resp = NULL;
    int st = http_request_psram(rota, HTTP_METHOD_GET, chave, NULL, NULL, 0, 8000, &resp, ORBIT_MAX_AGENDA_BYTES + 1);
    if (st == 200 && resp && orbit_agenda_ler(resp, ag)) guardar_agenda(ag);
    free(resp);
    free(ag);
}

static void consultar_mensagem(const char *url, const char *chave)
{
    char rota[200];
    snprintf(rota, sizeof rota, "%s/api/device/messages/last", url);
    char *resp = NULL;
    int st = http_request_psram(rota, HTTP_METHOD_GET, chave, NULL, NULL, 0, 8000, &resp, ORBIT_MAX_MENSAGEM_BYTES + 1);
    orbit_mensagem_t m;
    if (st == 200 && resp && orbit_mensagem_ler(resp, &m)) guardar_mensagem(&m);
    free(resp);
}

static void tarefa(void *arg)
{
    (void)arg;
    int espera_s = 8;
    for (;;) {
        char url[160], chave[96];
        orbit_acesso(url, sizeof url, chave, sizeof chave);
        if (!url[0]) {
            vTaskDelay(pdMS_TO_TICKS(5000));
            continue;
        }
        if (!net_connected()) {
            espera_s = 8;
            vTaskDelay(pdMS_TO_TICKS(2000));
            continue;
        }
        char rota[200];
        snprintf(rota, sizeof rota, "%s/api/device/summary?v=1.1", url);
        char *resp = NULL;
        int st = http_request_psram(rota, HTTP_METHOD_GET, chave, NULL, NULL, 0, 8000, &resp, ORBIT_MAX_BYTES + 1);
        orbit_resumo_t r;
        if (st == 200 && resp && orbit_ler(resp, &r)) {
            guardar_resumo(&r, true, resp);
            espera_s = 8;
        } else {
            ESP_LOGW(TAG, "consulta falhou (http %d)", st);
            espera_s = 12;
        }
        free(resp);
        if (st > 0) {
            consultar_tarefas(url, chave);
            consultar_agenda(url, chave);
            consultar_mensagem(url, chave);
        }
        for (int s = 0; s < espera_s; s++) {
            if (s_sinc_agora) {
                s_sinc_agora = false;
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    }
}

void orbit_sincronizar_agora(void) { s_sinc_agora = true; }

void orbit_iniciar(void)
{
    orbit_garantir_lock();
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
