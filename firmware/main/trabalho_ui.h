#pragma once
// Tela Início do firmware Trabalho (Orbit): só mostra contagens e horários do orbit.summary v1.
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

void trabalho_ui_open(void);
void trabalho_ui_close(void);
bool trabalho_ui_is_open(void);

#ifdef __cplusplus
}
#endif
