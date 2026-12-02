#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

// Modos de visualizacao da Agenda
typedef enum {
    AGENDA_VIEW_HOJE = 0,
    AGENDA_VIEW_7DIAS,
    AGENDA_VIEW_MES,
    AGENDA_VIEW_ATRASADOS,
    AGENDA_VIEW_TOTAL,
} agenda_view_mode_t;

// Tipos de escopo para alteracao/exclusao de serie recorrente
typedef enum {
    AGENDA_SERIE_SO_ESTE = 0,
    AGENDA_SERIE_ESTE_E_PROXIMOS,
    AGENDA_SERIE_TODA_SERIE,
} agenda_serie_scope_t;

// Tipos de itens exibidos na agenda
typedef enum {
    AGENDA_ITEM_EVENTO = 0,
    AGENDA_ITEM_TAREFA,
    AGENDA_ITEM_LEMBRETE,
} agenda_item_type_t;

// Preferencias da Agenda (persistidas em JSON via persist.h ou NVS)
typedef struct {
    char default_cal_id[32];   // calendario padrao para criacao
    char visible_cals[128];    // lista de IDs visiveis separados por virgula
    agenda_view_mode_t initial_view;
    int first_day_of_week;     // 0 = Domingo, 1 = Segunda-feira
    bool show_tasks_and_reminders;
    int default_lead_time_min; // -1 = desligado, 0 = na hora (padrao), >0 minutos
} agenda_prefs_t;

#define AGENDA_EXDATE_MAX 16
#define AGENDA_LEAD_KEEP  (-1000)  // lead_time_min ausente no payload: mantem o valor local

// Estrutura de dados de um Evento
typedef struct {
    char uid[40];
    char cal_id[32];
    char title[64];
    char desc[128];
    int64_t start_ts;          // timestamp de inicio (primeira ocorrencia, se recorrente)
    int64_t end_ts;            // timestamp de fim
    int lead_time_min;         // antecedencia de aviso (-1 = off, 0 = na hora)
    char recurrence[32];       // "", "daily", "weekdays", "weekly", "monthly", "yearly" (ou RRULE FREQ=...)
    int64_t recurrence_id;     // se for uma instancia especifica de serie
    int64_t until_ts;          // fim da serie (0 = sem fim)
    int64_t exdates[AGENDA_EXDATE_MAX]; // inicios de ocorrencias excluidas
    uint8_t exdate_count;
    int64_t updated_at;
    int64_t synced_at;         // updated_at da ultima versao sincronizada (base para conflito)
    int64_t notified_occ;      // inicio da ultima ocorrencia que ja avisou
    bool has_conflict;         // se esta em conflito com versao remota
    char remote_conflict_json[768]; // versao concorrente para revisao
    uint8_t sync_flags;        // 1=sincronizado, 0=pendente
} agenda_event_t;

// Ciclo de vida da UI de Agenda
void agenda_ui_init(void);
void agenda_ui_open(void);
void agenda_ui_close(void);
bool agenda_ui_is_open(void);
void agenda_ui_refresh_if_dirty(void);

// Preferencias de Agenda (expostas para settings_ui)
void agenda_prefs_get(agenda_prefs_t *out);
void agenda_prefs_set(const agenda_prefs_t *in);

// Operacoes CRUD de eventos no Bento (com suporte a offline e recorrencia).
// occ_ts e o inicio da ocorrencia escolhida (usado nos escopos "so este" e "este e os proximos").
bool agenda_event_create(const char *title, int64_t start_ts, int64_t end_ts, int lead_time_min, const char *cal_id, const char *recurrence);
bool agenda_event_edit(const char *uid, int64_t occ_ts, const char *new_title, int64_t new_start, int64_t new_end, int lead_time_min, agenda_serie_scope_t scope);
bool agenda_event_delete(const char *uid, int64_t occ_ts, agenda_serie_scope_t scope);

// Proximo aviso de evento vencido (uma vez por ocorrencia). Chamado pela tarefa da UI.
bool agenda_poll_due(int64_t now_ts, char *title, size_t len, int64_t *occ_ts);

// Resolucao de conflito no Bento (qual versao manter: true=versao do Bento, false=versao externa)
bool agenda_conflict_resolve(const char *uid, bool keep_local);

// Integracao de sincronizacao (usado pelo mqtt_link / broker)
bool agenda_upsert_remote(const char *uid, const char *title, const char *desc, int64_t start_ts, int64_t end_ts,
                          int lead_time_min, const char *cal_id, const char *recurrence, int64_t until_ts,
                          const int64_t *exdates, int exdate_count, int64_t updated_at);
bool agenda_delete_remote(const char *uid);
bool agenda_record_conflict(const char *uid, const char *remote_json, int64_t updated_at);

// Fila offline para envio idempotente via MQTT
bool agenda_pop_unsynced_json(char *uid, size_t ulen, char *json, size_t jlen);
void agenda_mark_unsynced(const char *uid);
void agenda_mark_published(const char *uid);
bool agenda_peek_tombstone(char *uid, size_t len);
void agenda_tombstone_done(const char *uid);
int agenda_unsynced_count(bool mark_all);

#ifdef __cplusplus
}
#endif
