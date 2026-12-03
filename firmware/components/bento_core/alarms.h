#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

// Modos de repetição de alarmes
typedef enum {
    ALARM_REP_ONCE = 0,         // Uma vez
    ALARM_REP_DAILY,            // Todos os dias
    ALARM_REP_WEEKDAYS,         // Dias úteis (Seg a Sex)
    ALARM_REP_WEEKENDS,         // Fins de semana (Sáb e Dom)
    ALARM_REP_CUSTOM_DAYS,      // Dias da semana escolhidos (máscara de bits: bit 0=Dom..bit 6=Sáb)
    ALARM_REP_WEEKLY_DAY,       // Semanal em um dia específico (segunda, terça, etc.)
    ALARM_REP_MONTHLY_DAY,      // Mensal por dia do mês (ex.: todo dia 15, ou dia 31 tocando no último dia do mês)
    ALARM_REP_MONTHLY_POS,      // Mensal por posição na semana (ex.: 1ª segunda, última sexta)
} alarm_repeat_mode_t;

void alarms_init(void);
bool alarms_add(int hour, int min, uint8_t days_mask, const char *label);
bool alarms_add_full(int hour, int min, alarm_repeat_mode_t mode, uint8_t days_mask,
                     uint8_t month_day, int8_t pos_week, uint8_t pos_wday, const char *label);
bool alarms_update(uint32_t id, int hour, int min, alarm_repeat_mode_t mode, uint8_t days_mask,
                   uint8_t month_day, int8_t pos_week, uint8_t pos_wday, const char *label);
bool alarms_set_enabled(uint32_t id, bool enabled);
bool alarms_toggle_enabled(uint32_t id);
bool alarms_remove_match(const char *query);
int alarms_count(void);
void alarms_format_for_prompt(char *buf, size_t len);
int alarms_dump_lines(char *buf, size_t len);
void alarms_clear_all(void);

// Polling de alarmes disparados
bool alarms_poll_due(time_t now, uint32_t *out_id, char *out_label, size_t len,
                     char *out_repeat, size_t rep_len);
bool alarms_complete_id(uint32_t id);

// Próximo alarme ativo depois de `now` (olha até 32 dias à frente, conta adiados). false se não houver.
bool alarms_next(time_t now, time_t *when, char *label, size_t len);

// Até `max` próximos alarmes ativos, do mais cedo ao mais tarde (conta adiados). Devolve quantos.
typedef struct { time_t quando; char rotulo[64]; } alarm_proximo_t;
int alarms_proximos(time_t now, alarm_proximo_t *out, int max);

// Snooze (adiar) e configurações
bool alarms_snooze_occurrence(uint32_t id, bool *out_limit_reached);
int alarms_get_snooze_duration_sec(void);
void alarms_set_snooze_duration_sec(int sec);

// Ocorrência que passou com o Bento desligado. Devolve cada uma uma única vez (depois de a hora estar
// válida), com o id do alarme, o rótulo e o horário (s Unix) da ocorrência perdida.
bool alarms_take_missed(uint32_t *out_id, char *out_label, size_t len, int64_t *out_when_ts);

// Sincroniza alarmes vindos do Orbit (Meu Dia / Agenda), sem apagar alarmes locais do usuário.
typedef struct {
    uint32_t orbit_id;
    int hour;
    int min;
    char label[64];
} alarm_orbit_entry_t;
void alarms_sync_orbit(const alarm_orbit_entry_t *entries, int count, time_t now);
uint32_t alarms_versao(void);

// F1.3 / F4.2 / F4.3: prontidão do agendador, bloqueio antes de reiniciar e flush síncrono.
bool alarms_pronto(void);
bool alarms_tem_em_breve(time_t now, int margem_seg);
void alarms_preparar_reinicio(void);

void alarms_ui_open(void);
void alarms_ui_close(void);
bool alarms_ui_is_open(void);
