#include "trabalho_ui.h"
#include "trabalho_ui_int.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "alarms.h"
#include "descanso_eco.h"
#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "fonts.h"
#include "nav.h"
#include "sdcard_store.h"
#include "settings_ui.h"
#include "tasks_ui.h"
#include "wifi_ui.h"

#define N_PAGINAS 7
#define PAG_REVISAR 4

trab_ctx_t g_trab;

static lv_obj_t *s_conteudo, *s_pontos[N_PAGINAS], *s_lista;
static lv_timer_t *s_timer, *s_timer_botoes;
static int s_pagina, s_lista_y, s_lista_h, s_ag_qtd, s_msg_idx;
static bool s_reset_rolagem, s_oculto, s_linhas_orbit;
static uint32_t s_assin;

typedef struct { uint32_t id; char titulo[72]; char cliente[32]; char hora[6]; char alarme[6]; } linha_sel_t;
static linha_sel_t *s_linhas;           // PSRAM: até 40 linhas
static orbit_agenda_item_t *s_ag_itens;  // PSRAM: até ORBIT_AGENDA_MAX itens

static void montar(void);

static const char *const k_mes[] = {"JAN", "FEV", "MAR", "ABR", "MAI", "JUN", "JUL", "AGO", "SET", "OUT", "NOV", "DEZ"};
static const char *const k_dia[] = {"DOM", "SEG", "TER", "QUA", "QUI", "SEX", "SÁB"};

void trab_copiar_utf8(char *dst, size_t n, const char *src)
{
    if (!dst || !n) return;
    if (!src) { dst[0] = 0; return; }
    size_t k = strnlen(src, n - 1);
    if (k == n - 1 && src[k] && ((unsigned char)src[k] & 0xC0) == 0x80)
        while (k > 0 && ((unsigned char)src[k] & 0xC0) == 0x80) k--;
    memcpy(dst, src, k);
    dst[k] = 0;
}

void trab_hhmm(time_t t, char *o, size_t n)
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

void trab_espera_txt(int min, char *b, size_t n)
{
    if (min < 60) snprintf(b, n, "%d min", min);
    else if (min < 1440) snprintf(b, n, "%d h %02d min", min / 60, min % 60);
    else snprintf(b, n, "%d d %d h", min / 1440, (min % 1440) / 60);
}

int trab_espera_agora(const orbit_mensagem_t *m, time_t recebido)
{
    int extra = recebido > 0 ? (int)((time(NULL) - recebido) / 60) : 0;
    return m->espera_min + (extra > 0 ? extra : 0);
}

const char *trab_nome_ou_padrao(const char *n) { return (n && n[0]) ? n : "Contato sem nome"; }

lv_obj_t *trab_caixa(lv_obj_t *pai, int x, int y, int w, int h, int raio)
{
    lv_obj_t *o = lv_obj_create(pai);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    if (raio >= 0) {
        lv_obj_set_style_bg_color(o, lv_color_hex(COL_CARTAO), 0);
        lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(o, raio, 0);
        lv_obj_set_style_border_color(o, lv_color_hex(COL_BORDA), 0);
        lv_obj_set_style_border_width(o, 1, 0);
    }
    return o;
}

lv_obj_t *trab_texto(lv_obj_t *pai, const lv_font_t *f, uint32_t cor, int x, int y, const char *t)
{
    lv_obj_t *l = ui_label(pai, f, cor, t);
    lv_obj_set_pos(l, x, y);
    return l;
}

lv_obj_t *trab_botao_xy(int x, int y, int w, int h, const char *rotulo, uint32_t fundo, uint32_t borda,
                        uint32_t cor, const lv_font_t *f, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *b = ui_button(g_trab.overlay, w, h, 14, fundo, borda, 1, f, cor, rotulo, cb, ud);
    lv_obj_set_pos(b, x, y);
    return b;
}

void trab_botao_h(int y, int h, const char *rotulo, uint32_t fundo, uint32_t cor, lv_event_cb_t cb)
{
    lv_obj_t *b = ui_button(g_trab.overlay, 432, h, 20, fundo, COL_BORDA, 1, &font_inter_24, cor, rotulo, cb, NULL);
    lv_obj_set_pos(b, 24, y);
}

void trab_botao_largo(int y, const char *rotulo, uint32_t fundo, uint32_t cor, lv_event_cb_t cb)
{
    trab_botao_h(y, 64, rotulo, fundo, cor, cb);
}

void trab_botao_meio(int x, int y, const char *rotulo, uint32_t fundo, uint32_t cor, lv_event_cb_t cb)
{
    lv_obj_t *b = ui_button(g_trab.overlay, 210, 72, 20, fundo, COL_BORDA, 1, &font_inter_24, cor, rotulo, cb, NULL);
    lv_obj_set_pos(b, x, y);
}

void trab_texto_rolavel(int y, int h, const char *t)
{
    lv_obj_t *cx = trab_caixa(g_trab.overlay, 24, y, 432, h, 18);
    lv_obj_add_flag(cx, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(cx, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(cx, LV_SCROLLBAR_MODE_ACTIVE);
    lv_obj_t *lb = trab_texto(cx, &font_inter_24, COL_IVORY, 14, 10, t);
    lv_label_set_long_mode(lb, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(lb, 392);
    g_trab.ov_caixa = cx;
}

void trab_novo_overlay(const char *titulo)
{
    if (g_trab.ov == OV_NENHUM) nav_push_back(trab_ov_voltar);
    if (g_trab.overlay) lv_obj_delete(g_trab.overlay);
    g_trab.ov_dyn = g_trab.ov_caixa = NULL;
    trab_agenda_limpar_refs();
    g_trab.overlay = trab_caixa(g_trab.painel, 0, 0, 480, 480, -1);
    lv_obj_set_style_bg_color(g_trab.overlay, lv_color_hex(COL_BG), 0);
    lv_obj_set_style_bg_opa(g_trab.overlay, LV_OPA_COVER, 0);
    lv_obj_add_flag(g_trab.overlay, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *t = trab_texto(g_trab.overlay, &font_inter_36, COL_IVORY, 24, 36, titulo);
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_obj_set_size(t, 432, 44);
}

void trab_fechar_overlay(void)
{
    nav_pop_back(trab_ov_voltar);
    if (g_trab.overlay) lv_obj_delete(g_trab.overlay);
    g_trab.overlay = NULL;
    g_trab.ov = OV_NENHUM;
    g_trab.ov_dyn = g_trab.ov_caixa = NULL;
    trab_agenda_limpar_refs();
    g_trab.forcar = true;
    montar();
}

void trab_cb_fechar(lv_event_t *ev) { (void)ev; trab_fechar_overlay(); }

void trab_remontar(void)
{
    if (g_trab.overlay) return;
    g_trab.forcar = true;
    montar();
}

void trab_ov_voltar(void)
{
    if (!g_trab.overlay) return;
    if (trab_agenda_voltar_passo()) return;
    if (trab_msg_voltar_passo()) return;
    trab_fechar_overlay();
}

static void cabecalho(const char *sup, const char *titulo)
{
    trab_texto(s_conteudo, &font_inter_20, COL_MUTED, 24, 14, sup);
    trab_texto(s_conteudo, &font_inter_36, COL_IVORY, 24, 40, titulo);
}

static void contagem_txt(int v, char *b, size_t n)
{
    if (v == ORBIT_AUSENTE) snprintf(b, n, "—");
    else snprintf(b, n, "%d", v);
}

static void cb_ir_pag(lv_event_t *ev)
{
    if (nav_gesture_consumed()) return;
    trabalho_ui_ir((int)(intptr_t)lv_event_get_user_data(ev));
}

static lv_obj_t *cartao_num(int x, int y, int w, int h, int v, const char *legenda, uint32_t cor_alerta, bool atual)
{
    char b[8];
    lv_obj_t *c = trab_caixa(s_conteudo, x, y, w, h, 16);
    contagem_txt(v, b, sizeof b);
    uint32_t cor = v == ORBIT_AUSENTE || !atual ? COL_MUTED : (v > 0 && cor_alerta ? cor_alerta : COL_IVORY);
    lv_obj_t *num = trab_texto(c, &font_inter_36, cor, 0, 8, b);
    lv_obj_align(num, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_t *lg = trab_texto(c, &font_inter_20, COL_MUTED, 0, 0, legenda);
    lv_label_set_long_mode(lg, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(lg, w - 4);
    lv_obj_set_style_text_align(lg, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(lg, LV_ALIGN_TOP_MID, 0, 44);
    return c;
}

static void pagina_hoje(const orbit_resumo_t *r, orbit_estado_t e, time_t recebido)
{
    bool atual = e == ORBIT_ATUAL;
    char b[64], h[8];
    time_t agora = time(NULL);
    struct tm tm_;
    localtime_r(&agora, &tm_);
    snprintf(b, sizeof b, "%s, %02d %s", k_dia[tm_.tm_wday], tm_.tm_mday, k_mes[tm_.tm_mon]);
    cabecalho(b, "Hoje");

    if (e == ORBIT_NUNCA) snprintf(b, sizeof b, "Indisponível");
    else {
        trab_hhmm(recebido, h, sizeof h);
        snprintf(b, sizeof b, atual ? "Atualizado %s" : "Desatualizado às %s", h);
    }
    lv_obj_t *est = trab_texto(s_conteudo, &font_inter_20, atual ? COL_MUTED : (e == ORBIT_NUNCA ? COL_MUTED : COL_AMBER), 0, 14, b);
    lv_obj_align(est, LV_ALIGN_TOP_RIGHT, -24, 14);

    lv_obj_t *hero = trab_caixa(s_conteudo, 20, 100, 440, 128, 24);
    const char *tag = NULL, *tit = "Indisponível", *sub = "";
    uint32_t cor_sub = COL_MUTED;
    int falhas = (r->automacoes_falhas > 0 ? r->automacoes_falhas : 0) + (r->envios_falhas > 0 ? r->envios_falhas : 0);
    if (e == ORBIT_NUNCA) { tit = "Indisponível"; sub = "Sem resposta do Orbit"; }
    else if (atual && r->atrasados > 0) {
        tag = "AGORA"; tit = "Retorno atrasado"; cor_sub = COL_LARANJA;
        snprintf(b, sizeof b, r->atrasados == 1 ? "1 follow-up vencido" : "%d follow-ups vencidos", r->atrasados);
        sub = b;
    } else if (atual && falhas) {
        tag = "FALHA"; tit = "Algo falhou"; cor_sub = COL_RED;
        snprintf(b, sizeof b, falhas == 1 ? "1 falha de automação ou envio" : "%d falhas de automação ou envio", falhas);
        sub = b;
    } else if (!r->prox_retorno_ok) { tit = "Próximo retorno"; sub = "Indisponível"; }
    else if (r->prox_retorno == 0) { tit = "Tudo em dia"; sub = "Sem retorno com horário"; cor_sub = atual ? COL_MUTED : COL_DIVIDER; }
    else {
        trab_hhmm(r->prox_retorno, h, sizeof h);
        tit = "Próximo retorno";
        snprintf(b, sizeof b, mesmo_dia(r->prox_retorno, agora) ? "Hoje às %s" : "Às %s", h);
        sub = b; cor_sub = atual ? COL_IVORY : COL_MUTED;
    }
    int y0 = 16;
    if (tag) {
        lv_obj_t *pill = trab_caixa(hero, 16, 10, 100, 30, LV_RADIUS_CIRCLE);
        lv_obj_set_style_bg_color(pill, lv_color_hex(0x3A1E10), 0);
        lv_obj_set_style_border_width(pill, 0, 0);
        lv_obj_center(trab_texto(pill, &font_inter_20, COL_LARANJA, 0, 0, tag));
        y0 = 46;
    }
    trab_texto(hero, &font_inter_36, atual ? COL_IVORY : COL_MUTED, 16, y0 + (tag ? 0 : 10), tit);
    trab_texto(hero, &font_inter_20, cor_sub, 16, y0 + (tag ? 44 : 50), sub);
    lv_obj_add_flag(hero, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(hero, cb_ir_pag, LV_EVENT_CLICKED, (void *)(intptr_t)2);

    lv_obj_t *c_sr = cartao_num(20, 238, 142, 100, r->sem_resposta, "Sem resposta", COL_LARANJA, atual);
    lv_obj_add_flag(c_sr, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(c_sr, cb_ir_pag, LV_EVENT_CLICKED, (void *)(intptr_t)1);

    lv_obj_t *c_ra = cartao_num(169, 238, 142, 100, r->rascunhos, "Rascunhos", 0, atual);
    lv_obj_add_flag(c_ra, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(c_ra, cb_ir_pag, LV_EVENT_CLICKED, (void *)(intptr_t)1);

    lv_obj_t *c_rt = cartao_num(318, 238, 142, 100, r->pend_hoje, "Retornos", 0, atual);
    lv_obj_add_flag(c_rt, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(c_rt, cb_ir_pag, LV_EVENT_CLICKED, (void *)(intptr_t)2);

    trab_texto(s_conteudo, &font_inter_24, COL_IVORY, 24, 346, "Agenda");
    time_t al = 0;
    char al_nome[24] = "";
    if (alarms_next(agora, &al, al_nome, sizeof al_nome)) {
        trab_hhmm(al, h, sizeof h);
        snprintf(b, sizeof b, "Alarme %s", h);
        lv_obj_align(trab_texto(s_conteudo, &font_inter_20, COL_MUTED, 0, 0, b), LV_ALIGN_TOP_RIGHT, -24, 350);
    }
    lv_obj_t *ag = trab_caixa(s_conteudo, 20, 380, 440, 54, 16);
    lv_obj_add_flag(ag, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(ag, cb_ir_pag, LV_EVENT_CLICKED, (void *)(intptr_t)3);
    orbit_agenda_item_t ag1 = {0};
    bool ag_cal_ok = false;
    int ag_tot = 0;
    bool ag_tem = orbit_agenda_primeiro(&ag1, &ag_cal_ok, &ag_tot, agora);
    if (r->prox_compromisso_ok && r->prox_compromisso) {
        trab_hhmm(r->prox_compromisso, h, sizeof h);
        const char *rot = (ag_tem && ag1.tipo == ORBIT_AGENDA_CALENDAR && strcmp(ag1.hora, h) == 0)
                              ? ag1.titulo : "Próximo compromisso";
        lv_obj_align(trab_texto(ag, &font_inter_24, COL_IVORY, 0, 0, h), LV_ALIGN_LEFT_MID, 16, 0);
        lv_obj_t *lb = trab_texto(ag, &font_inter_24, COL_MUTED, 0, 0, rot);
        lv_label_set_long_mode(lb, LV_LABEL_LONG_DOT);
        lv_obj_set_size(lb, 304, 30);
        lv_obj_align(lb, LV_ALIGN_LEFT_MID, 112, 0);
    } else if (ag_tem) {
        const char *tag_ag = ag1.hora[0] ? ag1.hora : (ag1.dia_todo ? "Dia todo" : "Hoje");
        lv_obj_align(trab_texto(ag, &font_inter_24, ag1.hora[0] ? COL_IVORY : COL_LARANJA, 0, 0, tag_ag), LV_ALIGN_LEFT_MID, 16, 0);
        int x_tit = ag1.dia_todo && !ag1.hora[0] ? 128 : 112;
        lv_obj_t *lb = trab_texto(ag, &font_inter_24, COL_MUTED, 0, 0, ag1.titulo);
        lv_label_set_long_mode(lb, LV_LABEL_LONG_DOT);
        lv_obj_set_size(lb, ag_tot > 1 ? 440 - x_tit - 68 : 440 - x_tit - 16, 30);
        lv_obj_align(lb, LV_ALIGN_LEFT_MID, x_tit, 0);
        if (ag_tot > 1) {
            snprintf(b, sizeof b, "+%d", ag_tot - 1);
            lv_obj_align(trab_texto(ag, &font_inter_20, COL_MUTED, 0, 0, b), LV_ALIGN_RIGHT_MID, -16, 0);
        }
    } else {
        bool indisp = !r->prox_compromisso_ok && !ag_cal_ok;
        lv_obj_center(trab_texto(ag, &font_inter_24, COL_MUTED, 0, 0, indisp ? "Indisponível" : "Sem compromisso"));
    }
}

static void linha_info(int y, const char *rotulo, const char *valor, uint32_t cor_valor)
{
    lv_obj_t *c = trab_caixa(s_conteudo, 20, y, 440, 46, 14);
    lv_obj_align(trab_texto(c, &font_inter_20, COL_MUTED, 0, 0, rotulo), LV_ALIGN_LEFT_MID, 16, 0);
    lv_obj_align(trab_texto(c, &font_inter_24, cor_valor, 0, 0, valor), LV_ALIGN_RIGHT_MID, -16, 0);
}

static void faixa_espera(int x, const char *rotulo, int n, bool atual, uint32_t cor_alerta)
{
    char b[8];
    lv_obj_t *c = trab_caixa(s_conteudo, x, 230, 140, 42, 14);
    contagem_txt(n, b, sizeof b);
    uint32_t cor = n == ORBIT_AUSENTE || !atual ? COL_MUTED : (n > 0 && cor_alerta ? cor_alerta : COL_IVORY);
    lv_obj_align(trab_texto(c, &font_inter_20, COL_MUTED, 0, 0, rotulo), LV_ALIGN_LEFT_MID, 12, 0);
    lv_obj_align(trab_texto(c, &font_inter_24, cor, 0, 0, b), LV_ALIGN_RIGHT_MID, -12, 0);
}

static void cb_msg_nav(lv_event_t *ev)
{
    if (nav_gesture_consumed()) return;
    int d = (int)(intptr_t)lv_event_get_user_data(ev);
    int q = orbit_mensagens_qtd();
    if (q <= 1) return;
    s_msg_idx = (s_msg_idx + d + q) % q;
    g_trab.forcar = true;
    montar();
}

static void pagina_mensagens(const orbit_resumo_t *r, bool atual)
{
    cabecalho("CONVERSAS", "Mensagens");
    cartao_num(20, 92, 216, 84, r->sem_resposta, "Sem resposta", COL_LARANJA, atual);
    cartao_num(244, 92, 216, 84, r->rascunhos, "Rascunhos", 0, atual);

    char b[24] = "—";
    uint32_t cor = COL_MUTED;
    if (r->espera_max_min != ORBIT_AUSENTE) {
        trab_espera_txt(r->espera_max_min, b, sizeof b);
        cor = !atual ? COL_MUTED : (r->espera_max_min >= 240 ? COL_LARANJA : COL_IVORY);
    } else if (r->sem_resposta == 0) {
        snprintf(b, sizeof b, "Nenhuma");
    }
    linha_info(182, "Mais antiga esperando", b, cor);
    faixa_espera(20, "< 1 h", r->espera_ate1h, atual, 0);
    faixa_espera(170, "1–4 h", r->espera_1a4h, atual, 0);
    faixa_espera(320, "> 4 h", r->espera_mais4h, atual, COL_LARANJA);

    int q = orbit_mensagens_qtd();
    if (q <= 0 || s_msg_idx >= q) s_msg_idx = 0;
    orbit_mensagem_t *m = heap_caps_calloc(1, sizeof *m, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!m) m = calloc(1, sizeof *m);
    time_t em = 0;
    orbit_estado_t e = m ? orbit_mensagem_obter_idx(s_msg_idx, m, &em) : ORBIT_NUNCA;
    lv_obj_t *c = trab_caixa(s_conteudo, 20, 278, 440, 156, 20);
    if (!m || e == ORBIT_NUNCA || !m->tem) {
        lv_obj_center(trab_texto(c, &font_inter_24, COL_MUTED, 0, 0,
                                 e == ORBIT_NUNCA ? "Mensagens indisponíveis" : "Nenhuma esperando resposta"));
        free(m);
        return;
    }
    bool velha = e == ORBIT_DESATUALIZADO;
    int min = trab_espera_agora(m, em);
    trab_espera_txt(min, b, sizeof b);
    if (q > 1) {
        char nav_txt[48];
        snprintf(nav_txt, sizeof nav_txt, "%d/%d · FILA", s_msg_idx + 1, q);
        trab_texto(c, &font_inter_20, COL_MUTED, 16, 12, nav_txt);
    } else {
        trab_texto(c, &font_inter_20, COL_MUTED, 16, 12, "MAIS ANTIGA SEM RESPOSTA");
    }
    lv_obj_align(trab_texto(c, &font_inter_20, velha ? COL_MUTED : (min >= 240 ? COL_LARANJA : COL_IVORY), 0, 0, b),
                 LV_ALIGN_TOP_RIGHT, q > 1 ? -96 : -16, 12);
    lv_obj_t *nome = trab_texto(c, &font_inter_24, velha ? COL_MUTED : COL_IVORY, 16, 40, trab_nome_ou_padrao(m->nome));
    lv_label_set_long_mode(nome, LV_LABEL_LONG_DOT);
    lv_obj_set_width(nome, q > 1 ? 328 : 408);
    lv_obj_t *tx = trab_texto(c, &font_inter_20, COL_MUTED, 16, 72, m->texto[0] ? m->texto : "(sem texto)");
    lv_label_set_long_mode(tx, LV_LABEL_LONG_DOT);
    lv_obj_set_size(tx, 408, 72);
    free(m);
    lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(c, trab_abrir_msg, LV_EVENT_CLICKED, (void *)(intptr_t)s_msg_idx);
    if (q > 1) {
        lv_obj_t *ba = ui_button(c, 36, 32, 10, COL_BG, COL_BORDA, 1, &font_inter_20, COL_IVORY, "<", cb_msg_nav, (void *)(intptr_t)-1);
        lv_obj_set_pos(ba, 352, 8);
        lv_obj_t *bp = ui_button(c, 36, 32, 10, COL_BG, COL_BORDA, 1, &font_inter_20, COL_IVORY, ">", cb_msg_nav, (void *)(intptr_t)1);
        lv_obj_set_pos(bp, 392, 8);
    }
}

static void marcar_feita(lv_event_t *ev)
{
    int i = (int)(uintptr_t)lv_event_get_user_data(ev);
    if (!s_linhas || i < 0 || i >= ORBIT_TAREFAS_MAX) return;
    uint32_t id = s_linhas[i].id;
    // Usa a origem da linha desenhada, não a fonte que pode ter chegado depois.
    if (s_linhas_orbit) orbit_tarefa_concluir(id);
    else tasks_complete_id(id);
    montar();
}

static void abrir_linha_i_idx(int i)
{
    if (s_linhas && i >= 0 && i < ORBIT_TAREFAS_MAX) {
        trab_abrir_tarefa_detalhe(s_linhas[i].id, s_linhas[i].titulo, s_linhas[i].cliente,
                                  s_linhas[i].hora, s_linhas[i].alarme, s_linhas_orbit);
    }
}

static void abrir_linha_i(lv_event_t *ev) { abrir_linha_i_idx((int)(uintptr_t)lv_event_get_user_data(ev)); }
static void cb_nova_tarefa(lv_event_t *ev) { (void)ev; trab_abrir_nova_tarefa(); }

typedef struct {
    uint32_t id;
    char titulo[72];
    char cliente[32];
    char hora[6];
    char alarme_hhmm[6];
    bool alarme, atrasada, feita;
} linha_t;

static void pagina_meu_dia(void)
{
    linha_t *l = heap_caps_calloc(ORBIT_TAREFAS_MAX, sizeof *l, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    orbit_tarefas_t *ot = orbit_tarefas_novo();
    if (!s_linhas) s_linhas = heap_caps_calloc(ORBIT_TAREFAS_MAX, sizeof *s_linhas, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!l || !ot || !s_linhas) { free(l); free(ot); return; }
    int n = 0, feitas = 0, total_orbit = 0;
    bool velho = false, do_orbit = false;
    time_t recebido = 0;
    orbit_estado_t e = orbit_tarefas_obter(ot, &recebido);
    if (e != ORBIT_NUNCA) {
        do_orbit = true;
        velho = e == ORBIT_DESATUALIZADO;
        total_orbit = ot->total;
        for (int i = 0; i < ot->n && n < ORBIT_TAREFAS_MAX; i++) {
            linha_t *x = &l[n++];
            x->id = ot->t[i].id;
            trab_copiar_utf8(x->titulo, sizeof x->titulo, ot->t[i].titulo);
            trab_copiar_utf8(x->cliente, sizeof x->cliente, ot->t[i].cliente);
            snprintf(x->hora, sizeof x->hora, "%s", ot->t[i].hora);
            snprintf(x->alarme_hhmm, sizeof x->alarme_hhmm, "%s", ot->t[i].alarme);
            x->alarme = ot->t[i].alarme[0] != 0;
            x->atrasada = ot->t[i].atrasada;
            x->feita = ot->t[i].feita;
        }
    } else {
        time_t agora = time(NULL);
        struct tm d;
        localtime_r(&agora, &d);
        d.tm_hour = 0; d.tm_min = 0; d.tm_sec = 0;
        int64_t ini = (int64_t)mktime(&d), fim = ini + 86399;
        task_brief_t t[7];
        int k = tasks_list_due(1, fim, t, 7);
        for (int i = 0; i < k; i++) {
            linha_t *x = &l[n++];
            x->id = t[i].id;
            trab_copiar_utf8(x->titulo, sizeof x->titulo, t[i].title);
            trab_hhmm((time_t)t[i].due_ts, x->hora, sizeof x->hora);
            x->alarme = t[i].reminder;
            x->atrasada = t[i].due_ts < ini;
            x->feita = false;
        }
    }
    s_linhas_orbit = do_orbit;
    for (int i = 0; i < n; i++) {
        s_linhas[i].id = l[i].id;
        trab_copiar_utf8(s_linhas[i].titulo, sizeof s_linhas[i].titulo, l[i].titulo);
        trab_copiar_utf8(s_linhas[i].cliente, sizeof s_linhas[i].cliente, l[i].cliente);
        snprintf(s_linhas[i].hora, sizeof s_linhas[i].hora, "%s", l[i].hora);
        snprintf(s_linhas[i].alarme, sizeof s_linhas[i].alarme, "%s", l[i].alarme_hhmm);
        feitas += l[i].feita;
    }
    char b[48];
    bool v1_com_cliente = do_orbit && !ot->v2 && ot->com_cliente > 0;
    if (velho) {
        char h[8];
        trab_hhmm(recebido, h, sizeof h);
        snprintf(b, sizeof b, "DESATUALIZADO ÀS %s", h);
    } else if (n && total_orbit > n) snprintf(b, sizeof b, "%d TAREFAS · %d AQUI", total_orbit, n);
    else if (n) snprintf(b, sizeof b, "FEITAS %d DE %d", feitas, n);
    else if (v1_com_cliente) snprintf(b, sizeof b, "NO ORBIT");
    else snprintf(b, sizeof b, "SEM PENDÊNCIAS");
    cabecalho(b, "Meu Dia");
    orbit_tarefa_envio_t envio = do_orbit ? orbit_tarefa_envio() : ORBIT_TAREFA_SEM_ACAO;
    const char *aviso = envio == ORBIT_TAREFA_ENVIANDO ? "Sincronizando…"
                      : envio == ORBIT_TAREFA_NAO_CONFIRMADA ? "Orbit não confirmou"
                      : envio == ORBIT_TAREFA_CONFIRMADA ? "Orbit confirmou" : NULL;
    if (aviso) {
        uint32_t cor = envio == ORBIT_TAREFA_NAO_CONFIRMADA ? COL_AMBER : COL_MUTED;
        lv_obj_align(trab_texto(s_conteudo, &font_inter_20, cor, 0, 0, aviso), LV_ALIGN_TOP_RIGHT, -24, ot->v2 ? 10 : 58);
    }
    if (do_orbit && ot->v2) {
        lv_obj_t *bn = ui_button(s_conteudo, 108, 42, 14, COL_CARTAO, COL_LARANJA, 1,
                                 &font_inter_20, COL_LARANJA, "+ Nova", cb_nova_tarefa, NULL);
        lv_obj_set_pos(bn, 348, 36);
    }

    lv_obj_t *c = trab_caixa(s_conteudo, 20, 100, 440, 336, 24);
    if (n == 0) {
        char m[64];
        if (v1_com_cliente) {
            snprintf(m, sizeof m, ot->com_cliente == 1 ? "1 tarefa de cliente" : "%d tarefas de clientes", ot->com_cliente);
            lv_obj_align(trab_texto(c, &font_inter_36, COL_IVORY, 0, 0, m), LV_ALIGN_CENTER, 0, -22);
            lv_obj_align(trab_texto(c, &font_inter_20, COL_MUTED, 0, 0, "ficam no notebook"), LV_ALIGN_CENTER, 0, 28);
        } else {
            lv_obj_center(trab_texto(c, &font_inter_24, COL_MUTED, 0, 0, do_orbit ? "Tudo feito por hoje" : "Sem tarefas hoje"));
        }
        free(l);
        free(ot);
        return;
    }
    lv_obj_add_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(c, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(c, LV_SCROLLBAR_MODE_ACTIVE);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    s_lista = c;
    int y = 4;
    for (int i = 0; i < n; i++) {
        const linha_t *x = &l[i];
        int h_linha = x->cliente[0] ? 68 : 56;
        lv_obj_t *circ = trab_caixa(c, 12, y + (h_linha - 34) / 2, 34, 34, -1);
        lv_obj_set_style_radius(circ, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(circ, 2, 0);
        lv_obj_set_style_border_color(circ, lv_color_hex(x->feita ? COL_LARANJA : x->atrasada ? COL_RED : COL_MUTED), 0);
        if (x->feita) {
            lv_obj_set_style_bg_color(circ, lv_color_hex(COL_LARANJA), 0);
            lv_obj_set_style_bg_opa(circ, LV_OPA_COVER, 0);
        } else if (envio != ORBIT_TAREFA_ENVIANDO) {
            lv_obj_add_flag(circ, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_set_ext_click_area(circ, 8);
            lv_obj_add_event_cb(circ, marcar_feita, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
        }
        lv_obj_t *tit = trab_texto(c, &font_inter_24, x->feita || velho ? COL_MUTED : COL_IVORY, 60, y + (x->cliente[0] ? 8 : 13), x->titulo);
        lv_label_set_long_mode(tit, LV_LABEL_LONG_DOT);
        lv_obj_set_size(tit, x->hora[0] ? 250 : 360, 30);
        if (x->feita) lv_obj_set_style_text_decor(tit, LV_TEXT_DECOR_STRIKETHROUGH, 0);
        if (x->cliente[0]) {
            lv_obj_t *cl = trab_texto(c, &font_inter_20, COL_MUTED, 60, y + 38, x->cliente);
            lv_label_set_long_mode(cl, LV_LABEL_LONG_DOT);
            lv_obj_set_size(cl, 360, 24);
        }
        if (!x->feita && envio != ORBIT_TAREFA_ENVIANDO) {
            lv_obj_t *area = trab_caixa(c, 56, y, 376, h_linha, -1);
            lv_obj_add_flag(area, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_add_event_cb(area, abrir_linha_i, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
        }
        if (x->hora[0]) {
            char hb[12];
            snprintf(hb, sizeof hb, "%s%s", x->hora, x->alarme ? " *" : "");
            lv_obj_align(trab_texto(c, &font_inter_20, x->atrasada && !x->feita ? COL_RED : COL_MUTED, 0, 0, hb),
                         LV_ALIGN_TOP_RIGHT, -16, y + (x->cliente[0] ? 10 : 16));
        }
        y += h_linha;
        ui_divider(c, 60, y - 1, 360);
    }
    if (total_orbit > n) {
        snprintf(b, sizeof b, "+ %d no Orbit", total_orbit - n);
        lv_obj_align(trab_texto(c, &font_inter_20, COL_MUTED, 0, 0, b), LV_ALIGN_TOP_MID, 0, y + 8);
        y += 40;
    }
    s_lista_h = y + 8;
    if (v1_com_cliente) {
        snprintf(b, sizeof b, ot->com_cliente == 1 ? "1 retorno no Orbit" : "%d retornos no Orbit", ot->com_cliente);
        lv_obj_align(trab_texto(s_conteudo, &font_inter_20, COL_MUTED, 0, 0, b), LV_ALIGN_TOP_RIGHT, -24, 20);
    }
    free(l);
    free(ot);
}

static void abrir_agenda_i_idx(int i)
{
    if (s_ag_itens && i >= 0 && i < s_ag_qtd) trab_abrir_agenda_item(&s_ag_itens[i]);
}

static void abrir_agenda_i(lv_event_t *ev) { abrir_agenda_i_idx((int)(uintptr_t)lv_event_get_user_data(ev)); }

static void pagina_agenda(const orbit_resumo_t *r)
{
    orbit_agenda_t *ag = orbit_agenda_novo();
    time_t ag_em = 0;
    orbit_estado_t ea = ag ? orbit_agenda_obter(ag, &ag_em) : ORBIT_NUNCA;
    char sup[48];
    if (ea == ORBIT_DESATUALIZADO) {
        char h[8];
        trab_hhmm(ag_em, h, sizeof h);
        snprintf(sup, sizeof sup, "DESATUALIZADO ÀS %s", h);
    } else if (ea != ORBIT_NUNCA && ag->total > 0) {
        int atras = 0;
        for (int i = 0; i < ag->n; i++) atras += ag->itens[i].atrasado ? 1 : 0;
        if (atras) snprintf(sup, sizeof sup, atras == 1 ? "%d ITENS · %d ATRASADO" : "%d ITENS · %d ATRASADOS", ag->total, atras);
        else snprintf(sup, sizeof sup, ag->total == 1 ? "1 ITEM" : "%d ITENS", ag->total);
    } else {
        snprintf(sup, sizeof sup, "HOJE E PRÓXIMOS DIAS");
    }
    cabecalho(sup, "Agenda");
    if (ea != ORBIT_NUNCA && !ag->calendario_ok) {
        lv_obj_align(trab_texto(s_conteudo, &font_inter_20, COL_AMBER, 0, 14, "Google Agenda off"), LV_ALIGN_TOP_RIGHT, -24, 14);
    }

    if (ea == ORBIT_NUNCA) {
        lv_obj_t *c = trab_caixa(s_conteudo, 20, 100, 440, 110, 22);
        char h[8];
        if (r->prox_compromisso_ok && r->prox_compromisso) {
            trab_hhmm(r->prox_compromisso, h, sizeof h);
            lv_obj_align(trab_texto(c, &font_inter_36, COL_LARANJA, 0, 0, h), LV_ALIGN_CENTER, 0, -20);
            lv_obj_align(trab_texto(c, &font_inter_24, COL_MUTED, 0, 0, "Próximo compromisso"), LV_ALIGN_CENTER, 0, 22);
        } else {
            lv_obj_center(trab_texto(c, &font_inter_24, COL_MUTED, 0, 0, r->prox_compromisso_ok ? "Sem compromisso hoje" : "Indisponível"));
        }
        free(ag);
        return;
    }

    lv_obj_t *c = trab_caixa(s_conteudo, 20, 100, 440, 336, 24);
    if (ag->n == 0) {
        lv_obj_center(trab_texto(c, &font_inter_24, COL_MUTED, 0, 0,
                                 ag->calendario_ok ? "Nada na agenda" : "Google Agenda indisponível"));
        free(ag);
        return;
    }

    lv_obj_add_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(c, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(c, LV_SCROLLBAR_MODE_ACTIVE);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    s_lista = c;

    if (!s_ag_itens) s_ag_itens = heap_caps_calloc(ORBIT_AGENDA_MAX, sizeof *s_ag_itens, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_ag_qtd = (s_ag_itens && ag->n > 0) ? ag->n : 0;
    if (s_ag_qtd > ORBIT_AGENDA_MAX) s_ag_qtd = ORBIT_AGENDA_MAX;
    if (s_ag_qtd > 0) memcpy(s_ag_itens, ag->itens, (size_t)s_ag_qtd * sizeof *s_ag_itens);

    char amanha[11] = "";
    {
        time_t t = time(NULL) + 86400;
        struct tm tm_;
        localtime_r(&t, &tm_);
        strftime(amanha, sizeof amanha, "%Y-%m-%d", &tm_);
    }
    int y = 4;
    for (int i = 0; i < ag->n; i++) {
        const orbit_agenda_item_t *it = &ag->itens[i];
        const int h_linha = 68;
        lv_obj_t *dot = trab_caixa(c, 18, y + 19, 10, 10, -1);
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(dot, lv_color_hex(it->atrasado ? COL_RED :
                                                    it->tipo == ORBIT_AGENDA_CALENDAR ? COL_LARANJA : COL_OBSERVAR), 0);

        lv_obj_t *tit = trab_texto(c, &font_inter_24, COL_IVORY, 40, y + 8, it->titulo);
        lv_label_set_long_mode(tit, LV_LABEL_LONG_DOT);
        lv_obj_set_size(tit, it->hora[0] ? 278 : 272, 30);

        char tag_buf[20];
        const char *tag_h = it->hora[0] ? tag_buf : (it->dia_todo ? "Dia todo" : "Sem hora");
        if (it->hora[0]) snprintf(tag_buf, sizeof tag_buf, "%s%s", it->hora, it->alarme[0] ? " *" : "");
        uint32_t cor_h = it->hora[0] ? (it->alarme[0] ? COL_LARANJA : COL_IVORY) : (it->dia_todo ? COL_LARANJA : COL_MUTED);
        if (it->em[0]) {  // v2: outro dia (atrasado ou próximos)
            if (!strcmp(it->em, amanha)) snprintf(tag_buf, sizeof tag_buf, "Amanhã");
            else snprintf(tag_buf, sizeof tag_buf, "%.2s/%.2s", it->em + 8, it->em + 5);
            tag_h = tag_buf;
            cor_h = it->atrasado ? COL_RED : COL_MUTED;
        }
        lv_obj_align(trab_texto(c, &font_inter_20, cor_h, 0, 0, tag_h), LV_ALIGN_TOP_RIGHT, -16, y + 11);

        const char *sub_base = it->cliente[0] ? it->cliente :
                               (it->tipo == ORBIT_AGENDA_CALENDAR ? "Google Agenda" : "Retorno Orbit");
        char sub_buf[48];
        if (it->atrasado) snprintf(sub_buf, sizeof sub_buf, "Atrasado · %s", sub_base);
        else snprintf(sub_buf, sizeof sub_buf, "%s", sub_base);
        lv_obj_t *sub = trab_texto(c, &font_inter_20, it->atrasado ? COL_RED : COL_MUTED, 40, y + 38, sub_buf);
        lv_label_set_long_mode(sub, LV_LABEL_LONG_DOT);
        lv_obj_set_size(sub, 380, 24);

        if (s_ag_itens && i < s_ag_qtd) {
            lv_obj_t *area = trab_caixa(c, 4, y, 428, h_linha, -1);
            lv_obj_add_flag(area, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_add_event_cb(area, abrir_agenda_i, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
        }
        y += h_linha;
        if (i < ag->n - 1) ui_divider(c, 40, y - 1, 384);
    }
    if (ag->total > ag->n) {
        char b[32];
        snprintf(b, sizeof b, "+ %d no Orbit", ag->total - ag->n);
        lv_obj_align(trab_texto(c, &font_inter_20, COL_MUTED, 0, 0, b), LV_ALIGN_TOP_MID, 0, y + 8);
        y += 40;
    }
    s_lista_h = y + 8;
    free(ag);
}

static void pagina_alarmes(void)
{
    cabecalho("DESPERTADOR", "Alarmes");
    alarm_proximo_t p[4];
    time_t agora = time(NULL);
    int n = alarms_proximos(agora, p, 4);
    if (n == 0) {
        lv_obj_t *c = trab_caixa(s_conteudo, 20, 100, 440, 110, 22);
        lv_obj_center(trab_texto(c, &font_inter_36, COL_MUTED, 0, 0, "Nenhum alarme"));
        return;
    }
    lv_obj_t *c = trab_caixa(s_conteudo, 20, 100, 440, n * 62 + 8, 22);
    for (int i = 0; i < n; i++) {
        char h[8], q[8];
        trab_hhmm(p[i].quando, h, sizeof h);
        if (mesmo_dia(p[i].quando, agora)) snprintf(q, sizeof q, "hoje");
        else if (mesmo_dia(p[i].quando, agora + 86400)) snprintf(q, sizeof q, "amanhã");
        else {
            struct tm tm_;
            localtime_r(&p[i].quando, &tm_);
            snprintf(q, sizeof q, "%s", k_dia[tm_.tm_wday]);
        }
        int y = 4 + i * 62;
        trab_texto(c, &font_inter_36, i == 0 ? COL_LARANJA : COL_IVORY, 18, y + 8, h);
        lv_obj_t *r = trab_texto(c, &font_inter_24, COL_IVORY, 138, y + 16, p[i].rotulo[0] ? p[i].rotulo : "Alarme");
        lv_label_set_long_mode(r, LV_LABEL_LONG_DOT);
        lv_obj_set_size(r, 190, 30);
        lv_obj_align(trab_texto(c, &font_inter_24, COL_MUTED, 0, y + 16, q), LV_ALIGN_TOP_RIGHT, -18, y + 16);
        if (i < n - 1) {
            lv_obj_t *ln = trab_caixa(c, 18, y + 62, 404, 1, -1);
            lv_obj_set_style_bg_color(ln, lv_color_hex(COL_DIVIDER), 0);
            lv_obj_set_style_bg_opa(ln, LV_OPA_COVER, 0);
        }
    }
}

static void linha_mais(lv_obj_t *c, int y, const char *nome, int v, uint32_t cor, bool atual)
{
    char b[8];
    lv_obj_t *d = trab_caixa(c, 18, y + 12, 14, 14, -1);
    lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(d, lv_color_hex(v == ORBIT_AUSENTE || !atual ? COL_DIVIDER : cor), 0);
    trab_texto(c, &font_inter_24, COL_IVORY, 46, y + 6, nome);
    contagem_txt(v, b, sizeof b);
    lv_obj_align(trab_texto(c, &font_inter_24, v == ORBIT_AUSENTE || !atual ? COL_MUTED : COL_IVORY, 0, y + 6, b),
                 LV_ALIGN_TOP_RIGHT, -18, y + 6);
}

static void pagina_mais(const orbit_resumo_t *r, bool atual)
{
    cabecalho("CARTEIRA", "Radar");
    lv_obj_t *c = trab_caixa(s_conteudo, 20, 100, 440, 150, 22);
    linha_mais(c, 8, "Crítico", r->radar_critico, COL_RED, atual);
    linha_mais(c, 54, "Atenção", r->radar_atencao, COL_ATENCAO, atual);
    linha_mais(c, 100, "Observar", r->radar_observar, COL_OBSERVAR, atual);
    trab_texto(s_conteudo, &font_inter_24, COL_IVORY, 24, 266, "Saúde");
    lv_obj_t *s = trab_caixa(s_conteudo, 20, 300, 440, 100, 22);
    linha_mais(s, 4, "Automações com falha", r->automacoes_falhas, COL_RED, atual);
    linha_mais(s, 50, "Envios com falha", r->envios_falhas, COL_RED, atual);
}

static void pontos_atualizar(void)
{
    for (int i = 0; i < N_PAGINAS; i++) {
        bool on = i == s_pagina;
        lv_obj_set_size(s_pontos[i], on ? 22 : 8, 8);
        lv_obj_set_style_bg_color(s_pontos[i], lv_color_hex(on ? COL_IVORY : 0x4A4B50), 0);
    }
    int x = 240 - (22 + (N_PAGINAS - 1) * 8 + (N_PAGINAS - 1) * 14) / 2;
    for (int i = 0; i < N_PAGINAS; i++) {
        lv_obj_set_pos(s_pontos[i], x, 450);
        x += (i == s_pagina ? 22 : 8) + 14;
    }
}

static uint32_t assinatura(void)
{
    char err[48];
    uint32_t has_err = orbit_acao_erro(err, sizeof err) ? 1u : 0u;
    return orbit_versao() * 2654435761u + alarms_versao() * 2246822519u + has_err * 374761393u + (uint32_t)(time(NULL) / 60);
}

static void montar(void)
{
    if (!g_trab.painel) return;
    if (s_lista && !s_reset_rolagem) s_lista_y = lv_obj_get_scroll_y(s_lista);
    s_reset_rolagem = false;
    lv_obj_clean(s_conteudo);
    s_lista = NULL;
    orbit_resumo_t r = {0};
    time_t recebido = 0;
    orbit_estado_t e = orbit_obter(&r, &recebido);
    if (e == ORBIT_NUNCA) {
        r.pend_hoje = r.atrasados = r.sem_resposta = r.rascunhos = ORBIT_AUSENTE;
        r.radar_critico = r.radar_atencao = r.radar_observar = ORBIT_AUSENTE;
        r.automacoes_falhas = r.envios_falhas = ORBIT_AUSENTE;
    }
    bool atual = e == ORBIT_ATUAL;
    switch (s_pagina) {
    case 0: pagina_hoje(&r, e, recebido); break;
    case 1: pagina_mensagens(&r, atual); break;
    case 2: pagina_meu_dia(); break;
    case 3: pagina_agenda(&r); break;
    case PAG_REVISAR: trab_pagina_revisar(s_conteudo); break;
    case 5: pagina_alarmes(); break;
    default: pagina_mais(&r, atual); break;
    }
    if (s_lista && s_lista_y > 0) {
        int max = s_lista_h > 336 ? s_lista_h - 336 : 0;
        lv_obj_scroll_to_y(s_lista, s_lista_y > max ? max : s_lista_y, LV_ANIM_OFF);
    }
    char err_msg[48];
    if (orbit_acao_erro(err_msg, sizeof err_msg)) {
        lv_obj_t *av = trab_caixa(s_conteudo, 40, s_pagina == PAG_REVISAR ? 96 : 400, 400, 36, 12);
        lv_obj_set_style_bg_color(av, lv_color_hex(0x3A1E10), 0);
        lv_obj_set_style_border_color(av, lv_color_hex(COL_LARANJA), 0);
        lv_obj_center(trab_texto(av, &font_inter_20, COL_LARANJA, 0, 0, err_msg));
    }
    g_trab.forcar = false;
    s_assin = assinatura();
    pontos_atualizar();
}

static void deslize(int dir)
{
    if (g_trab.overlay || !g_trab.painel) return;
    int p = s_pagina + dir;
    if (p < 0 || p >= N_PAGINAS) return;
    s_pagina = p;
    s_lista_y = 0;
    s_reset_rolagem = true;
    orbit_sincronizar_agora();
    montar();
}

static void gesto(lv_event_t *ev)
{
    (void)ev;
    lv_dir_t dir = lv_indev_get_gesture_dir(lv_indev_active());
    if (dir == LV_DIR_LEFT) deslize(1);
    else if (dir == LV_DIR_RIGHT) deslize(-1);
}

static void botoes(lv_timer_t *t)
{
    (void)t;
    static int ant_boot = 1, ant_lat = 1;
    int boot = gpio_get_level(GPIO_NUM_0), lat = gpio_get_level(GPIO_NUM_18);
    int dir = 0;
    if (boot == 1 && ant_boot == 0) dir = -1;
    if (lat == 1 && ant_lat == 0) dir = 1;
    ant_boot = boot;
    ant_lat = lat;
    if (dir && descanso_eco_acordar()) return;
    if (g_trab.overlay || s_oculto || settings_ui_is_open() || wifi_ui_is_open() ||
        tasks_ui_is_open() || alarms_ui_is_open() || sdcard_ui_is_open()) return;
    int p = s_pagina + dir;
    if (dir && p >= 0 && p < N_PAGINAS) trabalho_ui_ir(p);
}

static void tick(lv_timer_t *t)
{
    (void)t;
    if (s_oculto) return;
    if (g_trab.overlay) {
        trab_msg_overlay_tick();
        return;
    }
    if ((s_pagina >= 0 && s_pagina < N_PAGINAS) && !g_trab.forcar && assinatura() == s_assin) return;
    montar();
}

void trabalho_ui_ir(int pagina)
{
    if (pagina < 0 || pagina >= N_PAGINAS) return;
    s_pagina = pagina;
    s_lista_y = 0;
    s_reset_rolagem = true;
    orbit_sincronizar_agora();
    montar();
}

void trabalho_ui_teste(int passo)
{
    if (!g_trab.painel) return;
    if (passo <= 1 && s_pagina == 2) {
        if (passo == 0) abrir_linha_i_idx(1);
        else trab_agenda_teste_adiar();
    } else if (passo == 2) {
        if (s_pagina == 1) trab_abrir_msg(NULL);
    } else if (trab_msg_teste_passo(passo)) {
        return;
    } else if (passo == 7 && s_pagina == 3) {
        abrir_agenda_i_idx(0);
    } else if (s_pagina == PAG_REVISAR) {
        trab_revisar_teste(passo);
    }
}

void trabalho_ui_rolar(int dy)
{
    lv_obj_t *alvo = g_trab.overlay ? g_trab.ov_caixa : s_lista;
    if (alvo) lv_obj_scroll_by_bounded(alvo, 0, -dy, LV_ANIM_OFF);
}

void trabalho_ui_open(void)
{
    trabalho_ui_close();
    g_trab.painel = ui_panel_fullscreen(lv_layer_top());
    lv_obj_add_flag(g_trab.painel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(g_trab.painel, gesto, LV_EVENT_GESTURE, NULL);
    lv_obj_remove_flag(g_trab.painel, LV_OBJ_FLAG_SCROLLABLE);
    s_conteudo = trab_caixa(g_trab.painel, 0, 0, 480, 440, -1);
    lv_obj_add_flag(s_conteudo, LV_OBJ_FLAG_GESTURE_BUBBLE);
    for (int i = 0; i < N_PAGINAS; i++) {
        lv_obj_t *p = trab_caixa(g_trab.painel, 0, 450, 8, 8, -1);
        lv_obj_set_style_radius(p, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
        s_pontos[i] = p;
    }
    s_pagina = 0;
    s_oculto = false;
    montar();
    s_timer = lv_timer_create(tick, 1000, NULL);
    gpio_config_t cfg = {.pin_bit_mask = 1ULL << GPIO_NUM_0, .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE,
                         .pull_down_en = GPIO_PULLDOWN_DISABLE, .intr_type = GPIO_INTR_DISABLE};
    gpio_config(&cfg);
    s_timer_botoes = lv_timer_create(botoes, 20, NULL);
    nav_lateral_livre(true, deslize);
}

void trabalho_ui_ocultar(bool ocultar)
{
    if (!g_trab.painel || s_oculto == ocultar) return;
    s_oculto = ocultar;
    if (ocultar) {
        lv_obj_add_flag(g_trab.painel, LV_OBJ_FLAG_HIDDEN);
        nav_lateral_livre(false, NULL);
    } else {
        lv_obj_clear_flag(g_trab.painel, LV_OBJ_FLAG_HIDDEN);
        nav_lateral_livre(true, deslize);
        if (!g_trab.overlay) {
            g_trab.forcar = true;
            montar();
        }
    }
}

void trabalho_ui_close(void)
{
    nav_pop_back(trab_ov_voltar);
    nav_lateral_livre(false, NULL);
    if (s_timer) lv_timer_delete(s_timer);
    s_timer = NULL;
    if (s_timer_botoes) lv_timer_delete(s_timer_botoes);
    s_timer_botoes = NULL;
    if (g_trab.painel) lv_obj_delete(g_trab.painel);
    g_trab.painel = NULL;
    s_oculto = false;
    g_trab.overlay = NULL;
    g_trab.ov = OV_NENHUM;
    g_trab.ov_dyn = g_trab.ov_caixa = s_lista = NULL;
    trab_agenda_limpar_refs();
    trab_revisar_limpar();
    free(s_linhas);
    s_linhas = NULL;
    free(s_ag_itens);
    s_ag_itens = NULL;
    s_ag_qtd = 0;
    s_conteudo = NULL;
}

bool trabalho_ui_is_open(void) { return g_trab.painel != NULL && !s_oculto; }
