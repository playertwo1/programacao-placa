// Agenda v2 (docs/design/referencias/v2/agenda/): pagina da faixa de navegacao.
// Lista do dia em linha do tempo, estado vazio e detalhe de um evento
// (painel fora da faixa, com volta por gesto via nav_push_back).
#include "agenda_ui.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "fonts.h"
#include "hub.h"
#include "nav.h"
#include "ui_common.h"

#define AGENDA_MAX          6
#define AGENDA_REFRESH_MS   30000

// Geometria (coordenadas do painel; a lista comeca em y=115).
#define LIST_Y              115
#define LIST_H              320
#define ROW_Y0              10      // linha 1 em y=125 absoluto
#define ROW_STEP            84
#define AXIS_X              103     // eixo de 2 px, centro em x=104

static lv_obj_t *s_panel = NULL;
static lv_obj_t *s_summary = NULL;
static lv_obj_t *s_content = NULL;   // lista ou estado vazio; recriado a cada mudanca
static lv_obj_t *s_detail = NULL;
static lv_timer_t *s_timer = NULL;

static hub_agenda_ev_t s_ev[AGENDA_MAX];
static int s_n = 0;
static int s_next = -1;              // indice do proximo evento (ambar), -1 se nenhum
static hub_agenda_ev_t s_detail_ev;   // copia usada pelo detalhe

static void close_detail(void);
static void abrir_detalhe(void);

// Indice do primeiro evento com horario >= agora. Sem relogio sincronizado,
// usa o primeiro evento que tem horario.
static int proximo_indice(void)
{
    time_t agora = time(NULL);
    bool sincronizado = agora > 1700000000;
    int minuto_atual = -1;
    if (sincronizado) {
        struct tm tm;
        localtime_r(&agora, &tm);
        minuto_atual = tm.tm_hour * 60 + tm.tm_min;
    }
    for (int i = 0; i < s_n; i++) {
        int h = -1, m = -1;
        if (sscanf(s_ev[i].time, "%d:%d", &h, &m) != 2) continue;
        if (h < 0 || h > 23 || m < 0 || m > 59) continue;
        if (!sincronizado || h * 60 + m >= minuto_atual) return i;
    }
    return -1;
}

static void atualiza_resumo(void)
{
    char buf[40];
    if (s_n == 0) snprintf(buf, sizeof buf, "Hoje");
    else snprintf(buf, sizeof buf, "Hoje · %d %s", s_n, s_n == 1 ? "evento" : "eventos");
    lv_label_set_text(s_summary, buf);
}

static void evento_clicado(lv_event_t *e)
{
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (idx < 0 || idx >= s_n) return;
    s_detail_ev = s_ev[idx];
    abrir_detalhe();
}

static void monta_vazio(void)
{
    ui_divider(s_content, 24, 114, 432);

    lv_obj_t *titulo = ui_label(s_content, &font_inter_36, COL_IVORY, "Nada na agenda hoje");
    lv_obj_set_width(titulo, 432);
    lv_obj_set_style_text_align(titulo, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(titulo, 24, 190);

    lv_obj_t *desc = ui_label(s_content, &font_inter_20, COL_MUTED, "Os eventos do dia aparecem aqui");
    lv_obj_set_width(desc, 432);
    lv_obj_set_style_text_align(desc, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(desc, 24, 256);
}

static void monta_lista(void)
{
    lv_obj_t *lista = lv_obj_create(s_content);
    lv_obj_remove_style_all(lista);
    lv_obj_set_size(lista, 480, LIST_H);
    lv_obj_set_pos(lista, 0, LIST_Y);
    lv_obj_set_scroll_dir(lista, LV_DIR_VER);
    lv_obj_set_style_bg_color(lista, lv_color_hex(COL_DIVIDER), LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(lista, LV_OPA_COVER, LV_PART_SCROLLBAR);
    lv_obj_set_style_width(lista, 4, LV_PART_SCROLLBAR);
    lv_obj_set_style_radius(lista, 2, LV_PART_SCROLLBAR);

    // Eixo da linha do tempo, desenhado antes dos pontos.
    if (s_n > 1) {
        lv_obj_t *eixo = lv_obj_create(lista);
        lv_obj_remove_style_all(eixo);
        lv_obj_set_scrollable(eixo, false);
        lv_obj_set_size(eixo, 2, (s_n - 1) * ROW_STEP);
        lv_obj_set_pos(eixo, AXIS_X, ROW_Y0 + 32);
        lv_obj_set_style_bg_color(eixo, lv_color_hex(COL_MUTED), 0);
        lv_obj_set_style_bg_opa(eixo, LV_OPA_COVER, 0);
    }

    for (int i = 0; i < s_n; i++) {
        int y = ROW_Y0 + i * ROW_STEP;
        bool prox = (i == s_next);

        lv_obj_t *hora = ui_label(lista, &font_inter_24,
                                  s_ev[i].time[0] ? (prox ? COL_AMBER : COL_IVORY) : COL_MUTED,
                                  s_ev[i].time[0] ? s_ev[i].time : "—");
        lv_obj_set_width(hora, 72);
        lv_obj_set_pos(hora, 24, y + 20);

        lv_obj_t *ponto = lv_obj_create(lista);
        lv_obj_remove_style_all(ponto);
        lv_obj_set_scrollable(ponto, false);
        lv_obj_set_size(ponto, 13, 13);
        lv_obj_set_pos(ponto, 98, y + 26);
        lv_obj_set_style_radius(ponto, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(ponto, lv_color_hex(COL_BG), 0);
        lv_obj_set_style_bg_opa(ponto, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(ponto, 2, 0);
        lv_obj_set_style_border_color(ponto, lv_color_hex(prox ? COL_AMBER : COL_MUTED), 0);
        lv_obj_set_style_border_opa(ponto, LV_OPA_COVER, 0);

        lv_obj_t *cartao = lv_obj_create(lista);
        lv_obj_remove_style_all(cartao);
        lv_obj_set_scrollable(cartao, false);
        lv_obj_set_clickable(cartao, true);
        lv_obj_set_size(cartao, 332, 76);
        lv_obj_set_pos(cartao, 124, y + 2);
        lv_obj_set_style_radius(cartao, 14, 0);
        lv_obj_set_style_bg_color(cartao, lv_color_hex(COL_SURFACE), 0);
        lv_obj_set_style_bg_opa(cartao, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(cartao, lv_color_hex(COL_DIVIDER), LV_STATE_PRESSED);
        if (prox) {
            lv_obj_set_style_border_width(cartao, 1, 0);
            lv_obj_set_style_border_color(cartao, lv_color_hex(COL_AMBER), 0);
            lv_obj_set_style_border_opa(cartao, LV_OPA_COVER, 0);
        }
        lv_obj_add_event_cb(cartao, evento_clicado, LV_EVENT_CLICKED, (void *)(intptr_t)i);

        lv_obj_t *nome = ui_label(cartao, &font_inter_24, COL_IVORY,
                                  s_ev[i].title[0] ? s_ev[i].title : "Sem título");
        lv_label_set_long_mode(nome, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_height(nome, lv_font_get_line_height(lv_obj_get_style_text_font(nome, LV_PART_MAIN)));
        lv_obj_set_width(nome, 276);
        lv_obj_align(nome, LV_ALIGN_LEFT_MID, 16, 0);

        lv_obj_t *seta = ui_label(cartao, &font_inter_24, COL_MUTED, LV_SYMBOL_RIGHT);
        lv_obj_align(seta, LV_ALIGN_RIGHT_MID, -14, 0);
    }
}

// Recria o conteudo (lista ou vazio) abaixo do titulo e dos pontos.
static void monta_conteudo(void)
{
    if (s_content) {
        lv_obj_delete(s_content);
        s_content = NULL;
    }
    s_content = lv_obj_create(s_panel);
    lv_obj_remove_style_all(s_content);
    lv_obj_set_scrollable(s_content, false);
    lv_obj_set_size(s_content, 480, 480);
    lv_obj_set_pos(s_content, 0, 0);

    if (s_n == 0) monta_vazio();
    else monta_lista();

    lv_obj_move_background(s_content);
}

// Relê os eventos; reconstroi a tela se algo mudou (eventos ou o proximo).
static void atualiza(void)
{
    hub_agenda_ev_t tmp[AGENDA_MAX];
    int n = hub_agenda_get(tmp, AGENDA_MAX);
    bool mudou = (n != s_n);
    for (int i = 0; !mudou && i < n; i++) {
        if (strcmp(tmp[i].time, s_ev[i].time) != 0 || strcmp(tmp[i].title, s_ev[i].title) != 0) mudou = true;
    }
    if (n > 0) memcpy(s_ev, tmp, (size_t)n * sizeof tmp[0]);
    s_n = n;

    int prox = proximo_indice();
    if (prox != s_next) mudou = true;
    s_next = prox;

    if (!mudou && s_content) return;
    atualiza_resumo();
    monta_conteudo();
}

static void timer_cb(lv_timer_t *t)
{
    (void)t;
    if (s_panel) atualiza();
}

static void close_detail(void)
{
    if (s_detail) {
        lv_obj_delete(s_detail);
        s_detail = NULL;
    }
}

// Painel de detalhe (ag04). Sem botao: fecha por gesto de volta (nav_push_back).
static void abrir_detalhe(void)
{
    if (s_detail) return;

    s_detail = ui_panel_fullscreen(lv_layer_top());
    lv_obj_t *cabeca = ui_label(s_detail, &font_inter_36, COL_IVORY, "Evento");
    lv_obj_set_pos(cabeca, 24, 31);

    lv_obj_t *resumo = ui_label(s_detail, &font_inter_20, COL_MUTED, "Agenda de hoje");
    lv_obj_set_pos(resumo, 24, 81);

    lv_obj_t *titulo = ui_label(s_detail, &font_inter_36, COL_IVORY,
                                s_detail_ev.title[0] ? s_detail_ev.title : "Sem título");
    lv_label_set_long_mode(titulo, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(titulo, 432);
    lv_obj_set_pos(titulo, 24, 146);
    lv_obj_update_layout(s_detail);

    lv_obj_t *hora = ui_label(s_detail, &font_inter_24,
                              s_detail_ev.time[0] ? COL_IVORY : COL_MUTED,
                              s_detail_ev.time[0] ? s_detail_ev.time : "Sem horário");
    lv_obj_align_to(hora, titulo, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 16);

    nav_push_back(close_detail);
}

void agenda_ui_open(void)
{
    if (s_panel) return;

    s_panel = ui_panel_fullscreen(lv_layer_top());
    lv_obj_t *titulo = ui_label(s_panel, &font_inter_36, COL_IVORY, "Agenda");
    lv_obj_set_pos(titulo, 24, 31);
    s_summary = ui_label(s_panel, &font_inter_20, COL_MUTED, "Hoje");
    lv_obj_set_pos(s_summary, 24, 81);

    s_n = 0;
    s_next = -1;
    s_content = NULL;
    atualiza();

    nav_dots_create(s_panel, NAV_AGENDA, false);
    s_timer = lv_timer_create(timer_cb, AGENDA_REFRESH_MS, NULL);
}

void agenda_ui_close(void)
{
    if (s_detail) {
        nav_pop_back(close_detail);
        close_detail();
    }
    if (s_timer) {
        lv_timer_delete(s_timer);
        s_timer = NULL;
    }
    if (s_panel) {
        lv_obj_delete(s_panel);
        s_panel = NULL;
    }
    s_summary = NULL;
    s_content = NULL;
    s_n = 0;
    s_next = -1;
}

bool agenda_ui_is_open(void)
{
    return s_panel != NULL;
}
