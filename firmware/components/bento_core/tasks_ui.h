#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TASK_PUBLISHED (1u << 1)  // ja publicada/recebida uma vez (persistido)
#define TASK_SYNC_MQTT (1u << 0)  // publicada/recebida pelo broker; zerado = pendente de envio

// Tipos de recorrência de tarefas
typedef enum {
    TASK_REC_NONE = 0,
    TASK_REC_DAILY,
    TASK_REC_WEEKDAYS,
    TASK_REC_WEEKENDS,
    TASK_REC_WEEKLY,
    TASK_REC_MONTHLY,
} task_repeat_t;

void tasks_init(void);
int tasks_pending_count(void);
int tasks_total_count(void);
bool tasks_add(const char *title);
bool tasks_add_timed(const char *title, int64_t due_ts);
bool tasks_add_full(const char *title, const char *desc, int64_t due_ts, bool reminder, task_repeat_t rep);
bool tasks_complete_match(const char *query, char *matched_title, size_t len);
bool tasks_poll_due(int64_t now_ts, uint32_t *out_id, char *out_title, size_t len,
                    int64_t *out_due_ts, bool *out_missed);
// Consulta só de leitura (não marca aviso): tarefas pendentes com dia/hora em [from_ts, to_ts].
typedef struct {
    uint32_t id;
    char title[64];
    int64_t due_ts;
    bool reminder;
} task_brief_t;
int tasks_list_due(int64_t from_ts, int64_t to_ts, task_brief_t *out, int max);
bool tasks_snooze(uint32_t id, int snooze_sec);
bool tasks_dismiss(uint32_t id);
bool tasks_complete_id(uint32_t id);
bool tasks_reopen_id(uint32_t id);
bool tasks_update(uint32_t id, const char *title, const char *desc, int64_t due_ts, bool reminder, task_repeat_t rep);

// Aplica mudanca vinda do broker so se updated_at > o local (empate = local). true se aplicou.
// Com edição local pendente, a reentrega da última versão sincronizada é ignorada; só uma versão
// remota diferente dessa base marca conflito (mantém a versão remota mais recente).
// desc NULL, reminder -1 ou rep -1 = campo ausente no payload: mantém o valor local (em tarefa nova: padrão).
bool tasks_upsert_remote_full(const char *uid, const char *title, const char *desc, bool done,
                              int64_t due_ts, int reminder, int rep, int64_t updated_at, bool has_conflict);
bool tasks_delete_remote(const char *uid);  // apaga sem tombstone (veio do broker)

// Proxima tarefa pendente de envio como SyncEnvelope v1 (ja marcada como enviada; em falha, tasks_mark_unsynced).
bool tasks_pop_unsynced_json(char *uid, size_t ulen, char *json, size_t jlen);
void tasks_mark_unsynced(const char *uid);
int tasks_unsynced_count(bool mark_all);  // mark_all = true zera as marcas (reenvio completo)
bool tasks_peek_tombstone(char *uid, size_t len);  // proximo uid apagado ainda nao avisado
void tasks_tombstone_done(const char *uid);  // tira esse uid da lista e salva (apos publicar a retida vazia)
void tasks_mark_seen(const char *uid);
void tasks_mark_published(const char *uid);
void tasks_clear_seen(void);
int tasks_prune_unseen(void);
int tasks_tombstone_count(void);
void tasks_format_for_prompt(char *buf, size_t len);
int tasks_dump_lines(char *buf, size_t len);
void tasks_clear_all(void);
bool tasks_delete_id(uint32_t id);  // apaga uma tarefa criando a lapide (UI de Tarefas)

void tasks_ui_open(void);
void tasks_ui_close(void);
bool tasks_ui_is_open(void);
void tasks_ui_refresh_if_dirty(void);
void tasks_preparar_reinicio(void);
