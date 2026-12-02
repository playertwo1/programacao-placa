#include "trabalho_ui.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "fonts.h"
#include "orbit.h"
#include "ui_common.h"

#define COL_ATENCAO COL_AMBER
#define COL_OBSERVAR 0x8FB0E8

typedef struct {
    lv_obj_t *cartao, *valor, *legenda;
} cartao_t;

static lv_obj_t *s_painel;
static lv_timer_t *s_timer;
static lv_obj_t *s_estado, *s_retorno_tit, *s_retorno, *s_radar[3], *s_radar_dot[3], *s_rodape;
static cartao_t s_c[4];

static void hhmm(time_t t, char *o, size_t n)
{
    struct tm tm_;
    localtime_r(&t, &tm_);
    snprintf(o, n, "%02d:%02d", tm_.tm_hour, tm_.tm_min);
}

static bool mesmo_dia(time_t a, time_t b)
{
    struct tm x, y;
    localtime_r(&a, &x);
    localtime_r(&b, &y);
    return x.tm_year == y.tm_year && x.tm_yday == y.tm_yday;
}

// Contagem ausente aparece como "—", nunca como 0.
static void definir_contagem(cartao_t *c, int v, uint32_t cor_alerta, bool atual)
{
    char b[8];
    if (v == ORBIT_AUSENTE) snprintf(b, sizeof b, "—");
    else snprintf(b, sizeof b, "%d", v);
    lv_label_set_text(c->valor, b);
    uint32_t cor = v == ORBIT_AUSENTE || !atual ? COL_MUTED : (v > 0 && cor_alerta ? cor_alerta : COL_IVORY);
    lv_obj_set_style_text_color(c->valor, lv_color_hex(cor), 0);
}

static void atualizar(void)
{
    if (!s_painel) return;
    orbit_resumo_t r = {0};
    time_t recebido = 0;
    orbit_estado_t e = orbit_obter(&r, &recebido);
    bool atual = e == ORBIT_ATUAL;
    char b[64], h[8];

    if (e == ORBIT_NUNCA) {
        lv_label_set_text(s_estado, "Indisponível");
        lv_obj_set_style_text_color(s_estado, lv_color_hex(COL_MUTED), 0);
        memset(&r, 0, sizeof r);
        r.pend_hoje = r.atrasados = r.sem_resposta = r.rascunhos = ORBIT_AUSENTE;
        r.radar_critico = r.radar_atencao = r.radar_observar = ORBIT_AUSENTE;
        r.automacoes_falhas = r.envios_falhas = ORBIT_AUSENTE;
    } else {
        hhmm(recebido, h, sizeof h);
        snprintf(b, sizeof b, atual ? "Orbit · atualizado %s" : "Desatualizado às %s", h);
        lv_label_set_text(s_estado, b);
        lv_obj_set_style_text_color(s_estado, lv_color_hex(atual ? COL_MUTED : COL_AMBER), 0);
    }

    // Próximo retorno: horário se houver; atrasado em destaque; "Indisponível" só quando o Orbit não informou.
    time_t agora = time(NULL);
    if (r.atrasados != ORBIT_AUSENTE && r.atrasados > 0 && atual) {
        lv_label_set_text(s_retorno_tit, "Retorno");
        lv_label_set_text(s_retorno, "Há retorno atrasado");
        lv_obj_set_style_text_color(s_retorno, lv_color_hex(COL_RED), 0);
    } else if (!r.prox_retorno_ok) {
        lv_label_set_text(s_retorno_tit, "Próximo retorno");
        lv_label_set_text(s_retorno, "Indisponível");
        lv_obj_set_style_text_color(s_retorno, lv_color_hex(COL_MUTED), 0);
    } else if (r.prox_retorno == 0) {
        lv_label_set_text(s_retorno_tit, "Próximo retorno");
        lv_label_set_text(s_retorno, "Sem retorno com horário");
        lv_obj_set_style_text_color(s_retorno, lv_color_hex(atual ? COL_IVORY : COL_MUTED), 0);
    } else {
        hhmm(r.prox_retorno, h, sizeof h);
        snprintf(b, sizeof b, mesmo_dia(r.prox_retorno, agora) ? "Hoje às %s" : "Às %s", h);
        lv_label_set_text(s_retorno_tit, "Próximo retorno");
        lv_label_set_text(s_retorno, b);
        lv_obj_set_style_text_color(s_retorno, lv_color_hex(atual ? COL_IVORY : COL_MUTED), 0);
    }

    definir_contagem(&s_c[0], r.pend_hoje, 0, atual);
    definir_contagem(&s_c[1], r.atrasados, COL_RED, atual);
    definir_contagem(&s_c[2], r.sem_resposta, COL_ATENCAO, atual);
    definir_contagem(&s_c[3], r.rascunhos, 0, atual);

    const int radar[3] = {r.radar_critico, r.radar_atencao, r.radar_observar};
    static const char *const nome[3] = {"crítico", "atenção", "observar"};
    static const uint32_t cor[3] = {COL_RED, COL_ATENCAO, COL_OBSERVAR};
    for (int i = 0; i < 3; i++) {
        if (radar[i] == ORBIT_AUSENTE) snprintf(b, sizeof b, "— %s", nome[i]);
        else snprintf(b, sizeof b, "%d %s", radar[i], nome[i]);
        lv_label_set_text(s_radar[i], b);
        lv_obj_set_style_text_color(s_radar[i], lv_color_hex(radar[i] == ORBIT_AUSENTE || !atual ? COL_MUTED : COL_IVORY), 0);
        lv_obj_set_style_bg_color(s_radar_dot[i], lv_color_hex(radar[i] == ORBIT_AUSENTE || !atual ? COL_DIVIDER : cor[i]), 0);
    }

    // Rodapé: falha de automação ou de envio tem prioridade sobre o compromisso.
    int falhas_a = r.automacoes_falhas > 0 ? r.automacoes_falhas : 0;
    int falhas_e = r.envios_falhas > 0 ? r.envios_falhas : 0;
    if (atual && (falhas_a || falhas_e)) {
        b[0] = 0;
        if (falhas_a) snprintf(b, sizeof b, falhas_a == 1 ? "1 automação falhou" : "%d automações falharam", falhas_a);
        if (falhas_e) {
            size_t n = strlen(b);
            snprintf(b + n, sizeof b - n, falhas_e == 1 ? "%s1 envio falhou" : "%s%d envios falharam",
                     n ? " · " : "", falhas_e);
        }
        lv_label_set_text(s_rodape, b);
        lv_obj_set_style_text_color(s_rodape, lv_color_hex(COL_RED), 0);
    } else if (r.prox_compromisso_ok && r.prox_compromisso) {
        hhmm(r.prox_compromisso, h, sizeof h);
        snprintf(b, sizeof b, "Compromisso às %s", h);
        lv_label_set_text(s_rodape, b);
        lv_obj_set_style_text_color(s_rodape, lv_color_hex(COL_MUTED), 0);
    } else {
        lv_label_set_text(s_rodape, r.prox_compromisso_ok ? "Sem compromisso" : "Compromisso indisponível");
        lv_obj_set_style_text_color(s_rodape, lv_color_hex(COL_MUTED), 0);
    }
}

static void tick(lv_timer_t *t)
{
    (void)t;
    atualizar();
}

void trabalho_ui_open(void)
{
    trabalho_ui_close();
    s_painel = ui_panel_fullscreen(lv_layer_top());
    lv_obj_add_flag(s_painel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_painel, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_set_pos(ui_label(s_painel, &font_inter_36, COL_IVORY, "Trabalho"), 24, 31);
    s_estado = ui_label(s_painel, &font_inter_20, COL_MUTED, "");
    lv_obj_set_pos(s_estado, 24, 81);
    ui_divider(s_painel, 24, 114, 432);

    s_retorno_tit = ui_label(s_painel, &font_inter_20, COL_MUTED, "");
    lv_obj_set_pos(s_retorno_tit, 24, 126);
    s_retorno = ui_label(s_painel, &font_inter_36, COL_IVORY, "");
    lv_obj_set_pos(s_retorno, 24, 152);

    static const char *const legenda[4] = {"Hoje", "Atrasados", "Sem resposta", "Rascunhos"};
    for (int i = 0; i < 4; i++) {
        cartao_t *c = &s_c[i];
        c->cartao = lv_obj_create(s_painel);
        lv_obj_remove_style_all(c->cartao);
        lv_obj_set_size(c->cartao, 208, 84);
        lv_obj_set_pos(c->cartao, 24 + (i % 2) * 224, 212 + (i / 2) * 96);
        lv_obj_set_style_bg_color(c->cartao, lv_color_hex(COL_SURFACE), 0);
        lv_obj_set_style_bg_opa(c->cartao, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(c->cartao, 14, 0);
        lv_obj_remove_flag(c->cartao, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        c->valor = ui_label(c->cartao, &font_inter_36, COL_IVORY, "—");
        lv_obj_set_pos(c->valor, 16, 8);
        c->legenda = ui_label(c->cartao, &font_inter_20, COL_MUTED, legenda[i]);
        lv_obj_set_pos(c->legenda, 16, 52);
    }

    for (int i = 0; i < 3; i++) {
        lv_obj_t *d = lv_obj_create(s_painel);
        lv_obj_remove_style_all(d);
        lv_obj_set_size(d, 12, 12);
        lv_obj_set_pos(d, 24 + i * 146, 411);
        lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
        lv_obj_remove_flag(d, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        s_radar_dot[i] = d;
        s_radar[i] = ui_label(s_painel, &font_inter_20, COL_IVORY, "");
        lv_obj_set_pos(s_radar[i], 42 + i * 146, 404);
    }
    s_rodape = ui_label(s_painel, &font_inter_20, COL_MUTED, "");
    lv_obj_set_pos(s_rodape, 24, 438);

    atualizar();
    s_timer = lv_timer_create(tick, 1000, NULL);
}

void trabalho_ui_close(void)
{
    if (s_timer) lv_timer_delete(s_timer);
    s_timer = NULL;
    if (s_painel) lv_obj_delete(s_painel);
    s_painel = NULL;
}

bool trabalho_ui_is_open(void) { return s_painel != NULL; }
