#pragma once
// Casa Viva (H2/H3): tela do firmware Programação com os três moradores (Claude, Codex, Antigravity)
// e artes convertidas do agent-habitat (docs/DESIGN.md).
#include <stdbool.h>
#include <stdint.h>
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

void casa_ui_open(void);
void casa_ui_close(void);
bool casa_ui_is_open(void);
int casa_ui_cena(void);  // 0..7 da cena atual (harness e simulador)

// Monta a Casa Viva dentro da tela inicial do produto Programação (NAV_DESCANSO).
void casa_ui_embutir(lv_obj_t *pai);
void casa_ui_tick(void);
void casa_ui_definir_intervalo(int ms);  // intervalo mínimo entre quadros animados
bool casa_ui_atencao_ativa(void);
void casa_ui_tocar_morador(int i);
void casa_ui_tocar_janela(void);
void casa_ui_medir_fps(uint32_t *fps_x10, uint32_t *diram_livre, uint32_t *psram_livre);

// Seletor visual deslizável de Habitat (temas) e Habitantes (modelos por agente).
void casa_ui_galeria_abrir(void);
void casa_ui_galeria_fechar(void);
bool casa_ui_galeria_aberta(void);

#ifdef __cplusplus
}
#endif
