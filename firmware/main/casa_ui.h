#pragma once
// Casa Viva (H2): tela do firmware Programação com os três moradores (Claude, Codex, Antigravity).
// Desenhada com formas simples; as artes dos moradores (D6) entram na conversão do H2.1.
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

void casa_ui_open(void);
void casa_ui_close(void);
bool casa_ui_is_open(void);
int casa_ui_cena(void);  // 0..7 da cena atual (harness e simulador)

#ifdef __cplusplus
}
#endif
