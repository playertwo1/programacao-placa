#include "descanso_eco.h"

#include <math.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

#include "battery.h"
#include "bsp/esp-bsp.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "fonts.h"
#include "produto.h"
#include "nav.h"
#include "net.h"
#include "nvs.h"
#include "persist.h"
#include "settings_ui.h"
#include "ui_common.h"

enum { CENTRAL, EMPILHADO, HORA_DESTAQUE, CONTORNO, ANALOGICO, SEGMENTOS, MATRIZ, ESTILOS };
static const char *const nomes[ESTILOS] = {
    "Central", "Empilhado", "Hora em destaque", "Contorno", "Analógico", "Sete segmentos", "Matriz de pontos",
};
static const uint32_t tempos[] = {10, 20, 30, 60, 300, 1800, 3600, 10800};
static const char *const rotulos_tempo[] = {"10 s", "20 s", "30 s", "1 min", "5 min", "30 min", "1 h", "3 h"};
enum { N_TEMPOS = sizeof(tempos) / sizeof(tempos[0]) };
static uint8_t estilo = CENTRAL;
static uint8_t tempo = 2;
static lv_obj_t *tela, *relogio, *wifi, *bateria, *data, *cidade, *agentes[3];
static lv_obj_t *ajustes, *estilos, *resumo, *sub_tempo, *sub_estilos;
static lv_obj_t *botoes_tempo[N_TEMPOS], *botoes_estilo[ESTILOS];
static int hora = -1, minuto = -1;
static int64_t atualizacao_us;
static void (*ao_acordar_cb)(void);

void descanso_eco_init(void)
{
    nvs_handle_t h;
    if (nvs_open("ui", NVS_READONLY, &h) != ESP_OK) return;
    uint8_t valor;
    if (nvs_get_u8(h, "eco_estilo", &valor) == ESP_OK && valor < ESTILOS) estilo = valor;
    if (nvs_get_u8(h, "eco_tempo", &valor) == ESP_OK && valor < N_TEMPOS) tempo = valor;
    nvs_close(h);
}

static bool salvar(const char *chave, uint8_t valor)
{
    if (!persist_ui_pode_gravar()) return false;
    nvs_handle_t h;
    esp_err_t err = nvs_open("ui", NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_u8(h, chave, valor);
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    if (err != ESP_OK) ESP_LOGW("descanso_eco", "Falha ao salvar %s: %s", chave, esp_err_to_name(err));
    return err == ESP_OK;
}

static void rotulo(lv_obj_t *obj, const char *valor)
{
    if (strcmp(lv_label_get_text(obj), valor)) lv_label_set_text(obj, valor);
}

static void linha(lv_layer_t *layer, int x1, int y1, int x2, int y2, int largura, uint32_t cor)
{
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.p1.x = x1; d.p1.y = y1;
    d.p2.x = x2; d.p2.y = y2;
    d.width = largura;
    d.color = lv_color_hex(cor);
    lv_draw_line(layer, &d);
}

static void ponto(lv_layer_t *layer, int x, int y, int raio, uint32_t cor)
{
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = lv_color_hex(cor);
    d.radius = LV_RADIUS_CIRCLE;
    lv_area_t a = {x - raio, y - raio, x + raio, y + raio};
    lv_draw_rect(layer, &d, &a);
}

static void digitos(lv_layer_t *layer, const char *s, const lv_font_t *fonte,
                    int x, int y, int largura, uint32_t cor, lv_text_align_t align)
{
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.font = fonte;
    d.color = lv_color_hex(cor);
    d.align = align;
    d.text = s;
    d.text_local = true;
    lv_area_t a = {x, y, x + largura - 1, y + fonte->line_height - 1};
    lv_draw_label(layer, &d, &a);
}

static void ponteiro(lv_layer_t *l, int x, int y, float giro, int inicio, int fim, int largura, uint32_t cor)
{
    float angulo = giro * 6.283185307f;
    float sx = sinf(angulo), sy = -cosf(angulo);
    linha(l, x + lroundf(sx * inicio), y + lroundf(sy * inicio),
          x + lroundf(sx * fim), y + lroundf(sy * fim), largura, cor);
}

static void desenhar_analogico(lv_layer_t *l, int x, int y)
{
    for (int i = 0; i < 12; i++) {
        bool principal = (i % 3 == 0);
        ponteiro(l, x, y, i / 12.0f, principal ? 56 : 60, 64, principal ? 2 : 1,
                 principal ? COL_IVORY : 0x645D55);
    }
    ponteiro(l, x, y, (hora % 12 + minuto / 60.0f) / 12.0f, 0, 32, 4, COL_IVORY);
    ponteiro(l, x, y, minuto / 60.0f, 0, 47, 2, COL_MUTED);
    ponto(l, x, y, 3, COL_IVORY);
}

static void desenhar_segmentos(lv_layer_t *l, int x, int y, unsigned valor)
{
    static const uint8_t mascara[] = {0x3f, 0x06, 0x5b, 0x4f, 0x66, 0x6d, 0x7d, 0x07, 0x7f, 0x6f};
    static const int8_t linhas[][4] = {
        {5, 3, 32, 3}, {36, 9, 36, 34}, {36, 45, 36, 70}, {5, 76, 32, 76},
        {2, 45, 2, 70}, {2, 9, 2, 34}, {5, 39, 32, 39},
    };
    for (unsigned i = 0; i < 7; i++) {
        if (mascara[valor] & (1U << i)) {
            linha(l, x + linhas[i][0], y + linhas[i][1], x + linhas[i][2], y + linhas[i][3], 5, COL_IVORY);
        }
    }
}

static void desenhar_matriz(lv_layer_t *l, int x, int y, unsigned valor)
{
    static const uint8_t linhas[10][7] = {
        {14,17,17,17,17,17,14}, {4,12,4,4,4,4,14}, {14,17,1,6,8,16,31},
        {30,1,1,14,1,1,30}, {2,6,10,18,31,2,2}, {31,16,16,30,1,1,30},
        {14,16,16,30,17,17,14}, {31,1,2,4,8,8,8}, {14,17,17,14,17,17,14},
        {14,17,17,15,1,1,14},
    };
    for (unsigned row = 0; row < 7; row++) {
        for (unsigned col = 0; col < 5; col++) {
            if (linhas[valor][row] & (16U >> col)) ponto(l, x + col * 10, y + row * 10, 3, COL_IVORY);
        }
    }
}

static void desenhar_relogio(lv_event_t *e)
{
    lv_layer_t *l = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(lv_event_get_target_obj(e), &a);
    int x = a.x1, y = a.y1;
    char hhmm[32], hh[16], mm[16];
    if (hora < 0) {
        digitos(l, "--:--", &font_inter_80, x, y + 52, 480, COL_MUTED, LV_TEXT_ALIGN_CENTER);
        return;
    }
    snprintf(hhmm, sizeof(hhmm), "%02d:%02d", hora, minuto);
    snprintf(hh, sizeof(hh), "%02d", hora);
    snprintf(mm, sizeof(mm), "%02d", minuto);
    switch (estilo) {
    case EMPILHADO:
        digitos(l, hh, &font_inter_80, x, y + 1, 480, COL_IVORY, LV_TEXT_ALIGN_CENTER);
        digitos(l, mm, &font_inter_80, x, y + 72, 480, COL_MUTED, LV_TEXT_ALIGN_CENTER);
        break;
    case HORA_DESTAQUE:
        digitos(l, hh, &font_inter_80, x, y + 36, 230, COL_IVORY, LV_TEXT_ALIGN_RIGHT);
        linha(l, x + 240, y + 58, x + 240, y + 111, 2, 0x544D46);
        digitos(l, mm, &font_inter_36, x + 251, y + 75, 180, COL_MUTED, LV_TEXT_ALIGN_LEFT);
        break;
    case CONTORNO:
        for (int dy = -1; dy <= 1; dy++) {
            for (int dx = -1; dx <= 1; dx++) {
                if (dx || dy) digitos(l, hhmm, &font_inter_80, x + dx, y + 39 + dy,
                                      480, COL_IVORY, LV_TEXT_ALIGN_CENTER);
            }
        }
        digitos(l, hhmm, &font_inter_80, x, y + 39, 480, COL_BG, LV_TEXT_ALIGN_CENTER);
        break;
    case ANALOGICO:
        desenhar_analogico(l, x + 240, y + 77);
        break;
    case SEGMENTOS:
    case MATRIZ: {
        const unsigned vals[] = {hora / 10, hora % 10, minuto / 10, minuto % 10};
        const int xs[] = {122, 179, 257, 314};
        for (unsigned i = 0; i < 4; i++) {
            if (estilo == SEGMENTOS) desenhar_segmentos(l, x + xs[i], y + 38, vals[i]);
            else desenhar_matriz(l, x + xs[i], y + 47, vals[i]);
        }
        ponto(l, x + 240, y + 64, 3, COL_MUTED);
        ponto(l, x + 240, y + 90, 3, COL_MUTED);
        break;
    }
    default:
        digitos(l, hhmm, &font_inter_80, x, y + 56, 480, COL_IVORY, LV_TEXT_ALIGN_CENTER);
        break;
    }
}

static lv_obj_t *centro(lv_obj_t *pai, const lv_font_t *fonte, uint32_t cor, int y)
{
    lv_obj_t *obj = ui_label(pai, fonte, cor, "");
    lv_obj_set_width(obj, 432);
    lv_obj_set_pos(obj, 24, y);
    lv_obj_set_style_text_align(obj, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(obj, LV_LABEL_LONG_DOT);
    return obj;
}

static void atualizar(bool tem_pmu)
{
    static const char *const dias[] = {"dom", "seg", "ter", "qua", "qui", "sex", "sáb"};
    static const char *const meses[] = {"jan", "fev", "mar", "abr", "mai", "jun", "jul", "ago", "set", "out", "nov", "dez"};
    char buf[96];
    int h = -1, m = -1;
    if (net_time_synced()) {
        time_t agora = time(NULL);
        struct tm tm;
        localtime_r(&agora, &tm);
        h = tm.tm_hour; m = tm.tm_min;
        snprintf(buf, sizeof(buf), "%s, %d de %s", dias[tm.tm_wday], tm.tm_mday, meses[tm.tm_mon]);
    } else {
        snprintf(buf, sizeof(buf), "--/--");
    }
    rotulo(data, buf);
    if (h != hora || m != minuto) {
        hora = h; minuto = m;
        lv_obj_invalidate(relogio);
    }
    buf[0] = '\0';
    if (produto()->cidade) produto()->cidade(buf, sizeof(buf));
    rotulo(cidade, buf);
    rotulo(wifi, net_connected() ? LV_SYMBOL_WIFI : "");
    battery_status_t b;
    if (tem_pmu && battery_read(&b) == ESP_OK && b.battery_present && b.percent >= 0) {
        snprintf(buf, sizeof(buf), "%d%%", b.percent);
    } else {
        snprintf(buf, sizeof(buf), "--%%");
    }
    rotulo(bateria, buf);
    lv_obj_align(bateria, LV_ALIGN_TOP_RIGHT, -24, 28);

    unsigned contagem[3];
    bool disponivel = produto()->contar_trabalhando && produto()->contar_trabalhando(contagem);
    for (unsigned i = 0; i < 3; i++) {
        if (disponivel && contagem[i] > 0) snprintf(buf, sizeof(buf), "%u", contagem[i]);
        else buf[0] = '\0';
        rotulo(agentes[i], buf);
        lv_obj_set_hidden(agentes[i], !disponivel || contagem[i] == 0);
    }
}

bool descanso_eco_ativo(void) { return tela != NULL; }

bool descanso_eco_acordar(void)
{
    if (!tela) return false;
    for (lv_indev_t *in = lv_indev_get_next(NULL); in; in = lv_indev_get_next(in)) {
        if (lv_indev_get_type(in) == LV_INDEV_TYPE_POINTER && lv_indev_get_state(in) == LV_INDEV_STATE_PRESSED)
            lv_indev_wait_release(in);
    }
    lv_obj_delete(tela);
    tela = NULL;
    lv_display_trigger_activity(NULL);
    bsp_display_brightness_set(settings_get_brightness());
    if (ao_acordar_cb) ao_acordar_cb();
    return true;
}

void descanso_eco_registrar_ao_acordar(void (*cb)(void)) { ao_acordar_cb = cb; }

static void acordar_toque(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_PRESSED) {
        nav_mark_consumed();
        descanso_eco_acordar();
    }
}

static void abrir(bool tem_pmu)
{
    tela = ui_panel_fullscreen(lv_layer_top());
    lv_obj_set_scrollable(tela, false);
    lv_obj_set_clickable(tela, true);
    lv_obj_add_event_cb(tela, acordar_toque, LV_EVENT_PRESSED, NULL);
    relogio = lv_obj_create(tela);
    lv_obj_remove_style_all(relogio);
    lv_obj_set_clickable(relogio, false);
    lv_obj_set_scrollable(relogio, false);
    lv_obj_set_size(relogio, 480, 154);
    lv_obj_set_pos(relogio, 0, 70);
    lv_obj_add_event_cb(relogio, desenhar_relogio, LV_EVENT_DRAW_MAIN, NULL);
    wifi = ui_label(tela, &font_inter_20, COL_MUTED, "");
    lv_obj_set_pos(wifi, 24, 28);
    bateria = ui_label(tela, &font_inter_20, COL_MUTED, "");
    data = centro(tela, &font_inter_24, COL_MUTED, 227);
    cidade = centro(tela, &font_inter_20, COL_MUTED, 265);
    lv_obj_t *faixa = lv_obj_create(tela);
    lv_obj_remove_style_all(faixa);
    lv_obj_set_scrollable(faixa, false);
    lv_obj_set_clickable(faixa, false);
    lv_obj_set_size(faixa, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(faixa, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(faixa, 8, 0);
    lv_obj_align(faixa, LV_ALIGN_TOP_RIGHT, -96, 28);
    static const uint32_t cores[] = {0xD97757, 0xA855F7, 0x3FB950};
    for (unsigned i = 0; i < 3; i++) agentes[i] = ui_label(faixa, &font_inter_20, cores[i], "");
    hora = minuto = -1;
    atualizar(tem_pmu);
    atualizacao_us = esp_timer_get_time();
    int brilho = settings_get_brightness() * 30 / 100;
    bsp_display_brightness_set(brilho > 0 ? brilho : 1);
}

void descanso_eco_tick(bool elegivel, bool entrada_pressionada, bool tem_pmu)
{
    if (!elegivel) {
        descanso_eco_acordar();
        lv_display_trigger_activity(NULL);
        return;
    }
    if (!tela) {
        if (!entrada_pressionada && lv_display_get_inactive_time(NULL) >= (uint32_t)tempos[tempo] * 1000U) {
            abrir(tem_pmu);
        }
        return;
    }
    int64_t agora = esp_timer_get_time();
    if (agora - atualizacao_us >= 1000000LL) {
        atualizacao_us = agora;
        atualizar(tem_pmu);
    }
}

static lv_obj_t *painel_ajustes(const char *titulo, const char *sub, lv_obj_t **sub_label)
{
    lv_obj_t *p = ui_panel_fullscreen(lv_layer_top());
    lv_obj_set_scrollable(p, false);
    lv_obj_set_clickable(p, true);
    lv_obj_set_pos(ui_label(p, &font_inter_36, COL_IVORY, titulo), 24, 31);
    *sub_label = ui_label(p, &font_inter_20, COL_MUTED, sub);
    lv_obj_set_pos(*sub_label, 24, 81);
    ui_divider(p, 24, 114, 432);
    return p;
}

static void destacar(lv_obj_t *botao, bool selecionado)
{
    lv_obj_set_style_border_color(botao, lv_color_hex(selecionado ? COL_AMBER : COL_DIVIDER), 0);
    lv_obj_t *label = lv_obj_get_child(botao, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(selecionado ? COL_AMBER : COL_IVORY), 0);
}

static void fechar_estilos(void)
{
    nav_pop_back(fechar_estilos);
    if (estilos) lv_obj_delete(estilos);
    estilos = NULL;
}

void descanso_eco_ajustes_fechar(void)
{
    fechar_estilos();
    nav_pop_back(descanso_eco_ajustes_fechar);
    if (ajustes) lv_obj_delete(ajustes);
    ajustes = NULL;
}

static void escolher_estilo(lv_event_t *e)
{
    if (nav_gesture_consumed()) return;
    uint8_t i = (uintptr_t)lv_event_get_user_data(e);
    if (i != estilo && !salvar("eco_estilo", i)) {
        rotulo(sub_estilos, "Não foi possível salvar. Tente novamente.");
        return;
    }
    estilo = i;
    rotulo(resumo, nomes[estilo]);
    rotulo(sub_estilos, "Escolha o desenho do relógio");
    for (unsigned j = 0; j < ESTILOS; j++) destacar(botoes_estilo[j], j == estilo);
}

static void abrir_estilos(lv_event_t *e)
{
    (void)e;
    if (nav_gesture_consumed() || estilos) return;
    estilos = painel_ajustes("Estilo do relógio", "Escolha o desenho do relógio", &sub_estilos);
    for (unsigned i = 0; i < ESTILOS; i++) {
        lv_obj_t *b = ui_button(estilos, 208, 80, 14, COL_SURFACE, COL_DIVIDER, 1,
                                &font_inter_20, COL_IVORY, nomes[i], escolher_estilo, (void *)(uintptr_t)i);
        lv_obj_set_pos(b, i % 2 ? 248 : 24, 126 + (i / 2) * 82);
        botoes_estilo[i] = b;
        destacar(b, i == estilo);
    }
    nav_push_back(fechar_estilos);
}

static void escolher_tempo(lv_event_t *e)
{
    if (nav_gesture_consumed()) return;
    uint8_t i = (uintptr_t)lv_event_get_user_data(e);
    if (i != tempo && !salvar("eco_tempo", i)) {
        rotulo(sub_tempo, "Não foi possível salvar. Tente novamente.");
        return;
    }
    tempo = i;
    rotulo(sub_tempo, "Tempo sem interação");
    for (unsigned j = 0; j < N_TEMPOS; j++) destacar(botoes_tempo[j], j == tempo);
}

void descanso_eco_ajustes_abrir(void)
{
    if (ajustes || nav_gesture_consumed()) return;
    ajustes = painel_ajustes("Descanso econômico", "Tempo sem interação", &sub_tempo);
    for (unsigned i = 0; i < N_TEMPOS; i++) {
        lv_obj_t *b = ui_button(ajustes, 102, 74, 14, COL_SURFACE, COL_DIVIDER, 1,
                                &font_inter_20, COL_IVORY, rotulos_tempo[i], escolher_tempo, (void *)(uintptr_t)i);
        lv_obj_set_pos(b, 24 + (i % 4) * 110, 126 + (i / 4) * 82);
        botoes_tempo[i] = b;
        destacar(b, i == tempo);
    }
    lv_obj_t *estilo_bt = ui_button(ajustes, 432, 76, 14, COL_SURFACE, COL_DIVIDER, 1,
                                    &font_inter_24, COL_IVORY, "Estilo do relógio", abrir_estilos, NULL);
    lv_obj_set_pos(estilo_bt, 24, 304);
    resumo = centro(ajustes, &font_inter_20, COL_MUTED, 394);
    rotulo(resumo, nomes[estilo]);
    nav_push_back(descanso_eco_ajustes_fechar);
}
