#pragma once
// Agenda v2 (docs/design/referencias/v2/agenda/). Pagina da faixa.
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
void agenda_ui_open(void);
void agenda_ui_close(void);
bool agenda_ui_is_open(void);
#ifdef __cplusplus
}
#endif
