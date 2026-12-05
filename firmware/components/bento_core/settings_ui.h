#pragma once
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    SETTINGS_CHARGER_RIGHT = 0, // 'à direita' (padrão)
    SETTINGS_CHARGER_BOTTOM = 1, // 'embaixo'
    SETTINGS_CHARGER_LEFT = 2, // 'à esquerda'
    SETTINGS_CHARGER_TOP = 3, // 'em cima'
    SETTINGS_CHARGER_POS_COUNT
} settings_charger_pos_t;

void settings_ui_init(void);
void settings_ui_open(void);
void settings_ui_close(void);
void settings_conexoes_open(void);
bool settings_ui_is_open(void);
int settings_get_brightness(void);

// Posição do carregador e orientação
settings_charger_pos_t settings_get_charger_pos(void);
void settings_set_charger_pos(settings_charger_pos_t pos);
void settings_apply_rotation(void);

// Estado do toque para diagnostico (harness "!toque").
void settings_touch_diag(char *out, size_t n);
void settings_touch_raw(char *out, size_t n, int acao);

#ifdef __cplusplus
}
#endif
