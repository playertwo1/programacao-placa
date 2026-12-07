// Gerado por tools/clawd_placa/empacotar.py a partir do clawd-on-desk. Não editar à mão.
// Arte do Clawd: fan art do mascote da Anthropic (ver assets/LICENSE do clawd-on-desk), uso pessoal e não comercial.
#pragma once
#include <stddef.h>
#include <stdint.h>

#define CLAWD_W 74
#define CLAWD_H 60
#define CLAWD_ESCALA 6
#define CLAWD_FPS 12
#define CLAWD_MAX_UNICOS 96

typedef enum {
    CLAWD_PARADO,
    CLAWD_OLHANDO,
    CLAWD_LENDO,
    CLAWD_COCHILANDO,
    CLAWD_DORMINDO,
    CLAWD_DIGITANDO,
    CLAWD_MUSICA,
    CLAWD_CONSTRUINDO,
    CLAWD_AVISO,
    CLAWD_FELIZ,
    CLAWD_TOQUE_ESQ,
    CLAWD_TOQUE_DIR,
    CLAWD_N
} clawd_anim_id_t;

typedef struct {
    const uint8_t *z;       // quadros únicos (W*H índices cada), deflate cru
    uint32_t z_len;
    const uint8_t *seq;     // quadro único a mostrar em cada passo de 1/FPS s
    uint16_t passos;
    uint16_t unicos;
} clawd_anim_t;

extern const uint16_t clawd_paleta[255];
extern const clawd_anim_t clawd_anims[CLAWD_N];
