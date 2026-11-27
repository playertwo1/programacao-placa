/* Política de atividade e apresentação de ritmo adaptadas do VibePulse.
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
// - Painel de agentes ("Sua vez" e aprovacao segura com hold 2s, V8)
// - Voz WAV pelo PC na rede local (V6); tarefas/pareamento agora vivem em mqtt_link.c
// - Agenda do dia via Relay (V9.4/V9.5)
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
#include "esp_http_server.h"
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
#define HTTP_SMALL_MAX   4096
#define HTTP_VOICE_MAX   (96 * 1024)
#define APPROVAL_TTL_US  (115LL * 1000000LL)
#define DANGER_HOLD_MS   2000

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
#define STATUS_JOBS_MAX 8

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

static EXT_RAM_BSS_ATTR status_agentes_t s_status_agentes;
static EXT_RAM_BSS_ATTR status_agentes_t s_status_preview;
static EXT_RAM_BSS_ATTR bool s_preview_status;
static EXT_RAM_BSS_ATTR lv_obj_t *s_lista_jobs;

static EXT_RAM_BSS_ATTR struct {
    bool your_turn;
    uint32_t turn_seq;
    uint32_t seen_turn_seq;
    char turn_agent[32];
    char turn_project[64];
    bool has_approval;
    char app_id[64];
    char seen_app_id[64];
    char app_agent[32];
    char app_tool[32];
    char app_cmd[512];
    bool app_dangerous;
    int64_t app_seen_us;
} s_agent;

static volatile hub_bridge_mode_t s_bridge_mode = HUB_BRIDGE_ALONE;
static volatile bool s_open_agent_req = false;
static SemaphoreHandle_t s_lock = NULL;
static persist_debounce_t s_save_db;

// Telas LVGL
static lv_obj_t *s_usage_panel = NULL;
static lv_obj_t *s_agent_panel = NULL;
static lv_obj_t *s_pair_panel = NULL;
static lv_obj_t *s_hold_bar = NULL;
static lv_obj_t *s_hold_btn_lbl = NULL;
static lv_timer_t *s_hold_timer = NULL;
static bool s_hold_active = false;
static int64_t s_hold_start_us = 0;
static bool s_agent_is_preview = false;
static bool s_preview_app = false;
static bool s_preview_danger = false;
static volatile int s_pending_decision = 0;  // 0=nenhuma, 1=allow, 2=deny

static void on_save_timer(void)
{
    char *u = heap_caps_malloc(128, MALLOC_CAP_SPIRAM);
    char *b = heap_caps_malloc(128, MALLOC_CAP_SPIRAM);
    char *bk = heap_caps_malloc(80, MALLOC_CAP_SPIRAM);
    char *r = heap_caps_malloc(128, MALLOC_CAP_SPIRAM);
    char *rk = heap_caps_malloc(128, MALLOC_CAP_SPIRAM);
    if (!u || !b || !bk || !r || !rk) {
        free(u); free(b); free(bk); free(r); free(rk);
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(u, s_usage_url, 128);
    strlcpy(b, s_bridge_url, 128);
    strlcpy(bk, s_bridge_key, 80);
    strlcpy(r, s_relay_url, 128);
    strlcpy(rk, s_relay_key, 128);
    xSemaphoreGive(s_lock);

    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_str(h, "u_url", u);
        nvs_set_str(h, "b_url", b);
        nvs_set_str(h, "b_key", bk);
        nvs_set_str(h, "r_url", r);
        nvs_set_str(h, "r_key", rk);
        nvs_commit(h);
        nvs_close(h);
    }
    free(u); free(b); free(bk); free(r); free(rk);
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
        static const char *const provedores[] = {"claude", "codex"};
        *saida = (status_agentes_t){.recebido_us = esp_timer_get_time(), .seq = seq->valuedouble};
        for (unsigned p = 0; p < 2; p++) {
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
    free(resp);
    if (ok) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_status_agentes = status;
        xSemaphoreGive(s_lock);
    }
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
    if (!ok && r_url[0] && r_key[0]) {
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

static void poll_agents(void)
{
    char u_url[160], b_url[128];
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(u_url, s_usage_url, sizeof(u_url));
    strlcpy(b_url, s_bridge_url, sizeof(b_url));
    xSemaphoreGive(s_lock);
    if (!u_url[0] && b_url[0]) {
        snprintf(u_url, sizeof(u_url), "%s/api/tokens", b_url);
    }
    if (!u_url[0]) return;

    char url[160];
    derive_url_from_usage(u_url, "/api/agents", url, sizeof(url));

    char *resp = NULL;
    int st = http_request_psram(url, HTTP_METHOD_GET, NULL, NULL, NULL, 0, 1800, &resp, HTTP_SMALL_MAX);
    if (st != 200 || !resp) {
        free(resp);
        return;
    }

    cJSON *j = cJSON_Parse(resp);
    free(resp);
    if (!j) return;

    bool yt = cJSON_IsTrue(cJSON_GetObjectItem(j, "yourTurn"));
    cJSON *tseq_j = cJSON_GetObjectItem(j, "turnSeq");
    uint32_t tseq = cJSON_IsNumber(tseq_j) ? (uint32_t)tseq_j->valuedouble : 0;
    const char *ag = cJSON_GetStringValue(cJSON_GetObjectItem(j, "agent"));
    const char *pr = cJSON_GetStringValue(cJSON_GetObjectItem(j, "project"));
    cJSON *pa = cJSON_GetObjectItem(j, "pendingApproval");

    bool trigger = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_agent.your_turn = yt;
    s_agent.turn_seq = tseq;
    strlcpy(s_agent.turn_agent, ag ? ag : "Agente", sizeof(s_agent.turn_agent));
    strlcpy(s_agent.turn_project, pr ? pr : "", sizeof(s_agent.turn_project));

    if (cJSON_IsObject(pa)) {
        const char *aid = cJSON_GetStringValue(cJSON_GetObjectItem(pa, "id"));
        const char *aag = cJSON_GetStringValue(cJSON_GetObjectItem(pa, "agent"));
        const char *atl = cJSON_GetStringValue(cJSON_GetObjectItem(pa, "tool"));
        const char *acm = cJSON_GetStringValue(cJSON_GetObjectItem(pa, "command"));
        bool adng = cJSON_IsTrue(cJSON_GetObjectItem(pa, "dangerous")) ||
                    hub_command_is_dangerous(atl, acm);
        if (aid && aid[0]) {
            if (strcmp(s_agent.app_id, aid) != 0) {
                s_agent.app_seen_us = esp_timer_get_time();
            }
            s_agent.has_approval = true;
            strlcpy(s_agent.app_id, aid, sizeof(s_agent.app_id));
            strlcpy(s_agent.app_agent, aag ? aag : "Agente", sizeof(s_agent.app_agent));
            strlcpy(s_agent.app_tool, atl ? atl : "Tool", sizeof(s_agent.app_tool));
            strlcpy(s_agent.app_cmd, acm ? acm : "", sizeof(s_agent.app_cmd));
            s_agent.app_dangerous = adng;
            if (strcmp(s_agent.seen_app_id, aid) != 0) {
                strlcpy(s_agent.seen_app_id, aid, sizeof(s_agent.seen_app_id));
                trigger = true;
            }
        }
    } else {
        s_agent.has_approval = false;
        s_agent.app_id[0] = '\0';
    }

    if (yt && tseq > 0 && tseq != s_agent.seen_turn_seq) {
        s_agent.seen_turn_seq = tseq;
        trigger = true;
    }
    xSemaphoreGive(s_lock);
    cJSON_Delete(j);

    if (trigger) s_open_agent_req = true;
}

static void send_agent_decision_now(const char *decision)
{
    char u_url[160], b_url[128], aid[64];
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(u_url, s_usage_url, sizeof(u_url));
    strlcpy(b_url, s_bridge_url, sizeof(b_url));
    strlcpy(aid, s_agent.app_id, sizeof(aid));
    if (!u_url[0] && b_url[0]) {
        snprintf(u_url, sizeof(u_url), "%s/api/tokens", b_url);
    }
    int64_t age = esp_timer_get_time() - s_agent.app_seen_us;
    if (!aid[0] || age > APPROVAL_TTL_US) {
        s_agent.has_approval = false;
        xSemaphoreGive(s_lock);
        return;
    }
    s_agent.has_approval = false;
    xSemaphoreGive(s_lock);

    if (!u_url[0]) return;
    char url[160];
    derive_url_from_usage(u_url, "/api/agents/decide", url, sizeof(url));
    char body[160];
    snprintf(body, sizeof(body), "{\"id\":\"%s\",\"decision\":\"%s\"}", aid, decision);
    char *resp = NULL;
    http_request_psram(url, HTTP_METHOD_POST, NULL, "application/json", body, (int)strlen(body), 2000, &resp, 512);
    free(resp);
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
    int64_t last_agent = 0;
    int64_t last_bridge = 0;
    int64_t last_agenda = -999999999LL;

    int64_t proximo_status_us = 0;
    int espera_status_s = 1;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(100));
        int dec = s_pending_decision;
        if (dec != 0) {
            s_pending_decision = 0;
            send_agent_decision_now(dec == 1 ? "allow" : "deny");
        }

        if (!net_connected() || portal_active()) continue;
        ai_state_t ast = ai_state();
        if (ast == AI_TRANSCRIBING || ast == AI_THINKING || ast == AI_SPEAKING) continue;

        int64_t now = esp_timer_get_time();
        if (now >= proximo_status_us) {
            bool ok = consultar_status_agentes();
            espera_status_s = ok ? 1 : (espera_status_s >= 15 ? 30 : espera_status_s * 2);
            proximo_status_us = (ok ? now : esp_timer_get_time()) + espera_status_s * 1000000LL;
        }
        if (now - last_agent >= 5000000LL) {
            last_agent = now;
            poll_agents();
        }
        if (now - last_bridge >= 15000000LL) {
            last_bridge = now;
            poll_bridge();
        }
        if (now - last_usage >= 30000000LL) {
            last_usage = now;
            poll_usage();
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

static lv_obj_t *make_lbl(lv_obj_t *parent, const lv_font_t *font, uint32_t hex, const char *txt)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(hex), 0);
    lv_label_set_text(l, txt);
    return l;
}

static void add_back_btn(lv_obj_t *parent, lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, 108, 42);
    lv_obj_align(b, LV_ALIGN_TOP_RIGHT, -22, 12);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x1C1B19), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(0x33312E), 0);
    lv_obj_set_style_radius(b, 21, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = make_lbl(b, &font_inter_20, 0xE99A3D, "Voltar");
    lv_obj_center(l);
}

static unsigned jobs_ativos(status_job_t *jobs)
{
    if (!s_lock || !xSemaphoreTake(s_lock, pdMS_TO_TICKS(5))) return 0;
    const status_agentes_t *status = s_preview_status ? &s_status_preview : &s_status_agentes;
    int64_t idade = s_preview_status ? 0 : (esp_timer_get_time() - status->recebido_us) / 1000;
    unsigned total = 0;
    for (unsigned i = 0; i < status->total; i++) {
        if (idade + status->jobs[i].idade_ms <= STATUS_VALIDADE_MS) {
            jobs[total++] = status->jobs[i];
        }
    }
    xSemaphoreGive(s_lock);
    return total;
}

static uint32_t cor_job(const status_job_t *job)
{
    return job->provedor ? 0xBF9AFF : 0xE99A3D;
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

    s_lista_jobs = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_lista_jobs);
    lv_obj_set_size(s_lista_jobs, 480, 480);
    lv_obj_set_style_bg_color(s_lista_jobs, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_lista_jobs, LV_OPA_COVER, 0);
    lv_obj_remove_flag(s_lista_jobs, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(make_lbl(s_lista_jobs, &font_inter_36, 0xF3EEE6, "Agentes ativos"), 24, 10);
    add_back_btn(s_lista_jobs, ao_fechar_jobs);

    lv_obj_t *lista = lv_obj_create(s_lista_jobs);
    lv_obj_remove_style_all(lista);
    lv_obj_set_size(lista, 432, 396);
    lv_obj_set_pos(lista, 24, 68);
    lv_obj_set_scroll_dir(lista, LV_DIR_VER);
    lv_obj_set_flex_flow(lista, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(lista, 12, 0);
    for (unsigned i = 0; i < total; i++) {
        lv_obj_t *linha = make_lbl(lista, &font_inter_20, cor_job(&jobs[i]), "");
        lv_obj_set_width(linha, 420);
        lv_label_set_long_mode(linha, LV_LABEL_LONG_MODE_DOTS);
        lv_label_set_text_fmt(linha, "%s · %s\n%s", jobs[i].provedor ? "Codex" : "Claude",
                              jobs[i].projeto[0] ? jobs[i].projeto : "Projeto", atividade_job(&jobs[i]));
    }
}

lv_obj_t *hub_faixa_agentes(lv_obj_t *pai, int x, int y, int largura)
{
    lv_obj_t *l = make_lbl(pai, &font_inter_20, 0xE99A3D, "");
    lv_obj_set_size(l, largura, 34);
    lv_obj_set_pos(l, x, y);
    lv_obj_set_style_pad_ver(l, 4, 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_add_flag(l, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(l, ao_abrir_jobs, LV_EVENT_CLICKED, NULL);
    return l;
}

bool hub_atualizar_faixa(lv_obj_t *faixa)
{
    if (!faixa) return false;
    status_job_t jobs[STATUS_JOBS_MAX];
    unsigned total = jobs_ativos(jobs);
    if (!total) {
        lv_obj_add_flag(faixa, LV_OBJ_FLAG_HIDDEN);
        return false;
    }
    char texto[80];
    if (total == 1 && jobs[0].estado == 1) {
        snprintf(texto, sizeof(texto), "Agora%s%s%s%s",
                 jobs[0].modelo[0] ? " · " : "", jobs[0].modelo,
                 jobs[0].esforco[0] ? " · " : "", jobs[0].esforco);
    } else if (total == 1) {
        strlcpy(texto, "1 agente ativo", sizeof(texto));
    } else {
        snprintf(texto, sizeof(texto), "%u agentes ativos", total);
    }
    if (strcmp(lv_label_get_text(faixa), texto)) lv_label_set_text(faixa, texto);
    lv_color_t cor = lv_color_hex(total == 1 ? cor_job(&jobs[0]) : 0xE99A3D);
    if (!lv_color_eq(lv_obj_get_style_text_color(faixa, 0), cor)) {
        lv_obj_set_style_text_color(faixa, cor, 0);
    }
    lv_obj_remove_flag(faixa, LV_OBJ_FLAG_HIDDEN);
    return true;
}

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
            lv_color_hex(i < filled ? 0xE99A3D : 0x050505),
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

    lv_obj_t *l = make_lbl(card, &font_inter_20, 0xF3EEE6, lbl);
    lv_obj_set_width(l, x_contagem - 20);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_pos(l, 16, y);

    lv_obj_t *r = make_lbl(card, &font_inter_20, 0xAAA6A0, rstr);
    lv_obj_set_pos(r, x_contagem, y);

    lv_obj_t *pv = make_lbl(card, &font_inter_20, pct >= 0 ? 0xE99A3D : 0xAAA6A0, pstr);
    lv_obj_align(pv, LV_ALIGN_TOP_RIGHT, -16, y);

    add_segmented_bar(card, pct, y + 25);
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
    lv_obj_set_pos(card, 24, y);
    lv_obj_set_style_radius(card, 14, 0);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x161412), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(0x33312E), 0);

    lv_obj_t *hdr = make_lbl(card, &font_inter_24, 0xF3EEE6, name);
    lv_obj_set_pos(hdr, 16, 6);
    const char *badge = (p5h < 0 && pwk < 0) ? "SEM DADO" : (stale ? "CACHED" : "AO VIVO");
    lv_obj_t *sh = make_lbl(card, &font_inter_20, 0x85817B, badge);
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
        lv_obj_t *frase = make_lbl(card, &font_inter_20, 0xE99A3D, previsao);
        lv_obj_set_pos(frase, 16, altura - 32);
    }
    return altura + 8;
}

static void renderizar_uso(hub_usage_t u)
{
    int rolagem = s_cartoes_uso ? lv_obj_get_scroll_y(s_cartoes_uso) : 0;
    lv_obj_clean(s_usage_panel);
    s_uso_exibido = u;

    lv_obj_t *t = make_lbl(s_usage_panel, &font_inter_36, 0xF3EEE6, "Uso");
    lv_obj_set_pos(t, 24, 8);

    const char *st_txt = !u.has_data ? "Sem dados do PC"
                         : !u.online ? "Offline · Cache"
                         : u.via_relay ? "Via relay"
                                       : "PC na rede";
    lv_obj_t *sub = make_lbl(s_usage_panel, &font_inter_20, u.online ? 0xE99A3D : 0xAAA6A0, st_txt);
    lv_obj_set_pos(sub, 24, 52);
    add_back_btn(s_usage_panel, on_usage_back);
    s_faixa_uso = hub_faixa_agentes(s_usage_panel, 126, 14, 215);
    hub_atualizar_faixa(s_faixa_uso);

    lv_obj_t *cartoes = lv_obj_create(s_usage_panel);
    s_cartoes_uso = cartoes;
    lv_obj_remove_style_all(cartoes);
    lv_obj_set_size(cartoes, 480, 358);
    lv_obj_set_pos(cartoes, 0, 84);
    lv_obj_set_scroll_dir(cartoes, LV_DIR_VER);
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
    lv_obj_set_size(pbtn, 300, 32);
    lv_obj_align(pbtn, LV_ALIGN_BOTTOM_LEFT, 24, -6);
    lv_obj_add_event_cb(pbtn, on_open_pair, LV_EVENT_CLICKED, NULL);
    char bbuf[64];
    snprintf(bbuf, sizeof(bbuf), "Ponte: %s · Parear", hub_bridge_mode_label());
    make_lbl(pbtn, &font_inter_20, 0xAAA6A0, bbuf);
    if (rolagem > 0) {
        lv_obj_update_layout(cartoes);
        lv_obj_scroll_to_y(cartoes, rolagem, LV_ANIM_OFF);
    }
}

static void abrir_uso(hub_usage_t uso, bool previa)
{
    hub_usage_ui_close();
    s_preview_ritmo = previa;
    s_usage_panel = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_usage_panel);
    lv_obj_set_size(s_usage_panel, 480, 480);
    lv_obj_set_style_bg_color(s_usage_panel, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_usage_panel, LV_OPA_COVER, 0);
    lv_obj_set_clickable(s_usage_panel, true);
    lv_obj_set_scrollable(s_usage_panel, false);
    renderizar_uso(uso);
}

void hub_usage_ui_open(void)
{
    hub_usage_t uso = {0};
    hub_usage_snapshot(&uso);
    abrir_uso(uso, false);
}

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

void hub_usage_ui_close(void)
{
    if (s_usage_panel) lv_obj_delete(s_usage_panel);
    s_usage_panel = NULL;
    s_faixa_uso = NULL;
    s_cartoes_uso = NULL;
}

bool hub_usage_ui_is_open(void) { return s_usage_panel != NULL; }

static void stop_hold_timer(void)
{
    if (s_hold_timer) lv_timer_delete(s_hold_timer);
    s_hold_timer = NULL;
    s_hold_active = false;
}

static void on_agent_close(lv_event_t *e) { (void)e; hub_agent_ui_close(); }
static void on_agent_quota(lv_event_t *e) { (void)e; hub_agent_ui_close(); hub_usage_ui_open(); }
static void on_agent_deny(lv_event_t *e)
{
    (void)e;
    if (!s_agent_is_preview) s_pending_decision = 2;
    hub_agent_ui_close();
}

static void on_hold_tick(lv_timer_t *t)
{
    (void)t;
    if (!s_hold_active || !s_agent_panel) {
        stop_hold_timer();
        return;
    }
    int elapsed_ms = (int)((esp_timer_get_time() - s_hold_start_us) / 1000);
    if (s_hold_bar) {
        int pct = elapsed_ms * 100 / DANGER_HOLD_MS;
        lv_bar_set_value(s_hold_bar, pct > 100 ? 100 : pct, LV_ANIM_OFF);
    }
    if (hub_approval_gate_allows(true, elapsed_ms)) {
        stop_hold_timer();
        if (!s_agent_is_preview) s_pending_decision = 1;
        hub_agent_ui_close();
    }
}

static void on_approve_press(lv_event_t *e)
{
    (void)e;
    bool danger = s_agent_is_preview ? s_preview_danger : s_agent.app_dangerous;
    if (!danger) return;
    s_hold_active = true;
    s_hold_start_us = esp_timer_get_time();
    if (!s_hold_timer) s_hold_timer = lv_timer_create(on_hold_tick, 40, NULL);
    if (s_hold_btn_lbl) lv_label_set_text(s_hold_btn_lbl, "Segurando...");
}

static void on_approve_release(lv_event_t *e)
{
    (void)e;
    bool danger = s_agent_is_preview ? s_preview_danger : s_agent.app_dangerous;
    if (!danger) {
        if (!s_agent_is_preview) s_pending_decision = 1;
        hub_agent_ui_close();
        return;
    }
    if (s_hold_active) {
        stop_hold_timer();
        if (s_hold_bar) lv_bar_set_value(s_hold_bar, 0, LV_ANIM_OFF);
        if (s_hold_btn_lbl) lv_label_set_text(s_hold_btn_lbl, "Segure 2 s");
    }
}

static void open_agent_panel_impl(void)
{
    if (s_agent_panel) hub_agent_ui_close();

    bool is_app = s_agent_is_preview ? s_preview_app : s_agent.has_approval;
    bool danger = s_agent_is_preview ? s_preview_danger : s_agent.app_dangerous;
    char ag[32], sub[64], cmd[512];
    if (s_agent_is_preview) {
        strlcpy(ag, "Claude Code", sizeof(ag));
        strlcpy(sub, is_app ? "Bash · esp32-s3-amoled-2-16" : "esp32-s3-amoled-2-16", sizeof(sub));
        strlcpy(cmd, "git push origin main --force", sizeof(cmd));
    } else {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        strlcpy(ag, is_app ? s_agent.app_agent : s_agent.turn_agent, sizeof(ag));
        strlcpy(sub, is_app ? s_agent.app_tool : s_agent.turn_project, sizeof(sub));
        strlcpy(cmd, s_agent.app_cmd, sizeof(cmd));
        xSemaphoreGive(s_lock);
    }

    s_agent_panel = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_agent_panel);
    lv_obj_set_size(s_agent_panel, 480, 480);
    lv_obj_set_style_bg_color(s_agent_panel, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_agent_panel, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_agent_panel, 3, 0);
    lv_obj_set_style_border_color(s_agent_panel, lv_color_hex(0xE99A3D), 0);
    lv_obj_add_flag(s_agent_panel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_agent_panel, LV_OBJ_FLAG_SCROLLABLE);

    make_lbl(s_agent_panel, &font_inter_20, 0xE99A3D,
             is_app ? (danger ? "Ação perigosa" : "Aprovar ação") : "Sua vez");
    lv_obj_set_pos(lv_obj_get_child(s_agent_panel, 0), 26, 22);
    add_back_btn(s_agent_panel, on_agent_close);

    lv_obj_t *t = make_lbl(s_agent_panel, &font_inter_36, 0xF3EEE6, ag);
    lv_obj_set_pos(t, 26, 56);
    lv_obj_t *s = make_lbl(s_agent_panel, &font_inter_20, 0xAAA6A0, sub);
    lv_obj_set_pos(s, 26, 104);

    if (is_app) {
        lv_obj_t *box = lv_obj_create(s_agent_panel);
        lv_obj_remove_style_all(box);
        lv_obj_set_size(box, 428, 224);
        lv_obj_set_pos(box, 26, 140);
        lv_obj_set_style_radius(box, 16, 0);
        lv_obj_set_style_bg_color(box, lv_color_hex(0x1C1B19), 0);
        lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
        lv_obj_set_style_pad_all(box, 16, 0);
        lv_obj_set_scroll_dir(box, LV_DIR_VER);

        lv_obj_t *cl = make_lbl(box, &font_inter_20, 0xF3EEE6, cmd);
        lv_obj_set_width(cl, 392);
        lv_label_set_long_mode(cl, LV_LABEL_LONG_MODE_WRAP);

        s_hold_bar = lv_bar_create(s_agent_panel);
        lv_obj_set_size(s_hold_bar, 428, 8);
        lv_obj_set_pos(s_hold_bar, 26, 376);
        lv_bar_set_range(s_hold_bar, 0, 100);
        lv_bar_set_value(s_hold_bar, 0, LV_ANIM_OFF);
        lv_obj_set_style_bg_color(s_hold_bar, lv_color_hex(0x1C1B19), LV_PART_MAIN);
        lv_obj_set_style_bg_color(s_hold_bar, lv_color_hex(0xE99A3D), LV_PART_INDICATOR);

        lv_obj_t *b_ok = lv_button_create(s_agent_panel);
        lv_obj_set_size(b_ok, 232, 64);
        lv_obj_set_pos(b_ok, 26, 396);
        lv_obj_set_style_radius(b_ok, 18, 0);
        lv_obj_set_style_bg_color(b_ok, lv_color_hex(0xE99A3D), 0);
        lv_obj_set_style_bg_opa(b_ok, LV_OPA_COVER, 0);
        lv_obj_set_style_shadow_width(b_ok, 0, 0);
        lv_obj_add_event_cb(b_ok, on_approve_press, LV_EVENT_PRESSED, NULL);
        lv_obj_add_event_cb(b_ok, on_approve_release, LV_EVENT_RELEASED, NULL);
        lv_obj_add_event_cb(b_ok, on_approve_release, LV_EVENT_PRESS_LOST, NULL);
        s_hold_btn_lbl = make_lbl(b_ok, &font_inter_20, 0x000000, danger ? "Segure 2 s" : "Aprovar");
        lv_obj_center(s_hold_btn_lbl);

        lv_obj_t *b_no = lv_button_create(s_agent_panel);
        lv_obj_set_size(b_no, 180, 64);
        lv_obj_set_pos(b_no, 274, 396);
        lv_obj_set_style_radius(b_no, 18, 0);
        lv_obj_set_style_bg_color(b_no, lv_color_hex(0x1C1B19), 0);
        lv_obj_set_style_bg_opa(b_no, LV_OPA_COVER, 0);
        lv_obj_set_style_shadow_width(b_no, 0, 0);
        lv_obj_add_event_cb(b_no, on_agent_deny, LV_EVENT_CLICKED, NULL);
        lv_obj_t *nl = make_lbl(b_no, &font_inter_20, 0xF3EEE6, "Negar");
        lv_obj_center(nl);
    } else {
        lv_obj_t *msg = make_lbl(s_agent_panel, &font_inter_24, 0xF3EEE6,
                                 "O agente terminou a rodada e aguarda você no PC.");
        lv_obj_set_width(msg, 420);
        lv_label_set_long_mode(msg, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_pos(msg, 26, 176);

        lv_obj_t *bq = lv_button_create(s_agent_panel);
        lv_obj_set_size(bq, 206, 68);
        lv_obj_set_pos(bq, 26, 386);
        lv_obj_set_style_radius(bq, 18, 0);
        lv_obj_set_style_bg_color(bq, lv_color_hex(0x1C1B19), 0);
        lv_obj_set_style_bg_opa(bq, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(bq, 1, 0);
        lv_obj_set_style_border_color(bq, lv_color_hex(0x33312E), 0);
        lv_obj_set_style_shadow_width(bq, 0, 0);
        lv_obj_add_event_cb(bq, on_agent_quota, LV_EVENT_CLICKED, NULL);
        lv_obj_t *bql = make_lbl(bq, &font_inter_20, 0xF3EEE6, "Ver cota");
        lv_obj_center(bql);

        lv_obj_t *bd = lv_button_create(s_agent_panel);
        lv_obj_set_size(bd, 206, 68);
        lv_obj_set_pos(bd, 248, 386);
        lv_obj_set_style_radius(bd, 18, 0);
        lv_obj_set_style_bg_color(bd, lv_color_hex(0xE99A3D), 0);
        lv_obj_set_style_bg_opa(bd, LV_OPA_COVER, 0);
        lv_obj_set_style_shadow_width(bd, 0, 0);
        lv_obj_add_event_cb(bd, on_agent_close, LV_EVENT_CLICKED, NULL);
        lv_obj_t *bdl = make_lbl(bd, &font_inter_20, 0x000000, "Dispensar");
        lv_obj_center(bdl);
    }
}

void hub_agent_ui_open(void) { s_agent_is_preview = false; open_agent_panel_impl(); }

void hub_agent_ui_preview(bool approval, bool dangerous)
{
    s_agent_is_preview = true;
    s_preview_app = approval;
    s_preview_danger = dangerous;
    open_agent_panel_impl();
}

void hub_agent_ui_close(void)
{
    stop_hold_timer();
    if (s_agent_panel) lv_obj_delete(s_agent_panel);
    s_agent_panel = NULL;
    s_hold_bar = NULL;
    s_hold_btn_lbl = NULL;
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
    s_pair_panel = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_pair_panel);
    lv_obj_set_size(s_pair_panel, 480, 480);
    lv_obj_set_style_bg_color(s_pair_panel, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_pair_panel, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_pair_panel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_pair_panel, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *tt = make_lbl(s_pair_panel, &font_inter_36, 0xF3EEE6, "Pareamento");
    lv_obj_set_pos(tt, 26, 14);
    add_back_btn(s_pair_panel, on_pair_close);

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
        lv_obj_t *h = make_lbl(s_pair_panel, &font_inter_24, 0xAAA6A0,
                               "Configure o broker no portal em Wi-Fi > Celular");
        lv_obj_set_width(h, 400);
        lv_label_set_long_mode(h, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_style_text_align(h, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(h, LV_ALIGN_TOP_MID, 0, 160);
    }

    char rl[32];
    snprintf(rl, sizeof(rl), "Sala %s", room);
    lv_obj_t *rm = make_lbl(s_pair_panel, &font_inter_20, 0xF3EEE6, rl);
    lv_obj_align(rm, LV_ALIGN_TOP_MID, 0, 338);
    s_pair_state = make_lbl(s_pair_panel, &font_inter_20, 0xE99A3D, mqtt_link_state_text());
    lv_obj_align(s_pair_state, LV_ALIGN_TOP_MID, 0, 366);
    s_pair_timer = lv_timer_create(on_pair_tick, 1000, NULL);

    lv_obj_t *br = lv_button_create(s_pair_panel);
    lv_obj_set_size(br, 206, 56);
    lv_obj_align(br, LV_ALIGN_TOP_MID, 0, 406);
    lv_obj_set_style_radius(br, 18, 0);
    lv_obj_set_style_bg_color(br, lv_color_hex(0x1C1B19), 0);
    lv_obj_set_style_bg_opa(br, LV_OPA_COVER, 0);
    lv_obj_set_style_shadow_width(br, 0, 0);
    lv_obj_add_event_cb(br, on_pair_rev, LV_EVENT_CLICKED, NULL);
    lv_obj_t *brl = make_lbl(br, &font_inter_20, 0xE99A3D, "Revogar");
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
           a->online == b->online && a->via_relay == b->via_relay;
}

void hub_tick_lvgl(void)
{
    if (s_usage_panel && !s_preview_ritmo && !lv_obj_is_scrolling(s_cartoes_uso) &&
        lv_obj_get_child(lv_layer_top(), -1) == s_usage_panel) {
        hub_usage_t uso = {0};
        hub_usage_snapshot(&uso);
        if (!uso_igual(&uso, &s_uso_exibido)) renderizar_uso(uso);
    }
    hub_atualizar_faixa(s_faixa_uso);
    if (s_open_agent_req) {
        s_open_agent_req = false;
        hub_agent_ui_open();
    }
}

// ---------- Auto-teste loopback em 127.0.0.1:18737 (!hub test) ----------

static httpd_handle_t s_test_srv = NULL;
static bool s_test_decided = false;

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

static esp_err_t h_agents(httpd_req_t *r)
{
    httpd_resp_set_type(r, "application/json");
    httpd_resp_sendstr(r, "{\"yourTurn\":true,\"turnSeq\":7,\"agent\":\"Claude Code\","
                          "\"project\":\"esp32-s3-amoled-2-16\",\"pendingApproval\":{"
                          "\"id\":\"app-1\",\"agent\":\"Claude Code\",\"tool\":\"Bash\","
                          "\"command\":\"git push --force\",\"dangerous\":true}}");
    return ESP_OK;
}

static esp_err_t h_decide(httpd_req_t *r)
{
    char b[128] = {0};
    int n = httpd_req_recv(r, b, sizeof(b) - 1);
    if (n > 0 && strstr(b, "allow")) s_test_decided = true;
    httpd_resp_set_type(r, "application/json");
    httpd_resp_sendstr(r, "{\"ok\":true}");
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
        {"/api/agents", HTTP_GET, h_agents, NULL},
        {"/api/agents/decide", HTTP_POST, h_decide, NULL},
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

    s_test_decided = false;
    bool gate_ok = hub_command_is_dangerous("Bash", "git push --force") &&
                   !hub_approval_gate_allows(true, 900) &&
                   hub_approval_gate_allows(true, 2000);

    poll_usage();
    poll_agents();
    send_agent_decision_now("allow");
    s_open_agent_req = false;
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
    s_agent.has_approval = false;
    s_agent.your_turn = false;
    s_open_agent_req = false;
    s_bridge_mode = HUB_BRIDGE_ALONE;
    xSemaphoreGive(s_lock);

    snprintf(report, len,
             "gate=%d ping=%d usage=%d agenda=%d decide=%d voice=%d off=%d fb=%d bridge=%s",
             gate_ok ? 1 : 0, ping_ok ? 1 : 0, (us.claude_5h_pct == 42 && us.codex_wk_pct == 70) ? 1 : 0,
             strstr(abuf, "15:30") != NULL ? 1 : 0, s_test_decided ? 1 : 0,
             voice_ok ? 1 : 0, off_ok ? 1 : 0, fb_ok ? 1 : 0, vans);
    return gate_ok && ping_ok && (us.claude_5h_pct == 42) && s_test_decided && voice_ok && off_ok && fb_ok;
}
