#include "clawd.h"

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "clawd_quadros.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "hub.h"
#include "miniz.h"
#include "nav.h"
#include "nvs.h"
#include "persist.h"

static const char *TAG = "clawd";

#define TELA_W (CLAWD_W * CLAWD_ESCALA)
#define TELA_H (CLAWD_H * CLAWD_ESCALA)
#define PASSO_MS (1000 / CLAWD_FPS)
#define S (1000LL * 1000)
#define FELIZ_US (4 * S)            // comemora quando o último agente termina
#define COCHILO_US (2 * 60 * S)     // sem atividade: cochila...
#define SONO_US (10 * 60 * S)       // ...e dorme
#define VARIACAO_US (40 * S)        // parado: de vez em quando olha em volta ou lê

static uint8_t *s_quadros;          // quadros únicos da animação atual (índices da paleta)
static uint16_t *s_tela;            // quadro ampliado em RGB565
static lv_image_dsc_t s_dsc;
static lv_obj_t *s_img;

static clawd_anim_id_t s_anim = CLAWD_N;  // animação descomprimida em s_quadros
static int64_t s_anim_desde_us;
static int s_quadro = -1;                 // quadro único na tela
static int64_t s_atividade_us;            // último agente trabalhando, pedido ou toque
static int64_t s_feliz_ate_us, s_reacao_ate_us, s_variacao_ate_us, s_proxima_variacao_us;
static clawd_anim_id_t s_reacao, s_variacao;
static unsigned s_trabalhando_antes;

// O Habitat e o Habblaud (telas anteriores do Programação) deixavam chave e cache gravados.
static void apagar_restos_antigos(void)
{
    static const char *const ns[] = {"habitat", "habblaud"};
    for (unsigned i = 0; i < sizeof ns / sizeof ns[0]; i++) {
        nvs_handle_t h;
        if (nvs_open(ns[i], NVS_READWRITE, &h) == ESP_OK) {
            nvs_erase_all(h);
            nvs_commit(h);
            nvs_close(h);
        }
    }
    if (persist_esta_montada()) {
        unlink("/data/cache-habitat.json");
        unlink("/data/cache-habitat.tmp");
    }
}

void clawd_iniciar(void)
{
    apagar_restos_antigos();
    s_quadros = heap_caps_malloc((size_t)CLAWD_MAX_UNICOS * CLAWD_W * CLAWD_H, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_tela = heap_caps_aligned_alloc(64, (size_t)TELA_W * TELA_H * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_quadros || !s_tela) {
        ESP_LOGE(TAG, "sem PSRAM para o Clawd");
        free(s_quadros);
        free(s_tela);
        s_quadros = NULL;
        s_tela = NULL;
        return;
    }
    memset(s_tela, 0, (size_t)TELA_W * TELA_H * 2);
    s_dsc = (lv_image_dsc_t){
        .header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565, .w = TELA_W, .h = TELA_H, .stride = TELA_W * 2},
        .data_size = (uint32_t)TELA_W * TELA_H * 2,
        .data = (const uint8_t *)s_tela,
    };
    s_atividade_us = esp_timer_get_time();
}

static bool carregar(clawd_anim_id_t id)
{
    if (id == s_anim) return true;
    const clawd_anim_t *a = &clawd_anims[id];
    static tinfl_decompressor d;
    tinfl_init(&d);
    size_t ni = a->z_len, no = (size_t)a->unicos * CLAWD_W * CLAWD_H;
    tinfl_status st = tinfl_decompress(&d, a->z, &ni, s_quadros, s_quadros, &no, TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
    if (st != TINFL_STATUS_DONE || no != (size_t)a->unicos * CLAWD_W * CLAWD_H) {
        ESP_LOGE(TAG, "animação %d inválida (tinfl %d)", (int)id, (int)st);
        s_anim = CLAWD_N;
        return false;
    }
    s_anim = id;
    s_anim_desde_us = esp_timer_get_time();
    s_quadro = -1;
    return true;
}

// Amplia só o retângulo que mudou em relação ao quadro anterior e invalida só ele.
static void desenhar(int q)
{
    const uint8_t *novo = s_quadros + (size_t)q * CLAWD_W * CLAWD_H;
    static uint8_t ant[CLAWD_W * CLAWD_H];
    static bool tem_ant;
    int x0 = CLAWD_W, y0 = CLAWD_H, x1 = -1, y1 = -1;
    for (int y = 0; y < CLAWD_H; y++) {
        for (int x = 0; x < CLAWD_W; x++) {
            int i = y * CLAWD_W + x;
            if (tem_ant && ant[i] == novo[i]) continue;
            if (x < x0) x0 = x;
            if (x > x1) x1 = x;
            if (y < y0) y0 = y;
            if (y > y1) y1 = y;
        }
    }
    memcpy(ant, novo, sizeof ant);
    tem_ant = true;
    if (x1 < 0) return;
    for (int y = y0; y <= y1; y++) {
        uint16_t *linha = s_tela + (size_t)y * CLAWD_ESCALA * TELA_W;
        for (int x = x0; x <= x1; x++) {
            uint16_t c = clawd_paleta[novo[y * CLAWD_W + x]];
            uint16_t *p = linha + x * CLAWD_ESCALA;
            for (int k = 0; k < CLAWD_ESCALA; k++) p[k] = c;
        }
        size_t bytes = (size_t)(x1 - x0 + 1) * CLAWD_ESCALA * 2;
        for (int k = 1; k < CLAWD_ESCALA; k++) memcpy(linha + k * TELA_W + x0 * CLAWD_ESCALA, linha + x0 * CLAWD_ESCALA, bytes);
    }
    lv_area_t a;
    lv_obj_get_coords(s_img, &a);
    lv_area_t r = {a.x1 + x0 * CLAWD_ESCALA, a.y1 + y0 * CLAWD_ESCALA,
                   a.x1 + (x1 + 1) * CLAWD_ESCALA - 1, a.y1 + (y1 + 1) * CLAWD_ESCALA - 1};
    lv_obj_invalidate_area(s_img, &r);
}

static clawd_anim_id_t escolher(int64_t agora)
{
    unsigned c[3];
    bool dados = hub_contar_trabalhando(c);
    unsigned trab = c[0] + c[1] + c[2];
    bool pedido = hub_pedido_pendente();
    if (trab || pedido) s_atividade_us = agora;
    if (s_trabalhando_antes && !trab) s_feliz_ate_us = agora + FELIZ_US;
    s_trabalhando_antes = trab;

    if (agora < s_reacao_ate_us) return s_reacao;
    if (pedido) return CLAWD_AVISO;
    if (agora < s_feliz_ate_us) return CLAWD_FELIZ;
    if (trab >= 3) return CLAWD_CONSTRUINDO;
    if (trab == 2) return CLAWD_MUSICA;
    if (trab == 1) return CLAWD_DIGITANDO;

    int64_t parado = agora - s_atividade_us;
    if (!dados || parado >= SONO_US) return CLAWD_DORMINDO;
    if (parado >= COCHILO_US) return CLAWD_COCHILANDO;
    if (agora < s_variacao_ate_us) return s_variacao;
    if (!s_proxima_variacao_us) s_proxima_variacao_us = agora + VARIACAO_US;
    if (agora >= s_proxima_variacao_us) {
        s_variacao = (esp_random() & 1) ? CLAWD_OLHANDO : CLAWD_LENDO;
        const clawd_anim_t *a = &clawd_anims[s_variacao];
        s_variacao_ate_us = agora + (int64_t)a->passos * PASSO_MS * 1000;
        s_proxima_variacao_us = s_variacao_ate_us + VARIACAO_US;
        return s_variacao;
    }
    return CLAWD_PARADO;
}

static void passo(lv_timer_t *t)
{
    (void)t;
    if (!lv_obj_is_visible(s_img)) return;
    int64_t agora = esp_timer_get_time();
    if (!carregar(escolher(agora))) return;
    const clawd_anim_t *a = &clawd_anims[s_anim];
    unsigned n = (unsigned)((agora - s_anim_desde_us) / 1000 / PASSO_MS) % a->passos;
    int q = a->seq[n];
    if (q != s_quadro) {
        s_quadro = q;
        desenhar(q);
    }
}

static void ao_tocar(lv_event_t *e)
{
    if (nav_gesture_consumed()) return;
    lv_point_t p;
    lv_indev_get_point(lv_indev_active(), &p);
    lv_area_t a;
    lv_obj_get_coords(s_img, &a);
    clawd_anim_id_t r = p.x < (a.x1 + a.x2) / 2 ? CLAWD_TOQUE_ESQ : CLAWD_TOQUE_DIR;
    int64_t agora = esp_timer_get_time();
    s_reacao = r;
    s_reacao_ate_us = agora + (int64_t)clawd_anims[r].passos * PASSO_MS * 1000;
    s_atividade_us = agora;
    s_anim = CLAWD_N;  // recomeça a reação do primeiro quadro
    (void)e;
}

void clawd_ui_embutir(lv_obj_t *pai)
{
    if (!s_tela) return;
    s_img = lv_image_create(pai);
    lv_image_set_src(s_img, &s_dsc);
    lv_obj_align(s_img, LV_ALIGN_CENTER, 0, 10);
    lv_obj_move_to_index(s_img, 0);  // atrás da barra do topo
    lv_obj_set_clickable(s_img, true);
    lv_obj_add_flag(s_img, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_add_event_cb(s_img, ao_tocar, LV_EVENT_CLICKED, NULL);
    lv_timer_create(passo, PASSO_MS, NULL);
}
