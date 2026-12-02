#pragma once

#include "sdkconfig.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    HUB_BRIDGE_ALONE = 0,
    HUB_BRIDGE_LAN = 1,
} hub_bridge_mode_t;

typedef enum {
    HUB_RITMO_INDISPONIVEL,
    HUB_RITMO_APRENDENDO,
    HUB_RITMO_ATE_RESET,
    HUB_RITMO_ACABA,
} hub_ritmo_estado_t;

typedef struct {
    hub_ritmo_estado_t estado;
    double pct_no_reset;
    double fator;
    int64_t acaba_em;
    int deslocamento_min;
} hub_ritmo_t;

typedef struct {
    int claude_5h_pct;
    int claude_5h_min;
    int claude_wk_pct;
    int claude_wk_min;
    int codex_5h_pct;
    int codex_5h_min;
    int codex_wk_pct;
    int codex_wk_min;
    int ag_5h_pct;
    int ag_5h_min;
    int ag_wk_pct;
    int ag_wk_min;
    int claude_modelo_sem_pct;
    int claude_modelo_sem_min;
    char claude_modelo_sem_rotulo[24];
    hub_ritmo_t claude_ritmo;
    hub_ritmo_t codex_ritmo;
    bool claude_stale;
    bool codex_stale;
    bool ag_stale;
    bool has_data;
    bool online;
    bool via_relay;
    bool via_mqtt;
} hub_usage_t;

typedef enum {
    HUB_MQTT_STATUS, HUB_MQTT_PEDIDO, HUB_MQTT_USO, HUB_MQTT_HISTORICO,
    HUB_MQTT_TOTAL,
} hub_mqtt_topico_t;

typedef struct hub_mqtt_dados hub_mqtt_dados_t;
typedef bool (*hub_mqtt_injetar_t)(hub_mqtt_dados_t *, hub_mqtt_topico_t, const char *,
                                  int64_t, time_t, unsigned);

bool hub_mqtt_receber(hub_mqtt_dados_t *teste, hub_mqtt_topico_t topico,
                     const char *json, int64_t agora_us, time_t agora);
void hub_mqtt_invalidar(void);
#ifdef CONFIG_APP_DEV_TOOLS
unsigned hub_mqtt_testar(hub_mqtt_injetar_t injetar);
#endif

void hub_init(void);
void hub_tick_lvgl(void);

void hub_set_urls(const char *usage_url, const char *bridge_url,
                  const char *relay_url, const char *relay_key);
void hub_get_urls(char *usage_url, size_t ulen,
                  char *bridge_url, size_t blen,
                  char *relay_url, size_t rlen);

hub_bridge_mode_t hub_bridge_mode(void);
const char *hub_bridge_mode_label(void);

bool hub_bridge_ask_wav(const uint8_t *wav, int wav_len,
                        char *out_heard, size_t hl,
                        char *out_ans, size_t al);
bool hub_bridge_ask_text(const char *prompt, char *out_ans, size_t al);

bool hub_usage_snapshot(hub_usage_t *out);
time_t hub_uso_atualizado_em(void);
bool hub_agenda_idle(char *buf, size_t len);
// Eventos de hoje vindos do PC (até 6). time pode vir vazio. Copia sob lock.
typedef struct {
    char time[16];
    char title[64];
} hub_agenda_ev_t;
int hub_agenda_get(hub_agenda_ev_t *out, int max);
// Presenca do Lumen pelo topico retido sm/<sala>/presenca/lumen (LWT). mqtt_link
// chama isto a cada mudanca; o hub considera a fonte MQTT valida enquanto online.
void hub_lumen_presenca(bool online);
void hub_lumen_presenca_reset(void);  // presenca volta a desconhecida (queda do MQTT, retida vazia)
bool hub_alert_active(void);

// Para uso de V8.5 / testes: valida deteccao de comando perigoso e regra de segurar >= 2000 ms.
bool hub_command_is_dangerous(const char *tool, const char *cmd);
bool hub_approval_gate_allows(bool dangerous, int held_ms);

lv_obj_t *hub_faixa_agentes(lv_obj_t *pai, int x, int y, int largura);
bool hub_atualizar_faixa(lv_obj_t *faixa);
// Ordem: Claude, Codex e Antigravity. False quando a fonte está indisponível.
bool hub_contar_trabalhando(unsigned contagem[3]);
#ifdef CONFIG_APP_DEV_TOOLS
void hub_preview_agentes(unsigned quantidade);
void hub_preview_agente(unsigned agente, const char *modelo, const char *esforco);
#endif
void hub_jobs_fechar(void);

void hub_usage_ui_open(void);
#ifdef CONFIG_APP_DEV_TOOLS
bool hub_usage_ui_preview_ritmo(void);
#endif
#ifdef CONFIG_APP_DEV_TOOLS
bool hub_history_preview(void);
#endif
void hub_usage_ui_close(void);
bool hub_usage_ui_is_open(void);

void hub_agentes_ui_open(void);
void hub_agentes_ui_open_filtrado(int provedor);
void hub_agentes_ui_close(void);
void hub_agente_encerrar_ao_vivo(const char *session_id, uint8_t provedor, uint8_t resultado, const char *projeto);
bool hub_animacao_ativa(void);
void hub_pedido_abrir(void);
void hub_needs_you_habitat(int provedor);

void hub_agent_ui_close(void);
bool hub_agent_ui_is_open(void);
#ifdef CONFIG_APP_DEV_TOOLS
void hub_needs_you_preview(unsigned modo);
#endif
bool hub_pedido_pendente(void);
void hub_panico(void);
#ifdef CONFIG_APP_DEV_TOOLS
void hub_agent_ui_preview(bool approval, bool dangerous);
#endif

void hub_pair_ui_open(void);
void hub_pair_ui_close(void);
bool hub_pair_ui_is_open(void);

#ifdef CONFIG_APP_DEV_TOOLS
bool hub_run_self_test(char *report, size_t len);
#endif

#ifdef __cplusplus
}
#endif
