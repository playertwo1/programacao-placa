#include "trabalho_ui.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "driver/gpio.h"
#include "fonts.h"
#include "alarms.h"
#include "descanso_eco.h"
#include "nav.h"
#include "orbit.h"
#include "tasks_ui.h"
#include "ui_common.h"

#define COL_ATENCAO COL_AMBER
#define COL_OBSERVAR 0x8FB0E8
// Estilo Sinal (docs/design/referencias/trabalho/sinal/)
#define COL_LARANJA 0xFF6B35
#define COL_CARTAO 0x0D0E11
#define COL_BORDA 0x1E2026
#define N_PAGINAS 6

static lv_obj_t *s_painel, *s_conteudo, *s_pontos[N_PAGINAS];
static lv_timer_t *s_timer;
static int s_pagina;
static void montar(void);
static lv_obj_t *s_overlay;  // detalhe / adiar da tarefa; enquanto aberto, gestos e botões não trocam de página
static void fechar_overlay(void);
static void abrir_detalhe(uint32_t id, const char *titulo, bool do_orbit);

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

static lv_obj_t *caixa(lv_obj_t *pai, int x, int y, int w, int h, int raio)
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

static lv_obj_t *texto(lv_obj_t *pai, const lv_font_t *f, uint32_t cor, int x, int y, const char *t)
{
    lv_obj_t *l = ui_label(pai, f, cor, t);
    lv_obj_set_pos(l, x, y);
    return l;
}

static void cabecalho(const char *sup, const char *titulo)
{
    texto(s_conteudo, &font_inter_20, COL_MUTED, 24, 14, sup);
    texto(s_conteudo, &font_inter_36, COL_IVORY, 24, 40, titulo);
}

static const char *const k_mes[] = {"JAN", "FEV", "MAR", "ABR", "MAI", "JUN", "JUL", "AGO", "SET", "OUT", "NOV", "DEZ"};
static const char *const k_dia[] = {"DOM", "SEG", "TER", "QUA", "QUI", "SEX", "SÁB"};

// Contagem ausente aparece como "—", nunca como 0.
static void contagem_txt(int v, char *b, size_t n)
{
    if (v == ORBIT_AUSENTE) snprintf(b, n, "—");
    else snprintf(b, n, "%d", v);
}

static void cartao_num(int x, int y, int w, int h, int v, const char *legenda, uint32_t cor_alerta, bool atual)
{
    char b[8];
    lv_obj_t *c = caixa(s_conteudo, x, y, w, h, 16);
    contagem_txt(v, b, sizeof b);
    uint32_t cor = v == ORBIT_AUSENTE || !atual ? COL_MUTED : (v > 0 && cor_alerta ? cor_alerta : COL_IVORY);
    lv_obj_t *num = texto(c, &font_inter_36, cor, 0, 8, b);
    lv_obj_align(num, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_t *lg = texto(c, &font_inter_20, COL_MUTED, 0, 0, legenda);
    lv_label_set_long_mode(lg, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(lg, w - 4);
    lv_obj_set_style_text_align(lg, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(lg, LV_ALIGN_TOP_MID, 0, 44);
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
        hhmm(recebido, h, sizeof h);
        snprintf(b, sizeof b, atual ? "Atualizado %s" : "Desatualizado às %s", h);
    }
    lv_obj_t *est = texto(s_conteudo, &font_inter_20, atual ? COL_MUTED : (e == ORBIT_NUNCA ? COL_MUTED : COL_AMBER), 0, 14, b);
    lv_obj_align(est, LV_ALIGN_TOP_RIGHT, -24, 14);

    // Cartão principal: retorno atrasado > falha > próximo retorno.
    lv_obj_t *hero = caixa(s_conteudo, 20, 100, 440, 128, 24);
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
        hhmm(r->prox_retorno, h, sizeof h);
        tit = "Próximo retorno";
        snprintf(b, sizeof b, mesmo_dia(r->prox_retorno, agora) ? "Hoje às %s" : "Às %s", h);
        sub = b; cor_sub = atual ? COL_IVORY : COL_MUTED;
    }
    int y0 = 16;
    if (tag) {
        lv_obj_t *pill = caixa(hero, 16, 10, 100, 30, LV_RADIUS_CIRCLE);
        lv_obj_set_style_bg_color(pill, lv_color_hex(0x3A1E10), 0);
        lv_obj_set_style_border_width(pill, 0, 0);
        lv_obj_t *pt = texto(pill, &font_inter_20, COL_LARANJA, 0, 0, tag);
        lv_obj_center(pt);
        y0 = 46;
    }
    texto(hero, &font_inter_36, atual ? COL_IVORY : COL_MUTED, 16, y0 - (tag ? 0 : 0) + (tag ? 0 : 10), tit);
    texto(hero, &font_inter_20, cor_sub, 16, y0 + (tag ? 44 : 50), sub);

    cartao_num(20, 238, 142, 100, r->sem_resposta, "Sem resposta", COL_LARANJA, atual);
    cartao_num(169, 238, 142, 100, r->rascunhos, "Rascunhos", 0, atual);
    cartao_num(318, 238, 142, 100, r->pend_hoje, "Retornos", 0, atual);

    texto(s_conteudo, &font_inter_24, COL_IVORY, 24, 346, "Agenda");
    time_t al = 0;
    char al_nome[24] = "";
    if (alarms_next(agora, &al, al_nome, sizeof al_nome)) {
        hhmm(al, h, sizeof h);
        snprintf(b, sizeof b, "Alarme %s", h);
        lv_obj_align(texto(s_conteudo, &font_inter_20, COL_MUTED, 0, 0, b), LV_ALIGN_TOP_RIGHT, -24, 350);
    }
    lv_obj_t *ag = caixa(s_conteudo, 20, 380, 440, 54, 16);
    if (r->prox_compromisso_ok && r->prox_compromisso) {
        hhmm(r->prox_compromisso, h, sizeof h);
        lv_obj_align(texto(ag, &font_inter_24, COL_IVORY, 0, 0, h), LV_ALIGN_LEFT_MID, 16, 0);
        lv_obj_align(texto(ag, &font_inter_24, COL_MUTED, 0, 0, "Próximo compromisso"), LV_ALIGN_LEFT_MID, 112, 0);
    } else {
        lv_obj_center(texto(ag, &font_inter_24, COL_MUTED, 0, 0, r->prox_compromisso_ok ? "Sem compromisso" : "Indisponível"));
    }
}

// Linha de informação: rótulo à esquerda, valor à direita (cor opcional). n < 0 = "Indisponível".
static void linha_info(int y, const char *rotulo, const char *valor, uint32_t cor_valor)
{
    lv_obj_t *c = caixa(s_conteudo, 20, y, 440, 46, 14);
    lv_obj_align(texto(c, &font_inter_20, COL_MUTED, 0, 0, rotulo), LV_ALIGN_LEFT_MID, 16, 0);
    lv_obj_align(texto(c, &font_inter_24, cor_valor, 0, 0, valor), LV_ALIGN_RIGHT_MID, -16, 0);
}

static void linha_num(int y, const char *rotulo, int n, bool atual, uint32_t cor_alerta)
{
    char b[16];
    if (n < 0) snprintf(b, sizeof b, "—");
    else snprintf(b, sizeof b, "%d", n);
    uint32_t cor = !atual ? COL_MUTED : (n > 0 && cor_alerta ? cor_alerta : COL_IVORY);
    linha_info(y, rotulo, b, cor);
}

// "35 min", "7 h 05 min", "2 d 3 h" (espera da conversa mais antiga, v1.1).
static void espera_txt(int min, char *b, size_t n)
{
    if (min < 60) snprintf(b, n, "%d min", min);
    else if (min < 1440) snprintf(b, n, "%d h %02d min", min / 60, min % 60);
    else snprintf(b, n, "%d d %d h", min / 1440, (min % 1440) / 60);
}

// Faixa de espera: rótulo e número lado a lado. Ausente = "—".
static void faixa_espera(int x, const char *rotulo, int n, bool atual, uint32_t cor_alerta)
{
    char b[8];
    lv_obj_t *c = caixa(s_conteudo, x, 230, 140, 42, 14);
    contagem_txt(n, b, sizeof b);
    uint32_t cor = n == ORBIT_AUSENTE || !atual ? COL_MUTED : (n > 0 && cor_alerta ? cor_alerta : COL_IVORY);
    lv_obj_align(texto(c, &font_inter_20, COL_MUTED, 0, 0, rotulo), LV_ALIGN_LEFT_MID, 12, 0);
    lv_obj_align(texto(c, &font_inter_24, cor, 0, 0, b), LV_ALIGN_RIGHT_MID, -12, 0);
}

static void pagina_mensagens(const orbit_resumo_t *r, bool atual)
{
    cabecalho("CONVERSAS", "Mensagens");
    cartao_num(20, 92, 216, 84, r->sem_resposta, "Sem resposta", COL_LARANJA, atual);
    cartao_num(244, 92, 216, 84, r->rascunhos, "Rascunhos", 0, atual);

    char b[24] = "—";
    uint32_t cor = COL_MUTED;
    if (r->espera_max_min != ORBIT_AUSENTE) {
        espera_txt(r->espera_max_min, b, sizeof b);
        cor = !atual ? COL_MUTED : (r->espera_max_min >= 240 ? COL_LARANJA : COL_IVORY);
    } else if (r->sem_resposta == 0) {
        snprintf(b, sizeof b, "Nenhuma");
    }
    linha_info(182, "Mais antiga esperando", b, cor);
    faixa_espera(20, "< 1 h", r->espera_ate1h, atual, 0);
    faixa_espera(170, "1–4 h", r->espera_1a4h, atual, 0);
    faixa_espera(320, "> 4 h", r->espera_mais4h, atual, COL_LARANJA);

    char e[8], a[8];
    contagem_txt(r->envios_falhas, e, sizeof e);
    contagem_txt(r->automacoes_falhas, a, sizeof a);
    snprintf(b, sizeof b, "%s · %s", e, a);
    bool falhou = r->envios_falhas > 0 || r->automacoes_falhas > 0;
    linha_info(280, "Falhas: envios · automações", b, !atual ? COL_MUTED : (falhou ? COL_RED : COL_IVORY));
    linha_num(328, "Retornos vencidos", r->atrasados, atual, COL_LARANJA);
    char h[8];
    snprintf(b, sizeof b, "—");
    cor = COL_MUTED;
    if (r->prox_retorno_ok) {
        if (r->prox_retorno) {
            hhmm(r->prox_retorno, h, sizeof h);
            snprintf(b, sizeof b, mesmo_dia(r->prox_retorno, time(NULL)) ? "Hoje %s" : "%s", h);
            cor = atual ? COL_IVORY : COL_MUTED;
        } else snprintf(b, sizeof b, "Nenhum");
    }
    linha_info(376, "Próximo retorno", b, cor);
}

static void marcar_feita(lv_event_t *ev)
{
    uint32_t id = (uint32_t)(uintptr_t)lv_event_get_user_data(ev);
    if (orbit_tarefas_obter(NULL, NULL) != ORBIT_NUNCA) orbit_tarefa_concluir(id);
    else tasks_complete_id(id);
    montar();
}

typedef struct { uint32_t id; char titulo[64]; bool do_orbit; } sel_t;
static sel_t s_sel;

static struct { uint32_t id; char titulo[64]; } s_linhas[ORBIT_TAREFAS_MAX];
static bool s_linhas_orbit;

static void abrir_linha_i_idx(int i)
{
    abrir_detalhe(s_linhas[i].id, s_linhas[i].titulo, s_linhas_orbit);
}

static void abrir_linha_i(lv_event_t *ev)
{
    int i = (int)(uintptr_t)lv_event_get_user_data(ev);
    abrir_detalhe(s_linhas[i].id, s_linhas[i].titulo, s_linhas_orbit);
}

// Linha da lista: círculo de marcar (48 px de toque), título e horário.
typedef struct {
    uint32_t id;
    char titulo[64];
    char hora[6];
    bool alarme, atrasada, feita;
} linha_t;

static void pagina_meu_dia(void)
{
    linha_t l[ORBIT_TAREFAS_MAX];
    int n = 0, total = 0, feitas = 0;
    bool velho = false, do_orbit = false;
    time_t recebido = 0;
    static orbit_tarefas_t ot;
    orbit_estado_t e = orbit_tarefas_obter(&ot, &recebido);
    if (e != ORBIT_NUNCA) {
        do_orbit = true;
        velho = e == ORBIT_DESATUALIZADO;
        for (int i = 0; i < ot.n && n < ORBIT_TAREFAS_MAX; i++) {
            linha_t *x = &l[n++];
            x->id = ot.t[i].id;
            snprintf(x->titulo, sizeof x->titulo, "%s", ot.t[i].titulo);
            snprintf(x->hora, sizeof x->hora, "%s", ot.t[i].hora);
            x->alarme = ot.t[i].alarme[0] != 0;
            x->atrasada = ot.t[i].atrasada;
            x->feita = ot.t[i].feita;
        }
    } else {
        time_t agora = time(NULL);
        struct tm d;
        localtime_r(&agora, &d);
        d.tm_hour = 0; d.tm_min = 0; d.tm_sec = 0;
        int64_t ini = (int64_t)mktime(&d), fim = ini + 86399;
        task_brief_t t[7];
        int k = tasks_list_due(1, fim, t, 7);  // atrasadas e de hoje, por horário
        for (int i = 0; i < k; i++) {
            linha_t *x = &l[n++];
            x->id = t[i].id;
            snprintf(x->titulo, sizeof x->titulo, "%s", t[i].title);
            hhmm((time_t)t[i].due_ts, x->hora, sizeof x->hora);
            x->alarme = t[i].reminder;
            x->atrasada = t[i].due_ts < ini;
            x->feita = false;
        }
    }
    s_linhas_orbit = do_orbit;
    for (int i = 0; i < n; i++) {
        s_linhas[i].id = l[i].id;
        snprintf(s_linhas[i].titulo, sizeof s_linhas[i].titulo, "%s", l[i].titulo);
        total++;
        feitas += l[i].feita;
    }
    char b[40];
    if (velho) {
        char h[8];
        hhmm(recebido, h, sizeof h);
        snprintf(b, sizeof b, "DESATUALIZADO ÀS %s", h);
    } else if (total) snprintf(b, sizeof b, "FEITAS %d DE %d", feitas, total);
    else if (do_orbit && ot.com_cliente > 0) snprintf(b, sizeof b, "NO ORBIT");
    else snprintf(b, sizeof b, "SEM PENDÊNCIAS");
    cabecalho(b, "Meu Dia");
    lv_obj_t *c = caixa(s_conteudo, 20, 100, 440, 336, 24);
    if (n == 0) {
        char m[64];
        if (do_orbit && ot.com_cliente > 0) {
            snprintf(m, sizeof m, ot.com_cliente == 1 ? "1 tarefa de cliente" : "%d tarefas de clientes", ot.com_cliente);
            lv_obj_t *l1 = texto(c, &font_inter_36, COL_IVORY, 0, 0, m);
            lv_obj_align(l1, LV_ALIGN_CENTER, 0, -22);
            lv_obj_align(texto(c, &font_inter_20, COL_MUTED, 0, 0, "ficam no notebook"), LV_ALIGN_CENTER, 0, 28);
        } else {
            lv_obj_center(texto(c, &font_inter_24, COL_MUTED, 0, 0, do_orbit ? "Tudo feito por hoje" : "Sem tarefas hoje"));
        }
        return;
    }
    int linhas = n > 6 ? 6 : n;
    int h_linha = 336 / 7 > 48 ? 48 : 336 / 7;
    for (int i = 0; i < linhas; i++) {
        const linha_t *x = &l[i];
        int y = 4 + i * (h_linha + 2);
        lv_obj_t *circ = caixa(c, 12, y + 7, 34, 34, -1);
        lv_obj_set_style_radius(circ, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(circ, 2, 0);
        lv_obj_set_style_border_color(circ, lv_color_hex(x->feita ? COL_LARANJA : x->atrasada ? COL_RED : COL_MUTED), 0);
        if (x->feita) {
            lv_obj_set_style_bg_color(circ, lv_color_hex(COL_LARANJA), 0);
            lv_obj_set_style_bg_opa(circ, LV_OPA_COVER, 0);
        } else {
            lv_obj_add_flag(circ, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_set_ext_click_area(circ, 8);
            lv_obj_add_event_cb(circ, marcar_feita, LV_EVENT_CLICKED, (void *)(uintptr_t)x->id);
        }
        lv_obj_t *tit = texto(c, &font_inter_24, x->feita || velho ? COL_MUTED : COL_IVORY, 60, y + 9, x->titulo);
        lv_label_set_long_mode(tit, LV_LABEL_LONG_DOT);
        lv_obj_set_width(tit, x->hora[0] ? 250 : 360);
        if (x->feita) lv_obj_set_style_text_decor(tit, LV_TEXT_DECOR_STRIKETHROUGH, 0);
        else {
            lv_obj_t *area = caixa(c, 56, y, 376, h_linha, -1);
            lv_obj_add_flag(area, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_add_event_cb(area, abrir_linha_i, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
        }
        if (x->hora[0]) {
            char hb[12];
            snprintf(hb, sizeof hb, "%s%s", x->hora, x->alarme ? " *" : "");
            lv_obj_align(texto(c, &font_inter_20, x->atrasada && !x->feita ? COL_RED : COL_MUTED, 0, 0, hb), LV_ALIGN_TOP_RIGHT, -16, y + 12);
        }
        if (i < linhas - 1) ui_divider(c, 60, y + h_linha + 1, 360);
    }
    if (n > linhas) {
        snprintf(b, sizeof b, "+ %d no Orbit", n - linhas);
        lv_obj_align(texto(c, &font_inter_20, COL_MUTED, 0, 0, b), LV_ALIGN_BOTTOM_MID, 0, -6);
    }
    if (do_orbit && ot.com_cliente > 0) {
        snprintf(b, sizeof b, ot.com_cliente == 1 ? "1 retorno no Orbit" : "%d retornos no Orbit", ot.com_cliente);
        lv_obj_align(texto(s_conteudo, &font_inter_20, COL_MUTED, 0, 0, b), LV_ALIGN_TOP_RIGHT, -24, 20);
    }
}

static void pagina_agenda(const orbit_resumo_t *r)
{
    cabecalho("HOJE", "Agenda");
    lv_obj_t *c = caixa(s_conteudo, 20, 100, 440, 110, 22);
    char h[8];
    if (r->prox_compromisso_ok && r->prox_compromisso) {
        hhmm(r->prox_compromisso, h, sizeof h);
        lv_obj_align(texto(c, &font_inter_36, COL_LARANJA, 0, 0, h), LV_ALIGN_CENTER, 0, -20);
        lv_obj_align(texto(c, &font_inter_24, COL_MUTED, 0, 0, "Próximo compromisso"), LV_ALIGN_CENTER, 0, 22);
    } else {
        lv_obj_center(texto(c, &font_inter_24, COL_MUTED, 0, 0, r->prox_compromisso_ok ? "Sem compromisso hoje" : "Indisponível"));
    }
}

static void pagina_alarmes(void)
{
    cabecalho("DESPERTADOR", "Alarmes");
    alarm_proximo_t p[4];
    time_t agora = time(NULL);
    int n = alarms_proximos(agora, p, 4);
    if (n == 0) {
        lv_obj_t *c = caixa(s_conteudo, 20, 100, 440, 110, 22);
        lv_obj_center(texto(c, &font_inter_36, COL_MUTED, 0, 0, "Nenhum alarme"));
        return;
    }
    lv_obj_t *c = caixa(s_conteudo, 20, 100, 440, n * 62 + 8, 22);
    for (int i = 0; i < n; i++) {
        char h[8], q[8];
        hhmm(p[i].quando, h, sizeof h);
        if (mesmo_dia(p[i].quando, agora)) snprintf(q, sizeof q, "hoje");
        else if (mesmo_dia(p[i].quando, agora + 86400)) snprintf(q, sizeof q, "amanhã");
        else {
            struct tm tm_;
            localtime_r(&p[i].quando, &tm_);
            snprintf(q, sizeof q, "%s", k_dia[tm_.tm_wday]);
        }
        int y = 4 + i * 62;
        texto(c, &font_inter_36, i == 0 ? COL_LARANJA : COL_IVORY, 18, y + 8, h);
        lv_obj_t *r = texto(c, &font_inter_24, COL_IVORY, 138, y + 16, p[i].rotulo[0] ? p[i].rotulo : "Alarme");
        lv_label_set_long_mode(r, LV_LABEL_LONG_DOT);
        lv_obj_set_size(r, 190, 30);
        lv_obj_t *d = texto(c, &font_inter_24, COL_MUTED, 0, y + 16, q);
        lv_obj_align(d, LV_ALIGN_TOP_RIGHT, -18, y + 16);
        if (i < n - 1) {
            lv_obj_t *ln = caixa(c, 18, y + 62, 404, 1, -1);
            lv_obj_set_style_bg_color(ln, lv_color_hex(COL_DIVIDER), 0);
            lv_obj_set_style_bg_opa(ln, LV_OPA_COVER, 0);
        }
    }
}

static void linha_mais(lv_obj_t *c, int y, const char *nome, int v, uint32_t cor, bool atual)
{
    char b[8];
    lv_obj_t *d = caixa(c, 18, y + 12, 14, 14, -1);
    lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(d, lv_color_hex(v == ORBIT_AUSENTE || !atual ? COL_DIVIDER : cor), 0);
    texto(c, &font_inter_24, COL_IVORY, 46, y + 6, nome);
    contagem_txt(v, b, sizeof b);
    lv_obj_t *n = texto(c, &font_inter_24, v == ORBIT_AUSENTE || !atual ? COL_MUTED : COL_IVORY, 0, y + 6, b);
    lv_obj_align(n, LV_ALIGN_TOP_RIGHT, -18, y + 6);
}

static void pagina_mais(const orbit_resumo_t *r, bool atual)
{
    cabecalho("CARTEIRA", "Radar");
    lv_obj_t *c = caixa(s_conteudo, 20, 100, 440, 150, 22);
    linha_mais(c, 8, "Crítico", r->radar_critico, COL_RED, atual);
    linha_mais(c, 54, "Atenção", r->radar_atencao, COL_ATENCAO, atual);
    linha_mais(c, 100, "Observar", r->radar_observar, COL_OBSERVAR, atual);
    texto(s_conteudo, &font_inter_24, COL_IVORY, 24, 266, "Saúde");
    lv_obj_t *s = caixa(s_conteudo, 20, 300, 440, 100, 22);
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
    int x = 240 - (22 + 5 * 8 + 5 * 14) / 2;
    for (int i = 0; i < N_PAGINAS; i++) {
        lv_obj_set_pos(s_pontos[i], x, 450);
        x += (i == s_pagina ? 22 : 8) + 14;
    }
}

static void montar(void)
{
    if (!s_painel) return;
    lv_obj_clean(s_conteudo);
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
    case 4: pagina_alarmes(); break;
    default: pagina_mais(&r, atual); break;
    }
    pontos_atualizar();
}

static void fechar_overlay(void)
{
    if (s_overlay) lv_obj_delete(s_overlay);
    s_overlay = NULL;
    montar();
}

static void adiar_agora(bool amanha, int minutos)
{
    char hh[8] = "";
    if (!amanha) {
        time_t t = time(NULL) + minutos * 60;
        hhmm(t, hh, sizeof hh);
    }
    if (s_sel.do_orbit) orbit_tarefa_adiar(s_sel.id, amanha, amanha ? NULL : hh);
    else tasks_snooze(s_sel.id, amanha ? 86400 : minutos * 60);
    fechar_overlay();
}

static void cb_concluir(lv_event_t *ev)
{
    (void)ev;
    if (s_sel.do_orbit) orbit_tarefa_concluir(s_sel.id);
    else tasks_complete_id(s_sel.id);
    fechar_overlay();
}
static void cb_fechar(lv_event_t *ev) { (void)ev; fechar_overlay(); }
static void cb_10min(lv_event_t *ev) { (void)ev; adiar_agora(false, 10); }
static void cb_1h(lv_event_t *ev) { (void)ev; adiar_agora(false, 60); }
static void cb_amanha(lv_event_t *ev) { (void)ev; adiar_agora(true, 0); }

static void novo_overlay(const char *titulo)
{
    if (s_overlay) lv_obj_delete(s_overlay);
    s_overlay = caixa(s_painel, 0, 0, 480, 480, -1);
    lv_obj_set_style_bg_color(s_overlay, lv_color_hex(COL_BG), 0);
    lv_obj_set_style_bg_opa(s_overlay, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_overlay, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *t = texto(s_overlay, &font_inter_36, COL_IVORY, 24, 36, titulo);
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_obj_set_width(t, 432);
}

static void botao_largo(int y, const char *rotulo, uint32_t fundo, uint32_t cor, lv_event_cb_t cb)
{
    lv_obj_t *b = ui_button(s_overlay, 432, 64, 20, fundo, COL_BORDA, 1, &font_inter_24, cor, rotulo, cb, NULL);
    lv_obj_set_pos(b, 24, y);
}

static void cb_adiar(lv_event_t *ev)
{
    (void)ev;
    novo_overlay("Adiar para");
    botao_largo(110, "Daqui a 10 minutos", COL_CARTAO, COL_IVORY, cb_10min);
    botao_largo(184, "Daqui a 1 hora", COL_CARTAO, COL_IVORY, cb_1h);
    botao_largo(258, "Amanhã", COL_CARTAO, COL_IVORY, cb_amanha);
    botao_largo(350, "Voltar", COL_BG, COL_MUTED, cb_fechar);
}

static void abrir_detalhe(uint32_t id, const char *titulo, bool do_orbit)
{
    s_sel.id = id;
    s_sel.do_orbit = do_orbit;
    snprintf(s_sel.titulo, sizeof s_sel.titulo, "%s", titulo);
    novo_overlay(titulo);
    botao_largo(150, "Concluir", COL_LARANJA, COL_BG, cb_concluir);
    botao_largo(226, "Adiar", COL_CARTAO, COL_IVORY, cb_adiar);
    botao_largo(350, "Voltar", COL_BG, COL_MUTED, cb_fechar);
}

// Deslize lateral vindo da navegação (o mesmo detector do toque real): +1 avança, -1 volta uma página.
static void deslize(int dir)
{
    if (s_overlay || !s_painel) return;
    int p = s_pagina + dir;
    if (p < 0 || p >= N_PAGINAS) return;
    s_pagina = p;
    montar();
}

static void gesto(lv_event_t *ev)
{
    (void)ev;
    lv_dir_t dir = lv_indev_get_gesture_dir(lv_indev_active());
    if (dir == LV_DIR_LEFT) deslize(1);
    else if (dir == LV_DIR_RIGHT) deslize(-1);
}

// Botões de cima: BOOT (GPIO0) volta uma página, o lateral (GPIO18) avança. Dispara ao soltar.
static lv_timer_t *s_timer_botoes;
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
    if (dir && descanso_eco_acordar()) return;  // o primeiro aperto só acorda a tela
    if (s_overlay) return;
    int p = s_pagina + dir;
    if (dir && p >= 0 && p < N_PAGINAS) trabalho_ui_ir(p);
}

static void tick(lv_timer_t *t)
{
    (void)t;
    montar();
}

void trabalho_ui_ir(int pagina)
{
    if (pagina < 0 || pagina >= N_PAGINAS) return;
    s_pagina = pagina;
    montar();
}

// Depuração (simulador): abre o detalhe da 2ª tarefa (passo 0) ou o menu Adiar (passo 1).
void trabalho_ui_teste(int passo)
{
    if (!s_painel || s_pagina != 2) return;
    if (passo == 0) abrir_linha_i_idx(1);
    else cb_adiar(NULL);
}

void trabalho_ui_open(void)
{
    trabalho_ui_close();
    s_painel = ui_panel_fullscreen(lv_layer_top());
    lv_obj_add_flag(s_painel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_painel, gesto, LV_EVENT_GESTURE, NULL);
    lv_obj_remove_flag(s_painel, LV_OBJ_FLAG_SCROLLABLE);
    s_conteudo = caixa(s_painel, 0, 0, 480, 440, -1);
    lv_obj_remove_flag(s_conteudo, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_flag(s_conteudo, LV_OBJ_FLAG_GESTURE_BUBBLE);
    for (int i = 0; i < N_PAGINAS; i++) {
        lv_obj_t *p = caixa(s_painel, 0, 450, 8, 8, -1);
        lv_obj_set_style_radius(p, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
        s_pontos[i] = p;
    }
    s_pagina = 0;
    montar();
    s_timer = lv_timer_create(tick, 1000, NULL);
    gpio_config_t cfg = {.pin_bit_mask = 1ULL << GPIO_NUM_0, .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE,
                         .pull_down_en = GPIO_PULLDOWN_DISABLE, .intr_type = GPIO_INTR_DISABLE};
    gpio_config(&cfg);
    s_timer_botoes = lv_timer_create(botoes, 20, NULL);
    nav_lateral_livre(true, deslize);
}

void trabalho_ui_close(void)
{
    nav_lateral_livre(false, NULL);
    if (s_timer) lv_timer_delete(s_timer);
    s_timer = NULL;
    if (s_timer_botoes) lv_timer_delete(s_timer_botoes);
    s_timer_botoes = NULL;
    if (s_painel) lv_obj_delete(s_painel);
    s_painel = NULL;
    s_overlay = NULL;
    s_conteudo = NULL;
}

bool trabalho_ui_is_open(void) { return s_painel != NULL; }
