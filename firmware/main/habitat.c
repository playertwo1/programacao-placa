#include "habitat.h"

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
#include "net.h"
#include "nvs.h"
#include "persist.h"
#include "sdkconfig.h"
#include "util.h"

static const char *TAG = "habitat";
#define MAX_BYTES 768
#define CACHE "cache-habitat"
#define HAB_POLL_S 5
#define HAB_BACKOFF_MAX_S 60
#define HAB_HTTP_TIMEOUT_MS 8000

static SemaphoreHandle_t s_lock;
static hab_resumo_t s_resumo;
static bool s_tem;
static bool s_ao_vivo;
static time_t s_recebido_em;
static int64_t s_recebido_us;
static char s_url[160], s_chave[96];
static int s_tema;
static char s_morador[HAB_N][24] = {"clawd", "cloudling", "atom"};
static int s_ultimo_http;
static time_t s_ultima_tentativa_em;
static volatile bool s_acordar;

static const char *const k_nomes[HAB_N + 1] = {"claude", "codex", "antigravity", NULL};

static bool dentro(const cJSON *obj, const char *const *permitidos)
{
    for (const cJSON *c = obj->child; c; c = c->next) {
        bool achou = false;
        for (const char *const *p = permitidos; *p; p++) achou |= c->string && !strcmp(c->string, *p);
        if (!achou) return false;
    }
    return true;
}

static bool bit(const cJSON *o, const char *campo, int8_t *saida)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, campo);
    *saida = HAB_AUSENTE;
    if (!v) return true;
    if (!cJSON_IsBool(v)) return false;
    *saida = cJSON_IsTrue(v) ? 1 : 0;
    return true;
}

bool habitat_ler(const char *json, hab_resumo_t *r)
{
    if (!json || strlen(json) > MAX_BYTES) return false;
    cJSON *j = cJSON_Parse(json);
    bool ok = false;
    if (!cJSON_IsObject(j)) goto fim;
    static const char *const raiz[] = {"schema", "generatedAt", "agents", NULL};
    if (!dentro(j, raiz)) goto fim;
    const cJSON *schema = cJSON_GetObjectItemCaseSensitive(j, "schema");
    if (!cJSON_IsNumber(schema) || schema->valuedouble != 1) goto fim;
    *r = (hab_resumo_t){0};
    const cJSON *g = cJSON_GetObjectItemCaseSensitive(j, "generatedAt");
    if (!cJSON_IsString(g) || !util_parse_iso_utc(g->valuestring, &r->gerado)) goto fim;
    for (int i = 0; i < HAB_N; i++) r->a[i] = (hab_agente_resumo_t){HAB_AUSENTE, HAB_AUSENTE, HAB_AUSENTE, 0, false};
    const cJSON *ags = cJSON_GetObjectItemCaseSensitive(j, "agents");
    if (!cJSON_IsObject(ags) || !dentro(ags, k_nomes)) goto fim;
    for (int i = 0; i < HAB_N; i++) {
        const cJSON *a = cJSON_GetObjectItemCaseSensitive(ags, k_nomes[i]);
        if (!a) continue;
        static const char *const p[] = {"working", "attention", "lastDoneAt", "hooks", NULL};
        if (!cJSON_IsObject(a) || !dentro(a, p)) goto fim;
        hab_agente_resumo_t *x = &r->a[i];
        if (!bit(a, "working", &x->trabalhando) || !bit(a, "attention", &x->atencao) || !bit(a, "hooks", &x->ganchos)) goto fim;
        const cJSON *f = cJSON_GetObjectItemCaseSensitive(a, "lastDoneAt");
        if (f) {
            if (cJSON_IsNull(f)) x->fim_ok = true;
            else if (cJSON_IsString(f) && util_parse_iso_utc(f->valuestring, &x->fim)) x->fim_ok = true;
            else goto fim;
        }
    }
    ok = true;
fim:
    cJSON_Delete(j);
    return ok;
}

static void garantir_lock(void)
{
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
}

// O resumo chega a cada 5 s e o generatedAt sempre muda; regravar a FAT (e o SD) a cada leitura gasta
// a flash à toa. Grava quando algum agente muda ou a cada HAB_GRAVAR_MIN_S, para o boot mostrar algo recente.
#define HAB_GRAVAR_MIN_S 600
static int64_t s_gravado_us;
static bool s_gravado;

static bool mesmos_agentes(const hab_resumo_t *x, const hab_resumo_t *y)
{
    for (int i = 0; i < HAB_N; i++) {
        const hab_agente_resumo_t *a = &x->a[i], *b = &y->a[i];
        if (a->trabalhando != b->trabalhando || a->atencao != b->atencao || a->ganchos != b->ganchos ||
            a->fim_ok != b->fim_ok || (a->fim_ok && a->fim != b->fim)) return false;
    }
    return true;
}

static void guardar(const hab_resumo_t *r, bool persistir, const char *json)
{
    garantir_lock();
    time_t agora = time(NULL);
    int64_t agora_us = esp_timer_get_time();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    persistir = persistir && (!s_gravado || !s_tem || !mesmos_agentes(&s_resumo, r) ||
                              agora_us - s_gravado_us >= (int64_t)HAB_GRAVAR_MIN_S * 1000000);
    s_resumo = *r;
    s_tem = true;
    s_ao_vivo = true;
    s_recebido_em = agora >= 1700000000 ? agora : r->gerado;
    s_recebido_us = agora_us;
    xSemaphoreGive(s_lock);
    if (persistir && json && persist_save(CACHE, json)) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_gravado = true;
        s_gravado_us = agora_us;
        xSemaphoreGive(s_lock);
    }
}

bool habitat_injetar(const char *json)
{
    hab_resumo_t r;
    if (!habitat_ler(json, &r)) return false;
    guardar(&r, true, json);
    return true;
}

void habitat_esquecer(void)
{
    garantir_lock();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_tem = false;
    s_ao_vivo = false;
    xSemaphoreGive(s_lock);
}

orbit_estado_t habitat_obter(hab_resumo_t *saida, time_t *recebido_em)
{
    garantir_lock();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    orbit_estado_t e = ORBIT_NUNCA;
    if (s_tem) {
        if (saida) *saida = s_resumo;
        if (recebido_em) *recebido_em = s_recebido_em;
        // Cache lido no boot (s_ao_vivo == false) nunca vale como atual.
        int64_t idade_s = (esp_timer_get_time() - s_recebido_us) / 1000000;
        bool velho = !s_ao_vivo || idade_s > HAB_VALIDADE_S;
        e = velho ? ORBIT_DESATUALIZADO : ORBIT_ATUAL;
    }
    xSemaphoreGive(s_lock);
    return e;
}

void habitat_definir_acesso(const char *url, const char *chave)
{
    garantir_lock();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (url) {
        snprintf(s_url, sizeof s_url, "%s", url);
        size_t n = strlen(s_url);
        while (n > 0 && s_url[n - 1] == '/') s_url[--n] = 0;
    }
    if (chave) snprintf(s_chave, sizeof s_chave, "%s", chave);
    s_acordar = true;
    xSemaphoreGive(s_lock);
    nvs_handle_t h;
    if (nvs_open("habitat", NVS_READWRITE, &h) == ESP_OK) {
        if (url) nvs_set_str(h, "url", s_url);
        if (chave) nvs_set_str(h, "key", chave);
        nvs_commit(h);
        nvs_close(h);
    }
}

void habitat_obter_url(char *saida, size_t n)
{
    if (!saida || !n) return;
    garantir_lock();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    snprintf(saida, n, "%s", s_url);
    xSemaphoreGive(s_lock);
}

int habitat_obter_tema(void)
{
    garantir_lock();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int t = s_tema;
    xSemaphoreGive(s_lock);
    return t;
}

void habitat_definir_tema(int tema)
{
    if (tema < 0) tema = 0;
    if (tema > 3) tema = 3;
    garantir_lock();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_tema = tema;
    xSemaphoreGive(s_lock);
    nvs_handle_t h;
    if (nvs_open("habitat", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, "tema", (int32_t)tema);
        nvs_commit(h);
        nvs_close(h);
    }
}

void habitat_obter_morador(int agente, char *id_out, size_t n)
{
    if (!id_out || !n) return;
    if (agente < 0 || agente >= HAB_N) { id_out[0] = 0; return; }
    garantir_lock();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    snprintf(id_out, n, "%s", s_morador[agente]);
    xSemaphoreGive(s_lock);
}

void habitat_definir_morador(int agente, const char *id)
{
    if (agente < 0 || agente >= HAB_N || !id || !id[0]) return;
    garantir_lock();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    snprintf(s_morador[agente], sizeof s_morador[agente], "%s", id);
    xSemaphoreGive(s_lock);
    nvs_handle_t h;
    if (nvs_open("habitat", NVS_READWRITE, &h) == ESP_OK) {
        char k[8];
        snprintf(k, sizeof k, "mor%d", agente);
        nvs_set_str(h, k, s_morador[agente]);
        nvs_commit(h);
        nvs_close(h);
    }
}

void habitat_saude_obter(hab_saude_t *saida)
{
    if (!saida) return;
    garantir_lock();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *saida = (hab_saude_t){
        .configurado = s_url[0] != 0,
        .tem_chave = s_chave[0] != 0,
        .ao_vivo = s_ao_vivo,
        .ultimo_http = s_ultimo_http,
        .ultima_leitura_em = s_tem ? s_recebido_em : 0,
        .ultima_tentativa_em = s_ultima_tentativa_em,
    };
    xSemaphoreGive(s_lock);
}

static void tarefa(void *arg)
{
    (void)arg;
    int espera_s = HAB_POLL_S;
    for (;;) {
        char url[160], chave[96];
        xSemaphoreTake(s_lock, portMAX_DELAY);
        snprintf(url, sizeof url, "%s", s_url);
        snprintf(chave, sizeof chave, "%s", s_chave);
        s_acordar = false;
        xSemaphoreGive(s_lock);

        if (!url[0]) {
            for (int i = 0; i < 5 && !s_acordar; i++) vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }
        if (!net_connected()) {
            espera_s = HAB_POLL_S;
            for (int i = 0; i < 2 && !s_acordar; i++) vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }

        size_t ulen = strlen(url);
        while (ulen > 0 && url[ulen - 1] == '/') url[--ulen] = 0;
        const char *suf = "/api/device/summary";
        size_t slen = strlen(suf);
        char rota[200];
        if (ulen >= slen && strcmp(url + ulen - slen, suf) == 0) {
            snprintf(rota, sizeof rota, "%s", url);
        } else {
            snprintf(rota, sizeof rota, "%s%s", url, suf);
        }
        char *resp = NULL;
        int st = http_request_psram(rota, HTTP_METHOD_GET, chave, NULL, NULL, 0,
                                    HAB_HTTP_TIMEOUT_MS, &resp, MAX_BYTES + 1);
        time_t agora = time(NULL);
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_ultimo_http = st;
        s_ultima_tentativa_em = agora >= 1700000000 ? agora : 0;
        xSemaphoreGive(s_lock);

        if (st == 200 && resp && habitat_injetar(resp)) {
            espera_s = HAB_POLL_S;
        } else {
            if (st == 200) ESP_LOGW(TAG, "resumo recusado");
            else ESP_LOGW(TAG, "consulta falhou (http %d)", st);
            espera_s = espera_s < HAB_BACKOFF_MAX_S ? espera_s * 2 : HAB_BACKOFF_MAX_S;
            if (espera_s > HAB_BACKOFF_MAX_S) espera_s = HAB_BACKOFF_MAX_S;
        }
        free(resp);
        for (int s = 0; s < espera_s && !s_acordar; s++) vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

void habitat_iniciar(void)
{
    garantir_lock();
    char *cache = persist_load(CACHE, MAX_BYTES + 1, NULL);
    if (cache) {
        hab_resumo_t r;
        if (habitat_ler(cache, &r)) {
            xSemaphoreTake(s_lock, portMAX_DELAY);
            s_resumo = r;
            s_tem = true;
            s_ao_vivo = false;
            s_recebido_em = r.gerado;
            s_recebido_us = esp_timer_get_time() - (int64_t)(HAB_VALIDADE_S + 1) * 1000000;
            xSemaphoreGive(s_lock);
            ESP_LOGI(TAG, "cache-habitat lido (desatualizado até chegar um resumo novo)");
        }
        free(cache);
    }
    nvs_handle_t h;
    if (nvs_open("habitat", NVS_READONLY, &h) == ESP_OK) {
        size_t n = sizeof s_url;
        if (nvs_get_str(h, "url", s_url, &n) == ESP_OK) {
            size_t len = strlen(s_url);
            while (len > 0 && s_url[len - 1] == '/') s_url[--len] = 0;
        }
        n = sizeof s_chave;
        nvs_get_str(h, "key", s_chave, &n);
        int32_t tm_v = 0;
        if (nvs_get_i32(h, "tema", &tm_v) == ESP_OK && tm_v >= 0 && tm_v <= 3) s_tema = (int)tm_v;
        for (int i = 0; i < HAB_N; i++) {
            char k[8];
            snprintf(k, sizeof k, "mor%d", i);
            size_t mn = sizeof s_morador[i];
            nvs_get_str(h, k, s_morador[i], &mn);
        }
        nvs_close(h);
    }
#ifndef CONFIG_APP_TRABALHO
    xTaskCreate(tarefa, "habitat", 6144, NULL, 3, NULL);
#endif
}

// ---------- Casa Viva ----------

static void trocar(casa_morador_t *m, casa_fase_t f, int64_t agora)
{
    m->fase = f;
    m->desde_ms = agora;
}

void casa_passo(casa_morador_t *m, int trabalhando, int atencao, int64_t agora)
{
    if (atencao != HAB_AUSENTE) m->janela = atencao == 1;
    int64_t t = agora - m->desde_ms;
    bool trab = trabalhando == 1;
    switch (m->fase) {
    case CASA_EM_CASA:
        if (trab) trocar(m, CASA_SAINDO, agora);
        break;
    case CASA_SAINDO:
        if (t >= CASA_SAIDA_MS) trocar(m, trab ? CASA_TRABALHANDO : CASA_COMEMORANDO, agora);
        break;
    case CASA_TRABALHANDO:
        if (trabalhando == 0) trocar(m, CASA_COMEMORANDO, agora);  // ausente não conclui nada
        break;
    case CASA_COMEMORANDO:
        if (t >= CASA_FESTA_MS) trocar(m, CASA_VOLTANDO, agora);
        break;
    case CASA_VOLTANDO:
        if (t >= CASA_VOLTA_MS) trocar(m, trab ? CASA_SAINDO : CASA_EM_CASA, agora);
        break;
    }
}

int casa_cena(const casa_morador_t m[HAB_N])
{
    int c = 0;
    for (int i = 0; i < HAB_N; i++) if (m[i].fase != CASA_EM_CASA) c |= 1 << i;
    return c;
}

void casa_cena_nome(int cena, char out[4])
{
    out[0] = cena & 1 ? '1' : '0';
    out[1] = cena & 2 ? '1' : '0';
    out[2] = cena & 4 ? '1' : '0';
    out[3] = 0;
}
