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
// Conclui/adia/cria no Orbit (rede em tarefa própria).
// O resultado é da última ação (concluir/adiar) no Orbit; no máximo uma requisição de edição em voo.
typedef enum {
    ORBIT_TAREFA_SEM_ACAO, ORBIT_TAREFA_ENVIANDO, ORBIT_TAREFA_CONFIRMADA,
    ORBIT_TAREFA_NAO_CONFIRMADA
} orbit_tarefa_envio_t;
orbit_tarefa_envio_t orbit_tarefa_envio(void);
// Concluir/adia só mudam a lista local após HTTP 200 ou 201; timeout não comprova que o Orbit não gravou.
void orbit_tarefa_concluir(uint32_t id);
void orbit_tarefa_adiar(uint32_t id, bool amanha, const char *hhmm);
void orbit_tarefa_criar(const char *titulo, const char *hora_hhmm, bool amanha, const char *alarme_hhmm);
// Endereço base do Orbit na rede local (ex.: http://192.168.1.10:8790).
void orbit_obter_url(char *saida, size_t n);

// ---- Agenda (orbit.agenda v1/v2, docs/roadmap/dois-firmwares/contratos/ORBIT-AGENDA-v1.md) ----
// A placa pede v2: hoje + retornos atrasados + próximos 7 dias (`em`/`atrasado`). Só os de hoje
// viram alarme e entram no "próximo" da página Hoje.
#define ORBIT_AGENDA_MAX 20
typedef enum {
    ORBIT_AGENDA_CALENDAR = 0,
    ORBIT_AGENDA_FOLLOWUP = 1,
} orbit_agenda_tipo_t;
typedef struct {
    orbit_agenda_tipo_t tipo;
    uint32_t id_tarefa; // >0 quando followup no Orbit
    char id_cal[98];    // Google Calendar eventId quando calendar
    char titulo[72];
    char cliente[32];   // vazio quando não é follow-up de cliente
    char hora[6];       // "HH:MM" ou vazio
    char alarme[6];     // "HH:MM" ou vazio
    char em[11];        // v2: "AAAA-MM-DD" quando não é hoje (atrasado ou próximos dias); vazio = hoje
    bool atrasado;      // v2: data anterior a hoje
    bool dia_todo;
} orbit_agenda_item_t;
typedef struct {
    int n;
    int total;
    bool calendario_ok;
    bool truncada;
    char dia[11];     // "AAAA-MM-DD"
    orbit_agenda_item_t itens[ORBIT_AGENDA_MAX];
} orbit_agenda_t;

orbit_agenda_t *orbit_agenda_novo(void);  // zerada, em PSRAM; libere com free()
bool orbit_agenda_ler(const char *json, orbit_agenda_t *saida);
orbit_estado_t orbit_agenda_obter(orbit_agenda_t *saida, time_t *recebido_em);
bool orbit_agenda_injetar(const char *json);
bool orbit_agenda_primeiro(orbit_agenda_item_t *saida, bool *cal_ok, int *total, time_t now);
// Ações sobre um item da agenda (follow-up ou evento do Google Agenda): atualiza local e envia ao Orbit.
void orbit_agenda_concluir_item(const orbit_agenda_item_t *item);
void orbit_agenda_adiar_item(const orbit_agenda_item_t *item, bool amanha, const char *hhmm);
void orbit_agenda_editar_item(const orbit_agenda_item_t *item, const char *titulo, const char *hora_hhmm,
                              bool alterar_hora, bool mover_amanha, const char *alarme_hhmm, bool alterar_alarme);

// ---- Revisar: sugestões da IA (orbit.review v1, docs/roadmap/dois-firmwares/contratos/ORBIT-REVIEW-v1.md) ----
// Só na RAM (nome de cliente e texto de sugestão nunca vão para a flash).
#define ORBIT_REVISAO_MAX 24
typedef enum { ORBIT_REV_AGENDA = 0, ORBIT_REV_OPORTUNIDADE = 1, ORBIT_REV_OUTRO = 2 } orbit_rev_grupo_t;
typedef struct {
    char fonte[20];      // "suggestion", "fact_suggestion", ...
    uint32_t id;
    orbit_rev_grupo_t grupo;
    char categoria[12];  // agenda, opportunity, fact, relation, summary, obsidian, note, client (cor do tipo)
    char rotulo[24];     // "Retorno", "Oportunidade", ...
    char rotulo_aprovar[24];  // texto do botão principal ("Agendar", "Criar oport.", ...); vazio = "Aprovar"
    char titulo[100];
    char cliente[36];
    char detalhe[124];
    char prazo[11];      // retorno: data sugerida pela IA (vazio = a placa pergunta "Para quando?")
    int confianca;       // 0..100, -1 = sem
    bool pode_aprovar, pode_rejeitar;
} orbit_rev_item_t;
typedef struct {
    int n, total;
    int qtd[3];          // pendentes por grupo no Orbit
    orbit_rev_item_t itens[ORBIT_REVISAO_MAX];
} orbit_revisao_t;
typedef enum { ORBIT_REV_APROVAR, ORBIT_REV_REJEITAR, ORBIT_REV_DEPOIS } orbit_rev_acao_t;

orbit_revisao_t *orbit_revisao_novo(void);  // zerada, em PSRAM; libere com free()
bool orbit_revisao_ler(const char *json, orbit_revisao_t *saida);
orbit_estado_t orbit_revisao_obter(orbit_revisao_t *saida, time_t *recebido_em);
bool orbit_revisao_injetar(const char *json);
// Tira o item da lista local já e envia a decisão. `prazo` ("AAAA-MM-DD") só vale para aprovar retorno.
void orbit_revisao_decidir(const char *fonte, uint32_t id, orbit_rev_acao_t acao, const char *prazo);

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
#define ORBIT_MSG_FILA_MAX 8
int orbit_mensagens_qtd(void);
orbit_estado_t orbit_mensagem_obter_idx(int idx, orbit_mensagem_t *saida, time_t *recebido_em);
bool orbit_mensagens_injetar(const char *json);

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
#define ORBIT_RESP_OPCOES_MAX 3
#define ORBIT_RESP_TITULO_MAX 36
bool orbit_resp_gerar(const char *ref);   // false se já há geração ou envio em andamento
bool orbit_resp_enviar(void);             // só vale em PRONTA ou NAO_ENVIADO; um toque repetido não faz nada
void orbit_resp_sha(const char *texto, char *sha17);  // 16 hex do SHA-256 (sha17 tem 17 bytes); testes e envio
void orbit_resp_cancelar(void);           // descarta o rascunho local (não cancela envio em andamento)
orbit_resp_estado_t orbit_resp_estado(char *erro, size_t erro_n);
size_t orbit_resp_texto(char *dst, size_t n);   // cópia do rascunho selecionado (vazia fora de PRONTA/ENVIANDO/...)
int orbit_resp_opcoes_qtd(void);
int orbit_resp_selecionada(void);
size_t orbit_resp_opcao(int idx, char *titulo, size_t nt, char *texto, size_t nx);
bool orbit_resp_selecionar(int idx);

// ---- Histórico da conversa aberta (sob demanda ao tocar "Ver anteriores") ----
typedef enum {
    ORBIT_HIST_NENHUMA,
    ORBIT_HIST_CARREGANDO,
    ORBIT_HIST_PRONTA,
    ORBIT_HIST_FALHOU,
} orbit_hist_estado_t;
#define ORBIT_HIST_TEXTO_MAX 4096
bool orbit_msg_hist_carregar(const char *ref);
void orbit_msg_hist_limpar(void);
orbit_hist_estado_t orbit_msg_hist_estado(int *qtd);
size_t orbit_msg_hist_texto(char *dst, size_t n);

// Tarefa que consulta o Orbit pela rede local. URL e chave vêm da NVS (ns "orbit": url, key) ou
// do menuconfig; sem URL fica parada.
void orbit_iniciar(void);
void orbit_sincronizar_agora(void);
void orbit_definir_acesso(const char *url, const char *chave);
#define ORBIT_PERFIS_REDE 2
bool orbit_definir_perfil_rede(unsigned slot, const char *ssid, const char *url);
void orbit_obter_perfil_rede(unsigned slot, char *ssid, size_t ns, char *url, size_t nu);

// Diagnóstico da conexão com o Orbit para Configurações -> Conexões e toast de ações.
typedef struct {
    bool configurado;
    bool conectado_wifi;
    int ultimo_http;
    time_t atualizado_em;
    char ssid[33];
    char url[160];
} orbit_saude_t;
void orbit_saude_obter(orbit_saude_t *saida);
bool orbit_acao_erro(char *dst, size_t n);

#ifdef __cplusplus
}
#endif
