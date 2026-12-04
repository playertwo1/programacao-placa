#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#include "lvgl.h"
#include "orbit.h"
#include "ui_common.h"

#define COL_ATENCAO COL_AMBER
#define COL_OBSERVAR 0x8FB0E8
// Estilo Sinal (docs/design/referencias/trabalho/sinal/)
#define COL_LARANJA 0xFF6B35
#define COL_CARTAO 0x0D0E11
#define COL_BORDA 0x1E2026
#define COL_VERDE 0x6FCF97

typedef enum {
    OV_NENHUM = 0,
    OV_TAREFA,
    OV_MSG,
    OV_RESP,
    OV_CONFIRMA,
    OV_AGENDA,
    OV_AGENDA_CONFIRMA,
    OV_AGENDA_EDIT,
    OV_AGENDA_TECLADO,
    OV_AGENDA_ALARME,
    OV_AGENDA_ADIAR,
    OV_REVISAR_PRAZO
} trab_ov_t;

typedef struct {
    lv_obj_t *painel;
    lv_obj_t *overlay;
    lv_obj_t *ov_dyn;
    lv_obj_t *ov_caixa;
    trab_ov_t ov;
    bool forcar;
    bool ag_edit_novo;
} trab_ctx_t;

extern trab_ctx_t g_trab;

// Helpers compartilhados (trabalho_ui.c).
void trab_copiar_utf8(char *dst, size_t n, const char *src);
void trab_hhmm(time_t t, char *o, size_t n);
void trab_espera_txt(int min, char *b, size_t n);
int trab_espera_agora(const orbit_mensagem_t *m, time_t recebido);
const char *trab_nome_ou_padrao(const char *n);

lv_obj_t *trab_caixa(lv_obj_t *pai, int x, int y, int w, int h, int raio);
lv_obj_t *trab_texto(lv_obj_t *pai, const lv_font_t *f, uint32_t cor, int x, int y, const char *t);
lv_obj_t *trab_botao_xy(int x, int y, int w, int h, const char *rotulo, uint32_t fundo, uint32_t borda,
                        uint32_t cor, const lv_font_t *f, lv_event_cb_t cb, void *ud);
void trab_botao_h(int y, int h, const char *rotulo, uint32_t fundo, uint32_t cor, lv_event_cb_t cb);
void trab_botao_largo(int y, const char *rotulo, uint32_t fundo, uint32_t cor, lv_event_cb_t cb);
void trab_botao_meio(int x, int y, const char *rotulo, uint32_t fundo, uint32_t cor, lv_event_cb_t cb);
void trab_texto_rolavel(int y, int h, const char *t);

void trab_novo_overlay(const char *titulo);
void trab_fechar_overlay(void);
void trab_ov_voltar(void);
void trab_cb_fechar(lv_event_t *ev);
void trab_remontar(void);  // reconstrói a página atual (sem overlay)

// Fluxo de mensagem / rascunho IA / envio (trabalho_msg.c).
void trab_abrir_msg(lv_event_t *ev);
void trab_msg_overlay_tick(void);
bool trab_msg_voltar_passo(void);
bool trab_msg_teste_passo(int passo);

// Fluxo de tarefa Meu Dia / item da Agenda (trabalho_agenda.c).
void trab_abrir_tarefa_detalhe(uint32_t id, const char *titulo, const char *cliente,
                               const char *hora, const char *alarme, bool do_orbit);
void trab_abrir_agenda_item(const orbit_agenda_item_t *it);
void trab_abrir_nova_tarefa(void);
void trab_agenda_limpar_refs(void);
bool trab_agenda_voltar_passo(void);
void trab_agenda_teste_adiar(void);

// Página Revisar: sugestões da IA (trabalho_revisar.c).
void trab_pagina_revisar(lv_obj_t *conteudo);
void trab_revisar_limpar(void);
bool trab_revisar_teste(int passo);
