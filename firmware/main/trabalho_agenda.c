#include "trabalho_ui_int.h"

#include <stdio.h>
#include <string.h>

#include "alarms.h"
#include "fonts.h"
#include "nav.h"
#include "tasks_ui.h"

typedef struct {
    uint32_t id;
    char titulo[72];
    char cliente[32];
    char hora[6];
    char alarme[6];
    bool do_orbit;
} sel_t;

static sel_t s_sel;
static orbit_agenda_item_t s_ag_sel;
static char s_ag_ed_tit[72];
static int s_ag_ed_h, s_ag_ed_m, s_ag_alm_h, s_ag_alm_m;
static bool s_ag_ed_tem_hora, s_ag_ed_amanha, s_ag_origem_tarefa;
static lv_obj_t *s_ag_lbl_h, *s_ag_lbl_m, *s_ag_lbl_ed_hm;

static void desenhar_ag_detalhe(void);
static void desenhar_ag_editar(void);
static void desenhar_ag_alarme(void);
static void desenhar_ag_adiar(void);
static void desenhar_ag_teclado(void);

void trab_agenda_limpar_refs(void)
{
    s_ag_origem_tarefa = false;
    g_trab.ag_edit_novo = false;
    s_ag_lbl_h = s_ag_lbl_m = s_ag_lbl_ed_hm = NULL;
}

static void parse_hhmm_ou_padrao(const char *hh, int *out_h, int *out_m, int add_min_padrao)
{
    int h = 0, m = 0;
    if (hh && strlen(hh) == 5 && sscanf(hh, "%d:%d", &h, &m) == 2 && h >= 0 && h < 24 && m >= 0 && m < 60) {
        *out_h = h;
        *out_m = m;
        return;
    }
    time_t t = time(NULL) + add_min_padrao * 60;
    struct tm tm_;
    localtime_r(&t, &tm_);
    *out_h = tm_.tm_hour;
    *out_m = (tm_.tm_min / 5) * 5;
}

static void adiar_agora(bool amanha, int minutos)
{
    char hh[8] = "";
    if (!amanha) trab_hhmm(time(NULL) + minutos * 60, hh, sizeof hh);
    if (s_sel.do_orbit) orbit_tarefa_adiar(s_sel.id, amanha, amanha ? NULL : hh);
    else tasks_snooze(s_sel.id, amanha ? 86400 : minutos * 60);
    trab_fechar_overlay();
}

static void cb_concluir(lv_event_t *ev)
{
    (void)ev;
    if (s_sel.do_orbit) orbit_tarefa_concluir(s_sel.id);
    else tasks_complete_id(s_sel.id);
    trab_fechar_overlay();
}

static void cb_10min(lv_event_t *ev) { (void)ev; adiar_agora(false, 10); }
static void cb_1h(lv_event_t *ev) { (void)ev; adiar_agora(false, 60); }
static void cb_amanha(lv_event_t *ev) { (void)ev; adiar_agora(true, 0); }

static void cb_adiar(lv_event_t *ev)
{
    (void)ev;
    trab_novo_overlay("Adiar para");
    g_trab.ov = OV_TAREFA;
    trab_botao_largo(110, "Daqui a 10 minutos", COL_CARTAO, COL_IVORY, cb_10min);
    trab_botao_largo(184, "Daqui a 1 hora", COL_CARTAO, COL_IVORY, cb_1h);
    trab_botao_largo(258, "Amanhã", COL_CARTAO, COL_IVORY, cb_amanha);
    trab_botao_largo(350, "Voltar", COL_BG, COL_MUTED, trab_cb_fechar);
}

static void preparar_sel_para_agenda(void)
{
    memset(&s_ag_sel, 0, sizeof s_ag_sel);
    s_ag_sel.tipo = ORBIT_AGENDA_FOLLOWUP;
    s_ag_sel.id_tarefa = s_sel.id;
    trab_copiar_utf8(s_ag_sel.titulo, sizeof s_ag_sel.titulo, s_sel.titulo);
    trab_copiar_utf8(s_ag_sel.cliente, sizeof s_ag_sel.cliente, s_sel.cliente);
    snprintf(s_ag_sel.hora, sizeof s_ag_sel.hora, "%s", s_sel.hora);
    snprintf(s_ag_sel.alarme, sizeof s_ag_sel.alarme, "%s", s_sel.alarme);
    s_ag_origem_tarefa = true;
    g_trab.ag_edit_novo = false;
}

static void cb_tarefa_abrir_editar(lv_event_t *ev)
{
    (void)ev;
    preparar_sel_para_agenda();
    trab_copiar_utf8(s_ag_ed_tit, sizeof s_ag_ed_tit, s_ag_sel.titulo);
    s_ag_ed_tem_hora = (s_ag_sel.hora[0] != 0);
    s_ag_ed_amanha = false;
    parse_hhmm_ou_padrao(s_ag_sel.hora[0] ? s_ag_sel.hora : NULL, &s_ag_ed_h, &s_ag_ed_m, 60);
    desenhar_ag_editar();
}

static void cb_tarefa_abrir_alarme(lv_event_t *ev)
{
    (void)ev;
    preparar_sel_para_agenda();
    if (s_ag_sel.alarme[0]) parse_hhmm_ou_padrao(s_ag_sel.alarme, &s_ag_alm_h, &s_ag_alm_m, 0);
    else if (s_ag_sel.hora[0]) parse_hhmm_ou_padrao(s_ag_sel.hora, &s_ag_alm_h, &s_ag_alm_m, 0);
    else parse_hhmm_ou_padrao(NULL, &s_ag_alm_h, &s_ag_alm_m, 60);
    desenhar_ag_alarme();
}

void trab_abrir_nova_tarefa(void)
{
    if (g_trab.overlay || !g_trab.painel) return;
    memset(&s_ag_sel, 0, sizeof s_ag_sel);
    s_ag_sel.tipo = ORBIT_AGENDA_FOLLOWUP;
    s_ag_origem_tarefa = true;
    g_trab.ag_edit_novo = true;
    s_ag_ed_tit[0] = 0;
    s_ag_ed_tem_hora = false;
    s_ag_ed_amanha = false;
    parse_hhmm_ou_padrao(NULL, &s_ag_ed_h, &s_ag_ed_m, 60);
    desenhar_ag_editar();
}

void trab_abrir_tarefa_detalhe(uint32_t id, const char *titulo, const char *cliente,
                               const char *hora, const char *alarme, bool do_orbit)
{
    s_ag_origem_tarefa = false;
    g_trab.ag_edit_novo = false;
    s_sel.id = id;
    s_sel.do_orbit = do_orbit;
    trab_copiar_utf8(s_sel.titulo, sizeof s_sel.titulo, titulo);
    trab_copiar_utf8(s_sel.cliente, sizeof s_sel.cliente, cliente ? cliente : "");
    snprintf(s_sel.hora, sizeof s_sel.hora, "%s", hora ? hora : "");
    snprintf(s_sel.alarme, sizeof s_sel.alarme, "%s", alarme ? alarme : "");
    trab_novo_overlay(s_sel.titulo);
    g_trab.ov = OV_TAREFA;
    if (s_sel.cliente[0]) {
        lv_obj_t *c = trab_texto(g_trab.overlay, &font_inter_24, COL_MUTED, 24, 86, s_sel.cliente);
        lv_label_set_long_mode(c, LV_LABEL_LONG_DOT);
        lv_obj_set_width(c, 432);
    }
    if (do_orbit) {
        trab_botao_h(126, 56, "Concluir", COL_LARANJA, COL_BG, cb_concluir);
        trab_botao_h(192, 56, "Editar", COL_CARTAO, COL_IVORY, cb_tarefa_abrir_editar);
        trab_botao_h(258, 56, "Colocar alarme", COL_CARTAO, COL_IVORY, cb_tarefa_abrir_alarme);
        trab_botao_h(324, 56, "Adiar", COL_CARTAO, COL_IVORY, cb_adiar);
        trab_botao_h(392, 56, "Voltar", COL_BG, COL_MUTED, trab_cb_fechar);
    } else {
        trab_botao_largo(150, "Concluir", COL_LARANJA, COL_BG, cb_concluir);
        trab_botao_largo(226, "Adiar", COL_CARTAO, COL_IVORY, cb_adiar);
        trab_botao_largo(350, "Voltar", COL_BG, COL_MUTED, trab_cb_fechar);
    }
}

static void cb_ag_voltar_detalhe(lv_event_t *ev)
{
    (void)ev;
    if (g_trab.ag_edit_novo) { trab_fechar_overlay(); return; }
    if (s_ag_origem_tarefa) {
        trab_abrir_tarefa_detalhe(s_sel.id, s_sel.titulo, s_sel.cliente, s_sel.hora, s_sel.alarme, s_sel.do_orbit);
        return;
    }
    desenhar_ag_detalhe();
}

static void cb_ag_concluir_confirmar(lv_event_t *ev)
{
    (void)ev;
    orbit_agenda_concluir_item(&s_ag_sel);
    trab_fechar_overlay();
}

static void cb_ag_concluir(lv_event_t *ev)
{
    (void)ev;
    if (s_ag_sel.tipo == ORBIT_AGENDA_CALENDAR) {
        trab_novo_overlay("Apagar evento?");
        g_trab.ov = OV_AGENDA_CONFIRMA;
        lv_obj_t *av = trab_texto(g_trab.overlay, &font_inter_24, COL_IVORY, 24, 112, s_ag_sel.titulo);
        lv_label_set_long_mode(av, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(av, 432);
        lv_obj_t *sub = trab_texto(g_trab.overlay, &font_inter_20, COL_MUTED, 24, 210,
                                   "Isso remove o compromisso do Google Agenda.");
        lv_label_set_long_mode(sub, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(sub, 432);
        trab_botao_meio(24, 340, "Voltar", COL_CARTAO, COL_IVORY, cb_ag_voltar_detalhe);
        trab_botao_meio(246, 340, "Apagar", COL_RED, COL_BG, cb_ag_concluir_confirmar);
        return;
    }
    orbit_agenda_concluir_item(&s_ag_sel);
    trab_fechar_overlay();
}

static void cb_ag_adiar_min(lv_event_t *ev)
{
    int mins = (int)(intptr_t)lv_event_get_user_data(ev);
    char hh[8] = "";
    if (mins > 0) trab_hhmm(time(NULL) + mins * 60, hh, sizeof hh);
    orbit_agenda_adiar_item(&s_ag_sel, mins <= 0, mins > 0 ? hh : NULL);
    trab_fechar_overlay();
}

static void cb_ag_abrir_adiar(lv_event_t *ev) { (void)ev; desenhar_ag_adiar(); }

static void cb_ag_abrir_alarme(lv_event_t *ev)
{
    (void)ev;
    if (s_ag_sel.alarme[0]) parse_hhmm_ou_padrao(s_ag_sel.alarme, &s_ag_alm_h, &s_ag_alm_m, 0);
    else if (s_ag_sel.hora[0]) parse_hhmm_ou_padrao(s_ag_sel.hora, &s_ag_alm_h, &s_ag_alm_m, 0);
    else parse_hhmm_ou_padrao(NULL, &s_ag_alm_h, &s_ag_alm_m, 60);
    desenhar_ag_alarme();
}

static void cb_ag_alm_dh(lv_event_t *ev)
{
    int d = (int)(intptr_t)lv_event_get_user_data(ev);
    s_ag_alm_h = (s_ag_alm_h + d + 24) % 24;
    if (s_ag_lbl_h) {
        char b[4]; snprintf(b, sizeof b, "%02d", s_ag_alm_h);
        lv_label_set_text(s_ag_lbl_h, b);
    }
}

static void cb_ag_alm_dm(lv_event_t *ev)
{
    int d = (int)(intptr_t)lv_event_get_user_data(ev);
    s_ag_alm_m = (s_ag_alm_m + d + 60) % 60;
    if (s_ag_lbl_m) {
        char b[4]; snprintf(b, sizeof b, "%02d", s_ag_alm_m);
        lv_label_set_text(s_ag_lbl_m, b);
    }
}

static void cb_ag_alm_antes(lv_event_t *ev)
{
    int antes = (int)(intptr_t)lv_event_get_user_data(ev);
    int h = 0, m = 0;
    parse_hhmm_ou_padrao(s_ag_sel.hora, &h, &m, 60);
    int tot = (h * 60 + m - antes + 1440) % 1440;
    s_ag_alm_h = tot / 60;
    s_ag_alm_m = tot % 60;
    char bh[4], bm[4];
    snprintf(bh, sizeof bh, "%02d", s_ag_alm_h);
    snprintf(bm, sizeof bm, "%02d", s_ag_alm_m);
    if (s_ag_lbl_h) lv_label_set_text(s_ag_lbl_h, bh);
    if (s_ag_lbl_m) lv_label_set_text(s_ag_lbl_m, bm);
}

static void cb_ag_alm_salvar(lv_event_t *ev)
{
    (void)ev;
    char hm[6];
    snprintf(hm, sizeof hm, "%02d:%02d", s_ag_alm_h, s_ag_alm_m);
    alarms_remove_match(s_ag_sel.titulo);
    alarms_add(s_ag_alm_h, s_ag_alm_m, 0, s_ag_sel.titulo);
    snprintf(s_ag_sel.alarme, sizeof s_ag_sel.alarme, "%s", hm);
    if ((s_ag_sel.tipo == ORBIT_AGENDA_FOLLOWUP && s_ag_sel.id_tarefa > 0) ||
        s_ag_sel.tipo == ORBIT_AGENDA_CALENDAR) {
        orbit_agenda_editar_item(&s_ag_sel, NULL, NULL, false, false, hm, true);
    }
    trab_fechar_overlay();
}

static void cb_ag_alm_remover(lv_event_t *ev)
{
    (void)ev;
    alarms_remove_match(s_ag_sel.titulo);
    s_ag_sel.alarme[0] = 0;
    if ((s_ag_sel.tipo == ORBIT_AGENDA_FOLLOWUP && s_ag_sel.id_tarefa > 0) ||
        s_ag_sel.tipo == ORBIT_AGENDA_CALENDAR) {
        orbit_agenda_editar_item(&s_ag_sel, NULL, NULL, false, false, NULL, true);
    }
    trab_fechar_overlay();
}

static void cb_ag_abrir_editar(lv_event_t *ev)
{
    (void)ev;
    trab_copiar_utf8(s_ag_ed_tit, sizeof s_ag_ed_tit, s_ag_sel.titulo);
    s_ag_ed_tem_hora = (s_ag_sel.hora[0] != 0);
    s_ag_ed_amanha = false;
    parse_hhmm_ou_padrao(s_ag_sel.hora[0] ? s_ag_sel.hora : NULL, &s_ag_ed_h, &s_ag_ed_m, 60);
    desenhar_ag_editar();
}

static void cb_ag_ed_kb_btn(lv_event_t *ev) { (void)ev; desenhar_ag_teclado(); }
static void cb_ag_ed_toggle_dia(lv_event_t *ev) { (void)ev; s_ag_ed_amanha = !s_ag_ed_amanha; desenhar_ag_editar(); }
static void cb_ag_ed_toggle_hora(lv_event_t *ev) { (void)ev; s_ag_ed_tem_hora = !s_ag_ed_tem_hora; desenhar_ag_editar(); }

static void cb_ag_ed_delta(lv_event_t *ev)
{
    int dm = (int)(intptr_t)lv_event_get_user_data(ev);
    int tot = (s_ag_ed_h * 60 + s_ag_ed_m + dm + 1440) % 1440;
    s_ag_ed_h = tot / 60;
    s_ag_ed_m = tot % 60;
    if (s_ag_lbl_ed_hm) {
        char b[8]; snprintf(b, sizeof b, "%02d:%02d", s_ag_ed_h, s_ag_ed_m);
        lv_label_set_text(s_ag_lbl_ed_hm, b);
    }
}

static void cb_ag_ed_salvar(lv_event_t *ev)
{
    (void)ev;
    if (g_trab.ag_edit_novo && !s_ag_ed_tit[0]) {
        desenhar_ag_teclado();
        return;
    }
    char hm[6];
    snprintf(hm, sizeof hm, "%02d:%02d", s_ag_ed_h, s_ag_ed_m);
    if (g_trab.ag_edit_novo) {
        orbit_tarefa_criar(s_ag_ed_tit, s_ag_ed_tem_hora ? hm : NULL, s_ag_ed_amanha, NULL);
    } else {
        orbit_agenda_editar_item(&s_ag_sel,
                                 s_ag_ed_tit[0] ? s_ag_ed_tit : NULL,
                                 s_ag_ed_tem_hora ? hm : NULL, true,
                                 s_ag_ed_amanha, NULL, false);
    }
    trab_fechar_overlay();
}

static void cb_ag_kb(lv_event_t *ev)
{
    lv_obj_t *kb = lv_event_get_target(ev);
    lv_event_code_t code = lv_event_get_code(ev);
    if (code == LV_EVENT_READY) {
        const char *tx = lv_textarea_get_text(lv_keyboard_get_textarea(kb));
        if (tx && tx[0]) trab_copiar_utf8(s_ag_ed_tit, sizeof s_ag_ed_tit, tx);
        desenhar_ag_editar();
    } else if (code == LV_EVENT_CANCEL) {
        desenhar_ag_editar();
    }
}

static void desenhar_ag_detalhe(void)
{
    trab_novo_overlay(s_ag_sel.titulo);
    g_trab.ov = OV_AGENDA;
    char sub[128];
    const char *orig = s_ag_sel.cliente[0] ? s_ag_sel.cliente :
                       (s_ag_sel.tipo == ORBIT_AGENDA_CALENDAR ? "Google Agenda" : "Retorno Orbit");
    const char *quando = s_ag_sel.hora[0] ? s_ag_sel.hora : (s_ag_sel.dia_todo ? "Dia todo" : "Sem hora");
    if (s_ag_sel.alarme[0]) snprintf(sub, sizeof sub, "%s · %s · Alarme %s", orig, quando, s_ag_sel.alarme);
    else snprintf(sub, sizeof sub, "%s · %s", orig, quando);
    lv_obj_t *c = trab_texto(g_trab.overlay, &font_inter_20, COL_MUTED, 24, 86, sub);
    lv_label_set_long_mode(c, LV_LABEL_LONG_DOT);
    lv_obj_set_width(c, 432);

    trab_botao_h(126, 56, "Marcar como feito", COL_LARANJA, COL_BG, cb_ag_concluir);
    trab_botao_h(192, 56, "Editar", COL_CARTAO, COL_IVORY, cb_ag_abrir_editar);
    trab_botao_h(258, 56, "Colocar alarme", COL_CARTAO, COL_IVORY, cb_ag_abrir_alarme);
    trab_botao_h(324, 56, "Adiar", COL_CARTAO, COL_IVORY, cb_ag_abrir_adiar);
    trab_botao_h(392, 56, "Voltar", COL_BG, COL_MUTED, trab_cb_fechar);
}

static void desenhar_ag_adiar(void)
{
    trab_novo_overlay("Adiar para");
    g_trab.ov = OV_AGENDA_ADIAR;
    trab_botao_xy(24, 110, 432, 64, "Daqui a 10 minutos", COL_CARTAO, COL_BORDA, COL_IVORY, &font_inter_24, cb_ag_adiar_min, (void *)(intptr_t)10);
    trab_botao_xy(24, 184, 432, 64, "Daqui a 1 hora", COL_CARTAO, COL_BORDA, COL_IVORY, &font_inter_24, cb_ag_adiar_min, (void *)(intptr_t)60);
    trab_botao_xy(24, 258, 432, 64, "Amanhã", COL_CARTAO, COL_BORDA, COL_IVORY, &font_inter_24, cb_ag_adiar_min, (void *)(intptr_t)0);
    trab_botao_h(350, 56, "Voltar", COL_BG, COL_MUTED, cb_ag_voltar_detalhe);
}

static void desenhar_ag_alarme(void)
{
    trab_novo_overlay("Colocar alarme");
    g_trab.ov = OV_AGENDA_ALARME;
    lv_obj_t *sub = trab_texto(g_trab.overlay, &font_inter_20, COL_MUTED, 24, 84, s_ag_sel.titulo);
    lv_label_set_long_mode(sub, LV_LABEL_LONG_DOT);
    lv_obj_set_width(sub, 432);

    trab_caixa(g_trab.overlay, 24, 122, 432, 84, 16);
    trab_botao_xy(38, 140, 54, 56, "-", COL_BG, COL_BORDA, COL_IVORY, &font_inter_24, cb_ag_alm_dh, (void *)(intptr_t)-1);
    char bh[4], bm[4];
    snprintf(bh, sizeof bh, "%02d", s_ag_alm_h);
    snprintf(bm, sizeof bm, "%02d", s_ag_alm_m);
    s_ag_lbl_h = trab_texto(g_trab.overlay, &font_inter_36, COL_LARANJA, 104, 146, bh);
    trab_texto(g_trab.overlay, &font_inter_36, COL_MUTED, 226, 146, ":");
    trab_botao_xy(162, 140, 54, 56, "+", COL_BG, COL_BORDA, COL_IVORY, &font_inter_24, cb_ag_alm_dh, (void *)(intptr_t)1);

    trab_botao_xy(254, 140, 54, 56, "-", COL_BG, COL_BORDA, COL_IVORY, &font_inter_24, cb_ag_alm_dm, (void *)(intptr_t)-5);
    s_ag_lbl_m = trab_texto(g_trab.overlay, &font_inter_36, COL_LARANJA, 320, 146, bm);
    trab_botao_xy(378, 140, 54, 56, "+", COL_BG, COL_BORDA, COL_IVORY, &font_inter_24, cb_ag_alm_dm, (void *)(intptr_t)5);

    if (s_ag_sel.hora[0]) {
        trab_botao_xy(38, 214, 126, 42, "Na hora", COL_BG, COL_BORDA, COL_IVORY, &font_inter_20, cb_ag_alm_antes, (void *)(intptr_t)0);
        trab_botao_xy(177, 214, 126, 42, "15m antes", COL_BG, COL_BORDA, COL_IVORY, &font_inter_20, cb_ag_alm_antes, (void *)(intptr_t)15);
        trab_botao_xy(316, 214, 126, 42, "30m antes", COL_BG, COL_BORDA, COL_IVORY, &font_inter_20, cb_ag_alm_antes, (void *)(intptr_t)30);
    }

    if (s_ag_sel.alarme[0]) {
        trab_botao_meio(24, 308, "Remover", COL_CARTAO, COL_RED, cb_ag_alm_remover);
        trab_botao_meio(246, 308, "Ativar", COL_LARANJA, COL_BG, cb_ag_alm_salvar);
    } else {
        trab_botao_h(314, 62, "Ativar alarme", COL_LARANJA, COL_BG, cb_ag_alm_salvar);
    }
    trab_botao_h(392, 56, "Voltar", COL_BG, COL_MUTED, cb_ag_voltar_detalhe);
}

static void desenhar_ag_editar(void)
{
    trab_novo_overlay(g_trab.ag_edit_novo ? "Nova tarefa" : "Editar item");
    g_trab.ov = OV_AGENDA_EDIT;
    s_ag_lbl_h = s_ag_lbl_m = NULL;

    lv_obj_t *bt = trab_botao_xy(24, 96, 432, 64,
                                 s_ag_ed_tit[0] ? s_ag_ed_tit : "Digitar título…",
                                 COL_CARTAO, COL_BORDA, s_ag_ed_tit[0] ? COL_IVORY : COL_MUTED,
                                 &font_inter_24, cb_ag_ed_kb_btn, NULL);
    lv_obj_t *bt_l = lv_obj_get_child(bt, 0);
    if (bt_l) {
        lv_label_set_long_mode(bt_l, LV_LABEL_LONG_DOT);
        lv_obj_set_width(bt_l, 404);
    }
    trab_texto(g_trab.overlay, &font_inter_20, COL_MUTED, 28, 166, "Toque acima para editar o título");

    trab_botao_xy(24, 198, 210, 50, s_ag_ed_amanha ? "Dia: Amanhã" : "Dia: Hoje",
                  COL_CARTAO, s_ag_ed_amanha ? COL_LARANJA : COL_BORDA, COL_IVORY, &font_inter_20, cb_ag_ed_toggle_dia, NULL);
    const char *sem_h = s_ag_sel.tipo == ORBIT_AGENDA_CALENDAR ? "Dia todo" : "Sem hora";
    trab_botao_xy(246, 198, 210, 50, s_ag_ed_tem_hora ? "Hora: Definida" : sem_h,
                  COL_CARTAO, s_ag_ed_tem_hora ? COL_LARANJA : COL_BORDA, COL_IVORY, &font_inter_20, cb_ag_ed_toggle_hora, NULL);

    trab_caixa(g_trab.overlay, 24, 256, 432, 64, 16);
    if (s_ag_ed_tem_hora) {
        trab_botao_xy(32, 263, 68, 50, "-1h", COL_BG, COL_BORDA, COL_IVORY, &font_inter_20, cb_ag_ed_delta, (void *)(intptr_t)-60);
        trab_botao_xy(106, 263, 68, 50, "-15m", COL_BG, COL_BORDA, COL_IVORY, &font_inter_20, cb_ag_ed_delta, (void *)(intptr_t)-15);
        char hm[8];
        snprintf(hm, sizeof hm, "%02d:%02d", s_ag_ed_h, s_ag_ed_m);
        s_ag_lbl_ed_hm = trab_texto(g_trab.overlay, &font_inter_24, COL_LARANJA, 206, 274, hm);
        trab_botao_xy(306, 263, 68, 50, "+15m", COL_BG, COL_BORDA, COL_IVORY, &font_inter_20, cb_ag_ed_delta, (void *)(intptr_t)15);
        trab_botao_xy(380, 263, 68, 50, "+1h", COL_BG, COL_BORDA, COL_IVORY, &font_inter_20, cb_ag_ed_delta, (void *)(intptr_t)60);
    } else {
        s_ag_lbl_ed_hm = NULL;
        lv_obj_t *nh = trab_texto(g_trab.overlay, &font_inter_20, COL_MUTED, 0, 276, sem_h);
        lv_obj_align(nh, LV_ALIGN_TOP_MID, 0, 276);
    }

    trab_botao_h(332, 58, "Salvar", COL_LARANJA, COL_BG, cb_ag_ed_salvar);
    trab_botao_h(398, 54, "Voltar", COL_BG, COL_MUTED, cb_ag_voltar_detalhe);
}

static void desenhar_ag_teclado(void)
{
    trab_novo_overlay("Editar título");
    g_trab.ov = OV_AGENDA_TECLADO;
    s_ag_lbl_h = s_ag_lbl_m = s_ag_lbl_ed_hm = NULL;

    lv_obj_t *ta = lv_textarea_create(g_trab.overlay);
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_max_length(ta, 70);
    lv_textarea_set_text(ta, s_ag_ed_tit);
    lv_obj_set_width(ta, 432);
    lv_obj_set_style_text_font(ta, &font_inter_24, 0);
    lv_obj_set_pos(ta, 24, 96);
    lv_obj_add_state(ta, LV_STATE_FOCUSED);

    lv_obj_t *kb = lv_keyboard_create(g_trab.overlay);
    lv_obj_set_size(kb, 480, 290);
    lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_keyboard_set_textarea(kb, ta);
    lv_obj_add_event_cb(kb, cb_ag_kb, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(kb, cb_ag_kb, LV_EVENT_CANCEL, NULL);
}

void trab_abrir_agenda_item(const orbit_agenda_item_t *it)
{
    if (!it || g_trab.overlay || !g_trab.painel) return;
    s_ag_origem_tarefa = false;
    g_trab.ag_edit_novo = false;
    s_ag_sel = *it;
    desenhar_ag_detalhe();
}

bool trab_agenda_voltar_passo(void)
{
    if (g_trab.ov == OV_AGENDA_TECLADO) {
        desenhar_ag_editar();
        nav_push_back(trab_ov_voltar);
        return true;
    }
    if (g_trab.ov == OV_AGENDA_EDIT || g_trab.ov == OV_AGENDA_ALARME ||
        g_trab.ov == OV_AGENDA_ADIAR || g_trab.ov == OV_AGENDA_CONFIRMA) {
        if (g_trab.ag_edit_novo) { trab_fechar_overlay(); return true; }
        cb_ag_voltar_detalhe(NULL);
        nav_push_back(trab_ov_voltar);
        return true;
    }
    return false;
}

void trab_agenda_teste_adiar(void) { cb_adiar(NULL); }
