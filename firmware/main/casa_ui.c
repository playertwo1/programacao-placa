#include "casa_ui.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "esp_timer.h"
#include "fonts.h"
#include "habitat.h"
#include "ui_common.h"

#define COL_CARTAO 0x0D0E11
#define COL_BORDA 0x1E2026
#define MORADOR 60

static const char *const k_nome[HAB_N] = {"Claude", "Codex", "Antigravity"};
static const char k_ini[HAB_N] = {'C', 'X', 'A'};
static const uint32_t k_cor[HAB_N] = {0xFF6B35, 0x8FB0E8, 0x7BD88F};

static lv_obj_t *s_painel, *s_janela, *s_luz, *s_aviso, *s_status;
static lv_obj_t *s_mor[HAB_N], *s_nome[HAB_N], *s_marca[HAB_N];
static casa_morador_t s_m[HAB_N];
static lv_timer_t *s_timer;
static int s_cena;

static lv_obj_t *caixa(lv_obj_t *pai, int x, int y, int w, int h, int raio, uint32_t cor)
{
    lv_obj_t *o = lv_obj_create(pai);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(o, lv_color_hex(cor), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(o, raio, 0);
    return o;
}

static int lerp(int a, int b, int64_t t, int64_t dur)
{
    if (t < 0) t = 0;
    if (t > dur) t = dur;
    return a + (int)((b - a) * t / dur);
}

// Posição do centro do morador i conforme a fase: em casa na sala, fora no quintal.
static void posicao(int i, const casa_morador_t *m, int64_t agora, int *x, int *y)
{
    int cx_casa = 120 + i * 120, cy_casa = 330;
    int cx_fora = 90 + i * 150, cy_fora = 410;
    int64_t t = agora - m->desde_ms;
    switch (m->fase) {
    case CASA_EM_CASA: *x = cx_casa; *y = cy_casa; break;
    case CASA_SAINDO: *x = lerp(cx_casa, cx_fora, t, CASA_SAIDA_MS); *y = lerp(cy_casa, cy_fora, t, CASA_SAIDA_MS); break;
    case CASA_TRABALHANDO: *x = cx_fora; *y = cy_fora; break;
    case CASA_COMEMORANDO:
        *x = cx_fora;
        *y = cy_fora - (int)(fabs(sin(t / 180.0)) * 22);  // pulinhos
        break;
    default: *x = lerp(cx_fora, cx_casa, t, CASA_VOLTA_MS); *y = lerp(cy_fora, cy_casa, t, CASA_VOLTA_MS); break;
    }
}

static void tick(lv_timer_t *t)
{
    (void)t;
    hab_resumo_t r;
    time_t em = 0;
    orbit_estado_t e = habitat_obter(&r, &em);
    int64_t agora = esp_timer_get_time() / 1000;
    bool atencao_alguma = false;
    for (int i = 0; i < HAB_N; i++) {
        // Dado desatualizado ou ausente não mexe em ninguém: o morador fica onde estava.
        int trab = e == ORBIT_ATUAL ? r.a[i].trabalhando : HAB_AUSENTE;
        int aten = e == ORBIT_ATUAL ? r.a[i].atencao : HAB_AUSENTE;
        casa_passo(&s_m[i], trab, aten, agora);
        int x, y;
        posicao(i, &s_m[i], agora, &x, &y);
        lv_obj_set_pos(s_mor[i], x - MORADOR / 2, y - MORADOR / 2);
        lv_obj_set_pos(s_nome[i], x - 58, y + MORADOR / 2 + 2);
        bool fora = s_m[i].fase != CASA_EM_CASA;
        bool trabalhando = s_m[i].fase == CASA_TRABALHANDO;
        lv_obj_set_style_border_width(s_mor[i], trabalhando ? 4 : 0, 0);
        lv_obj_set_style_border_color(s_mor[i], lv_color_hex(0xE99A3D), 0);
        lv_obj_set_style_bg_opa(s_mor[i], e == ORBIT_ATUAL ? LV_OPA_COVER : LV_OPA_40, 0);
        if (s_m[i].fase == CASA_COMEMORANDO) lv_obj_remove_flag(s_marca[i], LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(s_marca[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_pos(s_marca[i], x + 18, y - 44);
        (void)fora;
        atencao_alguma |= s_m[i].janela;
    }
    s_cena = casa_cena(s_m);
    // Luz âmbar na janela quando alguém trabalha; "!" vermelho quando há pedido de atenção.
    bool trabalha = false;
    for (int i = 0; i < HAB_N; i++) trabalha |= s_m[i].fase == CASA_TRABALHANDO || s_m[i].fase == CASA_SAINDO;
    lv_obj_set_style_bg_color(s_luz, lv_color_hex(trabalha ? 0xE99A3D : 0x1E2026), 0);
    if (atencao_alguma) lv_obj_remove_flag(s_aviso, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(s_aviso, LV_OBJ_FLAG_HIDDEN);

    char b[40];
    if (e == ORBIT_NUNCA) snprintf(b, sizeof b, "Indisponível");
    else {
        struct tm tm_;
        localtime_r(&em, &tm_);
        snprintf(b, sizeof b, e == ORBIT_ATUAL ? "Atualizado %02d:%02d" : "Desatualizado às %02d:%02d", tm_.tm_hour, tm_.tm_min);
    }
    lv_label_set_text(s_status, b);
    lv_obj_set_style_text_color(s_status, lv_color_hex(e == ORBIT_ATUAL ? 0xAAA6A0 : 0xE99A3D), 0);
    lv_obj_align(s_status, LV_ALIGN_TOP_MID, 0, 12);
}

void casa_ui_open(void)
{
    casa_ui_close();
    memset(s_m, 0, sizeof s_m);
    int64_t agora = esp_timer_get_time() / 1000;
    for (int i = 0; i < HAB_N; i++) s_m[i].desde_ms = agora;
    s_painel = ui_panel_fullscreen(lv_layer_top());
    s_status = ui_label(s_painel, &font_inter_20, 0xAAA6A0, "");
    // casa: telhado, corpo, porta e janela
    caixa(s_painel, 60, 90, 360, 50, 14, 0x1E2026);
    caixa(s_painel, 80, 130, 320, 250, 18, COL_CARTAO);
    lv_obj_t *porta = caixa(s_painel, 222, 290, 36, 90, 8, 0x1E2026);
    (void)porta;
    s_janela = caixa(s_painel, 330, 170, 56, 56, 10, 0x33312E);
    s_luz = caixa(s_janela, 6, 6, 44, 44, 8, 0x1E2026);
    s_aviso = ui_label(s_janela, &font_inter_36, 0xFA494F, "!");
    lv_obj_center(s_aviso);
    lv_obj_add_flag(s_aviso, LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < HAB_N; i++) {
        s_mor[i] = caixa(s_painel, 0, 0, MORADOR, MORADOR, LV_RADIUS_CIRCLE, k_cor[i]);
        char ini[2] = {k_ini[i], 0};
        lv_obj_t *l = ui_label(s_mor[i], &font_inter_36, 0x0D0E11, ini);
        lv_obj_center(l);
        s_nome[i] = ui_label(s_painel, &font_inter_20, 0xAAA6A0, k_nome[i]);
        lv_obj_set_width(s_nome[i], 116);
        lv_obj_set_style_text_align(s_nome[i], LV_TEXT_ALIGN_CENTER, 0);
        s_marca[i] = ui_label(s_painel, &font_inter_36, 0xE99A3D, "!");
        lv_obj_add_flag(s_marca[i], LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(s_marca[i], "*");
    }
    tick(NULL);
    s_timer = lv_timer_create(tick, 100, NULL);
}

void casa_ui_close(void)
{
    if (s_timer) lv_timer_delete(s_timer);
    s_timer = NULL;
    if (s_painel) lv_obj_delete(s_painel);
    s_painel = NULL;
}

bool casa_ui_is_open(void) { return s_painel != NULL; }
int casa_ui_cena(void) { return s_cena; }
