#pragma once
// Habitat na placa (firmware Programação): resumo habitat.summary v1 e máquina de estados da Casa Viva.
// Contrato: docs/roadmap/dois-firmwares/contratos/HABITAT-SUMMARY-v1.md. Só bits e horários: nenhum texto
// de sessão, projeto, prompt ou caminho chega à placa.
#include <stdbool.h>
#include <stdint.h>
#include <time.h>
#include "orbit.h"  // orbit_estado_t (mesmos estados: nunca, atual, desatualizado)

#ifdef __cplusplus
extern "C" {
#endif

#define HAB_AUSENTE (-1)  // não informado: a tela mostra "Indisponível", nunca "não" ou zero
#define HAB_VALIDADE_S 300

typedef enum { HAB_CLAUDE, HAB_CODEX, HAB_ANTIGRAVITY, HAB_N } hab_agente_t;

typedef struct {
    int8_t trabalhando, atencao, ganchos;  // 1, 0 ou HAB_AUSENTE
    time_t fim;                            // lastDoneAt
    bool fim_ok;
} hab_agente_resumo_t;

typedef struct {
    hab_agente_resumo_t a[HAB_N];
    time_t gerado;
} hab_resumo_t;

bool habitat_ler(const char *json, hab_resumo_t *saida);
orbit_estado_t habitat_obter(hab_resumo_t *saida, time_t *recebido_em);
bool habitat_injetar(const char *json);  // simulador, harness, testes; grava o cache-habitat
void habitat_esquecer(void);
void habitat_iniciar(void);              // carrega o cache-habitat (mostrado como desatualizado) e inicia coleta HTTP
void habitat_definir_acesso(const char *url, const char *chave);
void habitat_obter_url(char *saida, size_t n);
int habitat_obter_tema(void);
void habitat_definir_tema(int tema);
void habitat_obter_morador(int agente, char *id_out, size_t n);
void habitat_definir_morador(int agente, const char *id);

typedef struct {
    bool configurado;
    bool tem_chave;
    bool ao_vivo;
    int ultimo_http;
    time_t ultima_leitura_em;
    time_t ultima_tentativa_em;
} hab_saude_t;

void habitat_saude_obter(hab_saude_t *saida);

// ---- Casa Viva (H2.2): em casa -> saindo -> trabalhando -> comemorando -> voltando ----
typedef enum { CASA_EM_CASA, CASA_SAINDO, CASA_TRABALHANDO, CASA_COMEMORANDO, CASA_VOLTANDO } casa_fase_t;
typedef struct {
    casa_fase_t fase;
    int64_t desde_ms;
    bool janela;  // pedido de atenção: o morador aparece na janela
} casa_morador_t;

#define CASA_SAIDA_MS 1500
#define CASA_FESTA_MS 3000
#define CASA_VOLTA_MS 1500

// Avança um morador. trabalhando/atencao: 1, 0 ou HAB_AUSENTE (ausente não tira nem põe ninguém em casa).
void casa_passo(casa_morador_t *m, int trabalhando, int atencao, int64_t agora_ms);
// Cena 0..7: bit 0 Claude, bit 1 Codex, bit 2 Antigravity, ligado quando o morador está fora de casa.
int casa_cena(const casa_morador_t m[HAB_N]);
// "000".."111" (Claude, Codex, Antigravity).
void casa_cena_nome(int cena, char out[4]);

#ifdef __cplusplus
}
#endif
