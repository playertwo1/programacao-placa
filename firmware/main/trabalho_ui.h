#pragma once
// Tela Início do firmware Trabalho (Orbit): só mostra contagens e horários do orbit.summary v1.
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

void trabalho_ui_open(void);
void trabalho_ui_close(void);
void trabalho_ui_ocultar(bool ocultar);
bool trabalho_ui_is_open(void);
void trabalho_ui_teste(int passo);  // só simulador
void trabalho_ui_rolar(int dy);  // só simulador: rola a lista ou o texto aberto
void trabalho_ui_ir(int pagina);  // 0 Hoje · 1 Mensagens · 2 Meu Dia · 3 Agenda · 4 Revisar · 5 Alarmes · 6 Radar

#ifdef __cplusplus
}
#endif
