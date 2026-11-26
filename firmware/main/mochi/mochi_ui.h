#pragma once
#include <stdbool.h>
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    MOCHI_FACE_SLEEPING = 0,
    MOCHI_FACE_LISTENING = 1,
    MOCHI_FACE_THINKING = 2,
    MOCHI_FACE_SPEAKING = 3,
} mochi_face_state_t;

int mochi_character_count(void);
const char *mochi_character_name(int idx);
void mochi_showcase_open(const lv_font_t *font_title, const lv_font_t *font_small);
void mochi_showcase_close(void);
bool mochi_showcase_is_open(void);
void mochi_showcase_set(int char_idx, mochi_face_state_t st);

#ifdef __cplusplus
}
#endif
