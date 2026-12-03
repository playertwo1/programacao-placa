#pragma once
// Compositor 480x288 (1.5x nearest-neighbor sobre 320x192) para os 4 temas e 3 moradores
// convertidos de agent-habitat/assets (docs/DESIGN.md). Tudo alocado em PSRAM.
#include <stdbool.h>
#include <stdint.h>
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CASA_FB_W 480
#define CASA_FB_H 288

typedef struct {
    bool visivel;
    bool estacao_ativa;
    bool comemorando;
    bool atencao;
    uint8_t clip;       // CASA_CLIP_*
    int16_t ator;       // índice em casa_artes_atores_total() (< 0 usa padrão i)
    int16_t x_1x;       // pivô de pé no espaço 320x192
    int16_t y_1x;
    int16_t dy_pulo_1x; // pulo de celebração (negativo sobe)
    uint16_t comemorando_ms;
    uint8_t ajudantes;  // 0..3
} casa_artes_morador_t;

typedef struct {
    int tema;           // 0..3
    bool noite;
    bool luz_acesa;
    bool fumaca;
    int porta;          // 0=fechada, 1=abrindo, 2=aberta, 3=fechando
    int dia_yday;
    casa_artes_morador_t mor[3];
} casa_artes_estado_t;

const lv_image_dsc_t *casa_artes_dsc(void);
bool casa_artes_desenhar(const casa_artes_estado_t *est, int64_t agora_ms);
void casa_artes_liberar(void);
const char *casa_artes_tema_nome(int tema);
void casa_artes_estacao_pos(int tema, int i, int16_t *ax_1x, int16_t *ay_1x);
void casa_artes_porta_pos(int tema, int16_t *dx_1x, int16_t *dy_1x);
void casa_artes_recarregar_sd(void);
int casa_artes_atores_total(void);
int casa_artes_ator_por_id(const char *id);
const char *casa_artes_ator_id(int idx);
const char *casa_artes_ator_nome(int idx);
bool casa_artes_ator_no_sd(int idx);

#ifdef __cplusplus
}
#endif
