#include "trabalho_ui_int.h"

#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "fonts.h"
#include "nav.h"

// Mensagem aberta no detalhe (cópia: a leitura de fundo pode trocar a "última" enquanto se lê).
static char s_msg_ref[17], s_msg_nome[100], s_msg_texto[600];
static int s_msg_min0;
static time_t s_msg_t0;
static bool s_ver_hist;
static orbit_hist_estado_t s_hist_mostrado;
static orbit_resp_estado_t s_resp_mostrado;
static int s_resp_seg;

static int espera_agora_sel(void) { return s_msg_min0 + (int)((time(NULL) - s_msg_t0) / 60); }

static void desenhar_msg(void);
static void desenhar_resp(void);
static void desenhar_confirma(void);

static void cb_msg_voltar(lv_event_t *ev)
{
    (void)ev;
    orbit_resp_cancelar();
    desenhar_msg();
}

static void cb_gerar(lv_event_t *ev)
{
    (void)ev;
    orbit_resp_cancelar();
    orbit_resp_gerar(s_msg_ref);
    desenhar_resp();
}

static void cb_pedir_confirma(lv_event_t *ev)
{
    (void)ev;
    desenhar_confirma();
}

static void cb_enviar(lv_event_t *ev)
{
    (void)ev;
    orbit_resp_enviar();  // um toque repetido não faz nada (o estado já é ENVIANDO)
    g_trab.ov = OV_RESP;
    desenhar_resp();
}

static void cb_voltar_rascunho(lv_event_t *ev)
{
    (void)ev;
    g_trab.ov = OV_RESP;
    desenhar_resp();
}

static void cb_escolher_opcao(lv_event_t *ev)
{
    int idx = (int)(intptr_t)lv_event_get_user_data(ev);
    if (orbit_resp_selecionar(idx)) desenhar_resp();
}

static void cb_resp_fim(lv_event_t *ev)
{
    (void)ev;
    orbit_resp_cancelar();
    trab_fechar_overlay();
}

static void cb_alternar_hist(lv_event_t *ev)
{
    (void)ev;
    s_ver_hist = !s_ver_hist;
    if (s_ver_hist) orbit_msg_hist_carregar(s_msg_ref);
    desenhar_msg();
}

static void desenhar_msg(void)
{
    trab_novo_overlay(trab_nome_ou_padrao(s_msg_nome));
    g_trab.ov = OV_MSG;
    if (s_ver_hist) {
        int qtd = 0;
        orbit_hist_estado_t hs = orbit_msg_hist_estado(&qtd);
        s_hist_mostrado = hs;
        char b[48];
        if (hs == ORBIT_HIST_CARREGANDO) {
            trab_texto(g_trab.overlay, &font_inter_20, COL_MUTED, 24, 86, "Carregando histórico…");
            trab_texto_rolavel(120, 186, "Buscando mensagens anteriores no Orbit…");
        } else if (hs == ORBIT_HIST_FALHOU) {
            trab_texto(g_trab.overlay, &font_inter_20, COL_RED, 24, 86, "Histórico indisponível");
            trab_texto_rolavel(120, 186, "Não foi possível carregar o histórico desta conversa.");
        } else {
            snprintf(b, sizeof b, "Histórico (%d %s)", qtd, qtd == 1 ? "mensagem" : "mensagens");
            trab_texto(g_trab.overlay, &font_inter_20, COL_MUTED, 24, 86, b);
            char *hb = heap_caps_calloc(1, ORBIT_HIST_TEXTO_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (hb) orbit_msg_hist_texto(hb, ORBIT_HIST_TEXTO_MAX);
            trab_texto_rolavel(120, 186, (hb && hb[0]) ? hb : "(sem mensagens anteriores)");
            if (hs == ORBIT_HIST_PRONTA && g_trab.ov_caixa) {
                lv_obj_update_layout(g_trab.ov_caixa);
                lv_obj_scroll_to_y(g_trab.ov_caixa, LV_COORD_MAX, LV_ANIM_OFF);
            }
            free(hb);
        }
        trab_botao_xy(24, 318, 192, 64, "Última msg", COL_CARTAO, COL_LARANJA, COL_LARANJA, &font_inter_20, cb_alternar_hist, NULL);
    } else {
        s_hist_mostrado = ORBIT_HIST_NENHUMA;
        char t[24], b[48];
        trab_espera_txt(espera_agora_sel(), t, sizeof t);
        snprintf(b, sizeof b, "Espera há %s", t);
        trab_texto(g_trab.overlay, &font_inter_20, COL_MUTED, 24, 86, b);
        trab_texto_rolavel(120, 186, s_msg_texto[0] ? s_msg_texto : "(sem texto)");
        trab_botao_xy(24, 318, 192, 64, "Ver anteriores", COL_CARTAO, COL_BORDA, COL_IVORY, &font_inter_20, cb_alternar_hist, NULL);
    }
    trab_botao_xy(226, 318, 230, 64, "Gerar resposta", COL_LARANJA, COL_LARANJA, COL_BG, &font_inter_20, cb_gerar, NULL);
    trab_botao_h(392, 56, "Voltar", COL_BG, COL_MUTED, trab_cb_fechar);
}

void trab_abrir_msg(lv_event_t *ev)
{
    if (g_trab.overlay || !g_trab.painel) return;
    int idx = ev ? (int)(intptr_t)lv_event_get_user_data(ev) : 0;
    orbit_mensagem_t m;
    time_t em = 0;
    if (orbit_mensagem_obter_idx(idx, &m, &em) == ORBIT_NUNCA || !m.tem) return;
    snprintf(s_msg_ref, sizeof s_msg_ref, "%s", m.ref);
    snprintf(s_msg_nome, sizeof s_msg_nome, "%s", m.nome);
    snprintf(s_msg_texto, sizeof s_msg_texto, "%s", m.texto);
    s_msg_min0 = trab_espera_agora(&m, em);
    s_msg_t0 = time(NULL);
    s_ver_hist = false;
    s_hist_mostrado = ORBIT_HIST_NENHUMA;
    orbit_msg_hist_limpar();
    desenhar_msg();
}

static const char *erro_txt(const char *erro)
{
    if (!strcmp(erro, "ia")) return "A IA não respondeu.";
    if (!strcmp(erro, "tempo")) return "Demorou demais.";
    if (!strcmp(erro, "ocupado")) return "Já há uma resposta sendo gerada.";
    if (!strcmp(erro, "mudou")) return "A conversa mudou. Volte e abra de novo.";
    if (!strcmp(erro, "longo")) return "O rascunho ficou longo demais para a placa.";
    if (!strcmp(erro, "vazio")) return "A IA devolveu um texto vazio.";
    return "Sem resposta do Orbit.";
}

static void desenhar_resp(void)
{
    char erro[8];
    orbit_resp_estado_t e = orbit_resp_estado(erro, sizeof erro);
    s_resp_mostrado = e;
    s_resp_seg = 0;
    if (e == ORBIT_RESP_NENHUMA) { desenhar_msg(); return; }
    g_trab.ov = OV_RESP;
    if (e == ORBIT_RESP_GERANDO) {
        trab_novo_overlay(trab_nome_ou_padrao(s_msg_nome));
        g_trab.ov = OV_RESP;
        g_trab.ov_dyn = trab_texto(g_trab.overlay, &font_inter_24, COL_IVORY, 24, 100, "Gerando opções…");
        lv_obj_t *c = trab_texto(g_trab.overlay, &font_inter_20, COL_MUTED, 24, 150,
                                 "A IA do Orbit escreve 3 opções de resposta. Nada é enviado.");
        lv_label_set_long_mode(c, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(c, 432);
        trab_botao_h(392, 56, "Cancelar", COL_CARTAO, COL_IVORY, cb_msg_voltar);
    } else if (e == ORBIT_RESP_PRONTA) {
        char *t = heap_caps_calloc(1, ORBIT_RESP_TEXTO_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (t) orbit_resp_texto(t, ORBIT_RESP_TEXTO_MAX);
        int nop = orbit_resp_opcoes_qtd();
        int sel = orbit_resp_selecionada();
        trab_novo_overlay(trab_nome_ou_padrao(s_msg_nome));
        g_trab.ov = OV_RESP;
        if (nop > 1) {
            int gap = 8;
            int w = (432 - (nop - 1) * gap) / nop;
            for (int i = 0; i < nop && i < ORBIT_RESP_OPCOES_MAX; i++) {
                char tit[ORBIT_RESP_TITULO_MAX];
                orbit_resp_opcao(i, tit, sizeof tit, NULL, 0);
                bool ativa = (i == sel);
                lv_obj_t *b = ui_button(g_trab.overlay, w, 38, 12,
                                        ativa ? COL_CARTAO : COL_BG,
                                        ativa ? COL_LARANJA : COL_BORDA, 1,
                                        &font_inter_20, ativa ? COL_IVORY : COL_MUTED,
                                        tit[0] ? tit : "Opção", cb_escolher_opcao, (void *)(intptr_t)i);
                lv_obj_set_pos(b, 24 + i * (w + gap), 84);
                lv_obj_t *bl = lv_obj_get_child(b, 0);
                if (bl) {
                    lv_label_set_long_mode(bl, LV_LABEL_LONG_DOT);
                    lv_obj_set_width(bl, w - 12);
                    lv_obj_set_style_text_align(bl, LV_TEXT_ALIGN_CENTER, 0);
                }
            }
            trab_texto_rolavel(130, 176, t ? t : "");
        } else {
            trab_texto(g_trab.overlay, &font_inter_20, COL_MUTED, 24, 86, "Rascunho (role para ler tudo)");
            trab_texto_rolavel(120, 186, t ? t : "");
        }
        free(t);
        trab_botao_h(318, 64, "Enviar", COL_LARANJA, COL_BG, cb_pedir_confirma);
        trab_botao_h(392, 56, "Descartar", COL_BG, COL_MUTED, cb_msg_voltar);
    } else if (e == ORBIT_RESP_FALHOU) {
        trab_novo_overlay(trab_nome_ou_padrao(s_msg_nome));
        g_trab.ov = OV_RESP;
        trab_texto(g_trab.overlay, &font_inter_24, COL_RED, 24, 100, "Não foi possível gerar");
        lv_obj_t *c = trab_texto(g_trab.overlay, &font_inter_24, COL_MUTED, 24, 150, erro_txt(erro));
        lv_label_set_long_mode(c, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(c, 432);
        trab_botao_h(318, 64, "Tentar de novo", COL_CARTAO, COL_IVORY, cb_gerar);
        trab_botao_h(392, 56, "Voltar", COL_BG, COL_MUTED, cb_msg_voltar);
    } else if (e == ORBIT_RESP_ENVIANDO) {
        trab_novo_overlay(trab_nome_ou_padrao(s_msg_nome));
        g_trab.ov = OV_RESP;
        g_trab.ov_dyn = trab_texto(g_trab.overlay, &font_inter_24, COL_IVORY, 24, 100, "Enviando…");
        lv_obj_t *c = trab_texto(g_trab.overlay, &font_inter_20, COL_MUTED, 24, 150, "Aguarde a confirmação. Não repita o toque.");
        lv_label_set_long_mode(c, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(c, 432);
    } else if (e == ORBIT_RESP_ENVIADO) {
        trab_novo_overlay("Enviado");
        g_trab.ov = OV_RESP;
        lv_obj_set_style_text_color(lv_obj_get_child(g_trab.overlay, 0), lv_color_hex(COL_VERDE), 0);
        lv_obj_t *c = trab_texto(g_trab.overlay, &font_inter_24, COL_IVORY, 24, 110, "Mensagem enviada ao cliente.");
        lv_label_set_long_mode(c, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(c, 432);
        c = trab_texto(g_trab.overlay, &font_inter_20, COL_MUTED, 24, 190, trab_nome_ou_padrao(s_msg_nome));
        lv_label_set_long_mode(c, LV_LABEL_LONG_DOT);
        lv_obj_set_width(c, 432);
        trab_botao_h(392, 56, "Fechar", COL_CARTAO, COL_IVORY, cb_resp_fim);
    } else if (e == ORBIT_RESP_INCERTO) {
        trab_novo_overlay("Envio incerto");
        g_trab.ov = OV_RESP;
        lv_obj_set_style_text_color(lv_obj_get_child(g_trab.overlay, 0), lv_color_hex(COL_LARANJA), 0);
        lv_obj_t *c = trab_texto(g_trab.overlay, &font_inter_24, COL_IVORY, 24, 110, "Não deu para confirmar se saiu.");
        lv_label_set_long_mode(c, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(c, 432);
        c = trab_texto(g_trab.overlay, &font_inter_20, COL_MUTED, 24, 190,
                       "Veja no notebook antes de enviar de novo. A placa não repete sozinha.");
        lv_label_set_long_mode(c, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(c, 432);
        trab_botao_h(392, 56, "Fechar", COL_CARTAO, COL_IVORY, cb_resp_fim);
    } else {
        trab_novo_overlay("Não enviado");
        g_trab.ov = OV_RESP;
        lv_obj_set_style_text_color(lv_obj_get_child(g_trab.overlay, 0), lv_color_hex(COL_RED), 0);
        lv_obj_t *c = trab_texto(g_trab.overlay, &font_inter_24, COL_IVORY, 24, 110, "A mensagem não foi enviada.");
        lv_label_set_long_mode(c, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(c, 432);
        c = trab_texto(g_trab.overlay, &font_inter_20, COL_MUTED, 24, 160, "Nada chegou ao cliente.");
        lv_label_set_long_mode(c, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(c, 432);
        trab_botao_h(318, 64, "Tentar de novo", COL_CARTAO, COL_IVORY, cb_pedir_confirma);
        trab_botao_h(392, 56, "Fechar", COL_BG, COL_MUTED, cb_resp_fim);
    }
}

// Segundo toque explícito: nada vai ao Orbit antes deste "Enviar"; a partir daqui a placa envia de verdade (D74).
static void desenhar_confirma(void)
{
    char t[160];
    snprintf(t, sizeof t, "Enviar a %s?", trab_nome_ou_padrao(s_msg_nome));
    trab_novo_overlay(t);
    g_trab.ov = OV_CONFIRMA;
    lv_obj_t *titulo = lv_obj_get_child(g_trab.overlay, 0);
    lv_label_set_long_mode(titulo, LV_LABEL_LONG_WRAP);
    lv_obj_set_size(titulo, 432, LV_SIZE_CONTENT);
    lv_obj_t *c = trab_texto(g_trab.overlay, &font_inter_24, COL_MUTED, 24, 214,
                             "A mensagem vai ao cliente agora, exatamente como está no rascunho.");
    lv_label_set_long_mode(c, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(c, 432);
    trab_botao_meio(24, 380, "Enviar", COL_LARANJA, COL_BG, cb_enviar);
    trab_botao_meio(246, 380, "Cancelar", COL_CARTAO, COL_IVORY, cb_voltar_rascunho);
}

void trab_msg_overlay_tick(void)
{
    if (g_trab.ov == OV_MSG && s_ver_hist) {
        orbit_hist_estado_t hs = orbit_msg_hist_estado(NULL);
        if (hs != s_hist_mostrado) desenhar_msg();
        return;
    }
    if (g_trab.ov != OV_RESP) return;
    char erro[8];
    orbit_resp_estado_t e = orbit_resp_estado(erro, sizeof erro);
    if (e != s_resp_mostrado) { desenhar_resp(); return; }
    if (e == ORBIT_RESP_GERANDO && g_trab.ov_dyn) {
        char b[40];
        snprintf(b, sizeof b, "Gerando opções… %d s", ++s_resp_seg);
        lv_label_set_text(g_trab.ov_dyn, b);
    }
}

bool trab_msg_voltar_passo(void)
{
    if (g_trab.ov == OV_CONFIRMA) {
        cb_voltar_rascunho(NULL);
        nav_push_back(trab_ov_voltar);
        return true;
    }
    if (g_trab.ov == OV_RESP) {
        char e[8];
        if (orbit_resp_estado(e, sizeof e) == ORBIT_RESP_ENVIANDO) {
            nav_push_back(trab_ov_voltar);
            return true;
        }
        cb_msg_voltar(NULL);
        nav_push_back(trab_ov_voltar);
        return true;
    }
    return false;
}

bool trab_msg_teste_passo(int passo)
{
    if (passo == 2) { trab_abrir_msg(NULL); return true; }
    if (passo == 3 && g_trab.ov == OV_MSG) { cb_gerar(NULL); return true; }
    if (passo == 4 && g_trab.ov == OV_RESP) { cb_pedir_confirma(NULL); return true; }
    if (passo == 5 && g_trab.ov == OV_CONFIRMA) { cb_enviar(NULL); return true; }
    if (passo == 6 && g_trab.ov == OV_CONFIRMA) { cb_voltar_rascunho(NULL); return true; }
    return false;
}
