#include "historico_agentes.h"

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
#include "ui_common.h"

#define CAPACIDADE 64
#define MAX_ENVELOPE 8192
#define JANELA_S 86400
#define DATA_MINIMA 1700000000
#define CACHE "agentes-h24"

typedef struct {
    uint32_t fim;
    char id[25];
    uint8_t provedor, estado;
} registro_t;

typedef struct {
    uint32_t gerado;
    uint8_t total;
    bool parcial;
    registro_t itens[CAPACIDADE];
} snapshot_t;

static SemaphoreHandle_t s_lock;
static EXT_RAM_BSS_ATTR snapshot_t s_cache;
static char s_identidade[65];
static bool s_online, s_gravado, s_fonte_ausente;
static unsigned s_revisao;
static lv_obj_t *s_painel, *s_lista, *s_status, *s_atualizado;
static unsigned s_render_revisao;
static int64_t s_render_minuto;
static EXT_RAM_BSS_ATTR snapshot_t s_render;
#ifdef CONFIG_APP_DEV_TOOLS
static EXT_RAM_BSS_ATTR snapshot_t s_previa;
#endif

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
    if (!strcmp(s, "interrupted")) return 1;
    if (!strcmp(s, "error")) return 2;
    return -1;
}

static int comparar(const void *a, const void *b)
{
    const registro_t *x = a, *y = b;
    if (x->fim != y->fim) return x->fim > y->fim ? -1 : 1;
    return strcmp(x->id, y->id);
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
        registro_t *r = &out->itens[out->total];
        const char *id = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(item, "id"));
        const char *p = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(item, "provider"));
        int e = estado(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(item, "state")));
        if (!id || strlen(id) != 24 || strspn(id, "0123456789abcdef") != 24 || !p || e < 0) goto fim;
        if (!strcmp(p, "claude")) r->provedor = 0;
        else if (!strcmp(p, "codex")) r->provedor = 1;
        else goto fim;
        r->estado = e;
        if (!inteiro(cJSON_GetObjectItemCaseSensitive(item, "ended_at"),
                    out->gerado - JANELA_S, out->gerado, &r->fim)) goto fim;
        memcpy(r->id, id, sizeof(r->id));
        for (unsigned i = 0; i < out->total; i++) {
            if (!strcmp(r->id, out->itens[i].id)) goto fim;
        }
        out->total++;
    }
    qsort(out->itens, out->total, sizeof(registro_t), comparar);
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
    if (!len || len > MAX_ENVELOPE) return false;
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
    s_lock = xSemaphoreCreateMutex();
    if (!s_lock) return;
    hist_ag_trocar_chave(key);
    char *envelope = persist_load(CACHE, MAX_ENVELOPE, NULL);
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
                        !memcmp(s_cache.itens, snap->itens, snap->total * sizeof(registro_t));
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
        // O FAT recebe só o envelope cifrado. Não segure a trava de UI durante I/O.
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

static void escrever_hora(char *buf, size_t len, uint32_t ts, const char *fmt)
{
    time_t t = ts;
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(buf, len, fmt, &tm);
}

static void linha_registro(const registro_t *r)
{
    static const char *const nomes[] = {"Claude", "Codex"};
    static const char *const desfechos[] = {"Turno concluído", "Turno interrompido", "Turno falhou"};
    static const char *const icones[] = {LV_SYMBOL_OK, LV_SYMBOL_PAUSE, LV_SYMBOL_WARNING};
    static const uint32_t cores[] = {COL_IVORY, COL_MUTED, COL_RED};
    lv_obj_t *linha = lv_obj_create(s_lista);
    lv_obj_remove_style_all(linha);
    lv_obj_set_size(linha, 432, 80);
    lv_obj_set_scrollable(linha, false);
    lv_obj_set_style_bg_opa(linha, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(linha, lv_color_hex(COL_SURFACE), 0);
    lv_obj_set_style_radius(linha, 15, 0);
    lv_obj_set_style_border_color(linha, lv_color_hex(COL_DIVIDER), 0);
    lv_obj_set_style_border_width(linha, 1, 0);
    char hora[24];
    escrever_hora(hora, sizeof(hora), r->fim, "%d/%m · %H:%M");
    lv_obj_set_pos(ui_label(linha, &font_inter_20, r->provedor ? COL_CODEX : COL_AMBER, nomes[r->provedor]), 14, 11);
    lv_obj_t *t = ui_label(linha, &font_inter_20, COL_MUTED, hora);
    lv_obj_align(t, LV_ALIGN_TOP_RIGHT, -14, 11);
    lv_obj_set_pos(ui_label(linha, &font_inter_20, cores[r->estado], icones[r->estado]), 14, 44);
    lv_obj_set_pos(ui_label(linha, &font_inter_20, cores[r->estado], desfechos[r->estado]), 43, 44);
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
    if (!s_render.gerado) {
        lv_label_set_text(s_status, mqtt_link_connected() ? "Histórico indisponível neste Lumen" : "Aguardando conexão");
        return;
    }
    char hora[25], label[76];
    escrever_hora(hora, sizeof(hora), s_render.gerado, "%d/%m · %H:%M");
    snprintf(label, sizeof(label), "Última atualização: %s", hora);
    lv_label_set_text(s_atualizado, label);
    unsigned visiveis = 0;
    for (unsigned i = 0; i < s_render.total; i++) {
        const registro_t *r = &s_render.itens[i];
        if (na_janela(r->fim, agora)) { linha_registro(r); visiveis++; }
    }
    if (s_render.parcial || !online) {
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

void hist_ag_fechar(void)
{
    if (!s_painel) return;
    nav_pop_back(hist_ag_fechar);
    lv_obj_delete(s_painel);
    s_painel = s_lista = s_status = s_atualizado = NULL;
#ifdef CONFIG_APP_DEV_TOOLS
    memset(&s_previa, 0, sizeof(s_previa));
#endif
}

void hist_ag_abrir(void)
{
    if (s_painel) return;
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
    lv_obj_set_size(s_lista, 432, 303);
    lv_obj_set_scroll_dir(s_lista, LV_DIR_VER);
    lv_obj_set_flex_flow(s_lista, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_lista, 8, 0);
    nav_push_back(hist_ag_fechar);
    s_render_minuto = -1;
    hist_ag_tick();
}

#ifdef CONFIG_APP_DEV_TOOLS
bool hist_ag_teste(void)
{
    static const char *const bom =
        "{\"v\":1,\"generated_at\":1800000000,\"partial\":false,\"records\":["
        "{\"id\":\"000000000000000000000001\",\"provider\":\"claude\",\"state\":\"done\",\"ended_at\":1799999000},"
        "{\"id\":\"000000000000000000000002\",\"provider\":\"claude\",\"state\":\"done\",\"ended_at\":1799999100},"
        "{\"id\":\"000000000000000000000003\",\"provider\":\"codex\",\"state\":\"error\",\"ended_at\":1799999900}]}";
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
    if (agora < DATA_MINIMA) return;
    s_previa.gerado = agora;
    s_previa.total = 3;
    s_previa.itens[0] = (registro_t){.fim = agora - 120, .provedor = 0, .estado = 0};
    s_previa.itens[1] = (registro_t){.fim = agora - 600, .provedor = 1, .estado = 2};
    s_previa.itens[2] = (registro_t){.fim = agora - 1800, .provedor = 0, .estado = 0};
    hist_ag_abrir();
}
#endif
