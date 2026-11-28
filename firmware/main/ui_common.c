#include "ui_common.h"

#include "agenda_ui.h"
#include "alarms.h"
#include "fonts.h"
#include "hub.h"
#include "bento_ui.h"
#include "nav.h"
#include "portal.h"
#include "notif_ui.h"
#include "sdcard_store.h"
#include "settings_ui.h"
#include "tasks_ui.h"
#include "wifi_ui.h"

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


void ui_close_all_overlays(void)
{
    if (tasks_ui_is_open()) tasks_ui_close();
    if (alarms_ui_is_open()) alarms_ui_close();
    if (agenda_ui_is_open()) agenda_ui_close();
    if (bento_showcase_is_open()) bento_showcase_close();
    if (sdcard_ui_is_open()) sdcard_ui_close();
    hub_jobs_fechar();
    if (hub_usage_ui_is_open()) hub_usage_ui_close();
    if (hub_agent_ui_is_open()) hub_agent_ui_close();
    if (hub_pair_ui_is_open()) hub_pair_ui_close();
    if (notif_ui_is_open()) notif_ui_close();
    // portal em uso fica aberto (sessao do celular); o resto da tela Wi-Fi fecha
    if (wifi_ui_is_open() && !portal_active()) wifi_ui_close();
    settings_ui_close();  // tolera fechada; fecha tambem Som, Conexoes e Sobre
    nav_reset();
    if (wifi_ui_is_open()) wifi_ui_open();  // refaz a entrada de volta do portal
}
