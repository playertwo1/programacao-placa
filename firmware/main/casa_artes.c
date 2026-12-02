#include "casa_artes.h"
#include "casa_artes_dados.h"

#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#include "esp_heap_caps.h"

#define N_SPRITES ((int)(sizeof(k_casa_sprites) / sizeof(k_casa_sprites[0])))

typedef struct {
    uint8_t *idx;
    uint16_t *pal;
    uint8_t *alpha;
} spr_dec_t;

static spr_dec_t *s_cache;
static uint16_t *s_fb;
static uint16_t *s_bg;
static lv_image_dsc_t s_dsc;
static int s_bg_tema = -1, s_bg_dia = -1;
static bool s_bg_luz, s_bg_noite, s_bg_valido;

static inline uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b)
{
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

static inline uint16_t blend565(uint16_t bg, uint16_t fg, uint8_t a)
{
    uint32_t rb_bg = bg & 0xF81F;
    uint32_t g_bg = bg & 0x07E0;
    uint32_t rb_fg = fg & 0xF81F;
    uint32_t g_fg = fg & 0x07E0;
    uint32_t rb = (rb_bg * (255 - a) + rb_fg * a) >> 8;
    uint32_t g = (g_bg * (255 - a) + g_fg * a) >> 8;
    return (uint16_t)((rb & 0xF81F) | (g & 0x07E0));
}

static inline uint16_t escurecer565(uint16_t c)
{
    // Aproximação do nightFilter do DESIGN.md (~62% brilho sobre o cenário, nunca nos moradores).
    uint32_t r = ((c >> 11) & 31) * 158 / 256;
    uint32_t g = ((c >> 5) & 63) * 158 / 256;
    uint32_t b = (c & 31) * 182 / 256;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

static bool garantir_buffers(void)
{
    if (!s_cache) {
        s_cache = heap_caps_calloc((size_t)N_SPRITES, sizeof(spr_dec_t), MALLOC_CAP_SPIRAM);
        if (!s_cache) return false;
    }
    if (!s_fb) {
        s_fb = heap_caps_malloc(CASA_FB_W * CASA_FB_H * sizeof(uint16_t), MALLOC_CAP_SPIRAM);
        if (!s_fb) return false;
    }
    if (!s_bg) {
        s_bg = heap_caps_malloc(CASA_FB_W * CASA_FB_H * sizeof(uint16_t), MALLOC_CAP_SPIRAM);
        if (!s_bg) return false;
    }
    s_dsc = (lv_image_dsc_t){
        .header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565,
                   .w = CASA_FB_W, .h = CASA_FB_H, .stride = CASA_FB_W * 2},
        .data_size = CASA_FB_W * CASA_FB_H * 2,
        .data = (const uint8_t *)s_fb,
    };
    return true;
}

static const spr_dec_t *obter_sprite(uint16_t id)
{
    if (id >= N_SPRITES || !s_cache) return NULL;
    spr_dec_t *d = &s_cache[id];
    const casa_sprite_t *sp = &k_casa_sprites[id];
    if (sp->w == 0 || sp->h == 0) return NULL;
    if (d->idx) return d;

    uint8_t *idx = heap_caps_malloc(sp->raw_len, MALLOC_CAP_SPIRAM);
    uint16_t *pal = heap_caps_malloc((size_t)(sp->n_pal + 1) * sizeof(uint16_t), MALLOC_CAP_SPIRAM);
    uint8_t *alpha = heap_caps_malloc((size_t)(sp->n_pal + 1), MALLOC_CAP_SPIRAM);
    if (!idx || !pal || !alpha) {
        heap_caps_free(idx);
        heap_caps_free(pal);
        heap_caps_free(alpha);
        return NULL;
    }

    uLongf dst_len = sp->raw_len;
    if (uncompress(idx, &dst_len, &k_casa_blobs[sp->data_off], sp->data_len) != Z_OK || dst_len != sp->raw_len) {
        heap_caps_free(idx);
        heap_caps_free(pal);
        heap_caps_free(alpha);
        return NULL;
    }

    pal[0] = 0;
    alpha[0] = 0;
    const uint8_t *p = &k_casa_blobs[sp->pal_off];
    for (uint16_t i = 0; i < sp->n_pal; i++) {
        uint8_t r = p[i * 4 + 0];
        uint8_t g = p[i * 4 + 1];
        uint8_t b = p[i * 4 + 2];
        uint8_t a = p[i * 4 + 3];
        pal[i + 1] = rgb565(r, g, b);
        alpha[i + 1] = a;
    }

    d->idx = idx;
    d->pal = pal;
    d->alpha = alpha;
    return d;
}

static inline int esc15(int v)
{
    return v >= 0 ? (v * 3) / 2 : -((-v * 3 + 1) / 2);
}

static void blit_1x(uint16_t *dst, uint16_t id, int ox_1x, int oy_1x, bool noite)
{
    const spr_dec_t *d = obter_sprite(id);
    if (!d) return;
    const casa_sprite_t *sp = &k_casa_sprites[id];
    int sx0 = ox_1x + sp->bx;
    int sy0 = oy_1x + sp->by;

    for (uint16_t py = 0; py < sp->h; py++) {
        int gy = sy0 + py;
        int y0 = esc15(gy);
        int y1 = esc15(gy + 1);
        if (y1 <= 0 || y0 >= CASA_FB_H) continue;
        if (y0 < 0) y0 = 0;
        if (y1 > CASA_FB_H) y1 = CASA_FB_H;
        const uint8_t *row = d->idx + (size_t)py * sp->w;

        for (uint16_t px = 0; px < sp->w; px++) {
            uint8_t ci = row[px];
            if (!ci) continue;
            uint8_t a = d->alpha[ci];
            if (a < 16) continue;
            int gx = sx0 + px;
            int x0 = esc15(gx);
            int x1 = esc15(gx + 1);
            if (x1 <= 0 || x0 >= CASA_FB_W) continue;
            if (x0 < 0) x0 = 0;
            if (x1 > CASA_FB_W) x1 = CASA_FB_W;

            uint16_t col = d->pal[ci];
            if (noite) col = escurecer565(col);

            for (int y = y0; y < y1; y++) {
                uint16_t *out = dst + y * CASA_FB_W;
                if (a >= 245) {
                    for (int x = x0; x < x1; x++) out[x] = col;
                } else {
                    for (int x = x0; x < x1; x++) out[x] = blend565(out[x], col, a);
                }
            }
        }
    }
}

static void blit_15x(uint16_t *dst, uint16_t id, int ox_15, int oy_15)
{
    const spr_dec_t *d = obter_sprite(id);
    if (!d) return;
    const casa_sprite_t *sp = &k_casa_sprites[id];
    int dx0 = ox_15 + sp->bx;
    int dy0 = oy_15 + sp->by;

    for (uint16_t py = 0; py < sp->h; py++) {
        int dy = dy0 + py;
        if (dy < 0 || dy >= CASA_FB_H) continue;
        const uint8_t *row = d->idx + (size_t)py * sp->w;
        uint16_t *out = dst + dy * CASA_FB_W;

        for (uint16_t px = 0; px < sp->w; px++) {
            uint8_t ci = row[px];
            if (!ci) continue;
            int dx = dx0 + px;
            if (dx < 0 || dx >= CASA_FB_W) continue;
            uint8_t a = d->alpha[ci];
            if (a >= 245) out[dx] = d->pal[ci];
            else if (a >= 16) out[dx] = blend565(out[dx], d->pal[ci], a);
        }
    }
}

static void preencher_rect(uint16_t *dst, int x, int y, int w, int h, uint16_t col)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > CASA_FB_W) w = CASA_FB_W - x;
    if (y + h > CASA_FB_H) h = CASA_FB_H - y;
    for (int yy = y; yy < y + h; yy++) {
        uint16_t *row = dst + yy * CASA_FB_W + x;
        for (int xx = 0; xx < w; xx++) row[xx] = col;
    }
}

// Balão pixel art "!" no estilo do DESIGN.md (#302638 outline, #F6EADB fundo, #FA494F "!")
static void desenhar_balao_atencao(uint16_t *dst, int cx_15, int top_15)
{
    int x = cx_15 - 12;
    int y = top_15;
    uint16_t outline = rgb565(0x30, 0x26, 0x38);
    uint16_t fundo = rgb565(0xF6, 0xEA, 0xDB);
    uint16_t alerta = rgb565(0xFA, 0x49, 0x4F);
    preencher_rect(dst, x, y, 24, 20, outline);
    preencher_rect(dst, x + 2, y + 2, 20, 16, fundo);
    preencher_rect(dst, x + 8, y + 20, 6, 4, outline);
    preencher_rect(dst, x + 9, y + 18, 4, 4, fundo);
    preencher_rect(dst, x + 10, y + 4, 4, 7, alerta);
    preencher_rect(dst, x + 10, y + 13, 4, 3, alerta);
}

static void construir_fundo(const casa_tema_t *t, int dia, bool luz, bool noite)
{
    memset(s_bg, 0, CASA_FB_W * CASA_FB_H * sizeof(uint16_t));
    blit_1x(s_bg, t->shadow, 0, 0, noite);
    blit_1x(s_bg, t->backdrop, 0, 0, noite);
    int ti0 = ((dia % 6) + 6) % 6;
    int ti1 = (ti0 + 1) % 6;
    blit_1x(s_bg, t->tree_frames[ti0], t->tree_lx, t->tree_ly, noite);
    blit_1x(s_bg, t->tree_frames[ti1], t->tree_rx, t->tree_ry, noite);
    blit_1x(s_bg, t->night, 0, 0, noite);
    if (luz) blit_1x(s_bg, t->amber, 0, 0, false);
    for (int g = 0; g < 4; g++) {
        blit_1x(s_bg, t->garden[g].spr, t->garden[g].x, t->garden[g].y, noite);
    }
    blit_1x(s_bg, k_casa_vaso, t->door_ax - 26 - 8, t->door_ay + 4 - 16, noite);
    blit_1x(s_bg, k_casa_lampiao, t->door_ax + 27 - 8, t->door_ay - 16, noite && !luz);
    s_bg_tema = -1;
    for (int i = 0; i < CASA_TEMAS_N; i++) if (&k_casa_temas[i] == t) s_bg_tema = i;
    s_bg_dia = dia;
    s_bg_luz = luz;
    s_bg_noite = noite;
    s_bg_valido = true;
}

bool casa_artes_desenhar(const casa_artes_estado_t *est, int64_t agora_ms)
{
    if (!est || !garantir_buffers()) return false;
    int tema = est->tema;
    if (tema < 0 || tema >= CASA_TEMAS_N) tema = 0;
    const casa_tema_t *t = &k_casa_temas[tema];

    if (!s_bg_valido || s_bg_tema != tema || s_bg_dia != est->dia_yday ||
        s_bg_luz != est->luz_acesa || s_bg_noite != est->noite) {
        construir_fundo(t, est->dia_yday, est->luz_acesa, est->noite);
    }

    memcpy(s_fb, s_bg, CASA_FB_W * CASA_FB_H * sizeof(uint16_t));

    // Porta (camada 3)
    int df = est->porta;
    if (df < 0 || df > 3) df = 0;
    blit_1x(s_fb, t->door_frames[df], t->door_x, t->door_y, est->noite && !est->luz_acesa);

    // Fumaça da chaminé (camada 1/2)
    if (est->fumaca) {
        int sf = (int)((agora_ms / 450) % 4);
        blit_1x(s_fb, t->smoke_frames[sf], t->smoke_x, t->smoke_y, false);
    }

    // Adereços das estações ativas (camada 4)
    for (int i = 0; i < 3; i++) {
        if (est->mor[i].estacao_ativa) {
            blit_1x(s_fb, t->stations[i].prop_spr, t->stations[i].px, t->stations[i].py, est->noite);
        }
    }

    // Atores ordenados por y (camada 5)
    int ordem[3] = {0, 1, 2};
    for (int a = 0; a < 2; a++) {
        for (int b = a + 1; b < 3; b++) {
            if (est->mor[ordem[b]].y_1x < est->mor[ordem[a]].y_1x) {
                int tmp = ordem[a]; ordem[a] = ordem[b]; ordem[b] = tmp;
            }
        }
    }

    bool atencao_janela = false;
    for (int k = 0; k < 3; k++) {
        int i = ordem[k];
        const casa_artes_morador_t *m = &est->mor[i];
        if (!m->visivel) {
            if (m->atencao) atencao_janela = true;
            continue;
        }
        const casa_ator_art_t *art = &k_casa_atores[i];
        int clip = m->clip < CASA_CLIPS_N ? m->clip : CASA_CLIP_IDLE;
        int nf = art->n_frames[clip] > 0 ? art->n_frames[clip] : 1;
        int fi = (int)((agora_ms / 180) % nf);
        int x15 = esc15(m->x_1x) + art->ox;
        int y15 = esc15(m->y_1x + m->dy_pulo_1x) + art->oy;
        blit_15x(s_fb, art->frames[clip][fi], x15, y15);

        if (m->ajudantes > 0) {
            int hf = (int)((agora_ms / 400) % 2);
            int n = m->ajudantes > 3 ? 3 : m->ajudantes;
            for (int h = 0; h < n; h++) {
                blit_1x(s_fb, t->helpers[i * 2 + hf],
                        m->x_1x + t->helper_ox + h * t->helper_sp,
                        m->y_1x + t->helper_oy, false);
            }
        }
        if (m->atencao) {
            desenhar_balao_atencao(s_fb, esc15(m->x_1x), esc15(m->y_1x - 42));
        }
    }

    // Plaquinhas de conclusão ao lado das estações (habitat-done-signs.js)
    for (int i = 0; i < 3; i++) {
        if (!est->mor[i].comemorando) continue;
        int ax = t->stations[i].ax;
        int ay = t->stations[i].ay;
        int dir = ax > 192 ? -1 : 1;
        int sx = ax + dir * 28 - 20;
        if (sx < 0) sx = 0;
        if (sx > 320 - 64) sx = 320 - 64;
        int sy = ay - 58;
        if (sy < 0) sy = 0;
        uint16_t ms = est->mor[i].comemorando_ms;
        int fr = (ms < 120) ? 0 : (ms < 240) ? 1 : (((agora_ms / 450) % 2) ? 3 : 2);
        blit_1x(s_fb, k_casa_done_sign[fr], sx, sy, false);
        if (fr >= 2) {
            blit_1x(s_fb, k_casa_done_icons[i], sx + 15, sy + 26, false);
        }
    }

    // Camada 6: primeiro plano
    blit_1x(s_fb, t->fg, 0, 0, est->noite);

    // Morador na janela com pedido de atenção (quando ainda dentro da cabana)
    if (atencao_janela) {
        desenhar_balao_atencao(s_fb, esc15(t->door_ax + 38), esc15(t->door_ay - 52));
    }
    return true;
}

const lv_image_dsc_t *casa_artes_dsc(void)
{
    if (!garantir_buffers()) return NULL;
    return &s_dsc;
}

void casa_artes_liberar(void)
{
    if (s_cache) {
        for (int i = 0; i < N_SPRITES; i++) {
            heap_caps_free(s_cache[i].idx);
            heap_caps_free(s_cache[i].pal);
            heap_caps_free(s_cache[i].alpha);
        }
        heap_caps_free(s_cache);
        s_cache = NULL;
    }
    heap_caps_free(s_fb); s_fb = NULL;
    heap_caps_free(s_bg); s_bg = NULL;
    s_bg_valido = false;
}

const char *casa_artes_tema_nome(int tema)
{
    if (tema < 0 || tema >= CASA_TEMAS_N) tema = 0;
    return k_casa_temas[tema].nome;
}

void casa_artes_estacao_pos(int tema, int i, int16_t *ax_1x, int16_t *ay_1x)
{
    if (tema < 0 || tema >= CASA_TEMAS_N) tema = 0;
    if (i < 0 || i > 2) i = 0;
    if (ax_1x) *ax_1x = k_casa_temas[tema].stations[i].ax;
    if (ay_1x) *ay_1x = k_casa_temas[tema].stations[i].ay;
}

void casa_artes_porta_pos(int tema, int16_t *dx_1x, int16_t *dy_1x)
{
    if (tema < 0 || tema >= CASA_TEMAS_N) tema = 0;
    if (dx_1x) *dx_1x = k_casa_temas[tema].door_ax;
    if (dy_1x) *dy_1x = k_casa_temas[tema].door_ay;
}
