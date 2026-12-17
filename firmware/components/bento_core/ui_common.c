#include "ui_common.h"

#include "agenda_ui.h"
#include "alarms.h"
#include "fonts.h"
#include "bento_ui.h"
#include "nav.h"
#include "produto.h"
#include "notif_ui.h"
#include "sdcard_store.h"
#include "settings_ui.h"
#include "tasks_ui.h"

lv_obj_t *ui_label(lv_obj_t *pai, const lv_font_t *fonte, uint32_t cor, const char *texto)
{
    lv_obj_t *rotulo = lv_label_create(pai);
    lv_obj_set_style_text_font(rotulo, fonte, 0);
    lv_obj_set_style_text_color(rotulo, lv_color_hex(cor), 0);
    if (texto) lv_label_set_text(rotulo, texto);
    return rotulo;
}

lv_obj_t *ui_panel_fullscreen(lv_obj_t *pai)
{
    lv_obj_t *painel = lv_obj_create(pai);
    lv_obj_remove_style_all(painel);
    lv_obj_set_size(painel, 480, 480);
    lv_obj_set_style_bg_color(painel, lv_color_hex(COL_BG), 0);
    lv_obj_set_style_bg_opa(painel, LV_OPA_COVER, 0);
    return painel;
}

void ui_divider(lv_obj_t *pai, int x, int y, int largura)
{
    lv_obj_t *linha = lv_obj_create(pai);
    lv_obj_remove_style_all(linha);
    lv_obj_set_size(linha, largura, 1);
    lv_obj_set_pos(linha, x, y);
    lv_obj_set_style_bg_color(linha, lv_color_hex(COL_DIVIDER), 0);
    lv_obj_set_style_bg_opa(linha, LV_OPA_COVER, 0);
}

lv_obj_t *ui_button(lv_obj_t *pai, int largura, int altura, int raio,
                    uint32_t fundo, uint32_t borda, int espessura,
                    const lv_font_t *fonte, uint32_t cor, const char *texto,
                    lv_event_cb_t evento, void *dados)
{
    lv_obj_t *botao = lv_button_create(pai);
    lv_obj_set_size(botao, largura, altura);
    lv_obj_set_style_bg_color(botao, lv_color_hex(fundo), 0);
    lv_obj_set_style_bg_opa(botao, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(botao, espessura, 0);
    lv_obj_set_style_border_color(botao, lv_color_hex(borda), 0);
    lv_obj_set_style_border_opa(botao, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(botao, raio, 0);
    lv_obj_set_style_shadow_width(botao, 0, 0);
    if (evento) lv_obj_add_event_cb(botao, evento, LV_EVENT_CLICKED, dados);
    lv_obj_center(ui_label(botao, fonte, cor, texto));
    return botao;
}

static void on_header_back(lv_event_t *e)
{
    lv_obj_t *btn = lv_event_get_target(e);
    if (btn && lv_obj_has_state(btn, LV_STATE_DISABLED)) return;
    if (nav_gesture_consumed()) return;
    nav_back();
}

lv_obj_t *ui_back_button(lv_obj_t *pai)
{
    lv_obj_t *btn = ui_button(pai, 64, 64, 14, COL_SURFACE, COL_DIVIDER, 1,
                              &font_inter_24, COL_IVORY, LV_SYMBOL_LEFT,
                              on_header_back, NULL);
    lv_obj_set_pos(btn, 24, 32);
    lv_obj_set_ext_click_area(btn, 8);
    lv_obj_set_style_opa(btn, LV_OPA_40, LV_STATE_DISABLED);
    return btn;
}

lv_obj_t *ui_header(lv_obj_t *pai, const char *titulo, const char *subtitulo,
                    uint32_t cor_subtitulo, bool com_voltar)
{
    int x = 24;
    int largura = 432;
    if (com_voltar) {
        ui_back_button(pai);
        x = 100;
        largura = 356;
    }

    lv_obj_t *t = ui_label(pai, &font_inter_36, COL_IVORY, titulo);
    lv_obj_set_width(t, largura);
    lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_height(t, lv_font_get_line_height(&font_inter_36));
    lv_obj_set_pos(t, x, 31);

    lv_obj_t *s = ui_label(pai, &font_inter_20, cor_subtitulo, subtitulo);
    lv_obj_set_width(s, largura);
    lv_label_set_long_mode(s, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_height(s, lv_font_get_line_height(&font_inter_20));
    lv_obj_set_pos(s, x, 81);

    ui_divider(pai, 24, 114, 432);
    return s;
}


void ui_close_all_overlays(void)
{
    if (tasks_ui_is_open()) tasks_ui_close();
    if (alarms_ui_is_open()) alarms_ui_close();
    if (agenda_ui_is_open()) agenda_ui_close();
    if (bento_showcase_is_open()) bento_showcase_close();
    if (sdcard_ui_is_open()) sdcard_ui_close();
    if (produto()->fechar_antes) produto()->fechar_antes();
    if (notif_ui_is_open()) notif_ui_close();
    settings_ui_close();  // tolera fechada; fecha tambem Som, Conexoes e Sobre
    nav_reset();
    if (produto()->fechar_depois) produto()->fechar_depois();
}
