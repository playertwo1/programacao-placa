#pragma once

#include <stdbool.h>
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

#define COL_BG       0x000000
#ifdef CONFIG_APP_PROGRAMACAO
// Tokens do docs/DESIGN.md do agent-habitat (Cozy Cottage Edition)
#define COL_SURFACE  0x24232A
#define COL_IVORY    0xF6EADB
#define COL_MUTED    0xAAA6A0
#define COL_DIVIDER  0x302638
#define COL_AMBER    0xFFC45C
#else
#define COL_SURFACE  0x1C1B19
#define COL_IVORY    0xF3EEE6
#define COL_MUTED    0xAAA6A0
#define COL_DIVIDER  0x33312E
#define COL_AMBER    0xE99A3D
#endif
#define COL_CODEX    0xBF9AFF
#define COL_RED      0xFA494F
#define COL_ANTIGRAVITY 0xAAA6A0

lv_obj_t *ui_label(lv_obj_t *pai, const lv_font_t *fonte, uint32_t cor, const char *texto);
lv_obj_t *ui_panel_fullscreen(lv_obj_t *pai);
void ui_divider(lv_obj_t *pai, int x, int y, int largura);
lv_obj_t *ui_button(lv_obj_t *pai, int largura, int altura, int raio,
                    uint32_t fundo, uint32_t borda, int espessura,
                    const lv_font_t *fonte, uint32_t cor, const char *texto,
                    lv_event_cb_t evento, void *dados);
lv_obj_t *ui_back_button(lv_obj_t *pai);
lv_obj_t *ui_header(lv_obj_t *pai, const char *titulo, const char *subtitulo,
                    uint32_t cor_subtitulo, bool com_voltar);
void ui_close_all_overlays(void);

#ifdef __cplusplus
}
#endif
