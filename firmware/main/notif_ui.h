#pragma once
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Pode ser chamada de qualquer task. Guarda o texto sob mutex e sinaliza a UI.
// Apps fora da lista permitida são ignorados (retorna sem fazer nada).
void notif_ui_post(const char *app, const char *title, const char *body, bool silent);

// Chamar do loop LVGL (refresh_ui): abre o popup se houver notificação pendente.
void notif_ui_tick_lvgl(void);

bool notif_ui_is_open(void);
void notif_ui_close(void);
void notif_ui_set_preview(void);

#ifdef __cplusplus
}
#endif
