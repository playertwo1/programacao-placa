#pragma once
// Resumo do Orbit para a placa (contrato orbit.summary v1:
// docs/roadmap/dois-firmwares/contratos/ORBIT-SUMMARY-v1.md). Só contagens e horários.
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ORBIT_AUSENTE (-1)        // campo que o Orbit não calculou: a tela mostra "Indisponível", nunca zero
#define ORBIT_VALIDADE_S 300      // passado isso, "Desatualizado às HH:MM"

typedef struct {
    int pend_hoje, atrasados;          // followups
    time_t prox_retorno;               // 0 = sem retorno com hora; ver prox_retorno_ok
    int sem_resposta;                  // conversations.awaitingReply
    int rascunhos;                     // drafts.awaitingApproval
    int radar_critico, radar_atencao, radar_observar;
    time_t prox_compromisso;           // 0 = nenhum; ver prox_compromisso_ok
    int automacoes_falhas, envios_falhas;
    bool prox_retorno_ok;              // false = não informado ("Indisponível")
    bool prox_compromisso_ok;
    time_t gerado;                     // generatedAt do Orbit
} orbit_resumo_t;

typedef enum { ORBIT_NUNCA, ORBIT_ATUAL, ORBIT_DESATUALIZADO } orbit_estado_t;

// Valida e lê o JSON do contrato. Recusa o payload inteiro com qualquer campo fora da lista.
bool orbit_ler(const char *json, orbit_resumo_t *saida);

// Último resumo válido. recebido_em é a hora local do recebimento (para "Desatualizado às").
orbit_estado_t orbit_obter(orbit_resumo_t *saida, time_t *recebido_em);

// Guarda um resumo como se tivesse chegado agora (simulador, harness, testes).
bool orbit_injetar(const char *json);
// Esquece o resumo (teste do estado "Indisponível").
void orbit_esquecer(void);

// Tarefa que consulta o Orbit pela rede local. URL e chave vêm da NVS (ns "orbit": url, key) ou
// do menuconfig; sem URL fica parada.
void orbit_iniciar(void);
void orbit_definir_acesso(const char *url, const char *chave);

#ifdef __cplusplus
}
#endif
