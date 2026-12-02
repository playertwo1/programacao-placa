#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    BENTO_FACE_SLEEPING = 0,
    BENTO_FACE_LISTENING = 1,
    BENTO_FACE_THINKING = 2,
    BENTO_FACE_SPEAKING = 3,
    BENTO_FACE_CALM = 4,
} bento_face_state_t;

typedef enum {
    BENTO_RESULT_DONE = 0,
    BENTO_RESULT_FAILED = 1,
    BENTO_RESULT_CANCELED = 2,
} bento_result_type_t;

void bento_init(void);
int bento_character_count(void);
const char *bento_character_name(int idx);
int bento_get_character(void);
void bento_set_character(int idx);

lv_obj_t *bento_face_create(lv_obj_t *parent, int size_px);
void bento_face_set_state(bento_face_state_t st, int audio_level_0_100);
void bento_face_set_compact(bool compact);
void bento_face_next_idle_pose(void);

void bento_showcase_open(const lv_font_t *font_title, const lv_font_t *font_small);
void bento_showcase_close(void);
bool bento_showcase_is_open(void);
void bento_showcase_set(int char_idx, bento_face_state_t st);

// --- Animações de encerramento em tela cheia ---
void bento_resultado_anim_tocar(uint8_t provedor, bento_result_type_t resultado, const char *projeto);
void bento_resultado_anim_avancar(void);
bool bento_resultado_anim_ativa(void);
void bento_resultado_anim_tick(void);
void bento_resultado_anim_fechar(void);

#ifdef __cplusplus
}
#endif
