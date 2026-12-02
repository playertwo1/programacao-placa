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

// ---- Tarefas do Meu Dia (orbit.tasks v1 e v2, docs/roadmap/dois-firmwares/contratos/ORBIT-TASKS-v1.md) ----
// v1: só tarefas sem cliente trazem título. v2 (decisão D73 do Orbit, 02/12/2026): todas as tarefas, com o
// nome do cliente quando houver, em páginas de até 20. A estrutura é grande: aloque com orbit_tarefas_novo().
#define ORBIT_TAREFAS_MAX 40
typedef struct {
    uint32_t id;
    char titulo[72];
    char cliente[32]; // vazio = tarefa própria
    char hora[6];     // "HH:MM" ou vazio
    char alarme[6];   // "HH:MM" ou vazio
    bool atrasada, feita;
} orbit_tarefa_t;
typedef struct {
    int n;            // quantas estão na lista
    int total;        // quantas o Orbit tem (v2); em v1 igual a n
    int com_cliente;  // v1: tarefas abertas ligadas a cliente (só contagem)
    bool v2;
    orbit_tarefa_t t[ORBIT_TAREFAS_MAX];
} orbit_tarefas_t;

orbit_tarefas_t *orbit_tarefas_novo(void);  // zerada, em PSRAM; libere com free()
// Lê uma página (v1 ou v2). Em v2 a página precisa continuar a lista (offset == n); `tem_mais` diz se há outra.
bool orbit_tarefas_ler_pagina(const char *json, orbit_tarefas_t *acc, bool *tem_mais);
// Lê um payload isolado (zera `saida` antes).
bool orbit_tarefas_ler(const char *json, orbit_tarefas_t *saida);
orbit_estado_t orbit_tarefas_obter(orbit_tarefas_t *saida, time_t *recebido_em);
bool orbit_tarefas_injetar(const char *json);
// Conclui/adia no Orbit (rede em tarefa própria). A lista local muda já, o Orbit confirma na próxima consulta.
void orbit_tarefa_concluir(uint32_t id);
void orbit_tarefa_adiar(uint32_t id, bool amanha, const char *hhmm);
// Endereço base do Orbit na rede local (ex.: http://192.168.1.10:8790).
void orbit_obter_url(char *saida, size_t n);

// Muda a cada leitura nova ou mudança de estado (a tela só se reconstrói quando isto muda).
uint32_t orbit_versao(void);

// ---- Última mensagem sem resposta (orbit.message v1, D73) ----
// Só na RAM: o texto de cliente nunca vai para a flash nem para o log.
typedef struct {
    bool tem;               // false = o Orbit disse que não há conversa esperando
    int sem_resposta;
    char ref[17];           // referência opaca da conversa (16 hex), só vale para o Orbit
    char nome[100];
    char texto[600];
    int espera_min;         // minutos de espera no instante de `gerado`
    time_t gerado;
} orbit_mensagem_t;
bool orbit_mensagem_ler(const char *json, orbit_mensagem_t *saida);
orbit_estado_t orbit_mensagem_obter(orbit_mensagem_t *saida, time_t *recebido_em);
bool orbit_mensagem_injetar(const char *json);

// ---- Responder pela placa (D73, envio D74) ----
// Gera o rascunho com a IA do Orbit e, só depois de um segundo toque explícito ("Enviar a <cliente>?"),
// pede ao Orbit que aprove e ENVIE exatamente o texto mostrado (D74: "pode aprovar direto na placa").
// O corpo leva `job` e `sha` (16 hex do SHA-256 do texto na tela); o Orbit recusa se algo mudou.
typedef enum {
    ORBIT_RESP_NENHUMA,
    ORBIT_RESP_GERANDO,
    ORBIT_RESP_PRONTA,
    ORBIT_RESP_FALHOU,        // não foi possível gerar (erro em `erro`)
    ORBIT_RESP_ENVIANDO,
    ORBIT_RESP_ENVIADO,       // só com a confirmação do transporte (resposta `sent:true` do Orbit)
    ORBIT_RESP_NAO_ENVIADO,   // o Orbit disse que não saiu (um novo toque explícito pode tentar de novo)
    ORBIT_RESP_INCERTO,       // pode ter saído: nunca reenvia; ver no notebook
} orbit_resp_estado_t;
#define ORBIT_RESP_TEXTO_MAX 1536
bool orbit_resp_gerar(const char *ref);   // false se já há geração ou envio em andamento
bool orbit_resp_enviar(void);             // só vale em PRONTA ou NAO_ENVIADO; um toque repetido não faz nada
void orbit_resp_sha(const char *texto, char *sha17);  // 16 hex do SHA-256 (sha17 tem 17 bytes); testes e envio
void orbit_resp_cancelar(void);           // descarta o rascunho local (não cancela envio em andamento)
orbit_resp_estado_t orbit_resp_estado(char *erro, size_t erro_n);
size_t orbit_resp_texto(char *dst, size_t n);   // cópia do rascunho (vazia fora de PRONTA/ENVIANDO/...)

// Tarefa que consulta o Orbit pela rede local. URL e chave vêm da NVS (ns "orbit": url, key) ou
// do menuconfig; sem URL fica parada.
void orbit_iniciar(void);
void orbit_definir_acesso(const char *url, const char *chave);

#ifdef __cplusplus
}
#endif
