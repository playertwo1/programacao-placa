/* Atividade, ritmo, alerta e histórico adaptados do VibePulse.
 * https://github.com/niclasvestlund-YT/vibepulse
 * MIT License
 *
 * Copyright (c) 2026 Niclas Vestlund
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */
// Hub unificado em tarefa unica na PSRAM:
// - Painel de uso (Claude/Codex 5h e semana, LAN ou Relay, U1/U2)
// - Pedidos de agentes com decisão assinada (P2)
// - Voz WAV pelo PC na rede local (V6); tarefas/pareamento agora vivem em mqtt_link.c
// - Agenda do dia via Relay (V9.4/V9.5)
#include "ui_common.h"
#include "hub.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "ai.h"
#include "audio.h"
#include "cJSON.h"
#include "esp_attr.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "sdkconfig.h"
#ifdef CONFIG_APP_DEV_TOOLS
#include "esp_http_server.h"
#endif
#include "esp_log.h"
#include "esp_timer.h"
#include "crypto_box.h"
#include "http_util.h"
#include "mqtt_link.h"
#include "persist.h"
#include "util.h"
#include "fonts.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "mbedtls/base64.h"
#include "net.h"
#include "nvs.h"
#include "portal.h"
#include "sdkconfig.h"

#define NVS_NS           "hub"
#define DANGER_HOLD_MS   2000
#define HTTP_SMALL_MAX   4096
#define HTTP_VOICE_MAX   (96 * 1024)

static const char *TAG = "hub";

typedef struct {
    char time[16];
    char title[64];
} agenda_ev_t;

static EXT_RAM_BSS_ATTR char s_usage_url[128];
static EXT_RAM_BSS_ATTR char s_bridge_url[128];
static EXT_RAM_BSS_ATTR char s_bridge_key[80];
static EXT_RAM_BSS_ATTR char s_relay_url[128];
static EXT_RAM_BSS_ATTR char s_relay_key[128];

static EXT_RAM_BSS_ATTR hub_usage_t s_usage;
static EXT_RAM_BSS_ATTR agenda_ev_t s_agenda[6];
static int s_agenda_count = 0;

#define STATUS_VALIDADE_MS 120000
#define AGENTES 3
#define STATUS_JOBS_MAX (AGENTES * 4)

typedef struct {
    uint32_t idade_ms;
    uint8_t provedor;
    uint8_t estado;
    char projeto[48];
    char modelo[24];
    char esforco[16];
    char atividade[20];
} status_job_t;

typedef struct {
    int64_t recebido_us;
    double seq;
    unsigned total;
    status_job_t jobs[STATUS_JOBS_MAX];
} status_agentes_t;

#define HIST_SEMANAS 20
#define HIST_DIAS 7
#define HIST_TOTAL (HIST_SEMANAS * HIST_DIAS)
#define HIST_JSON_MAX (16 * 1024)
#define HIST_LADO 19
#define HIST_PASSO 22
#define HIST_LARGURA (HIST_SEMANAS * HIST_PASSO)
#define HIST_ALTURA (HIST_DIAS * HIST_PASSO)

typedef struct {
    int8_t pico, atividade;
} dia_historico_t;

typedef struct {
    dia_historico_t dias[HIST_TOTAL];
    uint16_t semanas_max, dias_max;
    int16_t pico_medio;
} provedor_historico_t;

typedef struct {
    provedor_historico_t provedores[2];
    int16_t sequencia;
    bool disponivel, antigo;
} historico_t;

static EXT_RAM_BSS_ATTR historico_t s_historico, s_historico_previa;
static EXT_RAM_BSS_ATTR uint16_t s_grade_historico[HIST_LARGURA * HIST_ALTURA];
static EXT_RAM_BSS_ATTR lv_image_dsc_t s_imagem_historico;
static EXT_RAM_BSS_ATTR char *s_json_historico_salvo;
static unsigned s_rev_historico, s_rev_historico_ui;
static lv_obj_t *s_painel_historico;
static bool s_historico_codex, s_historico_em_previa;

static EXT_RAM_BSS_ATTR status_agentes_t s_status_agentes;
#ifdef CONFIG_APP_DEV_TOOLS
static EXT_RAM_BSS_ATTR status_agentes_t s_status_preview;
static EXT_RAM_BSS_ATTR bool s_preview_status;
#else
#define s_preview_status false
#endif
static EXT_RAM_BSS_ATTR lv_obj_t *s_lista_jobs;

typedef struct {
    char id[33], hash[65], projeto[65], titulo[97], pergunta[97];
    time_t vence;
    unsigned opcoes;
    bool codex, aprovar;
} pedido_t;

typedef enum { CHAMAR, DECIDIR, ENVIANDO, FEITO } etapa_pedido_t;
typedef enum { SEM_DECISAO, APROVAR, NEGAR, TERMINAL, PANICO } decisao_t;
static EXT_RAM_BSS_ATTR pedido_t s_pedido, s_exibido, s_envio;
static EXT_RAM_BSS_ATTR char s_ultimo_id[33];
static etapa_pedido_t s_etapa;
static decisao_t s_decisao;
static bool s_panico_na_fila;
static int s_resultado;
static bool s_previa_pedido;
static lv_obj_t *s_anel_pedido;
static int s_angulo_pedido;
static int64_t s_prazo_ui, s_proximo_toque;
static unsigned s_toques;
static time_t s_inicio_alerta;

static volatile hub_bridge_mode_t s_bridge_mode = HUB_BRIDGE_ALONE;
static SemaphoreHandle_t s_lock = NULL;
static persist_debounce_t s_save_db;

#define LAN_VALIDADE_US 5000000LL
#define MQTT_VALIDADE_US 20000000LL

typedef struct hub_mqtt_dados {
    int64_t ultima_us;
    unsigned recebidos;
    status_agentes_t status;
    pedido_t pedido;
    hub_usage_t uso;
    historico_t historico;
} hub_mqtt_dados_t;

static EXT_RAM_BSS_ATTR hub_mqtt_dados_t s_mqtt;
static EXT_RAM_BSS_ATTR int64_t s_lan_us;

typedef enum { FONTE_NENHUMA, FONTE_LAN, FONTE_MQTT } fonte_t;

static fonte_t fonte_em(int64_t lan_us, int64_t mqtt_us, int64_t agora_us)
{
    if (lan_us && agora_us - lan_us < LAN_VALIDADE_US) return FONTE_LAN;
    if (agora_us >= LAN_VALIDADE_US && mqtt_us &&
        agora_us - mqtt_us < MQTT_VALIDADE_US) return FONTE_MQTT;
    return FONTE_NENHUMA;
}

static fonte_t fonte_locked(void)
{
    return fonte_em(s_lan_us, mqtt_link_connected() ? s_mqtt.ultima_us : 0,
                    esp_timer_get_time());
}

static bool mqtt_assumiu(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool ativo = fonte_locked() == FONTE_MQTT;
    xSemaphoreGive(s_lock);
    return ativo;
}

// Telas LVGL
static lv_obj_t *s_usage_panel = NULL;
static lv_obj_t *s_agent_panel = NULL;
static lv_obj_t *s_pair_panel = NULL;
static void on_save_timer(void)
{
    struct {
        char u[128], b[128], bk[80], r[128], rk[128];
    } *urls = heap_caps_malloc(sizeof(*urls), MALLOC_CAP_SPIRAM);
    if (!urls) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(urls->u, s_usage_url, sizeof(urls->u));
    strlcpy(urls->b, s_bridge_url, sizeof(urls->b));
    strlcpy(urls->bk, s_bridge_key, sizeof(urls->bk));
    strlcpy(urls->r, s_relay_url, sizeof(urls->r));
    strlcpy(urls->rk, s_relay_key, sizeof(urls->rk));
    xSemaphoreGive(s_lock);

    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_str(h, "u_url", urls->u);
        nvs_set_str(h, "b_url", urls->b);
        nvs_set_str(h, "b_key", urls->bk);
        nvs_set_str(h, "r_url", urls->r);
        nvs_set_str(h, "r_key", urls->rk);
        nvs_commit(h);
        nvs_close(h);
    }
    free(urls);
}

static void schedule_save(void)
{
    persist_debounce_kick(&s_save_db);
}

static void reset_usage_locked(void)
{
    s_usage.claude_5h_pct = -1;
    s_usage.claude_5h_min = -1;
    s_usage.claude_wk_pct = -1;
    s_usage.claude_wk_min = -1;
    s_usage.codex_5h_pct = -1;
    s_usage.codex_5h_min = -1;
    s_usage.codex_wk_pct = -1;
    s_usage.codex_wk_min = -1;
    s_usage.claude_modelo_sem_pct = -1;
    s_usage.claude_modelo_sem_min = -1;
    s_usage.claude_modelo_sem_rotulo[0] = '\0';
    s_usage.claude_ritmo = (hub_ritmo_t){0};
    s_usage.codex_ritmo = (hub_ritmo_t){0};
    s_usage.claude_stale = true;
    s_usage.codex_stale = true;
    s_usage.has_data = false;
    s_usage.online = false;
    s_usage.via_relay = false;
}

bool hub_command_is_dangerous(const char *tool, const char *cmd)
{
    static const char *const k_pats[] = {
        "rm ", "del ", "remove-item", "git push", "wrangler deploy",
        "publish", "format", "--force", "reset --hard",
    };
    for (size_t i = 0; i < sizeof(k_pats) / sizeof(k_pats[0]); i++) {
        if ((cmd && str_contains_ci(cmd, k_pats[i])) ||
            (tool && str_contains_ci(tool, k_pats[i]))) {
            return true;
        }
    }
    return false;
}

bool hub_approval_gate_allows(bool dangerous, int held_ms)
{
    return !dangerous || held_ms >= DANGER_HOLD_MS;
}

static int json_opt_int(cJSON *obj, const char *key)
{
    cJSON *it = cJSON_GetObjectItem(obj, key);
    return cJSON_IsNumber(it) ? it->valueint : -1;
}

static const char *texto_json(const cJSON *obj, const char *chave);
static void copiar_rotulo(char *destino, size_t capacidade, const char *texto);

static double numero_ritmo(const cJSON *obj, const char *provedor, const char *campo)
{
    char chave[40];
    snprintf(chave, sizeof(chave), "%sForecast%s", provedor, campo);
    const cJSON *valor = cJSON_GetObjectItemCaseSensitive(obj, chave);
    return cJSON_IsNumber(valor) ? valor->valuedouble : NAN;
}

static hub_ritmo_t ler_ritmo(const cJSON *obj, const char *provedor)
{
    char chave[32];
    snprintf(chave, sizeof(chave), "%sForecastState", provedor);
    const char *estado = texto_json(obj, chave);
    if (!strcmp(estado, "collecting")) {
        return (hub_ritmo_t){.estado = HUB_RITMO_APRENDENDO};
    }
    if (!strcmp(estado, "at_reset")) {
        double pct = numero_ritmo(obj, provedor, "PctAtReset");
        double fator = numero_ritmo(obj, provedor, "PaceFactor");
        if (pct >= 0 && pct <= 100 && fator > 0 && fator <= 1000) {
            return (hub_ritmo_t){.estado = HUB_RITMO_ATE_RESET, .pct_no_reset = pct, .fator = fator};
        }
    }
    if (!strcmp(estado, "exhausts")) {
        double at = numero_ritmo(obj, provedor, "At");
        double min = numero_ritmo(obj, provedor, "OffsetMin");
        if (min >= INT32_MIN && min <= 0 && trunc(min) == min &&
            (min == 0 || (at > 0 && at < 253402300800.0 && trunc(at) == at))) {
            return (hub_ritmo_t){
                .estado = HUB_RITMO_ACABA, .acaba_em = min < 0 ? (int64_t)at : 0,
                .deslocamento_min = (int)min,
            };
        }
    }
    return (hub_ritmo_t){0};
}

static bool ler_uso(const char *json_str, bool via_relay, hub_usage_t *uso)
{
    cJSON *j = cJSON_Parse(json_str);
    if (!j || !cJSON_IsObject(j)) {
        cJSON_Delete(j);
        return false;
    }
    uso->claude_5h_pct = json_opt_int(j, "claudeSessionPct");
    uso->claude_5h_min = json_opt_int(j, "claudeSessionResetMin");
    uso->claude_wk_pct = json_opt_int(j, "claudeWeekPct");
    uso->claude_wk_min = json_opt_int(j, "claudeWeekResetMin");
    uso->codex_5h_pct = json_opt_int(j, "codexSessionPct");
    uso->codex_5h_min = json_opt_int(j, "codexSessionResetMin");
    uso->codex_wk_pct = json_opt_int(j, "codexWeekPct");
    uso->codex_wk_min = json_opt_int(j, "codexWeekResetMin");
    uso->ag_5h_pct = json_opt_int(j, "antigravitySessionPct");
    uso->ag_5h_min = json_opt_int(j, "antigravitySessionResetMin");
    uso->ag_wk_pct = json_opt_int(j, "antigravityWeekPct");
    uso->ag_wk_min = json_opt_int(j, "antigravityWeekResetMin");
    uso->claude_stale = cJSON_IsTrue(cJSON_GetObjectItem(j, "claudeStale"));
    uso->codex_stale = cJSON_IsTrue(cJSON_GetObjectItem(j, "codexStale"));
    uso->ag_stale = (uso->ag_5h_pct < 0) || cJSON_IsTrue(cJSON_GetObjectItem(j, "antigravityStale"));
    uso->has_data = true;
    uso->online = true;
    uso->via_relay = via_relay;
    uso->claude_ritmo = ler_ritmo(j, "claude");
    uso->codex_ritmo = ler_ritmo(j, "codex");
    uso->claude_modelo_sem_pct = json_opt_int(j, "claudeModelWeekPct");
    uso->claude_modelo_sem_min = json_opt_int(j, "claudeModelWeekResetMin");
    copiar_rotulo(uso->claude_modelo_sem_rotulo, sizeof(uso->claude_modelo_sem_rotulo),
                  texto_json(j, "claudeModelWeekLabel"));
    cJSON_Delete(j);
    return true;
}

static bool parse_usage_json(const char *json_str, bool via_relay)
{
    hub_usage_t uso = {0};
    if (!ler_uso(json_str, via_relay, &uso)) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_usage = uso;
    xSemaphoreGive(s_lock);
    return true;
}

static void derive_url_from_usage(const char *usage_url, const char *suffix, char *out, size_t len)
{
    const char *pos = strstr(usage_url, "/api/tokens");
    if (pos) {
        size_t prefix = (size_t)(pos - usage_url);
        if (prefix >= len) prefix = len - 1;
        memcpy(out, usage_url, prefix);
        out[prefix] = '\0';
        strlcat(out, suffix, len);
    } else {
        snprintf(out, len, "%s%s", usage_url, suffix);
    }
}

static const char *texto_json(const cJSON *obj, const char *chave)
{
    const char *texto = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(obj, chave));
    return texto ? texto : "";
}

// Aceita apenas rótulos, com limite em fronteira de caractere UTF-8.
static void copiar_rotulo(char *destino, size_t capacidade, const char *texto)
{
    if (strpbrk(texto, "/\\:\r\n\t")) texto = "";
    size_t n = strlen(texto);
    if (n >= capacidade) {
        n = capacidade - 1;
        while (n && ((unsigned char)texto[n] & 0xc0) == 0x80) n--;
    }
    memcpy(destino, texto, n);
    destino[n] = '\0';
}

static bool parse_status_agentes(const char *json, status_agentes_t *saida)
{
    cJSON *raiz = cJSON_ParseWithOpts(json, NULL, true);
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(raiz, "v");
    const cJSON *seq = cJSON_GetObjectItemCaseSensitive(raiz, "seq");
    const cJSON *agentes = cJSON_GetObjectItemCaseSensitive(raiz, "agents");
    bool valido = cJSON_IsNumber(v) && v->valuedouble == 2 &&
                  cJSON_IsNumber(seq) && cJSON_IsObject(agentes);
    if (valido) {
        static const char *const provedores[AGENTES] = {"claude", "codex", "antigravity"};
        *saida = (status_agentes_t){.recebido_us = esp_timer_get_time(), .seq = seq->valuedouble};
        for (unsigned p = 0; p < AGENTES; p++) {
            const cJSON *jobs = cJSON_GetObjectItemCaseSensitive(
                cJSON_GetObjectItemCaseSensitive(agentes, provedores[p]), "jobs");
            if (!cJSON_IsArray(jobs)) continue;
            const cJSON *item;
            unsigned i = 0;
            cJSON_ArrayForEach(item, jobs) {
                if (i++ == 4) break;
                const cJSON *idade = cJSON_GetObjectItemCaseSensitive(item, "updated_ms");
                if (!cJSON_IsNumber(idade) || idade->valuedouble < 0 ||
                    idade->valuedouble > STATUS_VALIDADE_MS) continue;
                const char *estado = texto_json(item, "state");
                status_job_t *job = &saida->jobs[saida->total];
                if (!strcmp(estado, "working")) job->estado = 1;
                else if (!strcmp(estado, "waiting")) job->estado = 2;
                else if (!strcmp(estado, "error")) job->estado = 3;
                else continue;
                job->idade_ms = idade->valuedouble;
                job->provedor = p;
                copiar_rotulo(job->projeto, sizeof(job->projeto), texto_json(item, "project"));
                const char *modelo = texto_json(item, "model");
                if (str_contains_ci(modelo, "opus")) modelo = "opus";
                else if (str_contains_ci(modelo, "sonnet")) modelo = "sonnet";
                else if (str_contains_ci(modelo, "haiku")) modelo = "haiku";
                copiar_rotulo(job->modelo, sizeof(job->modelo), modelo);
                copiar_rotulo(job->esforco, sizeof(job->esforco), texto_json(item, "effort"));
                copiar_rotulo(job->atividade, sizeof(job->atividade), texto_json(item, "activity"));
                saida->total++;
            }
        }
    }
    cJSON_Delete(raiz);
    return valido;
}

static bool hex_valido(const char *valor, size_t tamanho)
{
    return valor && strlen(valor) == tamanho &&
           strspn(valor, "0123456789abcdef") == tamanho;
}

static pedido_t ler_pedido(const char *json, bool lan, time_t agora)
{
    pedido_t pedido = {0};
    cJSON *raiz = cJSON_ParseWithOpts(json, NULL, true);
    const cJSON *p = lan ? cJSON_GetObjectItemCaseSensitive(raiz, "pending") : raiz;
    const char *id = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(p, "request_id"));
    const char *hash = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(p, "view_sha256"));
    const char *prov = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(p, "provider"));
    double vence = cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(p, "expires_at"));
    if (hex_valido(id, 32) && hex_valido(hash, 64) && prov &&
        (!strcmp(prov, "claude") || !strcmp(prov, "codex")) &&
        agora > 1700000000 && vence >= agora + 3 && vence <= agora + 86400) {
        strlcpy(pedido.id, id, sizeof(pedido.id));
        strlcpy(pedido.hash, hash, sizeof(pedido.hash));
        pedido.vence = (time_t)vence;
        pedido.codex = !strcmp(prov, "codex");
        pedido.aprovar = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(p, "can_approve"));
        const char *projeto = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(p, "project"));
        const char *titulo = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(p, "title"));
        const char *prompt = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(p, "prompt"));
        if (projeto && !strpbrk(projeto, "/\\:")) strlcpy(pedido.projeto, projeto, sizeof(pedido.projeto));
        strlcpy(pedido.titulo, titulo ? titulo : "Decisão pendente", sizeof(pedido.titulo));
        strlcpy(pedido.pergunta, prompt ? prompt : "", sizeof(pedido.pergunta));
        double opcoes = cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(p, "options_total"));
        if (opcoes >= 1 && opcoes <= 999) pedido.opcoes = (unsigned)opcoes;
    }
    cJSON_Delete(raiz);
    return pedido;
}

static bool consultar_status_agentes(void)
{
    char base[128], url[160];
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(base, s_usage_url[0] ? s_usage_url : s_bridge_url, sizeof(base));
    xSemaphoreGive(s_lock);
    if (!base[0]) return false;

    derive_url_from_usage(base, "/api/agent-status", url, sizeof(url));
    char *resp = NULL;
    int http = http_request_psram(url, HTTP_METHOD_GET, NULL, NULL, NULL, 0, 900, &resp, HTTP_SMALL_MAX);
    status_agentes_t status;
    bool ok = http == 200 && resp && parse_status_agentes(resp, &status);
    pedido_t pedido = ok ? ler_pedido(resp, true, time(NULL)) : (pedido_t){0};
    free(resp);
    if (ok) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_status_agentes = status;
        s_pedido = pedido;
        s_lan_us = status.recebido_us;
        xSemaphoreGive(s_lock);
    }
    return ok;
}

static int numero_historico(const cJSON *objeto, const char *campo, int maximo, int padrao)
{
    double valor = cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(objeto, campo));
    return valor >= 0 && valor <= maximo ? (int)round(valor) : padrao;
}

static bool ler_historico(const char *json, historico_t *saida)
{
    cJSON *raiz = cJSON_ParseWithOpts(json, NULL, true);
    bool ok = cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(raiz, "v")) == 1 &&
              cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(raiz, "weeks")) == HIST_SEMANAS;
    *saida = (historico_t){0};
    saida->sequencia = numero_historico(raiz, "codingStreakDays", INT16_MAX, -1);
    saida->antigo = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(raiz, "stale"));
    for (int p = 0; ok && p < 2; p++) {
        const cJSON *objeto = cJSON_GetObjectItemCaseSensitive(raiz, p ? "codex" : "claude");
        const cJSON *dias = cJSON_GetObjectItemCaseSensitive(objeto, "days");
        if (!cJSON_IsArray(dias) || cJSON_GetArraySize(dias) != HIST_TOTAL) {
            ok = false;
            break;
        }
        provedor_historico_t *prov = &saida->provedores[p];
        prov->semanas_max = numero_historico(objeto, "maxWeeks", UINT16_MAX, 0);
        prov->dias_max = numero_historico(objeto, "maxDays", UINT16_MAX, 0);
        prov->pico_medio = numero_historico(objeto, "avgPeakPct", 100, -1);
        int i = 0;
        const cJSON *dia;
        cJSON_ArrayForEach(dia, dias) {
            double pico = cJSON_GetNumberValue(cJSON_GetArrayItem(dia, 0));
            double atividade = cJSON_GetNumberValue(cJSON_GetArrayItem(dia, 1));
            if (!cJSON_IsArray(dia) || cJSON_GetArraySize(dia) != 2 ||
                !(pico >= -1 && pico <= 100 && trunc(pico) == pico) ||
                !(atividade >= -1 && atividade <= 2 && trunc(atividade) == atividade)) {
                ok = false;
                break;
            }
            prov->dias[i++] = (dia_historico_t){.pico = (int8_t)pico, .atividade = (int8_t)atividade};
        }
    }
    saida->disponivel = ok;
    cJSON_Delete(raiz);
    return ok;
}

// O autoteste usa um estado isolado e os mesmos parsers do recebimento real.
bool hub_mqtt_receber(hub_mqtt_dados_t *teste, hub_mqtt_topico_t topico,
                     const char *json, int64_t agora_us, time_t agora)
{
    if (!teste && !s_lock) return false;
    hub_mqtt_dados_t *dados = teste ? teste : &s_mqtt;
    if (!teste) xSemaphoreTake(s_lock, portMAX_DELAY);
    bool ok = false;
    if (agora_us - dados->ultima_us >= MQTT_VALIDADE_US) dados->recebidos = 0;
    switch (topico) {
    case HUB_MQTT_STATUS: {
        status_agentes_t status;
        ok = parse_status_agentes(json, &status);
        if (ok) {
            status.recebido_us = agora_us;
            dados->status = status;
        }
        break;
    }
    case HUB_MQTT_PEDIDO: {
        pedido_t pedido = ler_pedido(json, false, agora);
        ok = pedido.id[0] || !json[0] || !strcmp(json, "{}") || !strcmp(json, "null");
        if (ok) dados->pedido = pedido;
        break;
    }
    case HUB_MQTT_USO: {
        hub_usage_t uso = {0};
        ok = ler_uso(json, false, &uso);
        if (ok) {
            uso.via_mqtt = true;
            dados->uso = uso;
        }
        break;
    }
    case HUB_MQTT_HISTORICO: {
        historico_t historico;
        ok = ler_historico(json, &historico);
        if (ok) dados->historico = historico;
        break;
    }
    case HUB_MQTT_TOTAL:
        break;
    }
    if (ok) {
        dados->recebidos |= 1U << topico;
        // Uma publicação vazia remove o pedido, mas não autentica o Lumen.
        if (json[0]) dados->ultima_us = agora_us;
    }
    if (!teste) xSemaphoreGive(s_lock);
    return ok;
}

void hub_mqtt_invalidar(void)
{
    if (!s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_mqtt.ultima_us = 0;
    s_mqtt.recebidos = 0;
    xSemaphoreGive(s_lock);
}

static bool recebido_mqtt(const hub_mqtt_dados_t *dados, hub_mqtt_topico_t topico)
{
    return (dados->recebidos & (1U << topico)) != 0;
}

static pedido_t pedido_atual_locked(void)
{
    fonte_t fonte = fonte_locked();
    if (fonte == FONTE_LAN) return s_pedido;
    if (fonte == FONTE_MQTT && recebido_mqtt(&s_mqtt, HUB_MQTT_PEDIDO)) return s_mqtt.pedido;
    return (pedido_t){0};
}

#ifdef CONFIG_APP_DEV_TOOLS
unsigned hub_mqtt_testar(hub_mqtt_injetar_t injetar)
{
    const int64_t inicio = 1000000;
    const time_t agora = 1800000000;
    hub_mqtt_dados_t *dados = heap_caps_calloc(1, sizeof(*dados), MALLOC_CAP_SPIRAM);
    if (!dados) return 0;
    unsigned testes = 0;
    const char *status = "{\"v\":2,\"seq\":123,\"agents\":{}}";
    if (injetar(dados, HUB_MQTT_STATUS, status, inicio, agora, 0) &&
        dados->status.seq == 123) testes |= 1;
    if (injetar(dados, HUB_MQTT_PEDIDO,
                "{\"request_id\":\"0123456789abcdef0123456789abcdef\",\"provider\":\"claude\","
                "\"view_sha256\":\"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\","
                "\"expires_at\":1800000060,\"can_approve\":true}", inicio, agora, 0) &&
        dados->pedido.aprovar) testes |= 2;
    if (injetar(dados, HUB_MQTT_PEDIDO, "{}", inicio, agora, 0) && !dados->pedido.id[0] &&
        injetar(dados, HUB_MQTT_PEDIDO, "", inicio + 1, agora, 0) &&
        dados->ultima_us == inicio) testes |= 4;
    if (injetar(dados, HUB_MQTT_USO, "{\"claudeSessionPct\":42}", inicio, agora, 0) &&
        dados->uso.claude_5h_pct == 42) testes |= 8;
    char *hist = heap_caps_malloc(4096, MALLOC_CAP_SPIRAM);
    if (hist) {
        char *p = hist + sprintf(hist, "{\"v\":1,\"weeks\":20,\"claude\":{\"days\":[");
        for (int i = 0; i < HIST_TOTAL; i++) p += sprintf(p, "%s[42,1]", i ? "," : "");
        p += sprintf(p, "]},\"codex\":{\"days\":[");
        for (int i = 0; i < HIST_TOTAL; i++) p += sprintf(p, "%s[42,1]", i ? "," : "");
        strcpy(p, "]}}");
        if (injetar(dados, HUB_MQTT_HISTORICO, hist, inicio, agora, 0) &&
            dados->historico.provedores[1].dias[139].pico == 42) testes |= 16;
        free(hist);
    }
    if (!injetar(dados, HUB_MQTT_STATUS, status, inicio + 1, agora, 1) &&
        dados->ultima_us == inicio) testes |= 32;
    if (!injetar(dados, HUB_MQTT_STATUS, status, inicio + 1, agora, 2) &&
        dados->ultima_us == inicio) testes |= 64;
    if (fonte_em(0, inicio, LAN_VALIDADE_US - 1) == FONTE_NENHUMA &&
        fonte_em(inicio, inicio, inicio + LAN_VALIDADE_US - 1) == FONTE_LAN &&
        fonte_em(inicio, inicio, inicio + LAN_VALIDADE_US) == FONTE_MQTT &&
        fonte_em(0, inicio, inicio + MQTT_VALIDADE_US - 1) == FONTE_MQTT &&
        fonte_em(0, inicio, inicio + MQTT_VALIDADE_US) == FONTE_NENHUMA &&
        fonte_em(inicio + MQTT_VALIDADE_US, inicio, inicio + MQTT_VALIDADE_US) == FONTE_LAN)
        testes |= 128;
    free(dados);
    return testes;
}
#endif

static void publicar_historico(const historico_t *dados)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (memcmp(dados, &s_historico, sizeof(*dados)) != 0) {
        s_historico = *dados;
        s_rev_historico++;
    }
    xSemaphoreGive(s_lock);
}

static void atualizar_fontes(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    fonte_t fonte = fonte_locked();
    if (fonte == FONTE_MQTT) {
        if (recebido_mqtt(&s_mqtt, HUB_MQTT_STATUS)) s_status_agentes = s_mqtt.status;
        if (recebido_mqtt(&s_mqtt, HUB_MQTT_USO)) s_usage = s_mqtt.uso;
        if (recebido_mqtt(&s_mqtt, HUB_MQTT_HISTORICO) &&
            memcmp(&s_mqtt.historico, &s_historico, sizeof(s_historico))) {
            s_historico = s_mqtt.historico;
            s_rev_historico++;
        }
    }
    if (fonte == FONTE_NENHUMA && s_historico.disponivel && !s_historico.antigo) {
        s_historico.antigo = true;
        s_rev_historico++;
    }
    xSemaphoreGive(s_lock);
}

static bool consultar_historico(void)
{
    char base[128], url[160];
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(base, s_usage_url[0] ? s_usage_url : s_bridge_url, sizeof(base));
    xSemaphoreGive(s_lock);
    if (!base[0]) return false;
    derive_url_from_usage(base, "/api/max-tracker", url, sizeof(url));
    char *resp = NULL;
    int status = http_request_psram(url, HTTP_METHOD_GET, NULL, NULL, NULL, 0, 2200, &resp, HIST_JSON_MAX);
    historico_t dados;
    bool ok = status == 200 && resp && ler_historico(resp, &dados);
    if (ok) {
        publicar_historico(&dados);
        if ((!s_json_historico_salvo || strcmp(s_json_historico_salvo, resp)) &&
            persist_save("max-tracker", resp)) {
            free(s_json_historico_salvo);
            s_json_historico_salvo = resp;
            resp = NULL;
        }
    } else {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (s_historico.disponivel && !s_historico.antigo) {
            s_historico.antigo = true;
            s_rev_historico++;
        }
        xSemaphoreGive(s_lock);
    }
    free(resp);
    return ok;
}

static void poll_usage(void)
{
    char u_url[160], b_url[128], r_url[128], r_key[128];
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(u_url, s_usage_url, sizeof(u_url));
    strlcpy(b_url, s_bridge_url, sizeof(b_url));
    strlcpy(r_url, s_relay_url, sizeof(r_url));
    strlcpy(r_key, s_relay_key, sizeof(r_key));
    xSemaphoreGive(s_lock);
    if (!u_url[0] && b_url[0]) {
        snprintf(u_url, sizeof(u_url), "%s/api/tokens", b_url);
    }

    bool ok = false;
    if (u_url[0]) {
        char *resp = NULL;
        int st = http_request_psram(u_url, HTTP_METHOD_GET, NULL, NULL, NULL, 0, 2200, &resp, HTTP_SMALL_MAX);
        if (st == 200 && resp) ok = parse_usage_json(resp, false);
        free(resp);
    }
    if (!ok && !mqtt_assumiu() && r_url[0] && r_key[0]) {
        char url[160];
        snprintf(url, sizeof(url), "%s/v1/usage", r_url);
        char *resp = NULL;
        int st = http_request_psram(url, HTTP_METHOD_GET, r_key, NULL, NULL, 0, 3000, &resp, HTTP_SMALL_MAX);
        if (st == 200 && resp) ok = parse_usage_json(resp, true);
        free(resp);
    }
    if (!ok) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_usage.online = false;
        xSemaphoreGive(s_lock);
    }
}

static void enviar_decisao(void)
{
    char base[128];
    xSemaphoreTake(s_lock, portMAX_DELAY);
    decisao_t decisao = s_decisao;
    pedido_t pedido = s_envio;
    pedido_t atual = pedido_atual_locked();
    bool valido = decisao == PANICO ? fonte_locked() == FONTE_LAN :
                  atual.id[0] && !strcmp(atual.id, pedido.id) &&
                  !strcmp(atual.hash, pedido.hash) &&
                  (decisao != APROVAR || atual.aprovar);
    strlcpy(base, s_usage_url[0] ? s_usage_url : s_bridge_url, sizeof(base));
    xSemaphoreGive(s_lock);
    if (!decisao) return;
    bool publicado = false;

    char url[192], rota[64], chave[128], mensagem[192], hmac[65], corpo[256];
    mqtt_link_key(chave, sizeof(chave));
    time_t agora = time(NULL);
    int status = 0;
    if (valido && base[0] && chave[0] && agora > 1700000000 &&
        (decisao == PANICO || agora < pedido.vence)) {
        const char *veredito = decisao == APROVAR ? "approve" :
                              decisao == TERMINAL ? "terminal" : "deny";
        if (decisao == PANICO) {
            strlcpy(rota, "/api/panic", sizeof(rota));
            snprintf(mensagem, sizeof(mensagem), "panic|deny|%lld", (long long)agora);
            sm_hmac_hex(chave, mensagem, hmac);
            snprintf(corpo, sizeof(corpo),
                     "{\"verdict\":\"deny\",\"ts\":%lld,\"hmac\":\"%s\"}", (long long)agora, hmac);
        } else {
            const char *prov = pedido.codex ? "codex" : "claude";
            snprintf(rota, sizeof(rota), "/api/interaction/%s", pedido.id);
            snprintf(mensagem, sizeof(mensagem), "v2|%s|%s|%s|%s|%lld",
                     prov, pedido.id, pedido.hash, veredito, (long long)agora);
            sm_hmac_hex(chave, mensagem, hmac);
            snprintf(corpo, sizeof(corpo),
                     "{\"provider\":\"%s\",\"view_sha256\":\"%s\",\"verdict\":\"%s\",\"ts\":%lld,\"hmac\":\"%s\"}",
                     prov, pedido.hash, veredito, (long long)agora, hmac);
        }
        derive_url_from_usage(base, rota, url, sizeof(url));
        status = http_request_psram(url, HTTP_METHOD_POST, NULL, "application/json",
                                    corpo, strlen(corpo), 2500, NULL, 512);
    }
    if (valido && status <= 0 && decisao != PANICO) {
        agora = time(NULL);
        xSemaphoreTake(s_lock, portMAX_DELAY);
        const pedido_t *remoto = &s_mqtt.pedido;
        bool alternar = mqtt_link_connected() && s_mqtt.ultima_us &&
                       esp_timer_get_time() - s_mqtt.ultima_us < MQTT_VALIDADE_US &&
                       recebido_mqtt(&s_mqtt, HUB_MQTT_PEDIDO) &&
                       agora < pedido.vence && agora < remoto->vence &&
                       !strcmp(remoto->id, pedido.id) && !strcmp(remoto->hash, pedido.hash) &&
                       (decisao != APROVAR || remoto->aprovar);
        xSemaphoreGive(s_lock);
        if (alternar) {
            const char *veredito = decisao == APROVAR ? "approve" :
                                  decisao == TERMINAL ? "terminal" : "deny";
            snprintf(corpo, sizeof(corpo),
                     "{\"request_id\":\"%s\",\"view_sha256\":\"%s\",\"verdict\":\"%s\",\"ts\":%lld}",
                     pedido.id, pedido.hash, veredito, (long long)agora);
            publicado = mqtt_link_publish_sealed("pc/agentes/decisao", corpo, false);
        }
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_resultado = publicado ? 2 : (status >= 200 && status < 300 ? 1 : -1);
    s_decisao = s_panico_na_fila ? PANICO : SEM_DECISAO;
    if (s_panico_na_fila) s_resultado = 0;
    s_panico_na_fila = false;
    xSemaphoreGive(s_lock);
}

static void poll_agenda(void)
{
    char r_url[128], r_key[128];
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(r_url, s_relay_url, sizeof(r_url));
    strlcpy(r_key, s_relay_key, sizeof(r_key));
    xSemaphoreGive(s_lock);
    if (!r_url[0] || !r_key[0]) return;

    char url[160];
    snprintf(url, sizeof(url), "%s/v1/agenda", r_url);
    char *resp = NULL;
    int st = http_request_psram(url, HTTP_METHOD_GET, r_key, NULL, NULL, 0, 3500, &resp, HTTP_SMALL_MAX);
    if (st == 200 && resp) {
        cJSON *j = cJSON_Parse(resp);
        cJSON *evs = j ? cJSON_GetObjectItem(j, "events") : NULL;
        if (cJSON_IsArray(evs)) {
            int n = cJSON_GetArraySize(evs);
            if (n > 6) n = 6;
            xSemaphoreTake(s_lock, portMAX_DELAY);
            s_agenda_count = 0;
            for (int i = 0; i < n; i++) {
                cJSON *e = cJSON_GetArrayItem(evs, i);
                const char *tm = cJSON_GetStringValue(cJSON_GetObjectItem(e, "time"));
                const char *tl = cJSON_GetStringValue(cJSON_GetObjectItem(e, "title"));
                if (tl && tl[0]) {
                    strlcpy(s_agenda[s_agenda_count].time, tm ? tm : "", 16);
                    strlcpy(s_agenda[s_agenda_count].title, tl, 64);
                    s_agenda_count++;
                }
            }
            xSemaphoreGive(s_lock);
        }
        cJSON_Delete(j);
    }
    free(resp);
}

static void poll_bridge(void)
{
    char b_url[128];
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(b_url, s_bridge_url, sizeof(b_url));
    xSemaphoreGive(s_lock);

    s_bridge_mode = HUB_BRIDGE_ALONE;
    if (!b_url[0]) return;
    char url[160], *resp = NULL;
    snprintf(url, sizeof(url), "%s/v1/ping", b_url);
    int st = http_request_psram(url, HTTP_METHOD_GET, NULL, NULL, NULL, 0, 1200, &resp, 256);
    free(resp);
    if (st == 200) s_bridge_mode = HUB_BRIDGE_LAN;
}

static void hub_task(void *arg)
{
    (void)arg;
    int64_t last_usage = -999999999LL;
    int64_t last_bridge = 0;
    int64_t last_agenda = -999999999LL;

    int64_t proximo_status_us = 0;
    int espera_status_s = 1;
    int64_t proximo_historico_us = 0;
    int espera_historico_s = 300;
    char *cache = persist_load("max-tracker", HIST_JSON_MAX, NULL);
    historico_t historico_cache;
    if (cache && ler_historico(cache, &historico_cache)) {
        historico_cache.antigo = true;
        publicar_historico(&historico_cache);
        s_json_historico_salvo = cache;
    } else {
        free(cache);
    }
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(100));
        enviar_decisao();

        if (!net_connected() || portal_active()) continue;
        ai_state_t ast = ai_state();
        if (ast == AI_TRANSCRIBING || ast == AI_THINKING || ast == AI_SPEAKING) continue;

        int64_t now = esp_timer_get_time();
        bool mqtt = mqtt_assumiu();
        if (!mqtt && now >= proximo_status_us) {
            bool ok = consultar_status_agentes();
            espera_status_s = ok ? 1 : (espera_status_s >= 15 ? 30 : espera_status_s * 2);
            proximo_status_us = (ok ? now : esp_timer_get_time()) + espera_status_s * 1000000LL;
        }
        if (now - last_bridge >= 15000000LL) {
            last_bridge = now;
            poll_bridge();
            if (mqtt && s_bridge_mode == HUB_BRIDGE_LAN &&
                consultar_status_agentes()) {
                mqtt = false;
                last_usage = -999999999LL;
                proximo_historico_us = 0;
            }
        }
        if (!mqtt && !mqtt_assumiu() && now - last_usage >= 30000000LL) {
            last_usage = now;
            poll_usage();
        }
        if (!mqtt && !mqtt_assumiu() && now >= proximo_historico_us) {
            bool ok = consultar_historico();
            proximo_historico_us = esp_timer_get_time() + (ok ? 300 : espera_historico_s) * 1000000LL;
            espera_historico_s = ok ? 300 : LV_MIN(1800, espera_historico_s * 2);
        }
        if (now - last_agenda >= 900000000LL) {
            last_agenda = now;
            poll_agenda();
        }
    }
}

void hub_init(void)
{
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    persist_debounce_init(&s_save_db, "hub_save", on_save_timer);

    xSemaphoreTake(s_lock, portMAX_DELAY);
    reset_usage_locked();
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        size_t l = sizeof(s_usage_url);  nvs_get_str(h, "u_url", s_usage_url, &l);
        l = sizeof(s_bridge_url);        nvs_get_str(h, "b_url", s_bridge_url, &l);
        l = sizeof(s_bridge_key);        nvs_get_str(h, "b_key", s_bridge_key, &l);
        l = sizeof(s_relay_url);         nvs_get_str(h, "r_url", s_relay_url, &l);
        l = sizeof(s_relay_key);         nvs_get_str(h, "r_key", s_relay_key, &l);
        nvs_close(h);
    }
    if (!s_usage_url[0] && CONFIG_HUB_USAGE_URL[0]) strlcpy(s_usage_url, CONFIG_HUB_USAGE_URL, sizeof(s_usage_url));
    if (!s_bridge_url[0] && CONFIG_HUB_BRIDGE_URL[0]) strlcpy(s_bridge_url, CONFIG_HUB_BRIDGE_URL, sizeof(s_bridge_url));
    if (!s_relay_url[0] && CONFIG_HUB_RELAY_URL[0]) strlcpy(s_relay_url, CONFIG_HUB_RELAY_URL, sizeof(s_relay_url));
    if (!s_relay_key[0] && CONFIG_HUB_RELAY_KEY[0]) strlcpy(s_relay_key, CONFIG_HUB_RELAY_KEY, sizeof(s_relay_key));
    xSemaphoreGive(s_lock);

    if (xTaskCreateWithCaps(hub_task, "hub", 8192, NULL, 3, NULL,
                            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        ESP_LOGW(TAG, "sem PSRAM para tarefa hub");
    }
}

void hub_set_urls(const char *usage_url, const char *bridge_url,
                  const char *relay_url, const char *relay_key)
{
    if (!s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (usage_url) strlcpy(s_usage_url, usage_url, sizeof(s_usage_url));
    if (bridge_url) strlcpy(s_bridge_url, bridge_url, sizeof(s_bridge_url));
    if (relay_url) strlcpy(s_relay_url, relay_url, sizeof(s_relay_url));
    if (relay_key && relay_key[0]) strlcpy(s_relay_key, relay_key, sizeof(s_relay_key));
    xSemaphoreGive(s_lock);
    schedule_save();
}

void hub_get_urls(char *usage_url, size_t ulen,
                  char *bridge_url, size_t blen,
                  char *relay_url, size_t rlen)
{
    if (!s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (usage_url && ulen) strlcpy(usage_url, s_usage_url, ulen);
    if (bridge_url && blen) strlcpy(bridge_url, s_bridge_url, blen);
    if (relay_url && rlen) strlcpy(relay_url, s_relay_url, rlen);
    xSemaphoreGive(s_lock);
}

void hub_get_bridge_url(char *buf, size_t len)
{
    if (!buf || !len) return;
    buf[0] = '\0';
    if (!s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(buf, s_bridge_url, len);
    xSemaphoreGive(s_lock);
}

void hub_get_bridge_key(char *buf, size_t len)
{
    if (!buf || !len) return;
    buf[0] = '\0';
    if (!s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(buf, s_bridge_key, len);
    xSemaphoreGive(s_lock);
}

hub_bridge_mode_t hub_bridge_mode(void) { return s_bridge_mode; }

const char *hub_bridge_mode_label(void)
{
    if (s_bridge_mode == HUB_BRIDGE_LAN) return "Lumen LAN";
    if (s_bridge_mode == HUB_BRIDGE_RELAY) return "Lumen Relay";
    return "Sozinha";
}

static bool play_wav_from_b64(const char *wav_b64, int fallback_sr)
{
    if (!wav_b64 || !wav_b64[0]) return false;
    size_t blen = strlen(wav_b64);
    size_t max_raw = (blen * 3) / 4 + 16;
    uint8_t *raw = heap_caps_malloc(max_raw, MALLOC_CAP_SPIRAM);
    if (!raw) return false;
    size_t raw_len = 0;
    int rc = mbedtls_base64_decode(raw, max_raw, &raw_len,
                                   (const unsigned char *)wav_b64, blen);
    if (rc != 0 || raw_len <= 44) {
        free(raw);
        return false;
    }
    int sr = fallback_sr > 0 ? fallback_sr : 22050;
    int offset = 0;
    if (memcmp(raw, "RIFF", 4) == 0 && memcmp(raw + 8, "WAVE", 4) == 0) {
        uint32_t hdr_sr = (uint32_t)raw[24] | ((uint32_t)raw[25] << 8) |
                          ((uint32_t)raw[26] << 16) | ((uint32_t)raw[27] << 24);
        if (hdr_sr >= 8000 && hdr_sr <= 48000) sr = (int)hdr_sr;
        offset = 44;
    }
    int samples = (int)((raw_len - (size_t)offset) / 2);
    bool played = audio_play_pcm16((const int16_t *)(raw + offset), samples, sr);
    free(raw);
    return played;
}

static bool bridge_voice_request(const char *ctype, const char *body, int body_len,
                                 char *out_heard, size_t hl,
                                 char *out_ans, size_t al)
{
    if (s_bridge_mode != HUB_BRIDGE_LAN) return false;
    char b_url[128], b_key[80];
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(b_url, s_bridge_url, sizeof(b_url));
    strlcpy(b_key, s_bridge_key, sizeof(b_key));  // chave antiga (legado), se houver
    xSemaphoreGive(s_lock);
    if (!b_url[0]) return false;
    if (!b_key[0]) {
        char rk[72];
        mqtt_link_key(rk, sizeof(rk));
        sm_hmac_hex(rk, "voice", b_key);  // 65 bytes cabem em b_key[80]
        if (!b_key[0]) return false;
    }

    char url[160];
    snprintf(url, sizeof(url), "%s/v1/voice", b_url);
    char *resp = NULL;
    int st = http_request_psram(url, HTTP_METHOD_POST, b_key, ctype,
                            body, body_len, 12000, &resp, HTTP_VOICE_MAX);
    if (st != 200 || !resp) {
        free(resp);
        s_bridge_mode = HUB_BRIDGE_ALONE;
        return false;
    }

    cJSON *j = cJSON_Parse(resp);
    free(resp);
    if (!j) return false;
    bool ok = cJSON_IsTrue(cJSON_GetObjectItem(j, "ok"));
    const char *hd = cJSON_GetStringValue(cJSON_GetObjectItem(j, "heard"));
    const char *an = cJSON_GetStringValue(cJSON_GetObjectItem(j, "answer"));
    const char *wb = cJSON_GetStringValue(cJSON_GetObjectItem(j, "wav_b64"));
    cJSON *sr_j = cJSON_GetObjectItem(j, "sample_rate");
    int sr = cJSON_IsNumber(sr_j) ? sr_j->valueint : 22050;
    if (ok && an && an[0]) {
        if (out_heard && hl && hd && hd[0]) strlcpy(out_heard, hd, hl);
        if (out_ans && al) strlcpy(out_ans, an, al);
        if (wb && wb[0]) play_wav_from_b64(wb, sr);
        cJSON_Delete(j);
        return true;
    }
    cJSON_Delete(j);
    return false;
}

bool hub_bridge_ask_wav(const uint8_t *wav, int wav_len,
                        char *out_heard, size_t hl,
                        char *out_ans, size_t al)
{
    return wav && wav_len > 44 &&
           bridge_voice_request("audio/wav", (const char *)wav, wav_len, out_heard, hl, out_ans, al);
}

bool hub_bridge_ask_text(const char *prompt, char *out_ans, size_t al)
{
    if (!prompt || !prompt[0]) return false;
    cJSON *req = cJSON_CreateObject();
    cJSON_AddStringToObject(req, "text", prompt);
    char *body = cJSON_PrintUnformatted(req);
    cJSON_Delete(req);
    if (!body) return false;
    bool ok = bridge_voice_request("application/json", body, (int)strlen(body), NULL, 0, out_ans, al);
    free(body);
    return ok;
}

bool hub_usage_snapshot(hub_usage_t *out)
{
    if (!out || !s_lock) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_usage;
    fonte_t fonte = fonte_locked();
    if (out->via_mqtt) out->online = fonte == FONTE_MQTT && recebido_mqtt(&s_mqtt, HUB_MQTT_USO);
    else if (!out->via_relay && fonte != FONTE_LAN) out->online = false;
    xSemaphoreGive(s_lock);
    if (!out->has_data) {
        out->claude_5h_pct = out->claude_5h_min = out->claude_wk_pct = out->claude_wk_min = -1;
        out->codex_5h_pct = out->codex_5h_min = out->codex_wk_pct = out->codex_wk_min = -1;
        out->ag_5h_pct = out->ag_5h_min = out->ag_wk_pct = out->ag_wk_min = -1;
        out->claude_modelo_sem_pct = out->claude_modelo_sem_min = -1;
        out->claude_modelo_sem_rotulo[0] = '\0';
        out->claude_ritmo = (hub_ritmo_t){0};
        out->codex_ritmo = (hub_ritmo_t){0};
    }
    return out->has_data;
}

bool hub_agenda_idle(char *buf, size_t len)
{
    if (!buf || !len) return false;
    buf[0] = '\0';
    if (!s_lock) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_agenda_count > 0) {
        if (s_agenda[0].time[0]) snprintf(buf, len, "Agenda · %s %s", s_agenda[0].time, s_agenda[0].title);
        else snprintf(buf, len, "Agenda · %s", s_agenda[0].title);
    }
    bool has = (s_agenda_count > 0);
    xSemaphoreGive(s_lock);
    return has;
}

bool hub_alert_active(void) { return s_agent_panel != NULL; }

// ---------- UI LVGL ----------

static unsigned jobs_ativos(status_job_t *jobs)
{
    if (!s_lock || !xSemaphoreTake(s_lock, pdMS_TO_TICKS(5))) return 0;
    const status_agentes_t *status = &s_status_agentes;
#ifdef CONFIG_APP_DEV_TOOLS
    if (s_preview_status) status = &s_status_preview;
#endif
    int64_t idade = s_preview_status || fonte_locked() == FONTE_NENHUMA ? 0 : (esp_timer_get_time() - status->recebido_us) / 1000;
    unsigned total = 0;
    for (unsigned i = 0; i < status->total; i++) {
        if (idade + status->jobs[i].idade_ms <= STATUS_VALIDADE_MS) {
            jobs[total++] = status->jobs[i];
        }
    }
    xSemaphoreGive(s_lock);
    return total;
}

// Claude em âmbar, Codex em violeta, Antigravity em verde-menta.
static const uint32_t COR_AGENTE[AGENTES] = {COL_AMBER, 0xBF9AFF, 0x6FD8A8};
static const char *const NOME_AGENTE[AGENTES] = {"Claude", "Codex", "Antigravity"};

static uint32_t cor_job(const status_job_t *job)
{
    return COR_AGENTE[job->provedor < AGENTES ? job->provedor : 0];
}

static const char *atividade_job(const status_job_t *job)
{
    if (job->estado == 2) return "Aguardando";
    if (job->estado == 3) return "Com erro";
    if (str_contains_ci(job->atividade, "read")) return "Lendo";
    if (str_contains_ci(job->atividade, "edit")) return "Editando";
    if (str_contains_ci(job->atividade, "test")) return "Testando";
    if (str_contains_ci(job->atividade, "build")) return "Compilando";
    return "Trabalhando";
}

void hub_jobs_fechar(void)
{
    if (s_lista_jobs) lv_obj_delete(s_lista_jobs);
    s_lista_jobs = NULL;
}

static void ao_fechar_jobs(lv_event_t *e) { (void)e; hub_jobs_fechar(); }

static void ao_abrir_jobs(lv_event_t *e)
{
    (void)e;
    status_job_t jobs[STATUS_JOBS_MAX];
    unsigned total = jobs_ativos(jobs);
    if (!total || s_lista_jobs) return;

    s_lista_jobs = ui_panel_fullscreen(lv_layer_top());
    lv_obj_remove_flag(s_lista_jobs, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(ui_label(s_lista_jobs, &font_inter_36, COL_IVORY, "Agentes ativos"), 24, 10);
    ui_back_button(s_lista_jobs, 108, 42, -22, 12, ao_fechar_jobs);

    lv_obj_t *lista = lv_obj_create(s_lista_jobs);
    lv_obj_remove_style_all(lista);
    lv_obj_set_size(lista, 432, 396);
    lv_obj_set_pos(lista, 24, 68);
    lv_obj_set_scroll_dir(lista, LV_DIR_VER);
    lv_obj_set_flex_flow(lista, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(lista, 12, 0);
    for (unsigned i = 0; i < total; i++) {
        lv_obj_t *linha = ui_label(lista, &font_inter_20, cor_job(&jobs[i]), "");
        lv_obj_set_width(linha, 420);
        lv_label_set_long_mode(linha, LV_LABEL_LONG_MODE_DOTS);
        lv_label_set_text_fmt(linha, "%s · %s\n%s", NOME_AGENTE[jobs[i].provedor < AGENTES ? jobs[i].provedor : 0],
                              jobs[i].projeto[0] ? jobs[i].projeto : "Projeto", atividade_job(&jobs[i]));
    }
}

// Um número por agente com atividades (Claude, Codex, Antigravity), cada um na
// sua cor. Agente sem atividade não aparece. Toque abre a lista de agentes.
lv_obj_t *hub_faixa_agentes(lv_obj_t *pai, int x, int y, int largura)
{
    (void)largura;
    lv_obj_t *faixa = lv_obj_create(pai);
    lv_obj_remove_style_all(faixa);
    lv_obj_set_size(faixa, LV_SIZE_CONTENT, 34);
    lv_obj_set_pos(faixa, x, y);
    lv_obj_set_flex_flow(faixa, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(faixa, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(faixa, 10, 0);
    lv_obj_set_ext_click_area(faixa, 8);
    for (unsigned p = 0; p < AGENTES; p++) {
        lv_obj_t *n = ui_label(faixa, &font_inter_20, COR_AGENTE[p], "");
        lv_obj_add_flag(n, LV_OBJ_FLAG_HIDDEN | LV_OBJ_FLAG_EVENT_BUBBLE);
    }
    lv_obj_add_flag(faixa, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(faixa, ao_abrir_jobs, LV_EVENT_CLICKED, NULL);
    return faixa;
}

bool hub_atualizar_faixa(lv_obj_t *faixa)
{
    if (!faixa || !s_lock) return false;
    status_job_t jobs[STATUS_JOBS_MAX];
    unsigned total = jobs_ativos(jobs);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool antigo = !s_preview_status && s_status_agentes.recebido_us && fonte_locked() == FONTE_NENHUMA;
    xSemaphoreGive(s_lock);
    unsigned por_agente[AGENTES] = {0};
    for (unsigned i = 0; i < total; i++) {
        if (jobs[i].provedor < AGENTES) por_agente[jobs[i].provedor]++;
    }
    for (unsigned p = 0; p < AGENTES; p++) {
        lv_obj_t *n = lv_obj_get_child(faixa, p);
        if (!n) continue;
        if (!por_agente[p]) {
            lv_obj_add_flag(n, LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        char texto[12];
        snprintf(texto, sizeof(texto), "%u", por_agente[p]);
        if (strcmp(lv_label_get_text(n), texto)) lv_label_set_text(n, texto);
        // Dado antigo (sem fonte conectada): número apagado em cinza.
        lv_color_t cor = lv_color_hex(antigo ? COL_MUTED : COR_AGENTE[p]);
        if (!lv_color_eq(lv_obj_get_style_text_color(n, 0), cor)) lv_obj_set_style_text_color(n, cor, 0);
        lv_obj_remove_flag(n, LV_OBJ_FLAG_HIDDEN);
    }
    if (!total) {
        lv_obj_add_flag(faixa, LV_OBJ_FLAG_HIDDEN);
        return false;
    }
    lv_obj_remove_flag(faixa, LV_OBJ_FLAG_HIDDEN);
    return true;
}

#ifdef CONFIG_APP_DEV_TOOLS
void hub_preview_agentes(unsigned quantidade)
{
    static const char exemplo[] =
        "{\"v\":2,\"seq\":1,\"agents\":{\"claude\":{\"active_count\":1,\"jobs\":["
        "{\"task_id\":\"1\",\"state\":\"working\",\"project\":\"Mochi\",\"activity\":\"editing\","
        "\"model\":\"claude-opus-4-8\",\"effort\":\"alto\",\"updated_ms\":120}]},"
        "\"codex\":{\"active_count\":1,\"jobs\":[{\"task_id\":\"2\",\"state\":\"waiting\","
        "\"project\":\"Lumen\",\"activity\":\"testing\",\"model\":\"gpt-5.5\",\"effort\":\"médio\","
        "\"updated_ms\":240}]}}}";
    s_preview_status = quantidade && parse_status_agentes(exemplo, &s_status_preview);
    if (s_preview_status && quantidade == 1) s_status_preview.total = 1;
}

// Prévia de um agente com modelo e esforço livres, para testar a faixa do topo.
void hub_preview_agente(unsigned agente, const char *modelo, const char *esforco)
{
    // Acumula: cada chamada soma um job à prévia (ui auto limpa).
    if (!s_preview_status) s_status_preview = (status_agentes_t){0};
    if (s_status_preview.total >= STATUS_JOBS_MAX) return;
    status_job_t *job = &s_status_preview.jobs[s_status_preview.total++];
    *job = (status_job_t){0};
    job->estado = 1;
    job->provedor = agente < AGENTES ? agente : 0;
    copiar_rotulo(job->modelo, sizeof(job->modelo), modelo);
    copiar_rotulo(job->esforco, sizeof(job->esforco), esforco);
    s_preview_status = true;
}
#endif

static EXT_RAM_BSS_ATTR lv_obj_t *s_faixa_uso;
static EXT_RAM_BSS_ATTR lv_obj_t *s_cartoes_uso;
static EXT_RAM_BSS_ATTR hub_usage_t s_uso_exibido;
static EXT_RAM_BSS_ATTR bool s_preview_ritmo;

static void fmt_reset(int mins, const char *verbo, char *out, size_t len)
{
    if (mins < 0) strlcpy(out, "zera em —", len);
    else if (mins >= 1440) snprintf(out, len, "%s em %dd %dh", verbo, mins / 1440, (mins % 1440) / 60);
    else if (mins >= 60) snprintf(out, len, "%s em %dh %02dmin", verbo, mins / 60, mins % 60);
    else snprintf(out, len, "%s em %dmin", verbo, mins);
}

static void add_segmented_bar(lv_obj_t *card, int pct, int y)
{
    enum { K_SEGS = 40, K_W = 7, K_GAP = 3 };
    int clamped = pct < 0 ? 0 : (pct > 100 ? 100 : pct);
    int filled = (clamped * K_SEGS + 50) / 100;
    for (int i = 0; i < K_SEGS; i++) {
        lv_obj_t *seg = lv_obj_create(card);
        lv_obj_remove_style_all(seg);
        lv_obj_set_size(seg, K_W, 8);
        lv_obj_set_pos(seg, 16 + i * (K_W + K_GAP), y);
        lv_obj_set_style_radius(seg, 2, 0);
        lv_obj_set_style_bg_opa(seg, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(
            seg,
            lv_color_hex(i < filled ? COL_AMBER : 0x050505),
            0);
    }
}

static void add_quota_row(lv_obj_t *card, const char *lbl, int pct, int reset_min, int y,
                          int x_contagem, bool acaba_antes)
{
    char pstr[16], rstr[32];
    if (pct >= 0) snprintf(pstr, sizeof(pstr), "%d%%", pct > 100 ? 100 : pct);
    else strlcpy(pstr, "—", sizeof(pstr));
    fmt_reset(reset_min, acaba_antes ? "acaba" : "zera", rstr, sizeof(rstr));

    lv_obj_t *l = ui_label(card, &font_inter_20, COL_IVORY, lbl);
    lv_obj_set_width(l, x_contagem - 20);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_pos(l, 16, y);

    lv_obj_t *r = ui_label(card, &font_inter_20, COL_MUTED, rstr);
    lv_obj_set_pos(r, x_contagem, y);

    lv_obj_t *pv = ui_label(card, &font_inter_20, pct >= 0 ? COL_AMBER : COL_MUTED, pstr);
    lv_obj_align(pv, LV_ALIGN_TOP_RIGHT, -16, y);

    add_segmented_bar(card, pct, y + 25);
}

static void abrir_historico(bool codex);
static void fechar_historico(void);

static void gesto_uso(lv_event_t *e)
{
    (void)e;
    if (lv_indev_get_gesture_dir(lv_indev_active()) == LV_DIR_LEFT) {
        s_historico_em_previa = false;
        abrir_historico(false);
    }
}

static void arrastar_uso(lv_event_t *e)
{
    static lv_point_t inicio;
    lv_point_t ponto;
    lv_indev_get_point(lv_indev_active(), &ponto);
    if (lv_event_get_code(e) == LV_EVENT_PRESSED) {
        inicio = ponto;
        return;
    }
    int deslocamento = inicio.x - ponto.x;
    if (!s_painel_historico && deslocamento >= 72 && deslocamento > 2 * abs(ponto.y - inicio.y)) {
        s_historico_em_previa = false;
        abrir_historico(false);
    }
}

static void toque_historico(lv_event_t *e)
{
    (void)e;
    s_historico_em_previa = false;
    abrir_historico(false);
}

static void on_usage_back(lv_event_t *e) { (void)e; hub_usage_ui_close(); }
static void on_open_pair(lv_event_t *e) { (void)e; hub_usage_ui_close(); hub_pair_ui_open(); }

static void texto_ritmo(const hub_ritmo_t *ritmo, char *texto, size_t capacidade)
{
    if (!ritmo) return;
    if (ritmo->estado == HUB_RITMO_APRENDENDO) {
        strlcpy(texto, "aprendendo o ritmo", capacidade);
    } else if (ritmo->estado == HUB_RITMO_ATE_RESET) {
        int decimos = (int)(ritmo->fator * 10 + 0.5);
        if (decimos >= 11) {
            snprintf(texto, capacidade, "dá para acelerar %d,%d×", decimos / 10, decimos % 10);
        } else if (decimos == 10) {
            strlcpy(texto, "no ritmo", capacidade);
        }
    } else if (ritmo->estado == HUB_RITMO_ACABA) {
        int64_t antecipacao = -(int64_t)ritmo->deslocamento_min;
        if (!antecipacao) {
            strlcpy(texto, "acaba no reset", capacidade);
            return;
        }
        static const char *const dias[] = {"dom", "seg", "ter", "qua", "qui", "sex", "sáb"};
        time_t instante = ritmo->acaba_em;
        struct tm local;
        if (!localtime_r(&instante, &local)) return;
        char antes[28];
        if (antecipacao >= 1440) {
            snprintf(antes, sizeof(antes), "%dd %dh", (int)(antecipacao / 1440), (int)(antecipacao / 60 % 24));
        } else if (antecipacao >= 60) {
            snprintf(antes, sizeof(antes), "%dh %02dmin", (int)(antecipacao / 60), (int)(antecipacao % 60));
        } else {
            snprintf(antes, sizeof(antes), "%dmin", (int)antecipacao);
        }
        snprintf(texto, capacidade, "acaba %s %02d:%02d · %s antes",
                 dias[local.tm_wday], local.tm_hour, local.tm_min, antes);
    }
}

static int add_provider_card(lv_obj_t *parent, const char *name, bool stale,
                             int p5h, int m5h, int pwk, int mwk, int y,
                             const hub_ritmo_t *ritmo, const hub_usage_t *modelo)
{
    lv_obj_t *card = lv_obj_create(parent);
    lv_obj_remove_style_all(card);
    char previsao[80] = "";
    if (!stale && pwk >= 0) texto_ritmo(ritmo, previsao, sizeof(previsao));
    bool tem_modelo = modelo && modelo->claude_modelo_sem_pct >= 0;
    int altura = 114 + (tem_modelo ? 38 : 0) + (previsao[0] ? 30 : 0);
    lv_obj_set_size(card, 432, altura);
    lv_obj_set_scrollable(card, false);
    lv_obj_add_event_cb(card, arrastar_uso, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(card, arrastar_uso, LV_EVENT_RELEASED, NULL);
    lv_obj_set_pos(card, 24, y);
    lv_obj_set_style_radius(card, 14, 0);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x161412), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(COL_DIVIDER), 0);

    lv_obj_t *hdr = ui_label(card, &font_inter_24, COL_IVORY, name);
    lv_obj_set_pos(hdr, 16, 6);
    const char *badge = (p5h < 0 && pwk < 0) ? "SEM DADO" : (stale ? "CACHED" : "AO VIVO");
    lv_obj_t *sh = ui_label(card, &font_inter_20, 0x85817B, badge);
    lv_obj_align(sh, LV_ALIGN_TOP_RIGHT, -16, 8);

    int ate_acabar = mwk;
    if (ritmo && previsao[0] && ritmo->estado == HUB_RITMO_ACABA) {
        int64_t minutos = (int64_t)mwk + ritmo->deslocamento_min;
        if (minutos > 0) ate_acabar = (int)minutos;
    }
    add_quota_row(card, "5 h", p5h, m5h, 35, 88, false);
    add_quota_row(card, "Sem.", pwk, ate_acabar, 73, 88, ate_acabar < mwk);
    if (tem_modelo) {
        char rotulo[36];
        const char *nome = modelo->claude_modelo_sem_rotulo;
        if (str_contains_ci(nome, "opus")) nome = "OPUS";
        else if (str_contains_ci(nome, "sonnet")) nome = "SONNET";
        else if (!nome[0]) nome = "MODELO";
        const char *sufixo = strstr(nome, " · ");
        int tamanho = sufixo ? (int)(sufixo - nome) : (int)strlen(nome);
        snprintf(rotulo, sizeof(rotulo), "%.*s · SEM.", tamanho, nome);
        add_quota_row(card, rotulo, modelo->claude_modelo_sem_pct,
                      modelo->claude_modelo_sem_min, 111, 179, false);
    }
    if (previsao[0]) {
        lv_obj_t *frase = ui_label(card, &font_inter_20, COL_AMBER, previsao);
        lv_obj_set_pos(frase, 16, altura - 32);
    }
    return altura + 8;
}

static void renderizar_uso(hub_usage_t u)
{
    int rolagem = s_cartoes_uso ? lv_obj_get_scroll_y(s_cartoes_uso) : 0;
    lv_obj_clean(s_usage_panel);
    s_uso_exibido = u;

    lv_obj_t *t = ui_label(s_usage_panel, &font_inter_36, COL_IVORY, "Uso");
    lv_obj_set_pos(t, 24, 8);

    const char *st_txt = !u.has_data ? "Sem dados do PC"
                         : !u.online ? "Dados desatualizados"
                         : u.via_mqtt ? "Via MQTT"
                         : u.via_relay ? "Via relay"
                                       : "PC na rede";
    lv_obj_t *sub = ui_label(s_usage_panel, &font_inter_20, u.online ? COL_AMBER : COL_MUTED, st_txt);
    lv_obj_set_pos(sub, 24, 52);
    ui_back_button(s_usage_panel, 108, 42, -22, 12, on_usage_back);
    s_faixa_uso = hub_faixa_agentes(s_usage_panel, 126, 14, 215);
    hub_atualizar_faixa(s_faixa_uso);

    lv_obj_t *cartoes = lv_obj_create(s_usage_panel);
    s_cartoes_uso = cartoes;
    lv_obj_remove_style_all(cartoes);
    lv_obj_set_size(cartoes, 480, 358);
    lv_obj_set_pos(cartoes, 0, 84);
    lv_obj_set_scroll_dir(cartoes, LV_DIR_VER);
    lv_obj_add_event_cb(cartoes, arrastar_uso, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(cartoes, arrastar_uso, LV_EVENT_RELEASED, NULL);
    lv_obj_set_scrollbar_mode(cartoes, LV_SCROLLBAR_MODE_AUTO);

    int y = add_provider_card(cartoes, "Claude", u.claude_stale,
                              u.claude_5h_pct, u.claude_5h_min, u.claude_wk_pct, u.claude_wk_min,
                              0, &u.claude_ritmo, &u);
    y += add_provider_card(cartoes, "Codex", u.codex_stale,
                           u.codex_5h_pct, u.codex_5h_min, u.codex_wk_pct, u.codex_wk_min,
                           y, &u.codex_ritmo, NULL);
    add_provider_card(cartoes, "Antigravity", u.ag_stale,
                      u.ag_5h_pct, u.ag_5h_min, u.ag_wk_pct, u.ag_wk_min, y, NULL, NULL);

    lv_obj_t *pbtn = lv_button_create(s_usage_panel);
    lv_obj_remove_style_all(pbtn);
    lv_obj_set_size(pbtn, 296, 32);
    lv_obj_align(pbtn, LV_ALIGN_BOTTOM_LEFT, 24, -6);
    lv_obj_add_event_cb(pbtn, on_open_pair, LV_EVENT_CLICKED, NULL);
    char bbuf[64];
    snprintf(bbuf, sizeof(bbuf), "Ponte: %s · Parear", hub_bridge_mode_label());
    ui_label(pbtn, &font_inter_20, COL_MUTED, bbuf);
    lv_obj_t *hist = lv_button_create(s_usage_panel);
    lv_obj_remove_style_all(hist);
    lv_obj_set_size(hist, 128, 36);
    lv_obj_align(hist, LV_ALIGN_BOTTOM_RIGHT, -18, -4);
    lv_obj_center(ui_label(hist, &font_inter_20, COL_AMBER, "Histórico"));
    lv_obj_add_event_cb(hist, toque_historico, LV_EVENT_CLICKED, NULL);
    if (rolagem > 0) {
        lv_obj_update_layout(cartoes);
        lv_obj_scroll_to_y(cartoes, rolagem, LV_ANIM_OFF);
    }
}

static void abrir_uso(hub_usage_t uso, bool previa)
{
    hub_usage_ui_close();
    s_preview_ritmo = previa;
    s_usage_panel = ui_panel_fullscreen(lv_layer_top());
    lv_obj_set_clickable(s_usage_panel, true);
    lv_obj_set_scrollable(s_usage_panel, false);
    lv_obj_set_gesture_bubble(s_usage_panel, false);
    lv_obj_add_event_cb(s_usage_panel, gesto_uso, LV_EVENT_GESTURE, NULL);
    renderizar_uso(uso);
}

void hub_usage_ui_open(void)
{
    hub_usage_t uso = {0};
    hub_usage_snapshot(&uso);
    abrir_uso(uso, false);
}

#ifdef CONFIG_APP_DEV_TOOLS
bool hub_usage_ui_preview_ritmo(void)
{
    static const char exemplo[] =
        "{\"claudeSessionPct\":26,\"claudeSessionResetMin\":168,"
        "\"claudeWeekPct\":78,\"claudeWeekResetMin\":1840,"
        "\"claudeModelWeekPct\":64,\"claudeModelWeekResetMin\":1840,\"claudeModelWeekLabel\":\"Opus\","
        "\"claudeForecastState\":\"exhausts\",\"claudeForecastAt\":1795888800,\"claudeForecastOffsetMin\":-180,"
        "\"codexSessionPct\":15,\"codexSessionResetMin\":210,\"codexWeekPct\":42,\"codexWeekResetMin\":2650,"
        "\"codexForecastState\":\"at_reset\",\"codexForecastPctAtReset\":75,\"codexForecastPaceFactor\":1.6,"
        "\"antigravitySessionPct\":32,\"antigravitySessionResetMin\":120,"
        "\"antigravityWeekPct\":58,\"antigravityWeekResetMin\":3000}";
    hub_usage_t uso = {0};
    if (!ler_uso(exemplo, false, &uso)) return false;
    abrir_uso(uso, true);
    return true;
}
#endif

void hub_usage_ui_close(void)
{
    fechar_historico();
    if (s_usage_panel) lv_obj_delete(s_usage_panel);
    s_usage_panel = NULL;
    s_faixa_uso = NULL;
    s_cartoes_uso = NULL;
}

bool hub_usage_ui_is_open(void) { return s_usage_panel != NULL; }

static void fechar_historico(void)
{
    if (s_painel_historico) lv_obj_delete(s_painel_historico);
    s_painel_historico = NULL;
}

static void voltar_historico(lv_event_t *e)
{
    (void)e;
    if (s_historico_codex) abrir_historico(false);
    else fechar_historico();
}

static void proximo_historico(lv_event_t *e)
{
    (void)e;
    abrir_historico(true);
}

static void gesto_historico(lv_event_t *e)
{
    lv_dir_t gesto = lv_indev_get_gesture_dir(lv_indev_active());
    if (gesto == LV_DIR_LEFT && !s_historico_codex) abrir_historico(true);
    if (gesto == LV_DIR_RIGHT) voltar_historico(e);
}

static lv_color_t cor_do_dia(dia_historico_t dia, bool codex)
{
    static const uint32_t cinzas[] = {0x353538, 0x55555A, 0x797980};
    if (dia.pico < 0) {
        return lv_color_hex(dia.atividade < 0 ? 0x171718 : cinzas[dia.atividade]);
    }
    if (dia.pico >= 100) return lv_color_hex(0xFA494F);
    return lv_color_mix(lv_color_hex(codex ? 0x82A9F4 : COL_AMBER),
                        lv_color_hex(codex ? 0x223658 : 0x543019),
                        (uint8_t)(dia.pico * 255 / 100));
}

static void desenhar_grade(const provedor_historico_t *prov)
{
    memset(s_grade_historico, 0, sizeof(s_grade_historico));
    for (int semana = 0; semana < HIST_SEMANAS; semana++) {
        for (int dia = 0; dia < HIST_DIAS; dia++) {
            uint16_t cor = lv_color_to_u16(cor_do_dia(prov->dias[semana * HIST_DIAS + dia], s_historico_codex));
            for (int y = 0; y < HIST_LADO; y++) {
                uint16_t *linha = s_grade_historico + (dia * HIST_PASSO + y) * HIST_LARGURA;
                for (int x = 0; x < HIST_LADO; x++) linha[semana * HIST_PASSO + x] = cor;
            }
        }
    }
}

static void renderizar_historico(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    historico_t hist = s_historico_em_previa ? s_historico_previa : s_historico;
    s_rev_historico_ui = s_rev_historico;
    xSemaphoreGive(s_lock);

    lv_obj_clean(s_painel_historico);
    uint32_t cor = s_historico_codex ? 0x82A9F4 : COL_AMBER;
    lv_obj_set_pos(ui_label(s_painel_historico, &font_inter_36, COL_IVORY, "Histórico"), 20, 12);
    ui_back_button(s_painel_historico, 108, 42, -22, 12, voltar_historico);
    lv_obj_set_pos(ui_label(s_painel_historico, &font_inter_24, cor,
                           s_historico_codex ? "Codex" : "Claude Code"), 20, 65);
    if (!s_historico_codex) {
        lv_obj_t *botao = lv_button_create(s_painel_historico);
        lv_obj_set_pos(botao, 350, 60);
        lv_obj_set_size(botao, 110, 42);
        lv_obj_set_style_bg_color(botao, lv_color_hex(0x25272B), 0);
        lv_obj_center(ui_label(botao, &font_inter_20, 0x82A9F4, "Codex"));
        lv_obj_add_event_cb(botao, proximo_historico, LV_EVENT_CLICKED, NULL);
    }

    if (!hist.disponivel) {
        lv_obj_center(ui_label(s_painel_historico, &font_inter_24, COL_MUTED, "Sem histórico do PC"));
        return;
    }
    const provedor_historico_t *prov = &hist.provedores[s_historico_codex];
    lv_obj_set_pos(ui_label(s_painel_historico, &font_inter_20, COL_MUTED,
                   hist.antigo ? "20 semanas · desatualizado" : "20 semanas · Seg a dom"), 20, 103);
    desenhar_grade(prov);
    s_imagem_historico = (lv_image_dsc_t){
        .header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565,
                   .w = HIST_LARGURA, .h = HIST_ALTURA, .stride = HIST_LARGURA * 2},
        .data_size = sizeof(s_grade_historico),
        .data = (const uint8_t *)s_grade_historico,
    };
    lv_obj_t *grade = lv_image_create(s_painel_historico);
    lv_image_set_src(grade, &s_imagem_historico);
    lv_obj_set_pos(grade, 20, 137);

    lv_obj_set_pos(ui_label(s_painel_historico, &font_inter_20, 0x797980, "Atividade"), 20, 299);
    lv_obj_set_pos(ui_label(s_painel_historico, &font_inter_20, cor, "Pico de cota"), 164, 299);
    lv_obj_set_pos(ui_label(s_painel_historico, &font_inter_20, 0xFA494F, "100%"), 384, 299);

    static const char *const rotulos[] = {"Dias em sequência", "Semanas no máximo",
                                         "Pico médio", "Dias no máximo"};
    int valores[] = {hist.sequencia, prov->semanas_max, prov->pico_medio, prov->dias_max};
    for (int i = 0; i < 4; i++) {
        int x = 20 + (i % 2) * 224;
        int y = 332 + (i / 2) * 68;
        lv_obj_t *numero = ui_label(s_painel_historico, &font_inter_24, COL_IVORY, "");
        if (valores[i] < 0) lv_label_set_text(numero, "—");
        else lv_label_set_text_fmt(numero, "%d%s", valores[i], i == 2 ? "%" : "");
        lv_obj_set_pos(numero, x, y);
        lv_obj_set_pos(ui_label(s_painel_historico, &font_inter_20, COL_MUTED, rotulos[i]), x, y + 29);
    }
}

static void abrir_historico(bool codex)
{
    if (!s_painel_historico) {
        s_painel_historico = ui_panel_fullscreen(lv_layer_top());
        lv_obj_set_scrollable(s_painel_historico, false);
        lv_obj_set_gesture_bubble(s_painel_historico, false);
        lv_obj_add_event_cb(s_painel_historico, gesto_historico, LV_EVENT_GESTURE, NULL);
    }
    s_historico_codex = codex;
    renderizar_historico();
}

#ifdef CONFIG_APP_DEV_TOOLS
bool hub_history_preview(void)
{
    // Fixture max-tracker-live-shape.json adaptado do VibePulse, sob MIT.
    static const char fixture[] =
        "{\"v\":1,\"weeks\":20,\"stale\":false,\"codingStreakDays\":2,\"claude\":{\"avgPeakPct\":59.1,\"maxWeeks"
        "\":1,\"maxDays\":1,\"days\":[[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-"
        "1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,"
        "-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1"
        "],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],"
        "[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-"
        "1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,"
        "-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1"
        "],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],"
        "[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-"
        "1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,"
        "-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1"
        "],[-1,-1],[-1,-1],[-1,-1],[16,1],[62,1],[99,1],[47,1],[89,1],[1,1],[100,1],[-1,-1],[-1,-1]"
        ",[-1,-1],[-1,0],[-1,2],[-1,-1],[-1,-1],[-1,-1],[-1,-1]]},\"codex\":{\"avgPeakPct\":68.3,\"maxWe"
        "eks\":1,\"maxDays\":1,\"days\":[[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1]"
        ",[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],["
        "-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1"
        ",-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-"
        "1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1]"
        ",[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],["
        "-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1"
        ",-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-"
        "1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1]"
        ",[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],["
        "-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1"
        ",-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[33,-"
        "1],[72,-1],[100,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1],[-1,-1]]}}";
    if (!ler_historico(fixture, &s_historico_previa)) return false;
    hub_usage_ui_open();
    s_historico_em_previa = true;
    abrir_historico(false);
    return true;
}
#endif

static void desenhar_pedido(void);

static void decidir_pedido(lv_event_t *e)
{
    decisao_t decisao = (decisao_t)(intptr_t)lv_event_get_user_data(e);
    if (s_etapa == CHAMAR) {
        s_etapa = DECIDIR;
    } else if (s_etapa == DECIDIR && time(NULL) < s_exibido.vence) {
        if (s_previa_pedido) {
            s_etapa = FEITO;
            s_prazo_ui = esp_timer_get_time() + 2500000;
        } else {
            xSemaphoreTake(s_lock, portMAX_DELAY);
            pedido_t atual = pedido_atual_locked();
            if (!s_decisao && atual.id[0] && !strcmp(atual.id, s_exibido.id) &&
                !strcmp(atual.hash, s_exibido.hash) &&
                (decisao == TERMINAL || atual.aprovar)) {
                s_envio = s_exibido;
                s_resultado = 0;
                s_decisao = decisao;
                s_etapa = ENVIANDO;
            }
            xSemaphoreGive(s_lock);
        }
    }
    desenhar_pedido();
}

static void botao_pedido(const char *texto, int x, int y, int largura, decisao_t decisao)
{
    lv_obj_t *botao = lv_button_create(s_agent_panel);
    lv_obj_set_pos(botao, x, y);
    lv_obj_set_size(botao, largura, 56);
    lv_obj_set_style_bg_color(botao, lv_color_hex(decisao == APROVAR ? 0x9A531B : 0x292321), 0);
    lv_obj_center(ui_label(botao, &font_inter_20, COL_IVORY, texto));
    lv_obj_add_event_cb(botao, decidir_pedido, LV_EVENT_CLICKED, (void *)(intptr_t)decisao);
}

static void desenhar_anel(lv_event_t *e)
{
    lv_area_t area;
    lv_obj_get_coords(lv_event_get_target_obj(e), &area);
    lv_draw_arc_dsc_t arco;
    lv_draw_arc_dsc_init(&arco);
    arco.center = (lv_point_t){area.x1 + 88, area.y1 + 88};
    arco.radius = 87;
    arco.width = 7;
    arco.color = lv_color_hex(0x292321);
    arco.end_angle = 360;
    lv_layer_t *camada = lv_event_get_layer(e);
    lv_draw_arc(camada, &arco);
    if (s_angulo_pedido > 0) {
        arco.color = lv_color_hex(s_exibido.codex ? 0x82A9F4 : COL_AMBER);
        arco.start_angle = 270;
        arco.end_angle = 270 + s_angulo_pedido;
        lv_draw_arc(camada, &arco);
    }
}

static void desenhar_pedido(void)
{
    if (!s_agent_panel) {
        s_agent_panel = ui_panel_fullscreen(lv_layer_top());
        lv_obj_set_scrollable(s_agent_panel, false);
    }
    lv_obj_clean(s_agent_panel);
    s_anel_pedido = NULL;
    uint32_t cor = s_exibido.codex ? 0x82A9F4 : COL_AMBER;
    lv_obj_set_pos(ui_label(s_agent_panel, &font_inter_20, cor,
                   s_exibido.codex ? "Codex" : "Claude Code"), 24, 24);
    if (s_etapa == CHAMAR) {
        s_anel_pedido = lv_obj_create(s_agent_panel);
        lv_obj_remove_style_all(s_anel_pedido);
        lv_obj_set_size(s_anel_pedido, 176, 176);
        lv_obj_set_pos(s_anel_pedido, 152, 80);
        lv_obj_set_clickable(s_anel_pedido, false);
        lv_obj_set_scrollable(s_anel_pedido, false);
        s_angulo_pedido = 360;
        lv_obj_add_event_cb(s_anel_pedido, desenhar_anel, LV_EVENT_DRAW_MAIN, NULL);
        lv_obj_t *mochi = lv_obj_create(s_agent_panel);
        lv_obj_remove_style_all(mochi);
        lv_obj_set_size(mochi, 94, 76);
        lv_obj_align(mochi, LV_ALIGN_TOP_MID, 0, 130);
        lv_obj_set_style_radius(mochi, 32, 0);
        lv_obj_set_style_bg_color(mochi, lv_color_hex(0xF3DDCA), 0);
        lv_obj_set_style_bg_opa(mochi, LV_OPA_COVER, 0);
        lv_obj_set_scrollable(mochi, false);
        lv_obj_set_clickable(mochi, false);
        lv_obj_center(ui_label(mochi, &font_inter_24, 0x37251B, "^_^"));
        lv_obj_align(ui_label(s_agent_panel, &font_inter_36, COL_IVORY, "Sua vez"), LV_ALIGN_TOP_MID, 0, 270);
        lv_obj_align(ui_label(s_agent_panel, &font_inter_24, COL_IVORY, s_exibido.projeto),
                     LV_ALIGN_TOP_MID, 0, 322);
        botao_pedido("Ver pedido", 24, 390, 432, SEM_DECISAO);
    } else if (s_etapa == DECIDIR) {
        lv_obj_t *titulo = ui_label(s_agent_panel, &font_inter_24, COL_IVORY, s_exibido.titulo);
        lv_obj_set_width(titulo, 432);
        lv_obj_set_pos(titulo, 24, 78);
        lv_obj_t *pergunta = ui_label(s_agent_panel, &font_inter_20, COL_IVORY, s_exibido.pergunta);
        lv_obj_set_width(pergunta, 432);
        lv_obj_set_pos(pergunta, 24, 168);
        unsigned outras = s_exibido.opcoes - (s_exibido.opcoes && s_exibido.aprovar);
        if (outras > 0) {
            lv_obj_t *opcoes = ui_label(s_agent_panel, &font_inter_20, COL_MUTED, "");
            lv_label_set_text_fmt(opcoes, "%u %s no PC", outras,
                                  outras == 1 ? "opção a mais" : "opções a mais");
            lv_obj_set_pos(opcoes, 24, 288);
        }
        if (s_exibido.aprovar) {
            botao_pedido("Aprovar", 24, 326, 208, APROVAR);
            botao_pedido("Negar", 248, 326, 208, NEGAR);
        }
        botao_pedido("Deixar no PC", 24, 390, 432, TERMINAL);
    } else {
        const char *texto = s_etapa == ENVIANDO ? "Enviando…" :
                            (s_resultado < 0 || s_resultado == 2) && !s_previa_pedido ? "Confira no PC" : "Feito";
        lv_obj_center(ui_label(s_agent_panel, &font_inter_36, cor, texto));
    }
}

static void abrir_pedido(pedido_t pedido, bool previa)
{
    s_exibido = pedido;
    s_previa_pedido = previa;
    s_etapa = CHAMAR;
    s_inicio_alerta = time(NULL);
    s_toques = 0;
    s_proximo_toque = 0;
    desenhar_pedido();
}

void hub_agent_ui_open(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    pedido_t pedido = pedido_atual_locked();
    xSemaphoreGive(s_lock);
    if (pedido.id[0] && pedido.vence > time(NULL)) {
        strlcpy(s_ultimo_id, pedido.id, sizeof(s_ultimo_id));
        abrir_pedido(pedido, false);
    }
}

#ifdef CONFIG_APP_DEV_TOOLS
void hub_needs_you_preview(unsigned modo)
{
    pedido_t pedido = {
        .vence = time(NULL) + 118, .codex = modo == 1, .aprovar = modo != 2,
        .opcoes = modo == 0 ? 2 : 0, .projeto = "Segunda Mente",
    };
    strlcpy(pedido.titulo, modo == 0 ? "Autenticação" : "Permissão de execução", sizeof(pedido.titulo));
    strlcpy(pedido.pergunta, modo == 0 ? "Qual abordagem de autenticação usar?" :
            modo == 1 ? "Executar cargo test?" : "A solicitação está disponível no terminal.",
            sizeof(pedido.pergunta));
    abrir_pedido(pedido, true);
}
#endif

#ifdef CONFIG_APP_DEV_TOOLS
void hub_agent_ui_preview(bool approval, bool dangerous)
{
    hub_needs_you_preview(dangerous ? 2 : approval ? 1 : 0);
}
#endif

void hub_agent_ui_close(void)
{
    if (s_agent_panel) lv_obj_delete(s_agent_panel);
    s_agent_panel = NULL;
    s_anel_pedido = NULL;
}

bool hub_pedido_pendente(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    pedido_t pedido = pedido_atual_locked();
    bool pendente = pedido.id[0] && pedido.vence > time(NULL);
    xSemaphoreGive(s_lock);
    return pendente;
}

void hub_panico(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (!s_decisao) {
        s_decisao = PANICO;
        s_resultado = 0;
    } else if (s_decisao != PANICO) {
        s_panico_na_fila = true;
    }
    xSemaphoreGive(s_lock);
    if (s_agent_panel && !s_previa_pedido) {
        s_etapa = ENVIANDO;
        desenhar_pedido();
    }
}

static void atualizar_pedido(void)
{
    int64_t agora_us = esp_timer_get_time();
    time_t agora = time(NULL);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    pedido_t pedido = pedido_atual_locked();
    int resultado = s_resultado;
    xSemaphoreGive(s_lock);
    if (!s_agent_panel && pedido.id[0] && pedido.vence > agora &&
        strcmp(s_ultimo_id, pedido.id)) {
        strlcpy(s_ultimo_id, pedido.id, sizeof(s_ultimo_id));
        abrir_pedido(pedido, false);
    }
    if (!s_agent_panel) return;
    if (lv_obj_get_child(lv_layer_top(), -1) != s_agent_panel) lv_obj_move_foreground(s_agent_panel);
    if (s_etapa == ENVIANDO && resultado) {
        s_etapa = FEITO;
        s_prazo_ui = agora_us + 2500000;
        desenhar_pedido();
    }
    if (s_etapa == FEITO) {
        if (agora_us >= s_prazo_ui) hub_agent_ui_close();
        return;
    }
    if (s_etapa == ENVIANDO) return;
    if (agora >= s_exibido.vence ||
        (!s_previa_pedido && (strcmp(s_exibido.id, pedido.id) ||
                              strcmp(s_exibido.hash, pedido.hash)))) {
        hub_agent_ui_close();
        return;
    }
    if (s_anel_pedido) {
        int angulo = 360 * (s_exibido.vence - agora) /
                     LV_MAX(1, s_exibido.vence - s_inicio_alerta);
        if (angulo != s_angulo_pedido) {
            s_angulo_pedido = angulo;
            lv_obj_invalidate(s_anel_pedido);
        }
        if (s_toques < 3 && agora_us >= s_proximo_toque) {
            audio_chime();
            s_toques++;
            s_proximo_toque = agora_us + 8000000;
        }
    }
}

bool hub_agent_ui_is_open(void) { return s_agent_panel != NULL; }

static lv_timer_t *s_pair_timer = NULL;
static lv_obj_t *s_pair_state = NULL;

static void on_pair_close(lv_event_t *e) { (void)e; hub_pair_ui_close(); }
static void on_pair_rev(lv_event_t *e) { (void)e; mqtt_link_revoke(); hub_pair_ui_open(); }

static void on_pair_tick(lv_timer_t *t)
{
    (void)t;
    if (s_pair_state) lv_label_set_text(s_pair_state, mqtt_link_state_text());
}

void hub_pair_ui_open(void)
{
    if (s_pair_panel) hub_pair_ui_close();
    s_pair_panel = ui_panel_fullscreen(lv_layer_top());
    lv_obj_add_flag(s_pair_panel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_pair_panel, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *tt = ui_label(s_pair_panel, &font_inter_36, COL_IVORY, "Pareamento");
    lv_obj_set_pos(tt, 26, 14);
    ui_back_button(s_pair_panel, 108, 42, -22, 12, on_pair_close);

    char room[16];
    mqtt_link_room(room, sizeof(room));
    if (mqtt_link_has_broker()) {
        char *pj = heap_caps_malloc(512, MALLOC_CAP_SPIRAM);
        if (pj && mqtt_link_get_pair_json(pj, 512)) {
            lv_obj_t *qr = lv_qrcode_create(s_pair_panel);
            lv_qrcode_set_size(qr, 250);
            lv_qrcode_set_dark_color(qr, lv_color_black());
            lv_qrcode_set_light_color(qr, lv_color_white());
            lv_qrcode_update(qr, pj, strlen(pj));
            lv_obj_set_style_border_color(qr, lv_color_white(), 0);  // margem clara para a leitura
            lv_obj_set_style_border_width(qr, 8, 0);
            lv_obj_align(qr, LV_ALIGN_TOP_MID, 0, 62);
        }
        free(pj);
    } else {
        lv_obj_t *h = ui_label(s_pair_panel, &font_inter_24, COL_MUTED,
                               "Configure o broker no portal em Wi-Fi > Celular");
        lv_obj_set_width(h, 400);
        lv_label_set_long_mode(h, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_style_text_align(h, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(h, LV_ALIGN_TOP_MID, 0, 160);
    }

    char rl[32];
    snprintf(rl, sizeof(rl), "Sala %s", room);
    lv_obj_t *rm = ui_label(s_pair_panel, &font_inter_20, COL_IVORY, rl);
    lv_obj_align(rm, LV_ALIGN_TOP_MID, 0, 338);
    s_pair_state = ui_label(s_pair_panel, &font_inter_20, COL_AMBER, mqtt_link_state_text());
    lv_obj_align(s_pair_state, LV_ALIGN_TOP_MID, 0, 366);
    s_pair_timer = lv_timer_create(on_pair_tick, 1000, NULL);

    lv_obj_t *br = lv_button_create(s_pair_panel);
    lv_obj_set_size(br, 206, 56);
    lv_obj_align(br, LV_ALIGN_TOP_MID, 0, 406);
    lv_obj_set_style_radius(br, 18, 0);
    lv_obj_set_style_bg_color(br, lv_color_hex(COL_SURFACE), 0);
    lv_obj_set_style_bg_opa(br, LV_OPA_COVER, 0);
    lv_obj_set_style_shadow_width(br, 0, 0);
    lv_obj_add_event_cb(br, on_pair_rev, LV_EVENT_CLICKED, NULL);
    lv_obj_t *brl = ui_label(br, &font_inter_20, COL_AMBER, "Revogar");
    lv_obj_center(brl);
}

void hub_pair_ui_close(void)
{
    if (s_pair_timer) lv_timer_delete(s_pair_timer);
    s_pair_timer = NULL;
    s_pair_state = NULL;
    if (s_pair_panel) lv_obj_delete(s_pair_panel);
    s_pair_panel = NULL;
}

bool hub_pair_ui_is_open(void) { return s_pair_panel != NULL; }

static bool ritmo_igual(const hub_ritmo_t *a, const hub_ritmo_t *b)
{
    return a->estado == b->estado &&
           a->pct_no_reset == b->pct_no_reset &&
           a->fator == b->fator &&
           a->acaba_em == b->acaba_em &&
           a->deslocamento_min == b->deslocamento_min;
}

static bool uso_igual(const hub_usage_t *a, const hub_usage_t *b)
{
    return a->claude_5h_pct == b->claude_5h_pct && a->claude_5h_min == b->claude_5h_min &&
           a->claude_wk_pct == b->claude_wk_pct && a->claude_wk_min == b->claude_wk_min &&
           a->codex_5h_pct == b->codex_5h_pct && a->codex_5h_min == b->codex_5h_min &&
           a->codex_wk_pct == b->codex_wk_pct && a->codex_wk_min == b->codex_wk_min &&
           a->ag_5h_pct == b->ag_5h_pct && a->ag_5h_min == b->ag_5h_min &&
           a->ag_wk_pct == b->ag_wk_pct && a->ag_wk_min == b->ag_wk_min &&
           a->claude_modelo_sem_pct == b->claude_modelo_sem_pct &&
           a->claude_modelo_sem_min == b->claude_modelo_sem_min &&
           !strcmp(a->claude_modelo_sem_rotulo, b->claude_modelo_sem_rotulo) &&
           ritmo_igual(&a->claude_ritmo, &b->claude_ritmo) &&
           ritmo_igual(&a->codex_ritmo, &b->codex_ritmo) &&
           a->claude_stale == b->claude_stale && a->codex_stale == b->codex_stale &&
           a->ag_stale == b->ag_stale && a->has_data == b->has_data &&
           a->online == b->online && a->via_mqtt == b->via_mqtt && a->via_relay == b->via_relay;
}

void hub_tick_lvgl(void)
{
    if (!s_lock) return;
    atualizar_fontes();
    if (s_usage_panel && !s_preview_ritmo && !lv_obj_is_scrolling(s_cartoes_uso) &&
        lv_obj_get_child(lv_layer_top(), -1) == s_usage_panel) {
        hub_usage_t uso = {0};
        hub_usage_snapshot(&uso);
        if (!uso_igual(&uso, &s_uso_exibido)) renderizar_uso(uso);
    }
    hub_atualizar_faixa(s_faixa_uso);
    if (s_painel_historico && !s_historico_em_previa) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        bool mudou = s_rev_historico_ui != s_rev_historico;
        xSemaphoreGive(s_lock);
        if (mudou) renderizar_historico();
    }
    atualizar_pedido();
}

#ifdef CONFIG_APP_DEV_TOOLS
// ---------- Auto-teste loopback em 127.0.0.1:18737 (!hub test) ----------

static httpd_handle_t s_test_srv = NULL;

static esp_err_t h_tokens(httpd_req_t *r)
{
    httpd_resp_set_type(r, "application/json");
    httpd_resp_sendstr(r, "{\"claudeSessionPct\":42,\"claudeSessionResetMin\":115,"
                          "\"claudeWeekPct\":18,\"claudeWeekResetMin\":4200,"
                          "\"codexSessionPct\":28,\"codexSessionResetMin\":206,"
                          "\"codexWeekPct\":70,\"codexWeekResetMin\":7673,"
                          "\"claudeStale\":false,\"codexStale\":false}");
    return ESP_OK;
}

static esp_err_t h_agenda(httpd_req_t *r)
{
    httpd_resp_set_type(r, "application/json");
    httpd_resp_sendstr(r, "{\"events\":[{\"time\":\"15:30\",\"title\":\"Reunião ESP32\"}]}");
    return ESP_OK;
}

static esp_err_t h_ping(httpd_req_t *r)
{
    httpd_resp_set_type(r, "application/json");
    httpd_resp_sendstr(r, "{\"ok\":true,\"service\":\"lumen-mock\"}");
    return ESP_OK;
}

static esp_err_t h_voice(httpd_req_t *r)
{
    char *b = heap_caps_malloc(512, MALLOC_CAP_SPIRAM);
    if (b) { httpd_req_recv(r, b, 511); free(b); }

    // Gera WAV PCM16 22050 Hz de 80 ms na PSRAM para testar audio_play_pcm16().
    const int ns = 1764;
    size_t wlen = 44 + (size_t)ns * 2;
    uint8_t *w = heap_caps_malloc(wlen, MALLOC_CAP_SPIRAM);
    char *b64 = heap_caps_malloc(8192, MALLOC_CAP_SPIRAM);
    char *resp = heap_caps_malloc(9000, MALLOC_CAP_SPIRAM);
    if (!w || !b64 || !resp) {
        free(w); free(b64); free(resp);
        httpd_resp_send_err(r, HTTPD_500_INTERNAL_SERVER_ERROR, "mem");
        return ESP_OK;
    }
    uint32_t data = (uint32_t)(ns * 2);
    memcpy(w, "RIFF", 4); *(uint32_t *)(w + 4) = 36 + data; memcpy(w + 8, "WAVEfmt ", 8);
    *(uint32_t *)(w + 16) = 16; *(uint16_t *)(w + 20) = 1; *(uint16_t *)(w + 22) = 1;
    *(uint32_t *)(w + 24) = 22050; *(uint32_t *)(w + 28) = 44100;
    *(uint16_t *)(w + 32) = 2; *(uint16_t *)(w + 34) = 16;
    memcpy(w + 36, "data", 4); *(uint32_t *)(w + 40) = data;
    int16_t *pcm = (int16_t *)(w + 44);
    for (int i = 0; i < ns; i++) pcm[i] = (int16_t)(9000 * sinf(2.0f * (float)M_PI * 880.0f * i / 22050.0f));
    size_t olen = 0;
    mbedtls_base64_encode((unsigned char *)b64, 8192, &olen, w, wlen);
    free(w);
    snprintf(resp, 9000, "{\"ok\":true,\"heard\":\"oi\",\"answer\":\"Resposta Lumen\",\"sample_rate\":22050,\"wav_b64\":\"%s\"}", b64);
    free(b64);
    httpd_resp_set_type(r, "application/json");
    httpd_resp_sendstr(r, resp);
    free(resp);
    return ESP_OK;
}

bool hub_run_self_test(char *report, size_t len)
{
    if (portal_active()) {
        snprintf(report, len, "ERR portal_active");
        return false;
    }
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.server_port = 18737;
    cfg.ctrl_port = 32769;
    cfg.stack_size = 6144;
    if (httpd_start(&s_test_srv, &cfg) != ESP_OK) {
        snprintf(report, len, "ERR httpd_start");
        return false;
    }
    static const httpd_uri_t uris[] = {
        {"/api/tokens", HTTP_GET, h_tokens, NULL},
        {"/v1/agenda", HTTP_GET, h_agenda, NULL},
        {"/v1/ping", HTTP_GET, h_ping, NULL},
        {"/v1/voice", HTTP_POST, h_voice, NULL},
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        httpd_register_uri_handler(s_test_srv, &uris[i]);
    }

    char prev_u[128], prev_b[128], prev_bk[80], prev_r[128], prev_rk[128];
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(prev_u, s_usage_url, sizeof(prev_u));
    strlcpy(prev_b, s_bridge_url, sizeof(prev_b));
    strlcpy(prev_bk, s_bridge_key, sizeof(prev_bk));
    strlcpy(prev_r, s_relay_url, sizeof(prev_r));
    strlcpy(prev_rk, s_relay_key, sizeof(prev_rk));
    strlcpy(s_usage_url, "http://127.0.0.1:18737/api/tokens", sizeof(s_usage_url));
    strlcpy(s_bridge_url, "http://127.0.0.1:18737", sizeof(s_bridge_url));
    strlcpy(s_relay_url, "http://127.0.0.1:18737", sizeof(s_relay_url));
    strlcpy(s_relay_key, "test_relay_key_0123456789", sizeof(s_relay_key));
    xSemaphoreGive(s_lock);

    bool hmac_ok = mqtt_link_testar_hmac_pedido() == 3;
    bool gate_ok = hub_command_is_dangerous("Bash", "git push --force") &&
                   !hub_approval_gate_allows(true, 900) &&
                   hub_approval_gate_allows(true, 2000);

    poll_usage();
    poll_agenda();
    poll_bridge();
    bool ping_ok = (s_bridge_mode == HUB_BRIDGE_LAN);

    hub_usage_t us;
    hub_usage_snapshot(&us);
    char abuf[96] = "";
    hub_agenda_idle(abuf, sizeof(abuf));

    char vans[128] = "";
    bool voice_ok = hub_bridge_ask_text("Oi", vans, sizeof(vans)) && strstr(vans, "Lumen") != NULL;

    httpd_stop(s_test_srv);
    s_test_srv = NULL;

    poll_usage();
    hub_usage_t us_off;
    hub_usage_snapshot(&us_off);
    bool off_ok = !us_off.online;
    bool fb_ok = !hub_bridge_ask_text("Oi", vans, sizeof(vans));

    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(s_usage_url, prev_u, sizeof(s_usage_url));
    strlcpy(s_bridge_url, prev_b, sizeof(s_bridge_url));
    strlcpy(s_bridge_key, prev_bk, sizeof(s_bridge_key));
    strlcpy(s_relay_url, prev_r, sizeof(s_relay_url));
    strlcpy(s_relay_key, prev_rk, sizeof(s_relay_key));
    reset_usage_locked();
    s_agenda_count = 0;
    s_bridge_mode = HUB_BRIDGE_ALONE;
    xSemaphoreGive(s_lock);

    snprintf(report, len,
             "gate=%d ping=%d usage=%d agenda=%d hmac=%d voice=%d off=%d fb=%d bridge=%s",
             gate_ok ? 1 : 0, ping_ok ? 1 : 0, (us.claude_5h_pct == 42 && us.codex_wk_pct == 70) ? 1 : 0,
             strstr(abuf, "15:30") != NULL ? 1 : 0, hmac_ok ? 1 : 0,
             voice_ok ? 1 : 0, off_ok ? 1 : 0, fb_ok ? 1 : 0, vans);
    return gate_ok && ping_ok && (us.claude_5h_pct == 42) && hmac_ok && voice_ok && off_ok && fb_ok;
}
#endif
