#pragma once
// Gerado por tools/habitat_assets/converter.py a partir de agent-habitat/assets (D6).
#include <stdint.h>

#define CASA_TEMAS_N 4
#define CASA_ATORES_N 8
#define CASA_CLIP_WALK 0
#define CASA_CLIP_WORK 1
#define CASA_CLIP_WORK2 2
#define CASA_CLIP_DONE 3
#define CASA_CLIP_ATTN 4
#define CASA_CLIP_IDLE 5
#define CASA_CLIPS_N 6
#define CASA_CLIP_MAX_FRAMES 6

typedef struct {
    uint16_t bx, by, w, h;
    uint16_t n_pal;
    uint32_t pal_off;
    uint32_t data_off;
    uint32_t data_len;
    uint32_t raw_len;
} casa_sprite_t;

typedef struct {
    int16_t ax, ay;
    int16_t px, py;
    uint16_t prop_spr;
} casa_estacao_t;

typedef struct {
    uint16_t spr;
    int16_t x, y;
} casa_jardim_item_t;

typedef struct {
    const char *nome;
    uint16_t shadow, backdrop, night, amber, fg;
    int16_t door_x, door_y;
    uint16_t door_frames[4];
    int16_t smoke_x, smoke_y;
    uint16_t smoke_frames[4];
    int16_t tree_lx, tree_ly, tree_rx, tree_ry;
    uint16_t tree_frames[6];
    casa_jardim_item_t garden[4];
    uint16_t helpers[6];
    int16_t helper_ox, helper_oy, helper_sp;
    casa_estacao_t stations[3];
    int16_t door_ax, door_ay;
} casa_tema_t;

typedef struct {
    const char *id;
    const char *nome;
    int16_t ox, oy;
    uint8_t n_frames[CASA_CLIPS_N];
    uint16_t frames[CASA_CLIPS_N][CASA_CLIP_MAX_FRAMES];
} casa_ator_art_t;

extern const casa_sprite_t k_casa_sprites[288];
extern const uint8_t k_casa_blobs[323258];
extern const casa_tema_t k_casa_temas[CASA_TEMAS_N];
extern const casa_ator_art_t k_casa_atores[8];
extern const uint16_t k_casa_done_sign[4];
extern const uint16_t k_casa_done_icons[3];
extern const uint16_t k_casa_lampiao;
extern const uint16_t k_casa_vaso;
