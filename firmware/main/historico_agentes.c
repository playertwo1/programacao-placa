#include "historico_agentes.h"

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "cJSON.h"
#include "crypto_box.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "fonts.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "mqtt_link.h"
#include "nav.h"
#include "net.h"
#include "persist.h"
#include "sdcard_store.h"
#include "ui_common.h"

#define CAPACIDADE 64
#define JANELA_S 86400
#define DATA_MINIMA 1700000000
#define CACHE "agentes-h24"

typedef struct {
    uint32_t gerado;
    uint8_t total;
    bool parcial;
    hist_registro_t itens[CAPACIDADE];
} snapshot_t;

static SemaphoreHandle_t s_lock;

static bool garantir_lock(void)
{
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    return s_lock != NULL;
}
static EXT_RAM_BSS_ATTR snapshot_t s_cache;
static EXT_RAM_BSS_ATTR hist_registro_t s_hab_itens[16];
static uint8_t s_hab_total;
static char s_identidade[65];
static bool s_online, s_gravado, s_fonte_ausente;
static unsigned s_revisao;
static lv_obj_t *s_painel, *s_lista, *s_status, *s_atualizado;
static unsigned s_render_revisao;
static int64_t s_render_minuto;
static EXT_RAM_BSS_ATTR snapshot_t s_render;
static EXT_RAM_BSS_ATTR hist_registro_t s_hab_render[16];
static uint8_t s_hab_render_n;
#ifdef CONFIG_APP_DEV_TOOLS
static EXT_RAM_BSS_ATTR snapshot_t s_previa;
#endif

// Painel de detalhe de uma sessão encerrada
static lv_obj_t *s_painel_detalhe;
static bool s_detalhe_pushed;

static void fechar_detalhe_interno(void)
{
    if (s_painel_detalhe) {
        lv_obj_delete(s_painel_detalhe);
        s_painel_detalhe = NULL;
    }
}

static void voltar_detalhe(void)
{
    s_detalhe_pushed = false;
    fechar_detalhe_interno();
}

static void descartar_detalhe(void)
{
    fechar_detalhe_interno();
    if (s_detalhe_pushed) {
        s_detalhe_pushed = false;
        nav_pop_back(voltar_detalhe);
    }
}

static bool inteiro(const cJSON *v, uint32_t min, uint32_t max, uint32_t *out)
{
    if (!cJSON_IsNumber(v) || !(v->valuedouble >= min && v->valuedouble <= max)) return false;
    uint32_t n = (uint32_t)v->valuedouble;
    if (n != v->valuedouble) return false;
    *out = n;
    return true;
}

static int estado(const char *s)
{
    if (!s) return -1;
    if (!strcmp(s, "done")) return 0;
    if (!strcmp(s, "interrupted") || !strcmp(s, "canceled") || !strcmp(s, "cancelled")) return 1;
    if (!strcmp(s, "error") || !strcmp(s, "failed")) return 2;
    return -1;
}

static int comparar(const void *a, const void *b)
{
    const hist_registro_t *x = a, *y = b;
    if (x->fim != y->fim) return x->fim > y->fim ? -1 : 1;
    return strcmp(x->id, y->id);
}

static void copiar_campo(char *dst, size_t cap, const char *src)
{
    if (!src) { dst[0] = '\0'; return; }
    size_t n = strlen(src);
    if (n >= cap) {
        n = cap - 1;
        while (n && ((unsigned char)src[n] & 0xc0) == 0x80) n--;
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static bool ler(const char *json, snapshot_t *out)
{
    bool ok = false;
    cJSON *root = cJSON_ParseWithOpts(json, NULL, true);
    if (!root) return false;
    uint32_t versao;
    if (!inteiro(cJSON_GetObjectItemCaseSensitive(root, "v"), 1, 1, &versao)) goto fim;
    if (!inteiro(cJSON_GetObjectItemCaseSensitive(root, "generated_at"), DATA_MINIMA, UINT32_MAX, &out->gerado)) goto fim;
    cJSON *parcial = cJSON_GetObjectItemCaseSensitive(root, "partial");
    cJSON *itens = cJSON_GetObjectItemCaseSensitive(root, "records");
    if (!cJSON_IsBool(parcial) || !cJSON_IsArray(itens) || cJSON_GetArraySize(itens) > CAPACIDADE) goto fim;
    out->parcial = cJSON_IsTrue(parcial);
    cJSON *item;
    cJSON_ArrayForEach(item, itens) {
        hist_registro_t *r = &out->itens[out->total];
        const char *id = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(item, "id"));
        const char *p = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(item, "provider"));
        int e = estado(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(item, "state")));
        if (!id || strlen(id) != 24 || strspn(id, "0123456789abcdef") != 24 || !p || e < 0) goto fim;
        if (!strcmp(p, "claude")) r->provedor = 0;
        else if (!strcmp(p, "codex")) r->provedor = 1;
        else if (!strcmp(p, "antigravity")) r->provedor = 2;
        else goto fim;
        r->estado = e;
        if (!inteiro(cJSON_GetObjectItemCaseSensitive(item, "ended_at"),
                    out->gerado - JANELA_S, out->gerado, &r->fim)) goto fim;
        memcpy(r->id, id, sizeof(r->id));

        uint32_t dur = 0;
        const cJSON *dur_node = cJSON_GetObjectItemCaseSensitive(item, "duration_s");
        if (dur_node && cJSON_IsNumber(dur_node) && dur_node->valuedouble >= 0) {
            dur = (uint32_t)dur_node->valuedouble;
        }
        r->duracao_s = dur;

        copiar_campo(r->projeto, sizeof(r->projeto), cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(item, "project")));
        copiar_campo(r->resumo, sizeof(r->resumo), cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(item, "summary")));
        copiar_campo(r->motivo_falha, sizeof(r->motivo_falha), cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(item, "failure_reason")));

        for (unsigned i = 0; i < out->total; i++) {
            if (!strcmp(r->id, out->itens[i].id)) goto fim;
        }
        out->total++;
    }
    qsort(out->itens, out->total, sizeof(hist_registro_t), comparar);
    ok = true;
fim:
    cJSON_Delete(root);
    return ok;
}

static bool na_janela(uint32_t fim, time_t agora)
{
    return agora >= DATA_MINIMA && fim <= agora && fim > agora - JANELA_S;
}

static bool abrir_envelope(const char *key, const char *envelope, snapshot_t *out)
{
    size_t len = strlen(envelope);
    if (!len || len > HIST_AG_ENVELOPE_MAX) return false;
    char *plain = heap_caps_malloc(len + 1, MALLOC_CAP_SPIRAM);
    if (!plain) return false;
    char origem[16];
    bool ok = sm_open(key, envelope, plain, len + 1, origem, sizeof(origem)) &&
              !strcmp(origem, "lumen") && ler(plain, out);
    free(plain);
    return ok;
}

void hist_ag_trocar_chave(const char *key)
{
    if (!s_lock) return;
    char id[65];
    sm_hmac_hex(key, HIST_AG_TOPIC, id);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    memcpy(s_identidade, id, sizeof(id));
    memset(&s_cache, 0, sizeof(s_cache));
    s_online = s_gravado = s_fonte_ausente = false;
    s_revisao++;
    xSemaphoreGive(s_lock);
}

void hist_ag_init(const char *key)
{
    if (!garantir_lock()) return;
    hist_ag_trocar_chave(key);
    char *envelope = persist_load(CACHE, HIST_AG_ENVELOPE_MAX, NULL);
    if (envelope) {
        snapshot_t *snap = heap_caps_calloc(1, sizeof(*snap), MALLOC_CAP_SPIRAM);
        if (snap && abrir_envelope(key, envelope, snap)) {
            s_cache = *snap;
            s_gravado = true;
        }
        free(snap);
        free(envelope);
    }
}

bool hist_ag_receber(const char *key, const char *envelope)
{
    if (!s_lock) return false;
    snapshot_t *snap = heap_caps_calloc(1, sizeof(*snap), MALLOC_CAP_SPIRAM);
    if (!snap) return false;
    bool ok = abrir_envelope(key, envelope, snap);
    time_t agora = time(NULL);
    if (!ok || (agora >= DATA_MINIMA && (snap->gerado > agora + 300 || snap->gerado <= agora - JANELA_S))) {
        free(snap);
        return false;
    }
    char id[65];
    sm_hmac_hex(key, HIST_AG_TOPIC, id);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    ok = !strcmp(id, s_identidade);
    bool mesma_janela = s_cache.gerado && s_cache.total == snap->total && s_cache.parcial == snap->parcial &&
                        !memcmp(s_cache.itens, snap->itens, snap->total * sizeof(hist_registro_t));
    if (ok && s_cache.gerado <= snap->gerado && (s_cache.gerado != snap->gerado || mesma_janela)) {
        s_cache = *snap;
        s_online = !s_fonte_ausente;
        s_revisao++;
    } else {
        ok = false;
    }
    bool salvar = ok && (!mesma_janela || !s_gravado);
    xSemaphoreGive(s_lock);
    if (salvar) {
        bool gravado = persist_save(CACHE, envelope);
        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (!strcmp(id, s_identidade) && s_cache.gerado == snap->gerado) s_gravado = gravado;
        xSemaphoreGive(s_lock);
    }
    free(snap);
    return ok;
}

void hist_ag_presenca(bool online)
{
    if (!s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_fonte_ausente = !online;
    if (!online && s_online) {
        s_online = false;
        s_revisao++;
    }
    xSemaphoreGive(s_lock);
}

static bool tem_proximo(const hist_registro_t *arr, unsigned n, uint8_t provedor, uint32_t fim_ts)
{
    for (unsigned i = 0; i < n; i++) {
        if (arr[i].provedor != provedor) continue;
        int64_t diff = (int64_t)fim_ts - (int64_t)arr[i].fim;
        if (diff < 0) diff = -diff;
        if (diff <= 60) return true;
    }
    return false;
}

bool hist_ag_registrar_habitat(uint8_t provedor, uint32_t fim_ts)
{
    if (!garantir_lock() || provedor > 2 || fim_ts < DATA_MINIMA) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (tem_proximo(s_cache.itens, s_cache.total, provedor, fim_ts) ||
        tem_proximo(s_hab_itens, s_hab_total, provedor, fim_ts)) {
        xSemaphoreGive(s_lock);
        return false;
    }
    if (s_hab_total == 16) s_hab_total = 15;
    if (s_hab_total > 0) memmove(&s_hab_itens[1], &s_hab_itens[0], s_hab_total * sizeof(s_hab_itens[0]));
    hist_registro_t *r = &s_hab_itens[0];
    memset(r, 0, sizeof(*r));
    r->fim = fim_ts;
    r->provedor = provedor;
    r->estado = 0;
    snprintf(r->id, sizeof(r->id), "hab%010lu%u", (unsigned long)fim_ts, (unsigned)provedor);
    snprintf(r->resumo, sizeof(r->resumo), "Concluído (Habitat)");
    s_hab_total++;
    s_revisao++;
    xSemaphoreGive(s_lock);
    return true;
}

static void escrever_hora(char *buf, size_t len, uint32_t ts, const char *fmt)
{
    time_t t = ts;
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(buf, len, fmt, &tm);
}

static const char *nome_provedor(uint8_t p)
{
    if (p == 1) return "Codex";
    if (p == 2) return "Antigravity";
    return "Claude";
}

static uint32_t cor_provedor(uint8_t p)
{
    if (p == 1) return 0xA855F7; // violeta
    if (p == 2) return 0x3FB950; // verde
    return 0xD97757;             // âmbar
}

static const char *rotulo_resultado(uint8_t estado)
{
    if (estado == 0) return "Concluído";
    if (estado == 1) return "Cancelado";
    return "Falhou";
}

static uint32_t cor_resultado(uint8_t estado)
{
    if (estado == 0) return COL_IVORY;
    if (estado == 1) return COL_MUTED;
    return COL_RED;
}

static const char *icone_resultado(uint8_t estado)
{
    if (estado == 0) return LV_SYMBOL_OK;
    if (estado == 1) return LV_SYMBOL_PAUSE;
    return LV_SYMBOL_WARNING;
}

// ----------------------------------------------------------------------------
// Detalhes da Sessão Encerrada
// ----------------------------------------------------------------------------

static lv_obj_t *rotulo_dots(lv_obj_t *pai, const lv_font_t *fonte, uint32_t cor, const char *texto,
                             int x, int y, int largura)
{
    lv_obj_t *l = ui_label(pai, fonte, cor, texto);
    lv_obj_set_width(l, largura);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_height(l, lv_font_get_line_height(fonte));
    lv_obj_set_pos(l, x, y);
    return l;
}

static lv_obj_t *cabecalho_v2(lv_obj_t *pai, const char *titulo, const char *sub, uint32_t cor_sub)
{
    rotulo_dots(pai, &font_inter_36, COL_IVORY, titulo, 24, 31, 432);
    lv_obj_t *s = rotulo_dots(pai, &font_inter_20, cor_sub, sub, 24, 81, 432);
    ui_divider(pai, 24, 114, 432);
    return s;
}

void hist_ag_abrir_detalhe(const hist_registro_t *reg)
{
    if (!reg) return;
    descartar_detalhe();

    s_painel_detalhe = ui_panel_fullscreen(lv_layer_top());
    lv_obj_set_scrollable(s_painel_detalhe, false);
    lv_obj_set_clickable(s_painel_detalhe, true);
    s_detalhe_pushed = true;
    nav_push_back(voltar_detalhe);

    // Cabeçalho
    char sub[64];
    snprintf(sub, sizeof(sub), "Sessão encerrada · %s", nome_provedor(reg->provedor));
    cabecalho_v2(s_painel_detalhe, "Detalhe", sub, COL_MUTED);

    // Projeto
    rotulo_dots(s_painel_detalhe, &font_inter_36, COL_IVORY,
                reg->projeto[0] ? reg->projeto : "Sessão no PC", 24, 120, 432);

    // Agente e resultado
    lv_obj_t *l_prov = ui_label(s_painel_detalhe, &font_inter_24, cor_provedor(reg->provedor), nome_provedor(reg->provedor));
    lv_obj_set_pos(l_prov, 24, 163);

    lv_obj_t *l_res = ui_label(s_painel_detalhe, &font_inter_24, cor_resultado(reg->estado), rotulo_resultado(reg->estado));
    lv_obj_set_pos(l_res, 170, 163);

    // Horário e Duração
    char horario[32], duracao[32], info_tempo[80];
    escrever_hora(horario, sizeof(horario), reg->fim, "%H:%M");
    if (reg->duracao_s >= 60) {
        snprintf(duracao, sizeof(duracao), "%" PRIu32 "m %" PRIu32 "s", reg->duracao_s / 60, reg->duracao_s % 60);
    } else if (reg->duracao_s > 0) {
        snprintf(duracao, sizeof(duracao), "%" PRIu32 "s", reg->duracao_s);
    } else {
        snprintf(duracao, sizeof(duracao), "duração n/d");
    }
    snprintf(info_tempo, sizeof(info_tempo), "%s · %s", horario, duracao);
    lv_obj_t *l_tempo = ui_label(s_painel_detalhe, &font_inter_20, COL_MUTED, info_tempo);
    lv_obj_set_pos(l_tempo, 24, 195);

    // Divisor
    ui_divider(s_painel_detalhe, 24, 225, 432);

    // Resumo do que foi feito
    lv_obj_t *l_resumo_tit = ui_label(s_painel_detalhe, &font_inter_20, COL_MUTED, "Resumo");
    lv_obj_set_pos(l_resumo_tit, 24, 235);

    const char *txt_resumo = reg->resumo[0] ? reg->resumo : "Nenhum resumo curto informado.";
    lv_obj_t *lbl_resumo = ui_label(s_painel_detalhe, &font_inter_20, COL_IVORY, txt_resumo);
    lv_obj_set_pos(lbl_resumo, 24, 260);
    lv_obj_set_width(lbl_resumo, 432);
    lv_label_set_long_mode(lbl_resumo, LV_LABEL_LONG_WRAP);

    // Se falhou, exibir motivo da falha
    if (reg->estado == 2) {
        ui_divider(s_painel_detalhe, 24, 345, 432);

        lv_obj_t *l_falha_tit = ui_label(s_painel_detalhe, &font_inter_20, COL_RED, "Motivo da falha");
        lv_obj_set_pos(l_falha_tit, 24, 355);

        const char *txt_falha = reg->motivo_falha[0] ? reg->motivo_falha : "Erro durante a execução do agente.";
        lv_obj_t *lbl_falha = ui_label(s_painel_detalhe, &font_inter_20, COL_IVORY, txt_falha);
        lv_obj_set_pos(lbl_falha, 24, 380);
        lv_obj_set_width(lbl_falha, 432);
        lv_label_set_long_mode(lbl_falha, LV_LABEL_LONG_WRAP);
    }
}

static void ao_clique_item_historico(lv_event_t *e)
{
    if (nav_gesture_consumed()) return;
    uintptr_t idx = (uintptr_t)lv_event_get_user_data(e);
    if (idx < s_render.total) {
        hist_ag_abrir_detalhe(&s_render.itens[idx]);
    } else if (idx >= 100 && (idx - 100) < s_hab_render_n) {
        hist_ag_abrir_detalhe(&s_hab_render[idx - 100]);
    }
}

static void linha_registro(const hist_registro_t *r, unsigned idx)
{
    lv_obj_t *linha = lv_obj_create(s_lista);
    lv_obj_remove_style_all(linha);
    lv_obj_set_size(linha, 432, 80);
    lv_obj_set_scrollable(linha, false);
    lv_obj_set_style_bg_opa(linha, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(linha, lv_color_hex(COL_SURFACE), 0);
    lv_obj_set_style_radius(linha, 15, 0);
    lv_obj_set_style_border_color(linha, lv_color_hex(COL_DIVIDER), 0);
    lv_obj_set_style_border_width(linha, 1, 0);
    lv_obj_set_clickable(linha, true);
    lv_obj_add_event_cb(linha, ao_clique_item_historico, LV_EVENT_CLICKED, (void *)(uintptr_t)idx);

    char hora[24];
    escrever_hora(hora, sizeof(hora), r->fim, "%d/%m · %H:%M");
    lv_obj_set_pos(ui_label(linha, &font_inter_20, cor_provedor(r->provedor), nome_provedor(r->provedor)), 14, 11);
    lv_obj_t *t = ui_label(linha, &font_inter_20, COL_MUTED, hora);
    lv_obj_align(t, LV_ALIGN_TOP_RIGHT, -14, 11);

    lv_obj_set_pos(ui_label(linha, &font_inter_20, cor_resultado(r->estado), icone_resultado(r->estado)), 14, 44);
    char texto_res[64];
    snprintf(texto_res, sizeof(texto_res), "Sessão %s", rotulo_resultado(r->estado));
    lv_obj_set_pos(ui_label(linha, &font_inter_20, cor_resultado(r->estado), texto_res), 43, 44);

    lv_obj_t *ch = ui_label(linha, &font_inter_20, COL_MUTED, LV_SYMBOL_RIGHT);
    lv_obj_align(ch, LV_ALIGN_RIGHT_MID, -14, 12);
}

static void renderizar(time_t agora, bool online)
{
    int rolagem = lv_obj_get_scroll_y(s_lista);
    lv_obj_clean(s_lista);
    lv_label_set_text(s_atualizado, "");
    if (agora < DATA_MINIMA || (s_render.gerado && s_render.gerado > agora + 300)) {
        lv_label_set_text(s_status, "Aguardando relógio sincronizar");
        return;
    }
    if (!s_render.gerado && s_hab_total == 0) {
        lv_label_set_text(s_status, mqtt_link_connected() ? "Histórico indisponível neste Lumen" : "Aguardando conexão");
        return;
    }
    if (s_render.gerado) {
        char hora[25], label[76];
        escrever_hora(hora, sizeof(hora), s_render.gerado, "%d/%m · %H:%M");
        snprintf(label, sizeof(label), "Última atualização: %s", hora);
        lv_label_set_text(s_atualizado, label);
    } else {
        lv_label_set_text(s_atualizado, "Registrado via Habitat");
    }

    bool tem_sd = sdcard_is_mounted();
    unsigned limite_exibicao = tem_sd ? CAPACIDADE : 10;
    unsigned visiveis = 0;
    if (s_render.gerado) {
        for (unsigned i = 0; i < s_render.total; i++) {
            const hist_registro_t *r = &s_render.itens[i];
            if (na_janela(r->fim, agora)) {
                if (visiveis < limite_exibicao) linha_registro(r, i);
                visiveis++;
            }
        }
        for (unsigned i = 0; i < s_hab_render_n; i++) {
            const hist_registro_t *r = &s_hab_render[i];
            if (na_janela(r->fim, agora) && !tem_proximo(s_render.itens, s_render.total, r->provedor, r->fim)) {
                if (visiveis < limite_exibicao) linha_registro(r, 100 + i);
                visiveis++;
            }
        }
    } else {
        for (unsigned i = 0; i < s_hab_render_n; i++) {
            const hist_registro_t *r = &s_hab_render[i];
            if (na_janela(r->fim, agora)) {
                if (visiveis < limite_exibicao) linha_registro(r, 100 + i);
                visiveis++;
            }
        }
    }

    if (!tem_sd) {
        lv_label_set_text(s_status, "Sem microSD · últimas 10 sessões");
    } else if (s_render.parcial || !online) {
        lv_label_set_text(s_status, s_render.parcial ? "Histórico parcial" : "Último histórico recebido");
    } else {
        lv_label_set_text(s_status, visiveis ? "Últimas 24 h" : "Nenhuma atividade nas últimas 24 h");
    }

    if (visiveis && rolagem > 0) {
        lv_obj_update_layout(s_lista);
        lv_obj_scroll_to_y(s_lista, rolagem, LV_ANIM_OFF);
    }
}

void hist_ag_tick(void)
{
    if (!s_painel) return;
    time_t agora = net_time_synced() ? time(NULL) : 0;
    bool online = false;
    unsigned revisao = 0;
    bool conectado = mqtt_link_connected();
    static bool anterior_conectado;
    if (lv_obj_is_scrolling(s_lista)) return;
    if (s_lock) {
        if (xSemaphoreTake(s_lock, 0) != pdTRUE) return;
        revisao = s_revisao;
        if (s_render_revisao == revisao && s_render_minuto == agora / 60 && anterior_conectado == conectado) {
            xSemaphoreGive(s_lock);
            return;
        }
#ifdef CONFIG_APP_DEV_TOOLS
        if (s_previa.gerado) {
            s_render = s_previa;
            online = true;
        } else
#endif
        {
            s_render = s_cache;
            memcpy(s_hab_render, s_hab_itens, s_hab_total * sizeof(s_hab_itens[0]));
            s_hab_render_n = s_hab_total;
            online = s_online && conectado;
        }
        xSemaphoreGive(s_lock);
    } else if (s_render_minuto == agora / 60 && anterior_conectado == conectado) {
        return;
    }
    s_render_revisao = revisao;
    s_render_minuto = agora / 60;
    anterior_conectado = conectado;
    renderizar(agora, online);
}

static bool s_pagina_nav;

void hist_ag_fechar(void)
{
    descartar_detalhe();
    if (!s_painel) return;
    if (!s_pagina_nav) nav_pop_back(hist_ag_fechar);
    s_pagina_nav = false;
    lv_obj_delete(s_painel);
    s_painel = s_lista = s_status = s_atualizado = NULL;
#ifdef CONFIG_APP_DEV_TOOLS
    memset(&s_previa, 0, sizeof(s_previa));
#endif
}

static void construir_painel(bool como_pagina)
{
    if (s_painel) return;
    descartar_detalhe();
    s_pagina_nav = como_pagina;
    s_painel = ui_panel_fullscreen(lv_layer_top());
    lv_obj_set_clickable(s_painel, true);
    lv_obj_set_scrollable(s_painel, false);
    lv_obj_set_pos(ui_label(s_painel, &font_inter_36, COL_IVORY, "Histórico de agentes"), 24, 27);
    s_status = ui_label(s_painel, &font_inter_20, COL_IVORY, "");
    lv_obj_set_pos(s_status, 24, 79);
    s_atualizado = ui_label(s_painel, &font_inter_20, COL_MUTED, "");
    lv_obj_set_pos(s_atualizado, 24, 107);
    ui_divider(s_painel, 24, 139, 432);
    s_lista = lv_obj_create(s_painel);
    lv_obj_remove_style_all(s_lista);
    lv_obj_set_pos(s_lista, 24, 151);
    lv_obj_set_size(s_lista, 432, como_pagina ? 286 : 303);
    lv_obj_set_scroll_dir(s_lista, LV_DIR_VER);
    lv_obj_set_flex_flow(s_lista, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_lista, 8, 0);
    if (como_pagina) {
#ifdef CONFIG_APP_PROGRAMACAO
        nav_dots_create(s_painel, NAV_HISTORICO, false);
#endif
    } else {
        nav_push_back(hist_ag_fechar);
    }
    s_render_minuto = -1;
    hist_ag_tick();
}

void hist_ag_abrir(void)
{
    construir_painel(false);
}

void hist_ag_abrir_pagina(void)
{
    construir_painel(true);
}

unsigned hist_ag_ultimas_encerradas(hist_registro_t *dst, unsigned max_itens)
{
    if (!dst || !max_itens || !garantir_lock()) return 0;
    unsigned coletados = 0;
    time_t agora = net_time_synced() ? time(NULL) : 0;
    hist_registro_t temp[CAPACIDADE];
    unsigned temp_n = 0;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    const snapshot_t *src = &s_cache;
#ifdef CONFIG_APP_DEV_TOOLS
    if (s_previa.gerado) src = &s_previa;
#endif
    for (unsigned i = 0; i < src->total && temp_n < CAPACIDADE; i++) {
        if (!agora || na_janela(src->itens[i].fim, agora)) {
            temp[temp_n++] = src->itens[i];
        }
    }
    for (unsigned i = 0; i < s_hab_total && temp_n < CAPACIDADE; i++) {
        if ((!agora || na_janela(s_hab_itens[i].fim, agora)) &&
            !tem_proximo(src->itens, src->total, s_hab_itens[i].provedor, s_hab_itens[i].fim)) {
            temp[temp_n++] = s_hab_itens[i];
        }
    }
    xSemaphoreGive(s_lock);

    if (temp_n > 1) qsort(temp, temp_n, sizeof(hist_registro_t), comparar);
    unsigned lim = max_itens < 10 ? max_itens : 10;
    for (unsigned i = 0; i < temp_n && coletados < lim; i++) {
        dst[coletados++] = temp[i];
    }
    return coletados;
}

#ifdef CONFIG_APP_DEV_TOOLS
bool hist_ag_teste(void)
{
    static const char *const bom =
        "{\"v\":1,\"generated_at\":1800000000,\"partial\":false,\"records\":["
        "{\"id\":\"000000000000000000000001\",\"provider\":\"claude\",\"state\":\"done\",\"ended_at\":1799999000,\"project\":\"Bento\",\"summary\":\"Concluiu refatoracao\",\"duration_s\":120},"
        "{\"id\":\"000000000000000000000002\",\"provider\":\"claude\",\"state\":\"interrupted\",\"ended_at\":1799999100,\"project\":\"Lumen\",\"summary\":\"Cancelado pelo usuario\",\"duration_s\":45},"
        "{\"id\":\"000000000000000000000003\",\"provider\":\"codex\",\"state\":\"error\",\"ended_at\":1799999900,\"project\":\"Backend\",\"summary\":\"Tentativa de build\",\"failure_reason\":\"Timeout no teste\"}]}";
    snapshot_t *s = heap_caps_calloc(1, sizeof(*s), MALLOC_CAP_SPIRAM);
    if (!s) return false;
    bool ok = ler(bom, s) && s->total == 3 && s->itens[0].estado == 2 &&
              na_janela(1799913601, 1800000000) && !na_janela(1799913600, 1800000000) &&
              !na_janela(1800000001, 1800000000) && !na_janela(1799999900, 0);
    memset(s, 0, sizeof(*s));
    ok = ok && !ler("{\"v\":1,\"generated_at\":1800000000,\"partial\":false,\"records\":[{}]}", s);
    char *envelope = heap_caps_malloc(2048, MALLOC_CAP_SPIRAM);
    memset(s, 0, sizeof(*s));
    ok = ok && envelope && sm_seal("fixture", "lumen", bom, envelope, 2048) &&
         abrir_envelope("fixture", envelope, s) && s->total == 3 &&
         !abrir_envelope("outra chave", envelope, s);
    free(envelope);
    free(s);
    return ok;
}

void hist_ag_previa(void)
{
    hist_ag_fechar();
    time_t agora = time(NULL);
    if (agora < DATA_MINIMA) agora = 1800000000;
    s_previa.gerado = agora;
    s_previa.total = 3;

    s_previa.itens[0] = (hist_registro_t){
        .fim = agora - 120, .duracao_s = 240, .provedor = 0, .estado = 0,
        .projeto = "Bento", .resumo = "Refatorou firmware e historico de 24h", .motivo_falha = ""
    };
    strlcpy(s_previa.itens[0].id, "000000000000000000000001", sizeof(s_previa.itens[0].id));

    s_previa.itens[1] = (hist_registro_t){
        .fim = agora - 600, .duracao_s = 95, .provedor = 1, .estado = 2,
        .projeto = "Lumen", .resumo = "Compilação de release", .motivo_falha = "Falha no linking de dependências"
    };
    strlcpy(s_previa.itens[1].id, "000000000000000000000002", sizeof(s_previa.itens[1].id));

    s_previa.itens[2] = (hist_registro_t){
        .fim = agora - 1800, .duracao_s = 30, .provedor = 2, .estado = 1,
        .projeto = "Docs", .resumo = "Pesquisa e revisão", .motivo_falha = ""
    };
    strlcpy(s_previa.itens[2].id, "000000000000000000000003", sizeof(s_previa.itens[2].id));

#ifdef CONFIG_APP_PROGRAMACAO
    if (nav_current() == NAV_HISTORICO) hist_ag_abrir_pagina();
    else nav_goto(NAV_HISTORICO);
#else
    hist_ag_abrir();
#endif
}
#endif
