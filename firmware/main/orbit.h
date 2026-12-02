#pragma once
// Resumo do Orbit para a placa (contrato orbit.summary v1.1:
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
    int espera_max_min;                // v1.1 oldestWaitingMin (AUSENTE também quando não há conversa esperando)
    int espera_ate1h, espera_1a4h, espera_mais4h;  // v1.1 faixas; somam sem_resposta
    int rascunhos;                     // drafts.awaitingApproval
    int radar_critico, radar_atencao, radar_observar;
    time_t prox_compromisso;           // 0 = nenhum; ver prox_compromisso_ok
    int automacoes_falhas, envios_falhas;
    bool prox_retorno_ok;              // false = não informado ("Indisponível")
    bool prox_compromisso_ok;
    time_t gerado;                     // generatedAt do Orbit
} orbit_resumo_t;

typedef enum { ORBIT_NUNCA, ORBIT_ATUAL, ORBIT_DESATUALIZADO } orbit_estado_t;

// ISO 8601 UTC "AAAA-MM-DDTHH:MM:SSZ" -> time_t (usado também pelo habitat.c).
bool orbit_horario_z(const char *s, time_t *saida);

// Valida e lê o JSON do contrato. Recusa o payload inteiro com qualquer campo fora da lista.
bool orbit_ler(const char *json, orbit_resumo_t *saida);

// Último resumo válido. recebido_em é a hora local do recebimento (para "Desatualizado às").
orbit_estado_t orbit_obter(orbit_resumo_t *saida, time_t *recebido_em);

// Guarda um resumo como se tivesse chegado agora (simulador, harness, testes).
bool orbit_injetar(const char *json);
// Esquece o resumo (teste do estado "Indisponível").
void orbit_esquecer(void);

// ---- Tarefas do Meu Dia (orbit.tasks v1, docs/roadmap/dois-firmwares/contratos/ORBIT-TASKS-v1.md) ----
// Só tarefas sem cliente trazem título; as ligadas a cliente chegam como contagem.
#define ORBIT_TAREFAS_MAX 12
typedef struct {
    uint32_t id;
    char titulo[64];
    char hora[6];     // "HH:MM" ou vazio
    char alarme[6];   // "HH:MM" ou vazio
    bool atrasada, feita;
} orbit_tarefa_t;
typedef struct {
    int n;
    int com_cliente;  // tarefas abertas ligadas a cliente (só contagem)
    orbit_tarefa_t t[ORBIT_TAREFAS_MAX];
} orbit_tarefas_t;

bool orbit_tarefas_ler(const char *json, orbit_tarefas_t *saida);
orbit_estado_t orbit_tarefas_obter(orbit_tarefas_t *saida, time_t *recebido_em);
bool orbit_tarefas_injetar(const char *json);
// Conclui/adia no Orbit (rede em tarefa própria). A lista local muda já, o Orbit confirma na próxima consulta.
void orbit_tarefa_concluir(uint32_t id);
void orbit_tarefa_adiar(uint32_t id, bool amanha, const char *hhmm);
// Endereço base do Orbit na rede local (ex.: http://192.168.1.10:8790).
void orbit_obter_url(char *saida, size_t n);

// Tarefa que consulta o Orbit pela rede local. URL e chave vêm da NVS (ns "orbit": url, key) ou
// do menuconfig; sem URL fica parada.
void orbit_iniciar(void);
void orbit_definir_acesso(const char *url, const char *chave);

#ifdef __cplusplus
}
#endif
