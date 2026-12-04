// Página "Revisar": sugestões da IA do Orbit (retornos, oportunidades, demais) uma por vez, com
// botão principal com o verbo do tipo (Agendar, Criar oport., Salvar no cliente...), Descartar (pede um
// segundo toque) e Depois (some da placa e fica no PC/celular). Cor do ponto e do rótulo conforme o tipo.
// Contrato: docs/roadmap/dois-firmwares/contratos/ORBIT-REVIEW-v1.md. Texto só na RAM.
#include "trabalho_ui_int.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fonts.h"
#include "nav.h"

#define COL_REJ_FUNDO 0x2A1212
#define COL_APR_FUNDO 0x10281A
#define REV_FILTRO_TUDO (-1)

static int s_filtro = REV_FILTRO_TUDO;
static int s_idx;
static orbit_rev_item_t s_sel;
static bool s_tem_sel, s_rej_armado;
static char s_aviso[32];
static lv_timer_t *s_timer_aviso;

// Mesmas cores do painel /revisar do Orbit.
static uint32_t cor_categoria(const char *c)
{
    if (!strcmp(c, "agenda")) return 0xFF7A45;
    if (!strcmp(c, "opportunity")) return 0x7EE787;
    if (!strcmp(c, "fact")) return 0xFFC24B;
    if (!strcmp(c, "relation")) return 0xB8A6FF;
    if (!strcmp(c, "summary") || !strcmp(c, "obsidian") || !strcmp(c, "note")) return 0xF49AC1;
    return 0x8E9197;  // client e desconhecidos
}

static int32_t largura(const char *t, const lv_font_t *f)
{
    lv_point_t tam;
    lv_text_get_size(&tam, t, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return tam.x;
}

// Texto do botão principal (140 px): tenta a letra 24, depois a 20; se ainda não couber, fica só o
// verbo ("Salvar no cliente" -> "Salvar").
static const lv_font_t *rotulo_aprovar(const orbit_rev_item_t *it, char *o, size_t n)
{
    snprintf(o, n, "%s", it->rotulo_aprovar[0] ? it->rotulo_aprovar : "Aprovar");
    if (largura(o, &font_inter_24) <= 124) return &font_inter_24;
    if (largura(o, &font_inter_20) <= 124) return &font_inter_20;
    char *sp = strchr(o, ' ');
    if (sp) *sp = 0;
    return &font_inter_24;
}

static void aviso_fim(lv_timer_t *t)
{
    (void)t;
    s_timer_aviso = NULL;
    s_aviso[0] = 0;
    s_rej_armado = false;
    if (!g_trab.overlay) trab_remontar();
}

static void aviso(const char *txt, uint32_t ms)
{
    snprintf(s_aviso, sizeof s_aviso, "%s", txt ? txt : "");
    if (s_timer_aviso) lv_timer_delete(s_timer_aviso);
    s_timer_aviso = lv_timer_create(aviso_fim, ms, NULL);
    lv_timer_set_repeat_count(s_timer_aviso, 1);
}

void trab_revisar_limpar(void)
{
    if (s_timer_aviso) lv_timer_delete(s_timer_aviso);
    s_timer_aviso = NULL;
    s_aviso[0] = 0;
    s_rej_armado = false;
    s_tem_sel = false;
    memset(&s_sel, 0, sizeof s_sel);
}

// "AAAA-MM-DD" daqui a `dias`; sem hora certa (SNTP) cai em today/tomorrow, que o Orbit também aceita.
static bool data_mais(int dias, char *o, size_t n)
{
    time_t t = time(NULL);
    struct tm tm_;
    localtime_r(&t, &tm_);
    if (tm_.tm_year + 1900 < 2025) {
        if (dias > 1) return false;
        snprintf(o, n, "%s", dias == 0 ? "today" : "tomorrow");
        return true;
    }
    tm_.tm_mday += dias;
    tm_.tm_hour = 12;
    tm_.tm_isdst = -1;
    mktime(&tm_);
    strftime(o, n, "%Y-%m-%d", &tm_);
    return true;
}

static void decidir(orbit_rev_acao_t acao, const char *prazo)
{
    if (!s_tem_sel) return;
    orbit_revisao_decidir(s_sel.fonte, s_sel.id, acao, prazo);
    s_tem_sel = false;
    s_rej_armado = false;
    aviso(acao == ORBIT_REV_APROVAR ? (s_sel.grupo == ORBIT_REV_AGENDA ? "Agendado" : "Salvo")
          : acao == ORBIT_REV_REJEITAR ? "Descartado" : "Fica para o PC", 2500);
}

static void cb_prazo(lv_event_t *ev)
{
    if (nav_gesture_consumed()) return;
    int dias = (int)(intptr_t)lv_event_get_user_data(ev);
    char d[12];
    if (!data_mais(dias, d, sizeof d)) return;
    decidir(ORBIT_REV_APROVAR, d);
    trab_fechar_overlay();
}

static void abrir_prazo(void)
{
    trab_novo_overlay("Para quando?");
    g_trab.ov = OV_REVISAR_PRAZO;
    lv_obj_t *cl = trab_texto(g_trab.overlay, &font_inter_20, COL_MUTED, 24, 86, s_sel.titulo);
    lv_label_set_long_mode(cl, LV_LABEL_LONG_DOT);
    lv_obj_set_size(cl, 432, 24);
    trab_botao_xy(24, 124, 210, 72, "Hoje", COL_CARTAO, COL_BORDA, COL_IVORY, &font_inter_24, cb_prazo, (void *)0);
    trab_botao_xy(246, 124, 210, 72, "Amanhã", COL_CARTAO, COL_BORDA, COL_IVORY, &font_inter_24, cb_prazo, (void *)1);
    trab_botao_xy(24, 208, 210, 72, "Em 3 dias", COL_CARTAO, COL_BORDA, COL_IVORY, &font_inter_24, cb_prazo, (void *)3);
    trab_botao_xy(246, 208, 210, 72, "Em 1 semana", COL_CARTAO, COL_BORDA, COL_IVORY, &font_inter_24, cb_prazo, (void *)7);
    trab_botao_largo(350, "Voltar", COL_BG, COL_MUTED, trab_cb_fechar);
}

static void cb_aprovar(lv_event_t *ev)
{
    if (ev && nav_gesture_consumed()) return;
    if (!s_tem_sel || !s_sel.pode_aprovar) return;
    if (s_sel.grupo == ORBIT_REV_AGENDA && !s_sel.prazo[0]) {
        abrir_prazo();
        return;
    }
    decidir(ORBIT_REV_APROVAR, s_sel.prazo[0] ? s_sel.prazo : NULL);
    trab_remontar();
}

static void cb_rejeitar(lv_event_t *ev)
{
    if (ev && nav_gesture_consumed()) return;
    if (!s_tem_sel || !s_sel.pode_rejeitar) return;
    if (!s_rej_armado) {
        s_rej_armado = true;
        aviso("", 3000);  // desarma sozinho
        trab_remontar();
        return;
    }
    decidir(ORBIT_REV_REJEITAR, NULL);
    trab_remontar();
}

static void cb_depois(lv_event_t *ev)
{
    if (ev && nav_gesture_consumed()) return;
    decidir(ORBIT_REV_DEPOIS, NULL);
    trab_remontar();
}

static void cb_filtro(lv_event_t *ev)
{
    if (nav_gesture_consumed()) return;
    s_filtro = (int)(intptr_t)lv_event_get_user_data(ev);
    s_idx = 0;
    s_rej_armado = false;
    trab_remontar();
}

static void cb_nav(lv_event_t *ev)
{
    if (nav_gesture_consumed()) return;
    s_idx += (int)(intptr_t)lv_event_get_user_data(ev);
    s_rej_armado = false;
    trab_remontar();
}

static lv_obj_t *botao_f(lv_obj_t *pai, int x, int y, int w, int h, const char *rot, uint32_t fundo,
                         uint32_t borda, uint32_t cor, const lv_font_t *f, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *b = ui_button(pai, w, h, 18, fundo, borda, 1, f, cor, rot, cb, ud);
    lv_obj_set_pos(b, x, y);
    return b;
}

static lv_obj_t *botao(lv_obj_t *pai, int x, int y, int w, int h, const char *rot, uint32_t fundo, uint32_t borda,
                       uint32_t cor, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *b = ui_button(pai, w, h, 18, fundo, borda, 1, &font_inter_24, cor, rot, cb, ud);
    lv_obj_set_pos(b, x, y);
    return b;
}

static void chip(lv_obj_t *c, int x, int f, const char *nome, int qtd)
{
    char b[24];
    if (qtd >= 0) snprintf(b, sizeof b, "%s %d", nome, qtd);
    else snprintf(b, sizeof b, "%s", nome);
    bool on = s_filtro == f;
    lv_obj_t *o = ui_button(c, 140, 42, 21, on ? COL_IVORY : COL_CARTAO, on ? COL_IVORY : COL_BORDA, 1,
                            &font_inter_20, on ? COL_BG : COL_MUTED, b, cb_filtro, (void *)(intptr_t)f);
    lv_obj_set_pos(o, x, 92);
}

void trab_pagina_revisar(lv_obj_t *c)
{
    orbit_revisao_t *rv = orbit_revisao_novo();
    time_t em = 0;
    orbit_estado_t e = rv ? orbit_revisao_obter(rv, &em) : ORBIT_NUNCA;
    char sup[48];
    if (e == ORBIT_DESATUALIZADO) {
        char h[8];
        trab_hhmm(em, h, sizeof h);
        snprintf(sup, sizeof sup, "DESATUALIZADO ÀS %s", h);
    } else if (e == ORBIT_ATUAL) {
        snprintf(sup, sizeof sup, "SUGESTÕES DA IA · %d", rv->total);
    } else {
        snprintf(sup, sizeof sup, "SUGESTÕES DA IA");
    }
    trab_texto(c, &font_inter_20, COL_MUTED, 24, 14, sup);
    trab_texto(c, &font_inter_36, COL_IVORY, 24, 40, "Revisar");
    if (s_aviso[0]) {
        lv_obj_align(trab_texto(c, &font_inter_24, COL_VERDE, 0, 0, s_aviso), LV_ALIGN_TOP_RIGHT, -24, 48);
    }

    if (e == ORBIT_NUNCA) {
        lv_obj_t *cx = trab_caixa(c, 20, 100, 440, 120, 22);
        lv_obj_align(trab_texto(cx, &font_inter_24, COL_MUTED, 0, 0, "Indisponível"), LV_ALIGN_CENTER, 0, -14);
        lv_obj_align(trab_texto(cx, &font_inter_20, COL_MUTED, 0, 0, "Sem resposta do Orbit"), LV_ALIGN_CENTER, 0, 18);
        s_tem_sel = false;
        free(rv);
        return;
    }

    chip(c, 20, REV_FILTRO_TUDO, "Tudo", rv->total);
    chip(c, 170, ORBIT_REV_AGENDA, "Agenda", rv->qtd[ORBIT_REV_AGENDA]);
    chip(c, 320, ORBIT_REV_OPORTUNIDADE, "Oport.", rv->qtd[ORBIT_REV_OPORTUNIDADE]);

    int vis[ORBIT_REVISAO_MAX], nv = 0;
    for (int i = 0; i < rv->n; i++) {
        if (s_filtro == REV_FILTRO_TUDO || (int)rv->itens[i].grupo == s_filtro) vis[nv++] = i;
    }
    if (s_idx >= nv) s_idx = nv - 1;
    if (s_idx < 0) s_idx = 0;

    lv_obj_t *cx = trab_caixa(c, 20, 146, 440, 206, 22);
    if (nv == 0) {
        s_tem_sel = false;
        bool algum = rv->total > 0;
        lv_obj_align(trab_texto(cx, &font_inter_24, COL_MUTED, 0, 0, algum ? "Nada nesta categoria" : "Nada para revisar"),
                     LV_ALIGN_CENTER, 0, -14);
        lv_obj_align(trab_texto(cx, &font_inter_20, COL_MUTED, 0, 0,
                                algum ? "Toque em Tudo para ver o resto" : "As sugestões da IA aparecem aqui"),
                     LV_ALIGN_CENTER, 0, 18);
        free(rv);
        return;
    }

    const orbit_rev_item_t *it = &rv->itens[vis[s_idx]];
    if (!s_tem_sel || s_sel.id != it->id || strcmp(s_sel.fonte, it->fonte) != 0) s_rej_armado = false;
    s_sel = *it;
    s_tem_sel = true;

    uint32_t cor_g = cor_categoria(it->categoria);
    lv_obj_t *dot = trab_caixa(cx, 18, 20, 10, 10, -1);
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(dot, lv_color_hex(cor_g), 0);
    trab_texto(cx, &font_inter_20, cor_g, 36, 12, it->rotulo[0] ? it->rotulo : "Sugestão");
    if (it->confianca >= 0) {
        char b[12];
        snprintf(b, sizeof b, "%d%%", it->confianca);
        lv_obj_align(trab_texto(cx, &font_inter_20, COL_MUTED, 0, 0, b), LV_ALIGN_TOP_RIGHT, -16, 12);
    }
    if (it->cliente[0]) {
        lv_obj_t *cl = trab_texto(cx, &font_inter_20, COL_IVORY, 18, 40, it->cliente);
        lv_label_set_long_mode(cl, LV_LABEL_LONG_DOT);
        lv_obj_set_size(cl, 404, 24);
    }
    lv_obj_t *ti = trab_texto(cx, &font_inter_24, COL_IVORY, 18, it->cliente[0] ? 68 : 44, it->titulo);
    lv_label_set_long_mode(ti, LV_LABEL_LONG_DOT);
    lv_obj_set_size(ti, 404, it->cliente[0] ? 90 : 114);

    char det[140];
    if (it->grupo == ORBIT_REV_AGENDA && it->prazo[0]) snprintf(det, sizeof det, "Para %.2s/%.2s", it->prazo + 8, it->prazo + 5);
    else snprintf(det, sizeof det, "%s", it->detalhe);
    if (!it->pode_aprovar && !it->pode_rejeitar) snprintf(det, sizeof det, "Revise no PC");
    lv_obj_t *dt = trab_texto(cx, &font_inter_20, COL_MUTED, 18, 168, det);
    lv_label_set_long_mode(dt, LV_LABEL_LONG_DOT);
    lv_obj_set_size(dt, nv > 1 ? 246 : 404, 24);

    if (nv > 1) {
        char pos[24];
        snprintf(pos, sizeof pos, "%d/%d", s_idx + 1, nv);
        botao(cx, 270, 156, 44, 42, "<", COL_CARTAO, COL_BORDA, s_idx > 0 ? COL_IVORY : COL_DIVIDER,
              s_idx > 0 ? cb_nav : NULL, (void *)(intptr_t)-1);
        lv_obj_t *pl = trab_texto(cx, &font_inter_20, COL_MUTED, 0, 0, pos);
        lv_obj_align(pl, LV_ALIGN_TOP_LEFT, 318, 166);
        lv_obj_set_width(pl, 54);
        lv_obj_set_style_text_align(pl, LV_TEXT_ALIGN_CENTER, 0);
        botao(cx, 376, 156, 44, 42, ">", COL_CARTAO, COL_BORDA, s_idx < nv - 1 ? COL_IVORY : COL_DIVIDER,
              s_idx < nv - 1 ? cb_nav : NULL, (void *)(intptr_t)1);
    }

    botao(c, 20, 362, 140, 70, s_rej_armado ? "Confirmar" : "Descartar", it->pode_rejeitar ? COL_REJ_FUNDO : COL_CARTAO,
          it->pode_rejeitar ? (s_rej_armado ? COL_RED : COL_BORDA) : COL_BORDA, it->pode_rejeitar ? COL_RED : COL_DIVIDER,
          it->pode_rejeitar ? cb_rejeitar : NULL, NULL);
    botao(c, 170, 362, 140, 70, "Depois", COL_CARTAO, COL_BORDA, COL_IVORY, cb_depois, NULL);
    char apr[24];
    const lv_font_t *f_apr = rotulo_aprovar(it, apr, sizeof apr);
    botao_f(c, 320, 362, 140, 70, apr, it->pode_aprovar ? COL_APR_FUNDO : COL_CARTAO, COL_BORDA,
            it->pode_aprovar ? COL_VERDE : COL_DIVIDER, f_apr, it->pode_aprovar ? cb_aprovar : NULL, NULL);
    free(rv);
}

// Harness/simulador: 8 aprovar, 9 rejeitar (dois toques), 10 depois.
bool trab_revisar_teste(int passo)
{
    if (passo == 8) cb_aprovar(NULL);
    else if (passo == 9) cb_rejeitar(NULL);
    else if (passo == 10) cb_depois(NULL);
    else return false;
    return true;
}
