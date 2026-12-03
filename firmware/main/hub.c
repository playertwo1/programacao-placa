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
#include "habitat.h"
#include "historico_agentes.h"
#include "bento_ui.h"
#include "descanso_eco.h"
#include "ui_state.h" 

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if !defined(CONFIG_APP_TRABALHO) && !defined(CONFIG_APP_PROGRAMACAO)
#include "ai.h"
#endif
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
#include "nav.h"
#include "settings_ui.h"
#include "nvs.h"
#include "portal.h"
#include "sdkconfig.h"

#define NVS_NS           "hub"
#define DANGER_HOLD_MS   2000
#define HTTP_SMALL_MAX   4096
#define HTTP_VOICE_MAX   (96 * 1024)

static const char *TAG = "hub";

typedef hub_agenda_ev_t agenda_ev_t;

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
#define HIST_LADO 16
#define HIST_PASSO_Y 19
#define HIST_IMG_W 434
#define HIST_IMG_H 130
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
static lv_obj_t *s_painel_agentes;

typedef struct {
    char id[33], hash[65], projeto[65], titulo[97], pergunta[97];
    time_t vence;
    unsigned opcoes;
    uint16_t hold_ms;
    bool codex, aprovar;
} pedido_t;

typedef enum { CHAMAR, DECIDIR, ENVIANDO, FEITO, VENCIDO } etapa_pedido_t;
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
static EXT_RAM_BSS_ATTR time_t s_uso_em;
// Presenca retida do Lumen: -1 nunca recebida, 0 offline, 1 online (sob s_lock).
static int s_presenca = -1;
// Protege fila de encerro, lista de sessoes vistas e s_reconectado_lumen (HTTP/MQTT/LVGL).
static portMUX_TYPE s_encerro_mux = portMUX_INITIALIZER_UNLOCKED;
// true ate o 1o snapshot real apos boot/(re)conexao: sessoes encerradas so vao ao historico.
static bool s_reconectado_lumen = true;

static void encerro_primeiro_snapshot_ok(void)
{
    taskENTER_CRITICAL(&s_encerro_mux);
    s_reconectado_lumen = false;
    taskEXIT_CRITICAL(&s_encerro_mux);
}

typedef enum { FONTE_NENHUMA, FONTE_LAN, FONTE_MQTT } fonte_t;

// Com presenca conhecida, ela manda; sem presenca vale a janela de 20 s da ultima mensagem.
static fonte_t fonte_em(int64_t lan_us, int64_t mqtt_us, int64_t agora_us, int presenca)
{
    if (lan_us && agora_us - lan_us < LAN_VALIDADE_US) return FONTE_LAN;
    if (agora_us >= LAN_VALIDADE_US && mqtt_us &&
        (presenca >= 0 ? presenca == 1 : agora_us - mqtt_us < MQTT_VALIDADE_US))
        return FONTE_MQTT;
    return FONTE_NENHUMA;
}

#ifdef CONFIG_APP_DEV_TOOLS
// Autoteste: ignora o broker real para medir so a fonte LAN de loopback.
static volatile bool s_teste_isolado;
#endif

static fonte_t fonte_locked(void)
{
#ifdef CONFIG_APP_DEV_TOOLS
    if (s_teste_isolado) return fonte_em(s_lan_us, 0, esp_timer_get_time(), -1);
#endif
    return fonte_em(s_lan_us, mqtt_link_connected() ? s_mqtt.ultima_us : 0,
                    esp_timer_get_time(), s_presenca);
}

void hub_lumen_presenca(bool online)
{
    if (!s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int nova = online ? 1 : 0;
    if (s_presenca != nova) {
        // Qualquer mudanca de presenca: o proximo snapshot real vira so historico
        taskENTER_CRITICAL(&s_encerro_mux);
        s_reconectado_lumen = true;
        taskEXIT_CRITICAL(&s_encerro_mux);
    }
    s_presenca = nova;
    if (!online) s_mqtt.recebidos = 0;
    xSemaphoreGive(s_lock);
}

void hub_lumen_presenca_reset(void)
{
    if (!s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_presenca = -1;
    s_mqtt.recebidos = 0;
    xSemaphoreGive(s_lock);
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
    time_t agora = time(NULL);
    if (agora >= 1700000000) s_uso_em = agora;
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



// ============================================================================
// Identidade contínua da sessão e Animações de encerramento ao vivo
// ============================================================================

#define SESSAO_ENCERRO_MAX 8
typedef struct {
    char session_id[33];
    uint8_t provedor;
    uint8_t resultado; // 0=concluido, 1=cancelado, 2=falhou
    char projeto[48];
} encerro_item_t;

static encerro_item_t s_fila_encerro[SESSAO_ENCERRO_MAX];
static uint8_t s_fila_head = 0;
static uint8_t s_fila_tail = 0;
static uint8_t s_fila_count = 0;

#define SESSAO_SEEN_MAX 32
static struct {
    char session_id[33];
    uint8_t provedor;
    uint8_t estado_final;
    bool encerrada;
} s_sessoes_rastreadas[SESSAO_SEEN_MAX];
static uint8_t s_sessoes_count = 0;   // entradas validas (ate SESSAO_SEEN_MAX)
static uint8_t s_sessoes_wr = 0;      // proxima posicao a escrever (anel)

static nav_page_t s_nav_anterior_anim = NAV_DESCANSO;
static bool s_anim_em_curso = false;

// Chamar so com s_encerro_mux tomado.
static bool sessao_ja_encerrada_locked(const char *session_id)
{
    if (!session_id || !session_id[0]) return false;
    for (uint8_t i = 0; i < s_sessoes_count; i++) {
        if (!strcmp(s_sessoes_rastreadas[i].session_id, session_id)) {
            return s_sessoes_rastreadas[i].encerrada;
        }
    }
    return false;
}

// Chamar so com s_encerro_mux tomado. Anel: cheio, sobrescreve a mais antiga.
static void registrar_sessao_encerrada_locked(const char *session_id, uint8_t prov, uint8_t estado)
{
    if (!session_id || !session_id[0]) return;
    for (uint8_t i = 0; i < s_sessoes_count; i++) {
        if (!strcmp(s_sessoes_rastreadas[i].session_id, session_id)) {
            s_sessoes_rastreadas[i].encerrada = true;
            s_sessoes_rastreadas[i].estado_final = estado;
            return;
        }
    }
    strlcpy(s_sessoes_rastreadas[s_sessoes_wr].session_id, session_id, sizeof(s_sessoes_rastreadas[0].session_id));
    s_sessoes_rastreadas[s_sessoes_wr].provedor = prov;
    s_sessoes_rastreadas[s_sessoes_wr].estado_final = estado;
    s_sessoes_rastreadas[s_sessoes_wr].encerrada = true;
    s_sessoes_wr = (s_sessoes_wr + 1) % SESSAO_SEEN_MAX;
    if (s_sessoes_count < SESSAO_SEEN_MAX) s_sessoes_count++;
}

void hub_agente_encerrar_ao_vivo(const char *session_id, uint8_t provedor, uint8_t resultado, const char *projeto)
{
    taskENTER_CRITICAL(&s_encerro_mux);
    if (sessao_ja_encerrada_locked(session_id)) {
        taskEXIT_CRITICAL(&s_encerro_mux);
        return;
    }
    registrar_sessao_encerrada_locked(session_id, provedor, resultado);

    // Se recebido logo apos (re)conectar, entra so no historico, sem animacao
    if (!s_reconectado_lumen && s_fila_count < SESSAO_ENCERRO_MAX) {
        encerro_item_t *item = &s_fila_encerro[s_fila_tail];
        if (session_id && session_id[0]) strlcpy(item->session_id, session_id, sizeof(item->session_id));
        else item->session_id[0] = '\0';
        item->provedor = provedor;
        item->resultado = resultado;
        if (projeto && projeto[0]) strlcpy(item->projeto, projeto, sizeof(item->projeto));
        else item->projeto[0] = '\0';

        s_fila_tail = (s_fila_tail + 1) % SESSAO_ENCERRO_MAX;
        s_fila_count++;
    }
    taskEXIT_CRITICAL(&s_encerro_mux);
}

bool hub_animacao_ativa(void)
{
    return s_anim_em_curso || bento_resultado_anim_ativa();
}

static void tick_fila_animacao(void)
{
    bento_resultado_anim_tick();

    if (bento_resultado_anim_ativa()) {
        s_anim_em_curso = true;
        return;
    }

    if (s_anim_em_curso) {
        // Acabou a animacao anterior
        s_anim_em_curso = false;
        taskENTER_CRITICAL(&s_encerro_mux);
        uint8_t fila_vazia = (s_fila_count == 0);
        taskEXIT_CRITICAL(&s_encerro_mux);
        if (fila_vazia) {
            // Retorna ao contexto original salvo, salvo se houver aviso aguardando
            if (!ui_alert_active() && !hub_alert_active() && !hub_pedido_pendente()) {
                if (nav_current() != s_nav_anterior_anim) {
                    nav_goto(s_nav_anterior_anim);
                }
            }
            return;
        }
    }

    taskENTER_CRITICAL(&s_encerro_mux);
    uint8_t ha_fila = s_fila_count;
    taskEXIT_CRITICAL(&s_encerro_mux);

    if (ha_fila > 0) {
        // Se houver pedido pendente ou aviso do sistema ativo, espera terminar antes de iniciar animacao
        if (ui_alert_active() || hub_alert_active() || hub_pedido_pendente()) {
            return;
        }

        // Desenfileira proximo encerramento (copia sob o mux, age fora dele)
        encerro_item_t item = {0};
        bool tem_item = false;
        taskENTER_CRITICAL(&s_encerro_mux);
        if (s_fila_count > 0) {
            item = s_fila_encerro[s_fila_head];
            s_fila_head = (s_fila_head + 1) % SESSAO_ENCERRO_MAX;
            s_fila_count--;
            tem_item = true;
        }
        taskEXIT_CRITICAL(&s_encerro_mux);
        if (!tem_item) return;

        s_nav_anterior_anim = nav_current();

        // Acorda do relogio economico se ativo
        if (descanso_eco_ativo()) {
            descanso_eco_acordar();
        }

        s_anim_em_curso = true;
        bento_resultado_anim_tocar(item.provedor, (bento_result_type_t)item.resultado, item.projeto);
    }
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
                else if (!strcmp(estado, "error") || !strcmp(estado, "failed")) {
                    job->estado = 3;
                } else if (!strcmp(estado, "done")) {
                    const char *task_id = texto_json(item, "task_id");
                    if (task_id && task_id[0]) {
                        hub_agente_encerrar_ao_vivo(task_id, p, 0, texto_json(item, "project"));
                    }
                    continue;
                } else if (!strcmp(estado, "canceled") || !strcmp(estado, "cancelled") || !strcmp(estado, "interrupted")) {
                    const char *task_id = texto_json(item, "task_id");
                    if (task_id && task_id[0]) {
                        hub_agente_encerrar_ao_vivo(task_id, p, 1, texto_json(item, "project"));
                    }
                    continue;
                } else continue;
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
        // Comando perigoso: segurar para aprovar. hold_ms do contrato; sem ele, heuristica do tool.
        double hold = cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(p, "hold_ms"));
        if (hold >= 1 && hold <= 10000) pedido.hold_ms = (uint16_t)hold;
        else if (!pedido.opcoes &&
                 hub_command_is_dangerous(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(p, "tool")), prompt))
            pedido.hold_ms = DANGER_HOLD_MS;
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
    if (ok) encerro_primeiro_snapshot_ok();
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
#ifdef CONFIG_APP_DEV_TOOLS
    if (!teste && s_teste_isolado) return false;
#endif
    hub_mqtt_dados_t *dados = teste ? teste : &s_mqtt;
    bool ok = false;
    // Parse fora do lock (nao trava a tarefa LVGL); so a copia fica sob o lock.
    status_agentes_t status = {0};
    pedido_t pedido = {0};
    hub_usage_t uso = {0};
    historico_t *historico = NULL;
    switch (topico) {
    case HUB_MQTT_STATUS:
        ok = parse_status_agentes(json, &status);
        if (ok) status.recebido_us = agora_us;
        if (ok && !teste) encerro_primeiro_snapshot_ok();
        break;
    case HUB_MQTT_PEDIDO:
        pedido = ler_pedido(json, false, agora);
        ok = pedido.id[0] || !json[0] || !strcmp(json, "{}") || !strcmp(json, "null");
        break;
    case HUB_MQTT_USO:
        ok = ler_uso(json, false, &uso);
        uso.via_mqtt = true;
        break;
    case HUB_MQTT_HISTORICO:
        historico = heap_caps_malloc(sizeof(*historico), MALLOC_CAP_SPIRAM);
        ok = historico && ler_historico(json, historico);
        break;
    case HUB_MQTT_TOTAL:
        break;
    }
    if (!teste) xSemaphoreTake(s_lock, portMAX_DELAY);
    // Com presenca online os dados nao expiram por tempo (o Lumen so publica ao mudar).
    if (!(teste ? false : s_presenca == 1) &&
        agora_us - dados->ultima_us >= MQTT_VALIDADE_US) dados->recebidos = 0;
    if (ok) {
        switch (topico) {
        case HUB_MQTT_STATUS: dados->status = status; break;
        case HUB_MQTT_PEDIDO: dados->pedido = pedido; break;
        case HUB_MQTT_USO: dados->uso = uso; break;
        case HUB_MQTT_HISTORICO: dados->historico = *historico; break;
        case HUB_MQTT_TOTAL: break;
        }
    }
    if (ok) {
        dados->recebidos |= 1U << topico;
        // Uma publicação vazia remove o pedido, mas não autentica o Lumen.
        if (json[0]) dados->ultima_us = agora_us;
    }
    if (!teste) xSemaphoreGive(s_lock);
    free(historico);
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
    if (fonte_em(0, inicio, LAN_VALIDADE_US - 1, -1) == FONTE_NENHUMA &&
        fonte_em(inicio, inicio, inicio + LAN_VALIDADE_US - 1, -1) == FONTE_LAN &&
        fonte_em(inicio, inicio, inicio + LAN_VALIDADE_US, -1) == FONTE_MQTT &&
        fonte_em(0, inicio, inicio + MQTT_VALIDADE_US - 1, -1) == FONTE_MQTT &&
        fonte_em(0, inicio, inicio + MQTT_VALIDADE_US, -1) == FONTE_NENHUMA &&
        fonte_em(inicio + MQTT_VALIDADE_US, inicio, inicio + MQTT_VALIDADE_US, -1) == FONTE_LAN &&
        // presenca online mantem a fonte MQTT sem novas mensagens; offline derruba na hora
        fonte_em(0, inicio, inicio + 10 * MQTT_VALIDADE_US, 1) == FONTE_MQTT &&
        fonte_em(0, inicio, inicio + 1, 0) == FONTE_NENHUMA &&
        fonte_em(0, 0, inicio + 1, 1) == FONTE_NENHUMA)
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
        if (recebido_mqtt(&s_mqtt, HUB_MQTT_USO)) {
            s_usage = s_mqtt.uso;
            time_t agora = time(NULL);
            if (agora >= 1700000000) s_uso_em = agora;
        }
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

static bool poll_usage(void)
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
    return ok;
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
        bool alternar = mqtt_link_connected() &&
                       fonte_em(0, s_mqtt.ultima_us, esp_timer_get_time(), s_presenca) == FONTE_MQTT &&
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

    if (!b_url[0]) {
        s_bridge_mode = HUB_BRIDGE_ALONE;
        return;
    }
    char url[160], *resp = NULL;
    snprintf(url, sizeof(url), "%s/v1/ping", b_url);
    int st = http_request_psram(url, HTTP_METHOD_GET, NULL, NULL, NULL, 0, 1200, &resp, 256);
    free(resp);
    s_bridge_mode = st == 200 ? HUB_BRIDGE_LAN : HUB_BRIDGE_ALONE;
}

static void hub_task(void *arg)
{
    (void)arg;
    int64_t last_agenda = -999999999LL;

    // Backoff exponencial em falhas seguidas (zera no sucesso) para nao martelar o PC fora da LAN.
    int64_t proximo_usage_us = 0;
    int espera_usage_s = 30;
    int64_t proximo_bridge_us = 0;
    int espera_bridge_s = 15;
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
#if !defined(CONFIG_APP_TRABALHO) && !defined(CONFIG_APP_PROGRAMACAO)
        ai_state_t ast = ai_state();
        if (ast == AI_TRANSCRIBING || ast == AI_THINKING || ast == AI_SPEAKING) continue;
#endif

        int64_t now = esp_timer_get_time();
        bool mqtt = mqtt_assumiu();
        if (!mqtt && now >= proximo_status_us) {
            bool ok = consultar_status_agentes();
            // sem bridge_url nao ha transicao de LAN que zere o backoff: teto de 60 s
            int teto = s_bridge_url[0] ? 600 : 60;
            espera_status_s = ok ? 1 : (espera_status_s < 15 ? 15 : LV_MIN(teto, espera_status_s * 2));
            proximo_status_us = esp_timer_get_time() + espera_status_s * 1000000LL;
        }
        if (now >= proximo_bridge_us) {
            bool lan_antes = s_bridge_mode == HUB_BRIDGE_LAN;
            poll_bridge();
            bool lan = s_bridge_mode == HUB_BRIDGE_LAN;
            proximo_bridge_us = esp_timer_get_time() + espera_bridge_s * 1000000LL;
            espera_bridge_s = lan ? 15 : LV_MIN(120, espera_bridge_s * 2);
            if (lan && !lan_antes) {
                // PC voltou na LAN: zera os backoffs dos polls LAN.
                proximo_status_us = 0;
                espera_status_s = 1;
                proximo_usage_us = 0;
                espera_usage_s = 30;
                proximo_historico_us = 0;
                espera_historico_s = 300;
            }
            if (mqtt && lan && consultar_status_agentes()) {
                mqtt = false;
                proximo_usage_us = 0;
                proximo_historico_us = 0;
            }
        }
        if (!mqtt && !mqtt_assumiu() && now >= proximo_usage_us) {
            bool ok = poll_usage();
            int teto = s_bridge_url[0] ? 600 : 60;
            espera_usage_s = ok ? 30 : (espera_usage_s < 60 ? 60 : LV_MIN(teto, espera_usage_s * 2));
            proximo_usage_us = esp_timer_get_time() + espera_usage_s * 1000000LL;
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

hub_bridge_mode_t hub_bridge_mode(void) { return s_bridge_mode; }

const char *hub_bridge_mode_label(void)
{
    if (s_bridge_mode == HUB_BRIDGE_LAN) return "Lumen LAN";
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

time_t hub_uso_atualizado_em(void)
{
    if (!s_lock) return 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    time_t em = s_uso_em;
    xSemaphoreGive(s_lock);
    return em;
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

int hub_agenda_get(hub_agenda_ev_t *out, int max)
{
    if (!out || max <= 0 || !s_lock) return 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int n = s_agenda_count < max ? s_agenda_count : max;
    for (int i = 0; i < n; i++) out[i] = s_agenda[i];
    xSemaphoreGive(s_lock);
    return n;
}

bool hub_alert_active(void) { return s_agent_panel != NULL; }

// ---------- UI LVGL ----------

// Jobs ainda válidos (120 s). idade_ms de cada cópia já inclui o tempo desde o recebimento.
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
            jobs[total] = status->jobs[i];
            jobs[total].idade_ms += (uint32_t)idade;
            total++;
        }
    }
    xSemaphoreGive(s_lock);
    return total;
}

bool hub_contar_trabalhando(unsigned contagem[3])
{
    memset(contagem, 0, AGENTES * sizeof(*contagem));
    if (!s_lock || !xSemaphoreTake(s_lock, pdMS_TO_TICKS(5))) return false;
    const status_agentes_t *status = &s_status_agentes;
    bool previa = false;
#ifdef CONFIG_APP_DEV_TOOLS
    previa = s_preview_status;
    if (previa) status = &s_status_preview;
#endif
    bool disponivel = previa || (status->recebido_us && fonte_locked() != FONTE_NENHUMA);
    if (disponivel) {
        int64_t idade = previa ? 0 : (esp_timer_get_time() - status->recebido_us) / 1000;
        for (unsigned i = 0; i < status->total; i++) {
            const status_job_t *job = &status->jobs[i];
            if (job->estado == 1 && job->provedor < AGENTES && idade + job->idade_ms <= STATUS_VALIDADE_MS)
                contagem[job->provedor]++;
        }
    }
    xSemaphoreGive(s_lock);
    return disponivel;
}

// Claude em âmbar, Codex em lilás, Antigravity em cinza quente.
static const uint32_t COR_AGENTE[AGENTES] = {COL_AMBER, COL_CODEX, COL_ANTIGRAVITY};
static const char *const NOME_AGENTE[AGENTES] = {"Claude", "Codex", "Antigravity"};

static uint32_t cor_job(const status_job_t *job)
{
    return COR_AGENTE[job->provedor < AGENTES ? job->provedor : 0];
}

// Atividade conhecida do job, ou NULL.
static const char *atividade_job(const status_job_t *job)
{
    if (job->estado == 2) return "Esperando";
    if (job->estado == 3) return NULL;
    if (str_contains_ci(job->atividade, "read")) return "Lendo";
    if (str_contains_ci(job->atividade, "edit") || str_contains_ci(job->atividade, "write")) return "Editando";
    if (str_contains_ci(job->atividade, "search") || str_contains_ci(job->atividade, "grep") ||
        str_contains_ci(job->atividade, "glob")) return "Buscando";
    if (str_contains_ci(job->atividade, "test")) return "Testando";
    if (str_contains_ci(job->atividade, "build") || str_contains_ci(job->atividade, "compil")) return "Compilando";
    if (str_contains_ci(job->atividade, "bash") || str_contains_ci(job->atividade, "run") ||
        str_contains_ci(job->atividade, "exec")) return "Rodando";
    if (str_contains_ci(job->atividade, "wait")) return "Esperando";
    return NULL;
}

static void texto_idade(uint32_t ms, char *out, size_t len)
{
    uint32_t s = ms / 1000;
    if (s < 60) snprintf(out, len, "há %u s", (unsigned)s);
    else if (s < 3600) snprintf(out, len, "há %u min", (unsigned)(s / 60));
    else snprintf(out, len, "há %u h", (unsigned)(s / 3600));
}

static void texto_prazo(time_t vence, char *out, size_t len)
{
    long r = (long)(vence - time(NULL));
    if (r < 0) r = 0;
    snprintf(out, len, "%ld:%02ld", r / 60, r % 60);
}

static uint32_t hash_texto(uint32_t h, const char *s)
{
    while (*s) h = (h ^ (uint8_t)*s++) * 16777619u;
    return (h ^ 0xFF) * 16777619u;
}

static lv_obj_t *rotulo_dots(lv_obj_t *pai, const lv_font_t *fonte, uint32_t cor, const char *texto,
                             int x, int y, int largura)
{
    lv_obj_t *l = ui_label(pai, fonte, cor, texto);
    lv_obj_set_width(l, largura);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_height(l, lv_font_get_line_height(fonte));
    lv_obj_set_pos(l, x, y);
    return l;
}

// Título (24,31) 36 px, subtítulo (24,81) 20 px e divisor em y=114.
static lv_obj_t *cabecalho_v2(lv_obj_t *pai, const char *titulo, const char *sub, uint32_t cor_sub)
{
    rotulo_dots(pai, &font_inter_36, COL_IVORY, titulo, 24, 31, 432);
    lv_obj_t *s = rotulo_dots(pai, &font_inter_20, cor_sub, sub, 24, 81, 432);
    ui_divider(pai, 24, 114, 432);
    return s;
}

static bool pedido_privado(const pedido_t *p) { return !p->aprovar && !p->pergunta[0]; }

// ---- Agentes (página da faixa) ----

typedef struct {
    status_job_t jobs[STATUS_JOBS_MAX];
    unsigned total;
    bool antigo;
    fonte_t fonte;
    bool pedido;
    pedido_t ped;
} agentes_vista_t;

static EXT_RAM_BSS_ATTR agentes_vista_t s_vista;
static lv_obj_t *s_lista_agentes;
static lv_obj_t *s_ag_contagem;
static uint32_t s_ag_sig;
static int s_ag_filtro = -1;
static bool s_ag_manter_filtro;
static struct { uint8_t provedor; char projeto[48]; } s_ag_linhas[STATUS_JOBS_MAX];

static lv_obj_t *s_detalhe_agente;
static lv_obj_t *s_det_contagem;
static uint8_t s_det_prov;
static char s_det_proj[48];
static bool s_det_pushed;
static uint32_t s_det_sig;

static int rank_estado(uint8_t estado) { return estado == 3 ? 0 : estado == 1 ? 1 : 2; }

static void agentes_coletar(agentes_vista_t *v)
{
    memset(v, 0, sizeof(*v));
    v->total = jobs_ativos(v->jobs);
    // Erro, trabalhando, sua vez (estável).
    for (unsigned i = 1; i < v->total; i++) {
        status_job_t chave = v->jobs[i];
        unsigned j = i;
        while (j > 0 && rank_estado(v->jobs[j - 1].estado) > rank_estado(chave.estado)) {
            v->jobs[j] = v->jobs[j - 1];
            j--;
        }
        v->jobs[j] = chave;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    v->antigo = !s_preview_status && s_status_agentes.recebido_us && fonte_locked() == FONTE_NENHUMA;
    v->fonte = fonte_locked();
    pedido_t p = pedido_atual_locked();
    xSemaphoreGive(s_lock);
    if (p.id[0] && p.vence > time(NULL)) {
        v->pedido = true;
        v->ped = p;
    }
}

static const char *texto_fonte(const agentes_vista_t *v)
{
    return v->fonte == FONTE_LAN ? "Em casa" : v->fonte == FONTE_MQTT ? "Fora de casa" : "PC desligado";
}

static void anexar_parte(char *out, size_t len, const char *parte)
{
    if (out[0]) strlcat(out, " · ", len);
    strlcat(out, parte, len);
}

static void resumo_agentes(const agentes_vista_t *v, char *out, size_t len)
{
    unsigned trab = 0, vez = 0, erro = 0;
    for (unsigned i = 0; i < v->total; i++) {
        if (v->jobs[i].estado == 1) trab++;
        else if (v->jobs[i].estado == 2) vez++;
        else if (v->jobs[i].estado == 3) erro++;
    }
    char t[40];
    out[0] = '\0';
    if (!v->total && !v->pedido) {
        strlcpy(out, v->fonte == FONTE_NENHUMA ? "PC desligado" : v->fonte == FONTE_LAN ?
                "Em casa · PC conectado" : "Fora de casa · PC conectado", len);
        return;
    }
    if (trab) { snprintf(t, sizeof(t), "%u trabalhando", trab); anexar_parte(out, len, t); }
    if (erro) { snprintf(t, sizeof(t), erro == 1 ? "%u erro" : "%u erros", erro); anexar_parte(out, len, t); }
    if (vez) { snprintf(t, sizeof(t), "%u sua vez", vez); anexar_parte(out, len, t); }
    if (v->pedido) anexar_parte(out, len, "1 pedido");
    anexar_parte(out, len, texto_fonte(v));
}

static uint32_t assinatura_agentes(const agentes_vista_t *v)
{
    uint32_t h = 2166136261u;
    char t[48];
    snprintf(t, sizeof(t), "f%d", s_ag_filtro);
    h = hash_texto(h, t);
    hab_resumo_t hr = {0};
    orbit_estado_t he = habitat_obter(&hr, NULL);
    snprintf(t, sizeof(t), "h%d:%d,%d,%d,%d,%d,%d", (int)he,
             (int)hr.a[0].trabalhando, (int)hr.a[1].trabalhando, (int)hr.a[2].trabalhando,
             (int)hr.a[0].atencao, (int)hr.a[1].atencao, (int)hr.a[2].atencao);
    h = hash_texto(h, t);
    h = hash_texto(h, v->antigo ? "a" : "n");
    h = hash_texto(h, texto_fonte(v));
    if (v->pedido) {
        h = hash_texto(h, v->ped.id);
        h = hash_texto(h, v->ped.hash);
        h = hash_texto(h, v->ped.pergunta);
        h = hash_texto(h, v->ped.titulo);
        h = hash_texto(h, v->ped.aprovar ? "1" : "0");
    }
    for (unsigned i = 0; i < v->total; i++) {
        const status_job_t *j = &v->jobs[i];
        t[0] = (char)('0' + j->estado);
        t[1] = (char)('0' + j->provedor);
        t[2] = '\0';
        h = hash_texto(h, t);
        h = hash_texto(h, j->projeto);
        const char *a = atividade_job(j);
        if (a) h = hash_texto(h, a);
        else {
            texto_idade(j->idade_ms, t, sizeof(t));
            h = hash_texto(h, t);
        }
    }
    return h;
}

static void ao_pedido_agentes(lv_event_t *e)
{
    (void)e;
    if (nav_gesture_consumed()) return;
    hub_pedido_abrir();
}

static void abrir_detalhe_agente(unsigned indice);

static void ao_toque_job(lv_event_t *e)
{
    if (nav_gesture_consumed()) return;
    unsigned i = (unsigned)(uintptr_t)lv_event_get_user_data(e);
    if (i < STATUS_JOBS_MAX) abrir_detalhe_agente(i);
}

static lv_obj_t *envoltorio_linha(lv_obj_t *lista, int altura)
{
    lv_obj_t *w = lv_obj_create(lista);
    lv_obj_remove_style_all(w);
    lv_obj_set_size(w, 432, altura);
    lv_obj_set_scrollable(w, false);
    lv_obj_set_clickable(w, false);
    return w;
}

#ifdef CONFIG_APP_PROGRAMACAO
#define HUB_PRESSED_BG  0x302638
#define HUB_SLOT_VAZIO  0x302638
#define HUB_SEM_USO_BG  0x141318
#define HUB_ATTN_BG     0x24232A
#define HUB_ATTN_BORDA  COL_AMBER
#else
#define HUB_PRESSED_BG  0x2C2A27
#define HUB_SLOT_VAZIO  0x2B2A28
#define HUB_SEM_USO_BG  0x141413
#define HUB_ATTN_BG     0x21190F
#define HUB_ATTN_BORDA  0x604622
#endif

static lv_obj_t *cartao_base(lv_obj_t *pai, int y, int altura, uint32_t fundo, uint32_t borda, lv_event_cb_t cb, void *dados)
{
    lv_obj_t *c = lv_obj_create(pai);
    lv_obj_remove_style_all(c);
    lv_obj_set_size(c, 432, altura);
    lv_obj_set_pos(c, 0, y);
    lv_obj_set_style_radius(c, 15, 0);
    lv_obj_set_style_bg_color(c, lv_color_hex(fundo), 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(c, 1, 0);
    lv_obj_set_style_border_color(c, lv_color_hex(borda), 0);
    lv_obj_set_style_bg_color(c, lv_color_hex(HUB_PRESSED_BG), LV_STATE_PRESSED);
    lv_obj_set_scrollable(c, false);
    lv_obj_set_clickable(c, true);
    lv_obj_set_ext_click_area(c, 3);
    lv_obj_add_event_cb(c, cb, LV_EVENT_CLICKED, dados);
    return c;
}

static void estado_job(const status_job_t *j, char *texto, size_t len, uint32_t *cor)
{
    if (j->estado == 3) { snprintf(texto, len, LV_SYMBOL_WARNING " Erro"); *cor = COL_RED; }
    else if (j->estado == 2) { snprintf(texto, len, LV_SYMBOL_PAUSE " Sua vez"); *cor = COL_IVORY; }
    else { snprintf(texto, len, LV_SYMBOL_PLAY " Trabalhando"); *cor = COL_AMBER; }
}

static void linha_job(lv_obj_t *lista, const status_job_t *j, unsigned indice, bool antigo)
{
    lv_obj_t *w = envoltorio_linha(lista, 80);
    if (antigo) lv_obj_set_style_opa(w, LV_OPA_60, 0);
    lv_obj_t *c = cartao_base(w, 2, 74, COL_SURFACE, COL_DIVIDER, ao_toque_job, (void *)(uintptr_t)indice);
    rotulo_dots(c, &font_inter_24, COL_IVORY, j->projeto[0] ? j->projeto : "Projeto", 12, 6, 380);
    uint32_t cor_estado;
    char estado[40];
    estado_job(j, estado, sizeof(estado), &cor_estado);
    lv_obj_t *prov = ui_label(c, &font_inter_20, cor_job(j), NOME_AGENTE[j->provedor < AGENTES ? j->provedor : 0]);
    lv_obj_set_pos(prov, 12, 41);
    const char *ativ = atividade_job(j);
    char idade[24];
    texto_idade(j->idade_ms, idade, sizeof(idade));
    rotulo_dots(c, &font_inter_20, COL_MUTED, ativ ? ativ : idade, j->provedor == 2 ? 124 : 94, 41, 120);
    lv_obj_t *st = ui_label(c, &font_inter_20, cor_estado, estado);
    lv_obj_align(st, LV_ALIGN_TOP_RIGHT, -40, 41);
    lv_obj_t *ch = ui_label(c, &font_inter_20, COL_MUTED, LV_SYMBOL_RIGHT);
    lv_obj_align(ch, LV_ALIGN_RIGHT_MID, -14, 0);
    s_ag_linhas[indice].provedor = j->provedor;
    strlcpy(s_ag_linhas[indice].projeto, j->projeto, sizeof(s_ag_linhas[indice].projeto));
}

static void cartao_pedido(lv_obj_t *lista, const agentes_vista_t *v)
{
    lv_obj_t *w = envoltorio_linha(lista, 104);
    lv_obj_t *c = cartao_base(w, 0, 96, HUB_ATTN_BG, HUB_ATTN_BORDA, ao_pedido_agentes, NULL);
    lv_obj_set_ext_click_area(c, 0);
    lv_obj_set_pos(ui_label(c, &font_inter_24, COL_AMBER, "Precisa de você"), 16, 12);
    char prazo[16];
    texto_prazo(v->ped.vence, prazo, sizeof(prazo));
    s_ag_contagem = ui_label(c, &font_inter_24, COL_AMBER, prazo);
    lv_obj_align(s_ag_contagem, LV_ALIGN_TOP_RIGHT, -16, 12);
    const char *previa = pedido_privado(&v->ped) ? "Confira o pedido no PC" :
                         v->ped.pergunta[0] ? v->ped.pergunta : v->ped.titulo;
    rotulo_dots(c, &font_inter_20, COL_IVORY, previa, 16, 58, 370);
    lv_obj_t *ch = ui_label(c, &font_inter_20, COL_AMBER, LV_SYMBOL_RIGHT);
    lv_obj_align(ch, LV_ALIGN_TOP_RIGHT, -14, 58);
}

static void abrir_historico_agentes(lv_event_t *e)
{
    (void)e;
    if (nav_gesture_consumed()) return;
#ifdef CONFIG_APP_PROGRAMACAO
    nav_goto(NAV_HISTORICO);
#else
    hist_ag_abrir();
#endif
}


static void ao_toque_encerrada(lv_event_t *e)
{
    if (nav_gesture_consumed()) return;
    hist_registro_t *r = (hist_registro_t *)lv_event_get_user_data(e);
    if (r) hist_ag_abrir_detalhe(r);
}

static EXT_RAM_BSS_ATTR hist_registro_t s_encerradas_mem[10];

static void linha_sessao_encerrada(lv_obj_t *lista, const hist_registro_t *r)
{
    static unsigned s_mem_idx = 0;
    unsigned idx = s_mem_idx % 10;
    s_encerradas_mem[idx] = *r;
    s_mem_idx++;

    lv_obj_t *w = envoltorio_linha(lista, 80);
    lv_obj_t *c = cartao_base(w, 2, 74, COL_SURFACE, COL_DIVIDER, ao_toque_encerrada, &s_encerradas_mem[idx]);

    rotulo_dots(c, &font_inter_24, COL_IVORY, r->projeto[0] ? r->projeto : "Sessão no PC", 12, 6, 380);

    uint32_t cor_prov = (r->provedor == 1) ? 0xA855F7 : (r->provedor == 2) ? 0x3FB950 : 0xD97757;
    const char *nome_prov = (r->provedor == 1) ? "Codex" : (r->provedor == 2) ? "Antigravity" : "Claude";
    lv_obj_t *prov = ui_label(c, &font_inter_20, cor_prov, nome_prov);
    lv_obj_set_pos(prov, 12, 41);

    char hora[24];
    time_t t = r->fim;
    struct tm tm_info;
    localtime_r(&t, &tm_info);
    strftime(hora, sizeof(hora), "%H:%M", &tm_info);
    rotulo_dots(c, &font_inter_20, COL_MUTED, hora, r->provedor == 2 ? 124 : 94, 41, 100);

    const char *rot_res = (r->estado == 0) ? LV_SYMBOL_OK " Concluído" :
                          (r->estado == 1) ? LV_SYMBOL_PAUSE " Cancelado" : LV_SYMBOL_WARNING " Falhou";
    uint32_t cor_res = (r->estado == 0) ? COL_IVORY : (r->estado == 1) ? COL_MUTED : COL_RED;
    lv_obj_t *st = ui_label(c, &font_inter_20, cor_res, rot_res);
    lv_obj_align(st, LV_ALIGN_TOP_RIGHT, -40, 41);

    lv_obj_t *ch = ui_label(c, &font_inter_20, COL_MUTED, LV_SYMBOL_RIGHT);
    lv_obj_align(ch, LV_ALIGN_RIGHT_MID, -14, 0);
}

static void renderizar_agentes(void);

static void ao_limpar_filtro(lv_event_t *e)
{
    (void)e;
    if (nav_gesture_consumed()) return;
    s_ag_filtro = -1;
    renderizar_agentes();
}

static void ao_pedido_habitat(lv_event_t *e)
{
    if (nav_gesture_consumed()) return;
    int prov = (int)(intptr_t)lv_event_get_user_data(e);
    hub_needs_you_habitat(prov);
}

static void cartao_pedido_habitat(lv_obj_t *lista, int prov)
{
    lv_obj_t *w = envoltorio_linha(lista, 104);
    lv_obj_t *c = cartao_base(w, 0, 96, HUB_ATTN_BG, HUB_ATTN_BORDA, ao_pedido_habitat, (void *)(intptr_t)prov);
    lv_obj_set_ext_click_area(c, 0);
    char tit[40];
    snprintf(tit, sizeof(tit), "%s · Precisa de você", NOME_AGENTE[prov < AGENTES ? prov : 0]);
    lv_obj_set_pos(ui_label(c, &font_inter_24, COL_AMBER, tit), 16, 12);
    rotulo_dots(c, &font_inter_20, COL_IVORY, "Responda no PC", 16, 54, 370);
    lv_obj_t *ch = ui_label(c, &font_inter_20, COL_AMBER, LV_SYMBOL_RIGHT);
    lv_obj_align(ch, LV_ALIGN_TOP_RIGHT, -14, 54);
}

static void cartao_habitat_ativo(lv_obj_t *lista, int prov)
{
    lv_obj_t *w = envoltorio_linha(lista, 80);
    lv_obj_t *c = cartao_base(w, 2, 74, COL_SURFACE, COL_DIVIDER, ao_limpar_filtro, NULL);
    lv_obj_set_clickable(c, false);
    lv_obj_set_pos(ui_label(c, &font_inter_24, COL_IVORY, "Sessão ativa no PC"), 12, 6);
    lv_obj_set_pos(ui_label(c, &font_inter_20, COR_AGENTE[prov < AGENTES ? prov : 0],
                            NOME_AGENTE[prov < AGENTES ? prov : 0]), 12, 41);
    lv_obj_t *st = ui_label(c, &font_inter_20, COL_AMBER, LV_SYMBOL_PLAY " Trabalhando");
    lv_obj_align(st, LV_ALIGN_TOP_RIGHT, -14, 41);
}

static void renderizar_agentes(void)
{
    int rolagem = s_lista_agentes ? lv_obj_get_scroll_y(s_lista_agentes) : 0;
    lv_obj_clean(s_painel_agentes);
    s_lista_agentes = s_ag_contagem = NULL;
    const agentes_vista_t *v = &s_vista;
    int filtro = (s_ag_filtro >= 0 && s_ag_filtro < AGENTES) ? s_ag_filtro : -1;

    hab_resumo_t hr = {0};
    orbit_estado_t he = habitat_obter(&hr, NULL);
    bool hab_ok = (he == ORBIT_ATUAL);

    unsigned jobs_vis = 0;
    for (unsigned i = 0; i < v->total; i++) {
        if (filtro < 0 || v->jobs[i].provedor == (uint8_t)filtro) jobs_vis++;
    }
    bool pedido_vis = v->pedido && (filtro < 0 || (v->ped.codex ? 1 : 0) == filtro);
    int hab_aten_prov = -1;
    if (!pedido_vis && hab_ok) {
        if (filtro >= 0) {
            if (hr.a[filtro].atencao == 1) hab_aten_prov = filtro;
        } else {
            for (int p = 0; p < AGENTES; p++) {
                if (hr.a[p].atencao == 1) { hab_aten_prov = p; break; }
            }
        }
    }
    bool hab_trab_extra = false;
    if (hab_ok) {
        if (filtro >= 0) {
            hab_trab_extra = (hr.a[filtro].trabalhando == 1 && jobs_vis == 0);
        } else if (jobs_vis == 0) {
            for (int p = 0; p < AGENTES; p++) hab_trab_extra |= (hr.a[p].trabalhando == 1);
        }
    }

    char resumo[96];
    if (filtro >= 0) {
        snprintf(resumo, sizeof(resumo), "Filtrado · %s",
                 hab_ok ? "Habitat conectado" : texto_fonte(v));
    } else {
        resumo_agentes(v, resumo, sizeof(resumo));
    }
    const char *titulo = filtro >= 0 ? NOME_AGENTE[filtro] : "Agentes";
    cabecalho_v2(s_painel_agentes, titulo, resumo, COL_MUTED);
    lv_obj_t *historico = ui_button(s_painel_agentes, 161, 52, 14, COL_SURFACE, COL_DIVIDER, 1,
                                    &font_inter_20, COL_IVORY, "Histórico", abrir_historico_agentes, NULL);
    lv_obj_set_pos(historico, 295, 25);
    lv_obj_set_ext_click_area(historico, 14);

    hist_registro_t ultimas_todas[10];
    unsigned num_todas = hist_ag_ultimas_encerradas(ultimas_todas, 10);
    hist_registro_t ultimas[10];
    unsigned num_ultimas = 0;
    for (unsigned k = 0; k < num_todas; k++) {
        if (filtro < 0 || ultimas_todas[k].provedor == (uint8_t)filtro) ultimas[num_ultimas++] = ultimas_todas[k];
    }

    if (!jobs_vis && !pedido_vis && hab_aten_prov < 0 && !hab_trab_extra && num_ultimas == 0) {
        // O rosto procedural do Bento é um singleton na raiz; aqui só texto.
        lv_obj_t *t = ui_label(s_painel_agentes, &font_inter_24, COL_IVORY, "Nenhum agente agora");
        lv_obj_align(t, LV_ALIGN_TOP_MID, 0, filtro >= 0 ? 210 : 248);
        lv_obj_t *s = ui_label(s_painel_agentes, &font_inter_20, COL_MUTED,
                               (v->fonte == FONTE_NENHUMA && !hab_ok)
                                   ? "Sem conexão com o PC"
                                   : "Eles aparecem aqui quando começarem");
        lv_obj_align(s, LV_ALIGN_TOP_MID, 0, filtro >= 0 ? 250 : 290);
        if (filtro >= 0) {
            lv_obj_t *b = ui_button(s_painel_agentes, 240, 56, 14, COL_SURFACE, COL_DIVIDER, 1,
                                    &font_inter_20, COL_AMBER, "Ver todos os agentes", ao_limpar_filtro, NULL);
            lv_obj_align(b, LV_ALIGN_TOP_MID, 0, 316);
        }
    } else {
        lv_obj_t *lista = lv_obj_create(s_painel_agentes);
        s_lista_agentes = lista;
        lv_obj_remove_style_all(lista);
        lv_obj_set_size(lista, 432, 314);
        lv_obj_set_pos(lista, 24, 122);
        lv_obj_set_scroll_dir(lista, LV_DIR_VER);
        lv_obj_set_scrollbar_mode(lista, LV_SCROLLBAR_MODE_OFF);
        lv_obj_set_flex_flow(lista, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(lista, 0, 0);

        if (filtro >= 0) {
            lv_obj_t *wf = envoltorio_linha(lista, 48);
            lv_obj_t *bf = ui_button(wf, 432, 42, 12, COL_SURFACE, COL_DIVIDER, 1,
                                     &font_inter_20, COL_AMBER, "Ver todos os agentes", ao_limpar_filtro, NULL);
            lv_obj_set_pos(bf, 0, 0);
        }
        if (pedido_vis) cartao_pedido(lista, v);
        else if (hab_aten_prov >= 0) cartao_pedido_habitat(lista, hab_aten_prov);
        for (unsigned i = 0; i < v->total; i++) {
            if (filtro < 0 || v->jobs[i].provedor == (uint8_t)filtro) linha_job(lista, &v->jobs[i], i, v->antigo);
        }
        if (hab_trab_extra) {
            for (int p = 0; p < AGENTES; p++) {
                if ((filtro < 0 || filtro == p) && hr.a[p].trabalhando == 1) cartao_habitat_ativo(lista, p);
            }
        }

        if (num_ultimas > 0) {
            lv_obj_t *w_div = envoltorio_linha(lista, 36);
            ui_label(w_div, &font_inter_20, COL_MUTED, "Encerradas recentemente");
            for (unsigned k = 0; k < num_ultimas; k++) {
                linha_sessao_encerrada(lista, &ultimas[k]);
            }
        }

        if (rolagem > 0) {
            lv_obj_update_layout(lista);
            lv_obj_scroll_to_y(lista, rolagem, LV_ANIM_OFF);
        }
    }
    nav_dots_create(s_painel_agentes, NAV_AGENTES, false);
    s_ag_sig = assinatura_agentes(v);
}

void hub_agentes_ui_close(void);

// ---- Detalhe de um job ----

static void fechar_detalhe_agente(void)
{
    if (s_detalhe_agente) lv_obj_delete(s_detalhe_agente);
    s_detalhe_agente = NULL;
    s_det_contagem = NULL;
}

static void voltar_detalhe_agente(void)
{
    s_det_pushed = false;
    fechar_detalhe_agente();
}

static void descartar_detalhe_agente(void)
{
    fechar_detalhe_agente();
    if (s_det_pushed) {
        s_det_pushed = false;
        nav_pop_back(voltar_detalhe_agente);
    }
}

static const status_job_t *achar_job_detalhe(const agentes_vista_t *v)
{
    for (unsigned i = 0; i < v->total; i++) {
        if (v->jobs[i].provedor == s_det_prov && !strcmp(v->jobs[i].projeto, s_det_proj)) return &v->jobs[i];
    }
    return NULL;
}

static bool pedido_do_job(const agentes_vista_t *v, const status_job_t *j)
{
    return v->pedido && v->ped.projeto[0] && j->provedor < 2 &&
           v->ped.codex == (j->provedor == 1) && !strcmp(v->ped.projeto, j->projeto);
}

// Usa s_vista já coletado. Se o job sumiu, volta à lista.
static void renderizar_detalhe_agente(void)
{
    const agentes_vista_t *v = &s_vista;
    const status_job_t *j = achar_job_detalhe(v);
    if (!j) {
        descartar_detalhe_agente();
        return;
    }
    bool com_pedido = pedido_do_job(v, j);
    char sub[48], idade[24], estado[40], atividade[56], modelo[64], prazo[16] = "";
    snprintf(sub, sizeof(sub), "%s · %s", texto_fonte(v), v->fonte == FONTE_NENHUMA ? "dados antigos" : "PC conectado");
    texto_idade(j->idade_ms, idade, sizeof(idade));
    uint32_t cor_estado;
    estado_job(j, estado, sizeof(estado), &cor_estado);
    const char *ativ = atividade_job(j);
    if (com_pedido) {
        snprintf(estado, sizeof(estado), LV_SYMBOL_WARNING " Precisa de você");
        cor_estado = COL_AMBER;
        texto_prazo(v->ped.vence, prazo, sizeof(prazo));
    }
    snprintf(atividade, sizeof(atividade), "%s%s%s", ativ ? ativ : "", ativ ? " · " : "", idade);
    if (j->modelo[0] && j->esforco[0]) snprintf(modelo, sizeof(modelo), "%s · Esforço %s", j->modelo, j->esforco);
    else if (j->modelo[0]) snprintf(modelo, sizeof(modelo), "%s", j->modelo);
    else if (j->esforco[0]) snprintf(modelo, sizeof(modelo), "Modelo não informado · Esforço %s", j->esforco);
    else snprintf(modelo, sizeof(modelo), "Modelo não informado");

    uint32_t sig = hash_texto(hash_texto(hash_texto(hash_texto(2166136261u, sub), estado), atividade), modelo);
    sig = hash_texto(sig, j->projeto);
    sig ^= com_pedido ? 0x9E3779B1u : 0;
    if (s_detalhe_agente && sig == s_det_sig) {
        if (s_det_contagem && prazo[0] && strcmp(lv_label_get_text(s_det_contagem), prazo)) {
            char r[40];
            snprintf(r, sizeof(r), "Ver pedido · %s", prazo);
            lv_label_set_text(s_det_contagem, r);
        }
        return;
    }
    s_det_sig = sig;
    lv_obj_clean(s_detalhe_agente);
    s_det_contagem = NULL;
    cabecalho_v2(s_detalhe_agente, "Detalhe", sub, COL_MUTED);
    rotulo_dots(s_detalhe_agente, &font_inter_36, COL_IVORY, j->projeto[0] ? j->projeto : "Projeto", 24, 138, 432);
    lv_obj_set_pos(ui_label(s_detalhe_agente, &font_inter_24, cor_job(j),
                            NOME_AGENTE[j->provedor < AGENTES ? j->provedor : 0]), 24, 204);
    rotulo_dots(s_detalhe_agente, &font_inter_24, COL_MUTED, modelo, 24, 246, 432);
    lv_obj_set_pos(ui_label(s_detalhe_agente, &font_inter_24, cor_estado, estado), 24, 291);
    rotulo_dots(s_detalhe_agente, &font_inter_24, COL_IVORY, atividade, 24, 336, 432);
    if (com_pedido) {
        ui_divider(s_detalhe_agente, 24, 376, 432);
        lv_obj_t *b = lv_obj_create(s_detalhe_agente);
        lv_obj_remove_style_all(b);
        lv_obj_set_size(b, 432, 80);
        lv_obj_set_pos(b, 24, 380);
        lv_obj_set_clickable(b, true);
        lv_obj_add_event_cb(b, ao_pedido_agentes, LV_EVENT_CLICKED, NULL);
        char r[40];
        snprintf(r, sizeof(r), "Ver pedido · %s", prazo);
        s_det_contagem = ui_label(b, &font_inter_24, COL_AMBER, r);
        lv_obj_center(s_det_contagem);
    }
}

static void abrir_detalhe_agente(unsigned indice)
{
    if (s_detalhe_agente || !s_painel_agentes) return;
    s_det_prov = s_ag_linhas[indice].provedor;
    strlcpy(s_det_proj, s_ag_linhas[indice].projeto, sizeof(s_det_proj));
    s_detalhe_agente = ui_panel_fullscreen(lv_layer_top());
    lv_obj_set_scrollable(s_detalhe_agente, false);
    lv_obj_set_clickable(s_detalhe_agente, true);
    s_det_pushed = true;
    nav_push_back(voltar_detalhe_agente);
    agentes_coletar(&s_vista);
    s_det_sig = 0;
    renderizar_detalhe_agente();
}

static void atualizar_agentes(void)
{
    if (!s_painel_agentes) return;
    agentes_coletar(&s_vista);
    if (s_detalhe_agente) {
        renderizar_detalhe_agente();
        return;
    }
    uint32_t sig = assinatura_agentes(&s_vista);
    if (sig != s_ag_sig && !(s_lista_agentes && lv_obj_is_scrolling(s_lista_agentes))) {
        renderizar_agentes();
        return;
    }
    if (s_ag_contagem && s_vista.pedido) {
        char prazo[16];
        texto_prazo(s_vista.ped.vence, prazo, sizeof(prazo));
        if (strcmp(lv_label_get_text(s_ag_contagem), prazo)) lv_label_set_text(s_ag_contagem, prazo);
    }
}

void hub_agentes_ui_open(void)
{
    if (s_painel_agentes) hub_agentes_ui_close();
    if (!s_ag_manter_filtro) s_ag_filtro = -1;
    s_painel_agentes = ui_panel_fullscreen(lv_layer_top());
    lv_obj_set_scrollable(s_painel_agentes, false);
    lv_obj_set_clickable(s_painel_agentes, true);
    agentes_coletar(&s_vista);
    renderizar_agentes();
}

void hub_agentes_ui_open_filtrado(int provedor)
{
    s_ag_filtro = (provedor >= 0 && provedor < AGENTES) ? provedor : -1;
    if (nav_current() == NAV_AGENTES) {
        hub_agentes_ui_close();
        s_ag_manter_filtro = true;
        hub_agentes_ui_open();
        s_ag_manter_filtro = false;
    } else {
        s_ag_manter_filtro = true;
        nav_goto(NAV_AGENTES);
        s_ag_manter_filtro = false;
    }
}

void hub_agentes_ui_close(void)
{
    hist_ag_fechar();
    descartar_detalhe_agente();
    if (s_painel_agentes) lv_obj_delete(s_painel_agentes);
    s_painel_agentes = NULL;
    s_lista_agentes = s_ag_contagem = NULL;
    if (!s_ag_manter_filtro) s_ag_filtro = -1;
}


void hub_jobs_fechar(void) { hub_agentes_ui_close(); }

// ---- Faixa do Descanso ----

static void ao_faixa_agentes(lv_event_t *e)
{
    (void)e;
    if (nav_gesture_consumed()) return;
    nav_goto(NAV_AGENTES);
}

// Rótulo âmbar centralizado: "N agentes ativos" ou "Precisa de você". Sem agentes
// e sem pedido a faixa fica escondida (e sem alvo de toque); Agentes segue
// acessível pela faixa de páginas.
lv_obj_t *hub_faixa_agentes(lv_obj_t *pai, int x, int y, int largura)
{
    lv_obj_t *faixa = lv_obj_create(pai);
    lv_obj_remove_style_all(faixa);
    lv_obj_set_size(faixa, largura > 0 ? largura : 224, largura > 0 ? 40 : 80);
    lv_obj_set_pos(faixa, x, y);
    lv_obj_set_scrollable(faixa, false);
    lv_obj_t *n = ui_label(faixa, &font_inter_20, COL_AMBER, "");
    lv_obj_set_style_text_align(n, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(n, LV_ALIGN_TOP_MID, 0, largura > 0 ? 8 : 22);
    lv_obj_set_clickable(faixa, true);
    lv_obj_set_hidden(faixa, true);
    lv_obj_add_event_cb(faixa, ao_faixa_agentes, LV_EVENT_CLICKED, NULL);
    return faixa;
}

bool hub_atualizar_faixa(lv_obj_t *faixa)
{
    if (!faixa || !s_lock) return false;
    status_job_t jobs[STATUS_JOBS_MAX];
    unsigned total = jobs_ativos(jobs);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool antigo = !s_preview_status && s_status_agentes.recebido_us && fonte_locked() == FONTE_NENHUMA;
    pedido_t p = pedido_atual_locked();
    xSemaphoreGive(s_lock);
    bool pedido = p.id[0] && p.vence > time(NULL);
    if (!total && !pedido) {
        lv_obj_set_hidden(faixa, true);
        return false;
    }
    lv_obj_t *n = lv_obj_get_child(faixa, 0);
    if (n) {
        char texto[32];
        if (pedido) strlcpy(texto, "Precisa de você", sizeof(texto));
        else snprintf(texto, sizeof(texto), total == 1 ? "%u agente ativo" : "%u agentes ativos", total);
        if (strcmp(lv_label_get_text(n), texto)) lv_label_set_text(n, texto);
        lv_color_t cor = lv_color_hex(antigo && !pedido ? COL_MUTED : COL_AMBER);
        if (!lv_color_eq(lv_obj_get_style_text_color(n, 0), cor)) lv_obj_set_style_text_color(n, cor, 0);
    }
    lv_obj_set_hidden(faixa, false);
    return true;
}

#ifdef CONFIG_APP_DEV_TOOLS
void hub_preview_agentes(unsigned quantidade)
{
    static const char exemplo[] =
        "{\"v\":2,\"seq\":1,\"agents\":{\"claude\":{\"active_count\":1,\"jobs\":["
        "{\"task_id\":\"1\",\"state\":\"working\",\"project\":\"Bento\",\"activity\":\"editing\","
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

static EXT_RAM_BSS_ATTR hub_usage_t s_uso_exibido;
static EXT_RAM_BSS_ATTR bool s_preview_ritmo;
static lv_obj_t *s_cartao_pressionado;
static lv_timer_t *s_timer_historico;
static unsigned s_historico_provedor;

// "2 h 10", "4 d 6 h", "6 h 20 min", "35 min".
static void fmt_dur(int mins, char *out, size_t len)
{
    if (mins < 0) strlcpy(out, "—", len);
    else if (mins >= 1440) {
        if ((mins % 1440) / 60) snprintf(out, len, "%d d %d h", mins / 1440, (mins % 1440) / 60);
        else snprintf(out, len, "%d d", mins / 1440);
    } else if (mins >= 60) {
        if (mins % 60) snprintf(out, len, "%d h %d min", mins / 60, mins % 60);
        else snprintf(out, len, "%d h", mins / 60);
    } else snprintf(out, len, "%d min", mins);
}

// Réguas de 40 módulos 8×8 em passo de 10 px; vermelho quando a cota esgota.
static void barra_modulos(lv_obj_t *card, int pct, int y, uint32_t cor)
{
    enum { K_MODULOS = 40 };
    int p = pct < 0 ? 0 : (pct > 100 ? 100 : pct);
    int cheios = pct >= 100 ? K_MODULOS : (p * K_MODULOS + 50) / 100;
    uint32_t preenchido = pct >= 100 ? COL_RED : cor;
    for (int i = 0; i < K_MODULOS; i++) {
        lv_obj_t *m = lv_obj_create(card);
        lv_obj_remove_style_all(m);
        lv_obj_set_clickable(m, false);
        lv_obj_set_scrollable(m, false);
        lv_obj_set_size(m, 8, 8);
        lv_obj_set_pos(m, 16 + i * 10, y);
        lv_obj_set_style_radius(m, 2, 0);
        lv_obj_set_style_bg_opa(m, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(m, lv_color_hex(i < cheios ? preenchido : HUB_SLOT_VAZIO), 0);
    }
}

static void linha_cota(lv_obj_t *card, const char *rotulo, const char *meio, uint32_t cor_meio,
                       int pct, uint32_t cor, int y)
{
    char pstr[16];
    if (pct >= 0) snprintf(pstr, sizeof(pstr), "%d%%", pct > 100 ? 100 : pct);
    else strlcpy(pstr, "—", sizeof(pstr));
    lv_obj_set_pos(ui_label(card, &font_inter_20, COL_IVORY, rotulo), 16, y);
    rotulo_dots(card, &font_inter_20, cor_meio, meio, 94, y, 262);
    lv_obj_t *pv = ui_label(card, &font_inter_20, pct >= 100 ? COL_RED : (pct >= 0 ? cor : COL_MUTED), pstr);
    lv_obj_align(pv, LV_ALIGN_TOP_RIGHT, -16, y);
    barra_modulos(card, pct, y + 22, cor);
}

static void abrir_historico(bool codex);
static void fechar_historico(void);

static void abrir_historico_atrasado(lv_timer_t *t)
{
    (void)t;
    s_timer_historico = NULL;
    if (s_cartao_pressionado) lv_obj_remove_state(s_cartao_pressionado, LV_STATE_PRESSED);
    s_cartao_pressionado = NULL;
    if (!s_usage_panel || s_painel_historico) return;
    s_historico_em_previa = false;
    abrir_historico(s_historico_provedor == 1);
}

// Realce de ~180 ms (u05) antes de abrir o Histórico do provedor.
static void ao_toque_cartao_uso(lv_event_t *e)
{
    if (nav_gesture_consumed() || s_timer_historico || s_painel_historico) return;
    s_historico_provedor = (unsigned)(uintptr_t)lv_event_get_user_data(e);
    s_cartao_pressionado = lv_event_get_target_obj(e);
    lv_obj_add_state(s_cartao_pressionado, LV_STATE_PRESSED);
    s_timer_historico = lv_timer_create(abrir_historico_atrasado, 180, NULL);
    lv_timer_set_repeat_count(s_timer_historico, 1);
}

// Texto da linha semanal quando há previsão (só se o dado semanal existe e não está velho).
static bool texto_previsao(const hub_ritmo_t *ritmo, int mwk, char *texto, size_t capacidade)
{
    if (!ritmo) return false;
    if (ritmo->estado == HUB_RITMO_APRENDENDO) {
        strlcpy(texto, "coletando o ritmo", capacidade);
        return true;
    }
    if (ritmo->estado == HUB_RITMO_ATE_RESET) {
        snprintf(texto, capacidade, "chega a %d%% no reset", (int)(ritmo->pct_no_reset + 0.5));
        return true;
    }
    if (ritmo->estado == HUB_RITMO_ACABA) {
        int64_t minutos = (int64_t)mwk + ritmo->deslocamento_min;
        if (ritmo->deslocamento_min == 0 || minutos <= 0) {
            strlcpy(texto, "acaba no reset", capacidade);
        } else {
            char d[24];
            fmt_dur((int)minutos, d, sizeof(d));
            snprintf(texto, capacidade, "acaba em %s", d);
        }
        return true;
    }
    return false;
}

static void cartao_uso(lv_obj_t *pai, int y, unsigned provedor, bool tocavel, bool stale,
                       int p5, int m5, int pw, int mw,
                       const hub_ritmo_t *ritmo, const hub_usage_t *modelo)
{
    uint32_t cor = COR_AGENTE[provedor];
    lv_obj_t *card = lv_obj_create(pai);
    lv_obj_remove_style_all(card);
    lv_obj_set_size(card, 432, 112);
    lv_obj_set_pos(card, 24, y);
    lv_obj_set_scrollable(card, false);
    lv_obj_set_style_radius(card, 15, 0);
    lv_obj_set_style_bg_color(card, lv_color_hex(COL_SURFACE), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(COL_DIVIDER), 0);
    if (tocavel) {
        lv_obj_set_style_bg_color(card, lv_color_hex(HUB_PRESSED_BG), LV_STATE_PRESSED);
        lv_obj_set_clickable(card, true);
        lv_obj_add_event_cb(card, ao_toque_cartao_uso, LV_EVENT_CLICKED, (void *)(uintptr_t)provedor);
        lv_obj_t *ch = ui_label(card, &font_inter_20, cor, LV_SYMBOL_RIGHT);
        lv_obj_align(ch, LV_ALIGN_TOP_RIGHT, -16, 11);
    } else {
        lv_obj_set_clickable(card, false);
    }
    lv_obj_set_pos(ui_label(card, &font_inter_24, COL_IVORY, NOME_AGENTE[provedor]), 16, 8);

    if (p5 < 0 && pw < 0) {
        lv_obj_set_pos(ui_label(card, &font_inter_20, COL_MUTED, "Sem dados · Coletando"), 16, 44);
        return;
    }
    if (stale) {
        lv_obj_t *s = ui_label(card, &font_inter_20, COL_MUTED, "desatualizado");
        lv_obj_align(s, LV_ALIGN_TOP_RIGHT, tocavel ? -44 : -16, 11);
    }
    char d[24], meio[64];

    // 5 h
    if (p5 >= 100) strlcpy(meio, "Cota esgotada", sizeof(meio));
    else { fmt_dur(m5, d, sizeof(d)); snprintf(meio, sizeof(meio), "zera em %s", d); }
    linha_cota(card, "5 h", meio, p5 >= 100 ? COL_RED : COL_MUTED, p5, cor, 36);

    // Semana: com modelo mais pesado do Claude, ou previsão, ou reset.
    int pct = pw, minutos = mw;
    char previsao[48] = "";
    bool tem_modelo = modelo && modelo->claude_modelo_sem_pct >= 0 && modelo->claude_modelo_sem_pct > pw;
    if (tem_modelo) {
        const char *nome = modelo->claude_modelo_sem_rotulo;
        char rot[20];
        if (str_contains_ci(nome, "opus")) strlcpy(rot, "opus", sizeof(rot));
        else if (str_contains_ci(nome, "sonnet")) strlcpy(rot, "sonnet", sizeof(rot));
        else if (str_contains_ci(nome, "haiku")) strlcpy(rot, "haiku", sizeof(rot));
        else strlcpy(rot, nome[0] ? nome : "modelo", sizeof(rot));
        pct = modelo->claude_modelo_sem_pct;
        minutos = modelo->claude_modelo_sem_min;
        fmt_dur(minutos, d, sizeof(d));
        snprintf(meio, sizeof(meio), "%s · zera em %s", rot, d);
    } else if (pw >= 100) {
        strlcpy(meio, "Cota esgotada", sizeof(meio));
    } else if (!stale && pw >= 0 && texto_previsao(ritmo, mw, previsao, sizeof(previsao))) {
        strlcpy(meio, previsao, sizeof(meio));
    } else {
        fmt_dur(mw, d, sizeof(d));
        snprintf(meio, sizeof(meio), "zera em %s", d);
    }
    linha_cota(card, "Sem.", meio, pct >= 100 ? COL_RED : COL_MUTED, pct, cor, 70);
}

static void renderizar_uso(hub_usage_t u)
{
    lv_obj_clean(s_usage_panel);
    s_cartao_pressionado = NULL;
    s_uso_exibido = u;

    lv_obj_set_pos(ui_label(s_usage_panel, &font_inter_36, COL_IVORY, "Uso"), 24, 19);
    const char *esq = !u.has_data ? (u.online ? "Coletando dados" : "Lumen desligado")
                      : !u.online ? "Dados desatualizados"
                      : u.via_mqtt ? "Fora de casa"
                      : u.via_relay ? "Via relay"
                                    : "PC na rede";
    const char *dir = !u.online ? "Sem conexão" : u.via_mqtt ? "MQTT" : u.via_relay ? "Relay" : "Lumen LAN";
    lv_obj_set_pos(ui_label(s_usage_panel, &font_inter_20, u.online && u.has_data ? COL_AMBER : COL_MUTED, esq), 24, 65);
    lv_obj_t *origem = ui_label(s_usage_panel, &font_inter_20, COL_MUTED, dir);
    lv_obj_align(origem, LV_ALIGN_TOP_RIGHT, -24, 64);

    cartao_uso(s_usage_panel, 92, 0, true, u.claude_stale,
               u.claude_5h_pct, u.claude_5h_min, u.claude_wk_pct, u.claude_wk_min, &u.claude_ritmo, &u);
    cartao_uso(s_usage_panel, 212, 1, true, u.codex_stale,
               u.codex_5h_pct, u.codex_5h_min, u.codex_wk_pct, u.codex_wk_min, &u.codex_ritmo, NULL);
    cartao_uso(s_usage_panel, 332, 2, false, u.ag_stale,
               u.ag_5h_pct, u.ag_5h_min, u.ag_wk_pct, u.ag_wk_min, NULL, NULL);
    nav_dots_create(s_usage_panel, NAV_USO, false);
}

static void abrir_uso(hub_usage_t uso, bool previa)
{
    hub_usage_ui_close();
    s_preview_ritmo = previa;
    s_usage_panel = ui_panel_fullscreen(lv_layer_top());
    lv_obj_set_scrollable(s_usage_panel, false);
    lv_obj_set_clickable(s_usage_panel, true);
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
    if (s_timer_historico) lv_timer_delete(s_timer_historico);
    s_timer_historico = NULL;
    s_cartao_pressionado = NULL;
    if (s_usage_panel) lv_obj_delete(s_usage_panel);
    s_usage_panel = NULL;
}

bool hub_usage_ui_is_open(void) { return s_usage_panel != NULL; }

// ---- Histórico (detalhe aberto a partir de Uso) ----

static bool s_hist_legenda, s_hist_pushed;
static void voltar_historico(void);
static void renderizar_historico(void);

static void fechar_historico(void)
{
    if (s_painel_historico) lv_obj_delete(s_painel_historico);
    s_painel_historico = NULL;
    if (s_hist_pushed) {
        s_hist_pushed = false;
        nav_pop_back(voltar_historico);
    }
}

// Volta ao Uso: o painel de Uso continua por baixo.
static void voltar_historico(void)
{
    s_hist_pushed = false;
    fechar_historico();
}

static uint32_t cor_provedor_hist(bool codex) { return codex ? COL_CODEX : COL_AMBER; }

static lv_color_t cor_do_dia(dia_historico_t dia, bool codex)
{
    const uint32_t base = cor_provedor_hist(codex);
    const uint32_t fraco = codex ? 0x3C3057 : 0x543019;
    if (dia.pico < 0) {
        if (dia.atividade < 0) return lv_color_hex(HUB_SLOT_VAZIO);       // sem dado
        return lv_color_hex(dia.atividade == 0 ? HUB_SEM_USO_BG : fraco);  // sem uso / atividade sem pico
    }
    if (dia.pico == 0) return lv_color_hex(HUB_SEM_USO_BG);
    if (dia.pico >= 100) return lv_color_hex(COL_RED);
    return lv_color_mix(lv_color_hex(base), lv_color_hex(fraco), (uint8_t)(dia.pico * 255 / 100));
}

// Células 16×16 com cantos suaves, passo 22×19: imagem 434×130.
static void desenhar_grade(const provedor_historico_t *prov)
{
    memset(s_grade_historico, 0, sizeof(s_grade_historico));
    for (int semana = 0; semana < HIST_SEMANAS; semana++) {
        for (int dia = 0; dia < HIST_DIAS; dia++) {
            uint16_t cor = lv_color_to_u16(cor_do_dia(prov->dias[semana * HIST_DIAS + dia], s_historico_codex));
            for (int y = 0; y < HIST_LADO; y++) {
                uint16_t *linha = s_grade_historico + (dia * HIST_PASSO_Y + y) * HIST_LARGURA;
                for (int x = 0; x < HIST_LADO; x++) {
                    int dx = x < 4 ? 3 - x : (x > HIST_LADO - 5 ? x - (HIST_LADO - 4) : 0);
                    int dy = y < 4 ? 3 - y : (y > HIST_LADO - 5 ? y - (HIST_LADO - 4) : 0);
                    if (dx * dx + dy * dy > 9 + 2) continue;
                    linha[semana * HIST_PASSO + x] = cor;
                }
            }
        }
    }
}

static void ao_aba_historico(lv_event_t *e)
{
    if (nav_gesture_consumed()) return;
    bool codex = lv_event_get_user_data(e) != NULL;
    if (codex != s_historico_codex) abrir_historico(codex);
}

static void ao_mapa_historico(lv_event_t *e)
{
    (void)e;
    if (nav_gesture_consumed()) return;
    s_hist_legenda = !s_hist_legenda;
    renderizar_historico();
}

static void aba_historico(bool codex, bool ativa)
{
    int x = codex ? 242 : 24;
    lv_obj_t *alvo = lv_obj_create(s_painel_historico);
    lv_obj_remove_style_all(alvo);
    lv_obj_set_size(alvo, 206, 80);
    lv_obj_set_pos(alvo, x, 117);
    lv_obj_set_scrollable(alvo, false);
    lv_obj_set_clickable(alvo, true);
    lv_obj_add_event_cb(alvo, ao_aba_historico, LV_EVENT_CLICKED, codex ? (void *)1 : NULL);
    lv_obj_t *t = ui_label(alvo, &font_inter_24, ativa ? cor_provedor_hist(codex) : COL_MUTED, codex ? "Codex" : "Claude");
    lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 22);
    lv_obj_t *linha = lv_obj_create(alvo);
    lv_obj_remove_style_all(linha);
    lv_obj_set_clickable(linha, false);
    lv_obj_set_size(linha, 206, ativa ? 2 : 1);
    lv_obj_set_pos(linha, 0, 58);
    lv_obj_set_style_bg_opa(linha, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(linha, lv_color_hex(ativa ? cor_provedor_hist(codex) : COL_DIVIDER), 0);
}

static void legenda_historico(void)
{
    lv_obj_t *alvo = lv_obj_create(s_painel_historico);
    lv_obj_remove_style_all(alvo);
    lv_obj_set_size(alvo, 432, 220);
    lv_obj_set_pos(alvo, 24, 196);
    lv_obj_set_scrollable(alvo, false);
    lv_obj_set_clickable(alvo, true);
    lv_obj_add_event_cb(alvo, ao_mapa_historico, LV_EVENT_CLICKED, NULL);
    static const char *const textos[] = {"0% · sem uso", "Parcial", "100% · no máximo", "Sem dado"};
    const uint32_t cores[] = {HUB_SEM_USO_BG, cor_provedor_hist(s_historico_codex), COL_RED, HUB_SLOT_VAZIO};
    for (int i = 0; i < 4; i++) {
        int y = 5 + i * 52;
        lv_obj_t *q = lv_obj_create(alvo);
        lv_obj_remove_style_all(q);
        lv_obj_set_clickable(q, false);
        lv_obj_set_size(q, 22, 22);
        lv_obj_set_pos(q, 0, y + 2);
        lv_obj_set_style_radius(q, 4, 0);
        lv_obj_set_style_bg_opa(q, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(q, lv_color_hex(cores[i]), 0);
        if (i == 0) {
            lv_obj_set_style_border_width(q, 1, 0);
            lv_obj_set_style_border_color(q, lv_color_hex(COL_DIVIDER), 0);
        }
        lv_obj_set_pos(ui_label(alvo, &font_inter_24, COL_IVORY, textos[i]), 36, y);
    }
}

static void renderizar_historico(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    historico_t hist = s_historico_em_previa ? s_historico_previa : s_historico;
    s_rev_historico_ui = s_rev_historico;
    xSemaphoreGive(s_lock);

    lv_obj_clean(s_painel_historico);
    cabecalho_v2(s_painel_historico, "Histórico",
                 hist.disponivel && hist.antigo ? "Últimas 20 semanas · desatualizado" : "Últimas 20 semanas",
                 COL_MUTED);
    aba_historico(false, !s_historico_codex);
    aba_historico(true, s_historico_codex);

    if (!hist.disponivel) {
        lv_obj_t *m = ui_label(s_painel_historico, &font_inter_24, COL_MUTED, "Sem histórico do PC");
        lv_obj_align(m, LV_ALIGN_TOP_MID, 0, 270);
        return;
    }
    if (s_hist_legenda) {
        legenda_historico();
        return;
    }
    const provedor_historico_t *prov = &hist.provedores[s_historico_codex];
    desenhar_grade(prov);
    s_imagem_historico = (lv_image_dsc_t){
        .header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565,
                   .w = HIST_IMG_W, .h = HIST_IMG_H, .stride = HIST_LARGURA * 2},
        .data_size = sizeof(s_grade_historico),
        .data = (const uint8_t *)s_grade_historico,
    };
    lv_obj_t *grade = lv_image_create(s_painel_historico);
    lv_image_set_src(grade, &s_imagem_historico);
    lv_obj_set_pos(grade, 24, 196);
    lv_obj_set_clickable(grade, true);
    lv_obj_add_event_cb(grade, ao_mapa_historico, LV_EVENT_CLICKED, NULL);

    char texto[96];
    if (hist.sequencia < 0) strlcpy(texto, "— dias programando", sizeof(texto));
    else snprintf(texto, sizeof(texto), hist.sequencia == 1 ? "%d dia programando" : "%d dias programando", hist.sequencia);
    lv_obj_set_pos(ui_label(s_painel_historico, &font_inter_24, COL_IVORY, texto), 24, 344);
    char semanas[8], pico[8];
    snprintf(semanas, sizeof(semanas), "%u", (unsigned)prov->semanas_max % 1000);
    if (prov->pico_medio < 0) strlcpy(pico, "—", sizeof(pico));
    else snprintf(pico, sizeof(pico), "%d%%", prov->pico_medio % 1000);
    snprintf(texto, sizeof(texto), "%s %s no máximo · Pico médio %s", semanas,
             prov->semanas_max == 1 ? "semana" : "semanas", pico);
    lv_obj_set_pos(ui_label(s_painel_historico, &font_inter_20, COL_MUTED, texto), 24, 380);
    lv_obj_set_pos(ui_label(s_painel_historico, &font_inter_20, COL_MUTED, "Toque no mapa para ver a legenda"), 24, 421);
}

static void abrir_historico(bool codex)
{
    if (!s_painel_historico) {
        s_painel_historico = ui_panel_fullscreen(lv_layer_top());
        lv_obj_set_scrollable(s_painel_historico, false);
        lv_obj_set_clickable(s_painel_historico, true);
        s_hist_legenda = false;
        s_hist_pushed = true;
        nav_push_back(voltar_historico);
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

static bool s_p2_bloq;             // nav_block(true) ativo (liberado uma única vez)
static lv_obj_t *s_rotulo_prazo;   // contagem m:ss do P2 em tela cheia (etapa CHAMAR)
static decisao_t s_decisao_ui;     // decisão escolhida nesta tela

static lv_obj_t *s_barra_hold;     // progresso de segurar para aprovar
static int64_t s_hold_inicio_us;   // 0 = botao solto
static bool s_hab_needs_you;
static int s_hab_needs_prov;

static void aplicar_decisao(decisao_t decisao)
{
    if (s_etapa == CHAMAR) {
        s_etapa = DECIDIR;
    } else if (s_etapa == DECIDIR && time(NULL) < s_exibido.vence) {
        s_decisao_ui = decisao;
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

static void decidir_pedido(lv_event_t *e)
{
    aplicar_decisao((decisao_t)(intptr_t)lv_event_get_user_data(e));
}

// Aprovar perigoso: so vale segurando hold_ms; soltar antes nao faz nada.
static void segurar_aprovar(lv_event_t *e)
{
    lv_event_code_t codigo = lv_event_get_code(e);
    if (codigo == LV_EVENT_PRESSED) {
        s_hold_inicio_us = esp_timer_get_time();
    } else if (codigo == LV_EVENT_RELEASED || codigo == LV_EVENT_PRESS_LOST) {
        s_hold_inicio_us = 0;
        if (s_barra_hold) lv_obj_set_width(s_barra_hold, 0);
    }
}

static void ignorar_clique(lv_event_t *e) { (void)e; }

static void atualizar_hold(void)
{
    if (!s_hold_inicio_us || !s_barra_hold || s_etapa != DECIDIR || !s_exibido.hold_ms) return;
    int segurado = (int)((esp_timer_get_time() - s_hold_inicio_us) / 1000);
    if (segurado >= s_exibido.hold_ms) {
        s_hold_inicio_us = 0;
        aplicar_decisao(APROVAR);
        return;
    }
    lv_obj_set_width(s_barra_hold, 432 * segurado / s_exibido.hold_ms);
}

static void fechar_vencido(lv_event_t *e)
{
    (void)e;
    hub_agent_ui_close();
}

// Alvo de 80 px de altura (cartão de 64 px com área de toque estendida).
static lv_obj_t *botao_pedido(const char *texto, int x, int y, int largura, decisao_t decisao,
                              uint32_t cor_texto, lv_event_cb_t cb)
{
    lv_obj_t *botao = ui_button(s_agent_panel, largura, 64, 15, COL_SURFACE, COL_DIVIDER, 1,
                                &font_inter_24, cor_texto, texto, cb ? cb : decidir_pedido,
                                (void *)(intptr_t)decisao);
    lv_obj_set_pos(botao, x, y + 8);
    lv_obj_set_ext_click_area(botao, 8);
    return botao;
}

static void desenhar_anel(lv_event_t *e)
{
    lv_area_t area;
    lv_obj_get_coords(lv_event_get_target_obj(e), &area);
    uint32_t cor = s_exibido.codex ? COL_CODEX : COL_AMBER;
    lv_draw_arc_dsc_t arco;
    lv_draw_arc_dsc_init(&arco);
    arco.center = (lv_point_t){area.x1 + 83, area.y1 + 83};
    arco.radius = 80;
    arco.width = 5;
    arco.color = lv_color_mix(lv_color_hex(cor), lv_color_black(), 90);
    arco.end_angle = 360;
    lv_layer_t *camada = lv_event_get_layer(e);
    lv_draw_arc(camada, &arco);
    if (s_angulo_pedido > 0) {
        arco.color = lv_color_hex(cor);
        arco.start_angle = 270;
        arco.end_angle = 270 + s_angulo_pedido;
        lv_draw_arc(camada, &arco);
    }
}

static void texto_corpo(const char *texto, int y)
{
    lv_obj_t *corpo = ui_label(s_agent_panel, &font_inter_24, COL_IVORY, texto);
    lv_obj_set_size(corpo, 432, 74);
    lv_label_set_long_mode(corpo, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_line_space(corpo, 8, 0);
    lv_obj_set_pos(corpo, 24, y);
}

static void desenhar_pedido(void)
{
    if (!s_agent_panel) {
        s_agent_panel = ui_panel_fullscreen(lv_layer_top());
        lv_obj_set_scrollable(s_agent_panel, false);
        lv_obj_set_clickable(s_agent_panel, true);
        if (!s_p2_bloq) {
            s_p2_bloq = true;
            nav_block(true);
        }
    }
    lv_obj_clean(s_agent_panel);
    s_anel_pedido = NULL;
    s_rotulo_prazo = NULL;
    s_barra_hold = NULL;
    s_hold_inicio_us = 0;
    const uint32_t cor = s_exibido.codex ? COL_CODEX : COL_AMBER;
    const char *nome = s_exibido.codex ? "Codex" : "Claude";
    char sub[96];
    snprintf(sub, sizeof(sub), s_exibido.projeto[0] ? "%s · %s" : "%s", nome, s_exibido.projeto);

    if (s_etapa == CHAMAR) {
        rotulo_dots(s_agent_panel, &font_inter_24, cor, sub, 24, 30, 432);
        lv_obj_set_pos(ui_label(s_agent_panel, &font_inter_36, COL_IVORY, "Precisa de você"), 24, 78);
        s_anel_pedido = lv_obj_create(s_agent_panel);
        lv_obj_remove_style_all(s_anel_pedido);
        lv_obj_set_size(s_anel_pedido, 167, 167);
        lv_obj_set_pos(s_anel_pedido, 157, 146);
        lv_obj_set_clickable(s_anel_pedido, false);
        lv_obj_set_scrollable(s_anel_pedido, false);
        s_angulo_pedido = 360;
        lv_obj_add_event_cb(s_anel_pedido, desenhar_anel, LV_EVENT_DRAW_MAIN, NULL);
        // O rosto procedural do Bento é um singleton na raiz; aqui só uma mini-carinha.
        lv_obj_t *bento = lv_obj_create(s_agent_panel);
        lv_obj_remove_style_all(bento);
        lv_obj_set_size(bento, 104, 66);
        lv_obj_set_pos(bento, 188, 190);
        lv_obj_set_style_radius(bento, 30, 0);
        lv_obj_set_style_bg_color(bento, lv_color_hex(0xF3DDCA), 0);
        lv_obj_set_style_bg_opa(bento, LV_OPA_COVER, 0);
        lv_obj_set_clickable(bento, false);
        lv_obj_set_scrollable(bento, false);
        lv_obj_center(ui_label(bento, &font_inter_24, 0x37251B, "^_^"));
        char prazo[16];
        texto_prazo(s_exibido.vence, prazo, sizeof(prazo));
        s_rotulo_prazo = ui_label(s_agent_panel, &font_inter_36, cor, prazo);
        lv_obj_align(s_rotulo_prazo, LV_ALIGN_TOP_MID, 0, 322);
        botao_pedido("Toque para ver", 24, 376, 432, SEM_DECISAO, cor, NULL);
    } else if (s_etapa == DECIDIR) {
        bool privado = pedido_privado(&s_exibido);
        bool so_pc = !s_exibido.aprovar;
        const char *titulo = privado ? "Pedido privado" : s_exibido.opcoes ? "Pergunta" : "Permissão";
        if (privado) snprintf(sub, sizeof(sub), "%s · Conteúdo oculto", nome);
        else if (so_pc) snprintf(sub, sizeof(sub), "%s · Aprovação no PC", nome);
        cabecalho_v2(s_agent_panel, titulo, sub, COL_MUTED);
        if (privado) {
            texto_corpo("Confira o pedido no PC.", 142);
        } else if (so_pc) {
            texto_corpo(s_exibido.pergunta[0] ? s_exibido.pergunta : "Este pedido precisa ser revisado no terminal.", 142);
        } else {
            texto_corpo(s_exibido.pergunta[0] ? s_exibido.pergunta : s_exibido.titulo, 142);
        }
        unsigned outras = s_exibido.opcoes - (s_exibido.opcoes && s_exibido.aprovar);
        if (outras > 0 && !so_pc) {
            lv_obj_t *opcoes = ui_label(s_agent_panel, &font_inter_20, COL_MUTED, "");
            lv_label_set_text_fmt(opcoes, "+%u %s no PC", outras, outras == 1 ? "opção" : "opções");
            lv_obj_set_pos(opcoes, 24, 231);
        }
        if (so_pc) {
            botao_pedido("Deixar no PC", 24, 376, 432, TERMINAL, COL_IVORY, NULL);
        } else {
            if (s_exibido.hold_ms) {
                lv_obj_t *aprovar = botao_pedido("Segure para aprovar", 24, 266, 432, APROVAR,
                                                 COL_AMBER, ignorar_clique);
                s_barra_hold = lv_obj_create(aprovar);
                lv_obj_remove_style_all(s_barra_hold);
                lv_obj_set_size(s_barra_hold, 0, 64);
                lv_obj_set_pos(s_barra_hold, 0, 0);
                lv_obj_set_style_bg_color(s_barra_hold, lv_color_hex(COL_AMBER), 0);
                lv_obj_set_style_bg_opa(s_barra_hold, LV_OPA_40, 0);
                lv_obj_set_style_radius(s_barra_hold, 15, 0);
                lv_obj_set_clickable(s_barra_hold, false);
                lv_obj_move_to_index(s_barra_hold, 0);
                lv_obj_add_event_cb(aprovar, segurar_aprovar, LV_EVENT_PRESSED, NULL);
                lv_obj_add_event_cb(aprovar, segurar_aprovar, LV_EVENT_RELEASED, NULL);
                lv_obj_add_event_cb(aprovar, segurar_aprovar, LV_EVENT_PRESS_LOST, NULL);
            } else {
                botao_pedido(s_exibido.opcoes ? "Aprovar (recomendada)" : "Aprovar", 24, 266, 432, APROVAR, COL_AMBER, NULL);
            }
            botao_pedido("Negar", 24, 361, 208, NEGAR, COL_IVORY, NULL);
            botao_pedido("Deixar no PC", 248, 361, 208, TERMINAL, COL_IVORY, NULL);
        }
    } else if (s_etapa == VENCIDO) {
        cabecalho_v2(s_agent_panel, "Prazo encerrado", "Pedido vencido", COL_MUTED);
        texto_corpo("Voltou para o terminal.", 142);
        botao_pedido("Fechar", 24, 376, 432, SEM_DECISAO, COL_IVORY, fechar_vencido);
    } else if (s_etapa == ENVIANDO) {
        cabecalho_v2(s_agent_panel, "Enviando…", sub, COL_MUTED);
        texto_corpo("Aguardando a confirmação.", 142);
    } else {
        bool confira = (s_resultado < 0 || s_resultado == 2) && !s_previa_pedido;
        char titulo[40];
        if (confira) strlcpy(titulo, "Confira no PC", sizeof(titulo));
        else if (s_decisao_ui == TERMINAL) strlcpy(titulo, "Deixado no PC", sizeof(titulo));
        else if (s_decisao_ui == PANICO) strlcpy(titulo, "Pedido negado", sizeof(titulo));
        else snprintf(titulo, sizeof(titulo), "Enviado ao %s", nome);
        cabecalho_v2(s_agent_panel, titulo, confira ? "Resposta não confirmada" : "Decisão enviada", COL_MUTED);
        texto_corpo("Voltando à tela anterior.", 142);
    }
}

static void abrir_pedido(pedido_t pedido, bool previa, etapa_pedido_t etapa)
{
    s_exibido = pedido;
    s_previa_pedido = previa;
    s_etapa = etapa;
    s_decisao_ui = SEM_DECISAO;
    s_inicio_alerta = time(NULL);
    s_toques = 0;
    s_proximo_toque = 0;
    desenhar_pedido();
}

// Abre o P2 direto na decisão (cartão de pedido em Agentes, "Ver pedido").
void hub_pedido_abrir(void)
{
    if (s_agent_panel) {
        lv_obj_move_foreground(s_agent_panel);
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    pedido_t pedido = pedido_atual_locked();
    xSemaphoreGive(s_lock);
    if (pedido.id[0] && pedido.vence > time(NULL)) {
        strlcpy(s_ultimo_id, pedido.id, sizeof(s_ultimo_id));
        abrir_pedido(pedido, false, DECIDIR);
    }
}

#ifdef CONFIG_APP_DEV_TOOLS
void hub_needs_you_preview(unsigned modo)
{
    pedido_t pedido = {
        .vence = time(NULL) + 118, .codex = modo == 1, .aprovar = modo != 2 && modo != 3,
        .opcoes = modo == 0 ? 2 : 0, .projeto = "Segunda Mente",
        .hold_ms = modo == 4 ? DANGER_HOLD_MS : 0,
    };
    strlcpy(pedido.titulo, modo == 0 ? "Autenticação" : "Permissão de execução", sizeof(pedido.titulo));
    if (modo != 3) {
        strlcpy(pedido.pergunta, modo == 0 ? "Qual abordagem de autenticação usar?" :
                modo == 1 ? "Executar cargo test?" : modo == 4 ? "Executar rm -rf build?" : "A solicitação está disponível no terminal.",
                sizeof(pedido.pergunta));
    }
    abrir_pedido(pedido, true, CHAMAR);
}
#endif

#ifdef CONFIG_APP_DEV_TOOLS
void hub_agent_ui_preview(bool approval, bool dangerous)
{
    hub_needs_you_preview(dangerous ? 4 : approval ? 1 : 0);
}
#endif

static void ao_ver_agente_habitat(lv_event_t *e)
{
    (void)e;
    int prov = s_hab_needs_prov;
    hub_agent_ui_close();
    hub_agentes_ui_open_filtrado(prov);
}

void hub_needs_you_habitat(int provedor)
{
    if (s_agent_panel && !s_hab_needs_you) {
        lv_obj_move_foreground(s_agent_panel);
        return;
    }
    if (provedor < 0 || provedor >= AGENTES) provedor = 0;
    s_hab_needs_you = true;
    s_hab_needs_prov = provedor;
    if (!s_agent_panel) {
        s_agent_panel = ui_panel_fullscreen(lv_layer_top());
        lv_obj_set_scrollable(s_agent_panel, false);
        lv_obj_set_clickable(s_agent_panel, true);
        if (!s_p2_bloq) {
            s_p2_bloq = true;
            nav_block(true);
        }
    }
    lv_obj_clean(s_agent_panel);
    s_anel_pedido = NULL;
    s_rotulo_prazo = NULL;
    s_barra_hold = NULL;
    s_hold_inicio_us = 0;

    uint32_t cor = COR_AGENTE[provedor];
    lv_obj_set_pos(ui_label(s_agent_panel, &font_inter_24, cor, NOME_AGENTE[provedor]), 24, 30);
    lv_obj_set_pos(ui_label(s_agent_panel, &font_inter_36, COL_IVORY, "Precisa de você"), 24, 78);
    ui_divider(s_agent_panel, 24, 130, 432);
    texto_corpo("Há um pedido pendente no PC.\nResponda direto no computador.", 160);
    botao_pedido("Ver agente", 24, 286, 432, SEM_DECISAO, cor, ao_ver_agente_habitat);
    botao_pedido("Fechar", 24, 376, 432, SEM_DECISAO, COL_IVORY, fechar_vencido);
}

// Libera o bloqueio de gestos exatamente uma vez, por qualquer caminho de fechamento.
void hub_agent_ui_close(void)
{
    if (s_agent_panel) lv_obj_delete(s_agent_panel);
    s_agent_panel = NULL;
    s_anel_pedido = NULL;
    s_rotulo_prazo = NULL;
    s_barra_hold = NULL;
    s_hold_inicio_us = 0;
    s_hab_needs_you = false;
    if (s_p2_bloq) {
        s_p2_bloq = false;
        nav_block(false);
    }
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
        s_decisao_ui = PANICO;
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
        abrir_pedido(pedido, false, CHAMAR);
    }
    if (!s_agent_panel) return;
    if (s_hab_needs_you) {
        if (lv_obj_get_child(lv_layer_top(), -1) != s_agent_panel) lv_obj_move_foreground(s_agent_panel);
        hab_resumo_t hr;
        if (habitat_obter(&hr, NULL) == ORBIT_ATUAL && hr.a[s_hab_needs_prov].atencao == 0) {
            hub_agent_ui_close();
        }
        return;
    }
    atualizar_hold();
    // O P2 fica acima de qualquer coisa aberta (sem fechar nada por baixo).
    if (lv_obj_get_child(lv_layer_top(), -1) != s_agent_panel) lv_obj_move_foreground(s_agent_panel);
    if (s_etapa == ENVIANDO && resultado) {
        s_etapa = FEITO;
        s_prazo_ui = agora_us + 2500000;
        desenhar_pedido();
    }
    if (s_etapa == FEITO || s_etapa == VENCIDO) {
        if (agora_us >= s_prazo_ui) hub_agent_ui_close();
        return;
    }
    if (s_etapa == ENVIANDO) return;
    if (agora >= s_exibido.vence) {
        // Prazo acabou: avisa brevemente que voltou ao terminal.
        s_etapa = VENCIDO;
        s_prazo_ui = agora_us + 2500000;
        desenhar_pedido();
        return;
    }
    if (!s_previa_pedido && (strcmp(s_exibido.id, pedido.id) ||
                             strcmp(s_exibido.hash, pedido.hash))) {
        hub_agent_ui_close();
        return;
    }
    if (s_rotulo_prazo) {
        char prazo[16];
        texto_prazo(s_exibido.vence, prazo, sizeof(prazo));
        if (strcmp(lv_label_get_text(s_rotulo_prazo), prazo)) lv_label_set_text(s_rotulo_prazo, prazo);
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

// ---- Pareamento (detalhe de Configurações) ----

static lv_timer_t *s_pair_timer = NULL;
static lv_obj_t *s_pair_state = NULL;
static lv_obj_t *s_pair_conf = NULL;
static bool s_pair_pushed, s_pair_conf_bloq;
static char s_pair_sala[16];

static void fechar_confirmacao_revogar(void)
{
    if (s_pair_conf) lv_obj_delete(s_pair_conf);
    s_pair_conf = NULL;
    if (s_pair_conf_bloq) {
        s_pair_conf_bloq = false;
        nav_block(false);
    }
}

static void ao_cancelar_revogar(lv_event_t *e) { (void)e; fechar_confirmacao_revogar(); }

static void ao_confirmar_revogar(lv_event_t *e)
{
    (void)e;
    fechar_confirmacao_revogar();
    mqtt_link_revoke();
    hub_pair_ui_close();
    hub_pair_ui_open();
}

// c04: confirmação séria; só o botão da direita revoga.
static void ao_pedir_revogar(lv_event_t *e)
{
    (void)e;
    if (nav_gesture_consumed() || s_pair_conf || !s_pair_panel) return;
    s_pair_conf = ui_panel_fullscreen(lv_layer_top());
    lv_obj_set_scrollable(s_pair_conf, false);
    lv_obj_set_clickable(s_pair_conf, true);
    s_pair_conf_bloq = true;
    nav_block(true);
    cabecalho_v2(s_pair_conf, "Revogar chave?", "Pareamento atual", COL_MUTED);
    lv_obj_t *corpo = ui_label(s_pair_conf, &font_inter_24, COL_IVORY,
                               "O Lumen e o celular perderão a conexão até lerem o novo QR.");
    lv_obj_set_size(corpo, 432, 110);
    lv_label_set_long_mode(corpo, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_line_space(corpo, 8, 0);
    lv_obj_set_pos(corpo, 24, 142);
    lv_obj_t *cancelar = ui_button(s_pair_conf, 208, 64, 15, COL_SURFACE, COL_DIVIDER, 1,
                                   &font_inter_24, COL_IVORY, "Cancelar", ao_cancelar_revogar, NULL);
    lv_obj_set_pos(cancelar, 24, 384);
    lv_obj_set_ext_click_area(cancelar, 8);
    lv_obj_t *revogar = ui_button(s_pair_conf, 208, 64, 15, COL_SURFACE, COL_RED, 1,
                                  &font_inter_24, COL_RED, "Revogar", ao_confirmar_revogar, NULL);
    lv_obj_set_pos(revogar, 248, 384);
    lv_obj_set_ext_click_area(revogar, 8);
}

static void on_pair_tick(lv_timer_t *t)
{
    (void)t;
    if (s_pair_state) {
        char s[96];
        snprintf(s, sizeof(s), "Sala %s · %s", s_pair_sala, mqtt_link_state_text());
        if (strcmp(lv_label_get_text(s_pair_state), s)) lv_label_set_text(s_pair_state, s);
    }
}

static void voltar_pareamento(void)
{
    s_pair_pushed = false;
    hub_pair_ui_close();
    settings_ui_open();
}

void hub_pair_ui_open(void)
{
    if (s_pair_panel) hub_pair_ui_close();
    s_pair_panel = ui_panel_fullscreen(lv_layer_top());
    lv_obj_set_clickable(s_pair_panel, true);
    lv_obj_set_scrollable(s_pair_panel, false);
    s_pair_pushed = true;
    nav_push_back(voltar_pareamento);

    mqtt_link_room(s_pair_sala, sizeof(s_pair_sala));
    char sub[96];
    snprintf(sub, sizeof(sub), "Sala %s · %s", s_pair_sala, mqtt_link_state_text());
    s_pair_state = cabecalho_v2(s_pair_panel, "Pareamento", sub, COL_MUTED);

    if (mqtt_link_has_broker()) {
        char *pj = heap_caps_malloc(512, MALLOC_CAP_SPIRAM);
        if (pj && mqtt_link_get_pair_json(pj, 512)) {
            lv_obj_t *qr = lv_qrcode_create(s_pair_panel);
#ifdef CONFIG_APP_PROGRAMACAO
            lv_qrcode_set_size(qr, 208);
#else
            lv_qrcode_set_size(qr, 232);
#endif
            lv_qrcode_set_dark_color(qr, lv_color_black());
            lv_qrcode_set_light_color(qr, lv_color_hex(COL_IVORY));
            lv_qrcode_update(qr, pj, strlen(pj));
            lv_obj_set_style_border_color(qr, lv_color_hex(COL_IVORY), 0);  // margem clara para a leitura
            lv_obj_set_style_border_width(qr, 6, 0);
            lv_obj_align(qr, LV_ALIGN_TOP_MID, 0, 114);
            lv_obj_t *dica = ui_label(s_pair_panel, &font_inter_20, COL_MUTED, "Leia no Lumen e no celular");
            lv_obj_align(dica, LV_ALIGN_TOP_MID, 0, 336);
        }
        free(pj);
#ifdef CONFIG_APP_PROGRAMACAO
        char hurl[160] = "";
        habitat_obter_url(hurl, sizeof hurl);
        char hmsg[192];
        if (hurl[0]) snprintf(hmsg, sizeof hmsg, "Habitat LAN: %.120s", hurl);
        else snprintf(hmsg, sizeof hmsg, "Habitat LAN: configure em Wi-Fi > Celular");
        lv_obj_t *hl = ui_label(s_pair_panel, &font_inter_20, hurl[0] ? COL_IVORY : COL_MUTED, hmsg);
        lv_obj_set_width(hl, 432);
        lv_label_set_long_mode(hl, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_style_text_align(hl, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(hl, LV_ALIGN_TOP_MID, 0, 364);
#endif
    } else {
#ifdef CONFIG_APP_PROGRAMACAO
        char hurl[160] = "";
        habitat_obter_url(hurl, sizeof hurl);
        lv_obj_t *ht = ui_label(s_pair_panel, &font_inter_24, COL_IVORY, "Agent Habitat (LAN)");
        lv_obj_align(ht, LV_ALIGN_TOP_MID, 0, 146);
        lv_obj_t *hv = ui_label(s_pair_panel, &font_inter_20, hurl[0] ? COL_AMBER : COL_MUTED,
                                hurl[0] ? hurl : "Configure URL e chave em Wi-Fi > Celular");
        lv_obj_set_width(hv, 420);
        lv_label_set_long_mode(hv, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_style_text_align(hv, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(hv, LV_ALIGN_TOP_MID, 0, 184);

        lv_obj_t *h = ui_label(s_pair_panel, &font_inter_20, COL_MUTED,
                               "Lumen/Uso: configure o broker em Wi-Fi > Celular");
        lv_obj_set_width(h, 400);
        lv_label_set_long_mode(h, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_style_text_align(h, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(h, LV_ALIGN_TOP_MID, 0, 268);
#else
        lv_obj_t *h = ui_label(s_pair_panel, &font_inter_24, COL_MUTED,
                               "Configure o broker no portal em Wi-Fi > Celular");
        lv_obj_set_width(h, 400);
        lv_label_set_long_mode(h, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_style_text_align(h, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(h, LV_ALIGN_TOP_MID, 0, 200);
#endif
    }
    s_pair_timer = lv_timer_create(on_pair_tick, 1000, NULL);

    // Revogar: discreto, no canto, longe do QR.
    lv_obj_t *br = ui_button(s_pair_panel, 158, 56, 15, COL_SURFACE, COL_DIVIDER, 1,
                             &font_inter_24, COL_MUTED, "Revogar", ao_pedir_revogar, NULL);
    lv_obj_set_pos(br, 24, 400);
    lv_obj_set_ext_click_area(br, 8);
}

void hub_pair_ui_close(void)
{
    fechar_confirmacao_revogar();
    if (s_pair_timer) lv_timer_delete(s_pair_timer);
    s_pair_timer = NULL;
    s_pair_state = NULL;
    if (s_pair_panel) lv_obj_delete(s_pair_panel);
    s_pair_panel = NULL;
    if (s_pair_pushed) {
        s_pair_pushed = false;
        nav_pop_back(voltar_pareamento);
    }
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
    if (s_usage_panel && !s_preview_ritmo && !s_painel_historico && !s_timer_historico &&
        !s_agent_panel && !s_pair_panel) {
        hub_usage_t uso = {0};
        hub_usage_snapshot(&uso);
        if (!uso_igual(&uso, &s_uso_exibido)) renderizar_uso(uso);
    }
    if (s_painel_historico && !s_historico_em_previa) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        bool mudou = s_rev_historico_ui != s_rev_historico;
        xSemaphoreGive(s_lock);
        if (mudou) renderizar_historico();
    }
    atualizar_agentes();
    hist_ag_tick();
    atualizar_pedido();
    tick_fila_animacao();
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
    s_teste_isolado = true;
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.server_port = 18737;
    cfg.ctrl_port = 32769;
    cfg.stack_size = 6144;
    if (httpd_start(&s_test_srv, &cfg) != ESP_OK) {
        snprintf(report, len, "ERR httpd_start");
        s_teste_isolado = false;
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
    s_teste_isolado = false;
    xSemaphoreGive(s_lock);

    snprintf(report, len,
             "gate=%d ping=%d usage=%d agenda=%d hmac=%d voice=%d off=%d fb=%d bridge=%s",
             gate_ok ? 1 : 0, ping_ok ? 1 : 0, (us.claude_5h_pct == 42 && us.codex_wk_pct == 70) ? 1 : 0,
             strstr(abuf, "15:30") != NULL ? 1 : 0, hmac_ok ? 1 : 0,
             voice_ok ? 1 : 0, off_ok ? 1 : 0, fb_ok ? 1 : 0, vans);
    return gate_ok && ping_ok && (us.claude_5h_pct == 42) && hmac_ok && voice_ok && off_ok && fb_ok;
}
#endif
