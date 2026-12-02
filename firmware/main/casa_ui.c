#include "casa_ui.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "audio.h"
#include "esp_timer.h"
#include "fonts.h"
#include "habitat.h"
#include "historico_agentes.h"
#include "hub.h"
#include "nav.h"
#include "settings_ui.h"
#include "ui_common.h"
#include "ui_state.h"

#define COL_CARTAO 0x0D0E11
#define COL_BORDA 0x1E2026
#define MORADOR 60

static const char *const k_nome[HAB_N] = {"Claude", "Codex", "Antigravity"};
static const char k_ini[HAB_N] = {'C', 'X', 'A'};
static const uint32_t k_cor[HAB_N] = {0xD97757, 0xA855F7, 0x3FB950};

static lv_obj_t *s_painel, *s_raiz, *s_janela, *s_luz, *s_aviso, *s_status, *s_status_btn;
static lv_obj_t *s_mor[HAB_N], *s_nome[HAB_N], *s_marca[HAB_N];
static lv_obj_t *s_toast, *s_toast_lbl, *s_uso_btn, *s_uso_lbl;
static casa_morador_t s_m[HAB_N];
static casa_fase_t s_fase_ant[HAB_N];
static bool s_aten_ant[HAB_N];
static bool s_estado_iniciado;
static int s_toast_prov = -1;
static lv_timer_t *s_timer;
static int s_cena;
static bool s_embutida;
static int64_t s_ultimo_tick_ms;

static lv_obj_t *caixa(lv_obj_t *pai, int x, int y, int w, int h, int raio, uint32_t cor)
{
    lv_obj_t *o = lv_obj_create(pai);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(o, lv_color_hex(cor), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(o, raio, 0);
    return o;
}

static int lerp(int a, int b, int64_t t, int64_t dur)
{
    if (t < 0) t = 0;
    if (t > dur) t = dur;
    return a + (int)((b - a) * t / dur);
}

// Posição do centro do morador i conforme a fase: em casa na sala, fora no quintal.
static void posicao(int i, const casa_morador_t *m, int64_t agora, int *x, int *y)
{
    int cx_casa = 120 + i * 120, cy_casa = s_embutida ? 270 : 310;
    int cx_fora = 90 + i * 150, cy_fora = s_embutida ? 344 : 390;
    int64_t t = agora - m->desde_ms;
    switch (m->fase) {
    case CASA_EM_CASA: *x = cx_casa; *y = cy_casa; break;
    case CASA_SAINDO: *x = lerp(cx_casa, cx_fora, t, CASA_SAIDA_MS); *y = lerp(cy_casa, cy_fora, t, CASA_SAIDA_MS); break;
    case CASA_TRABALHANDO: *x = cx_fora; *y = cy_fora; break;
    case CASA_COMEMORANDO:
        *x = cx_fora;
        *y = cy_fora - (int)(fabs(sin(t / 180.0)) * 22);  // pulinhos
        break;
    default: *x = lerp(cx_fora, cx_casa, t, CASA_VOLTA_MS); *y = lerp(cy_fora, cy_casa, t, CASA_VOLTA_MS); break;
    }
}

void casa_ui_tocar_morador(int i)
{
    if (i < 0 || i >= HAB_N) return;
    if (!s_embutida && s_painel) casa_ui_close();
    hub_agentes_ui_open_filtrado(i);
}

void casa_ui_tocar_janela(void)
{
    if (hub_pedido_pendente()) {
        if (!s_embutida && s_painel) casa_ui_close();
        hub_pedido_abrir();
        return;
    }
    for (int i = 0; i < HAB_N; i++) {
        if (s_m[i].janela) {
            if (!s_embutida && s_painel) casa_ui_close();
            hub_needs_you_habitat(i);
            return;
        }
    }
}

static void ao_morador_clique(lv_event_t *e)
{
    if (nav_gesture_consumed()) return;
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    casa_ui_tocar_morador(i);
}

static void ao_janela_clique(lv_event_t *e)
{
    (void)e;
    if (nav_gesture_consumed()) return;
    casa_ui_tocar_janela();
}

static void ao_uso_clique(lv_event_t *e)
{
    (void)e;
    if (nav_gesture_consumed()) return;
    if (!s_embutida && s_painel) casa_ui_close();
    nav_goto(NAV_USO);
}

static void ao_status_clique(lv_event_t *e)
{
    (void)e;
    if (nav_gesture_consumed()) return;
    // H4 ligará diretamente a tela Saúde; por ora abre Configurações.
    settings_ui_open();
}

static void atualizar_uso_faixa(void)
{
    if (!s_uso_lbl) return;
    static hub_usage_t u;
    bool tem = hub_usage_snapshot(&u);
    char b[80];
    if (!tem || !u.has_data) {
        snprintf(b, sizeof b, "Uso · Indisponível");
        if (strcmp(lv_label_get_text(s_uso_lbl), b)) lv_label_set_text(s_uso_lbl, b);
        lv_obj_set_style_text_color(s_uso_lbl, lv_color_hex(COL_MUTED), 0);
        return;
    }
    char c5[16], x5[16], a5[16];
    if (u.claude_5h_pct >= 0) snprintf(c5, sizeof c5, "%d%%", u.claude_5h_pct > 100 ? 100 : u.claude_5h_pct);
    else snprintf(c5, sizeof c5, "—");
    if (u.codex_5h_pct >= 0) snprintf(x5, sizeof x5, "%d%%", u.codex_5h_pct > 100 ? 100 : u.codex_5h_pct);
    else snprintf(x5, sizeof x5, "—");
    if (u.ag_5h_pct >= 0) snprintf(a5, sizeof a5, "%d%%", u.ag_5h_pct > 100 ? 100 : u.ag_5h_pct);
    else snprintf(a5, sizeof a5, "—");
    snprintf(b, sizeof b, "5h · Claude %s · Codex %s · AG %s", c5, x5, a5);
    if (strcmp(lv_label_get_text(s_uso_lbl), b)) lv_label_set_text(s_uso_lbl, b);
    lv_obj_set_style_text_color(s_uso_lbl, lv_color_hex(u.online ? COL_IVORY : COL_MUTED), 0);
}

void casa_ui_tick(void)
{
    if (!s_raiz) return;
    int64_t agora = esp_timer_get_time() / 1000;
    if (s_embutida && s_ultimo_tick_ms && (agora - s_ultimo_tick_ms) < 90) return;
    s_ultimo_tick_ms = agora;

    hab_resumo_t r;
    time_t em = 0;
    orbit_estado_t e = habitat_obter(&r, &em);
    time_t agora_s = time(NULL);

    bool atencao_alguma = false;
    bool comemorando_algum = false;
    for (int i = 0; i < HAB_N; i++) {
        // Dado desatualizado ou ausente não mexe em ninguém: o morador fica onde estava.
        int trab = e == ORBIT_ATUAL ? r.a[i].trabalhando : HAB_AUSENTE;
        int aten = e == ORBIT_ATUAL ? r.a[i].atencao : HAB_AUSENTE;
        casa_passo(&s_m[i], trab, aten, agora);

        if (s_estado_iniciado) {
            if (s_m[i].fase == CASA_COMEMORANDO && s_fase_ant[i] != CASA_COMEMORANDO) {
                s_toast_prov = i;
                audio_beep();
                if (agora_s >= 1700000000) hist_ag_registrar_habitat((uint8_t)i, (uint32_t)agora_s);
            }
            if (s_m[i].janela && !s_aten_ant[i] && e == ORBIT_ATUAL &&
                !hub_pedido_pendente() && !ui_alert_active() && !hub_alert_active()) {
                audio_chime();
                hub_needs_you_habitat(i);
            }
        }
        s_fase_ant[i] = s_m[i].fase;
        s_aten_ant[i] = s_m[i].janela;
        if (s_m[i].fase == CASA_COMEMORANDO) comemorando_algum = true;

        int x, y;
        posicao(i, &s_m[i], agora, &x, &y);
        lv_obj_set_pos(s_mor[i], x - MORADOR / 2, y - MORADOR / 2);
        lv_obj_set_pos(s_nome[i], x - 58, y + MORADOR / 2 + 2);
        bool trabalhando = s_m[i].fase == CASA_TRABALHANDO;
        lv_obj_set_style_border_width(s_mor[i], trabalhando ? 4 : 0, 0);
        lv_obj_set_style_border_color(s_mor[i], lv_color_hex(0xE99A3D), 0);
        lv_obj_set_style_bg_opa(s_mor[i], e == ORBIT_ATUAL ? LV_OPA_COVER : LV_OPA_40, 0);
        if (s_m[i].fase == CASA_COMEMORANDO) lv_obj_remove_flag(s_marca[i], LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(s_marca[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_pos(s_marca[i], x + 18, y - 44);
        atencao_alguma |= s_m[i].janela;
    }
    s_estado_iniciado = true;
    s_cena = casa_cena(s_m);

    // Luz âmbar na janela quando alguém trabalha; "!" vermelho quando há pedido de atenção.
    bool trabalha = false;
    for (int i = 0; i < HAB_N; i++) trabalha |= s_m[i].fase == CASA_TRABALHANDO || s_m[i].fase == CASA_SAINDO;
    lv_obj_set_style_bg_color(s_luz, lv_color_hex(trabalha ? 0xE99A3D : 0x1E2026), 0);
    if (atencao_alguma) lv_obj_remove_flag(s_aviso, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(s_aviso, LV_OBJ_FLAG_HIDDEN);

    if (s_toast && s_toast_lbl) {
        if (comemorando_algum && s_toast_prov >= 0 && s_toast_prov < HAB_N) {
            char msg[32];
            snprintf(msg, sizeof msg, "%s terminou", k_nome[s_toast_prov]);
            if (strcmp(lv_label_get_text(s_toast_lbl), msg)) lv_label_set_text(s_toast_lbl, msg);
            lv_obj_remove_flag(s_toast, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_toast, LV_OBJ_FLAG_HIDDEN);
        }
    }

    char b[40];
    if (e == ORBIT_NUNCA) snprintf(b, sizeof b, "Habitat · Indisponível");
    else {
        struct tm tm_;
        localtime_r(&em, &tm_);
        snprintf(b, sizeof b, e == ORBIT_ATUAL ? "Atualizado %02d:%02d" : "Desatualizado às %02d:%02d", tm_.tm_hour, tm_.tm_min);
    }
    if (strcmp(lv_label_get_text(s_status), b)) lv_label_set_text(s_status, b);
    lv_obj_set_style_text_color(s_status, lv_color_hex(e == ORBIT_ATUAL ? 0xAAA6A0 : 0xE99A3D), 0);
    if (!s_embutida) lv_obj_align(s_status, LV_ALIGN_TOP_MID, 0, 12);
    atualizar_uso_faixa();
}

static void tick_timer(lv_timer_t *t)
{
    (void)t;
    casa_ui_tick();
}

static void construir(lv_obj_t *pai, bool embutida)
{
    s_raiz = pai;
    s_embutida = embutida;
    memset(s_m, 0, sizeof s_m);
    memset(s_fase_ant, 0, sizeof s_fase_ant);
    memset(s_aten_ant, 0, sizeof s_aten_ant);
    s_estado_iniciado = false;
    s_toast_prov = -1;
    s_ultimo_tick_ms = 0;

    int64_t agora = esp_timer_get_time() / 1000;
    for (int i = 0; i < HAB_N; i++) s_m[i].desde_ms = agora;

    if (embutida) {
        s_status_btn = lv_obj_create(pai);
        lv_obj_remove_style_all(s_status_btn);
        lv_obj_set_size(s_status_btn, 280, 32);
        lv_obj_set_pos(s_status_btn, 100, 44);
        lv_obj_set_scrollable(s_status_btn, false);
        lv_obj_set_clickable(s_status_btn, true);
        lv_obj_add_event_cb(s_status_btn, ao_status_clique, LV_EVENT_CLICKED, NULL);
        s_status = ui_label(s_status_btn, &font_inter_20, 0xAAA6A0, "");
        lv_obj_center(s_status);
    } else {
        s_status_btn = NULL;
        s_status = ui_label(pai, &font_inter_20, 0xAAA6A0, "");
    }

    int dy = embutida ? -10 : 0;
    // casa: telhado, corpo, porta e janela
    caixa(pai, 70, 90 + dy, 340, 44, 14, 0x1E2026);
    caixa(pai, 90, 126 + dy, 300, embutida ? 194 : 234, 18, COL_CARTAO);
    lv_obj_t *porta = caixa(pai, 222, embutida ? 240 : 280, 36, 80, 8, 0x1E2026);
    (void)porta;
    s_janela = caixa(pai, 318, 158 + dy, 56, 56, 10, 0x33312E);
    lv_obj_set_clickable(s_janela, true);
    lv_obj_set_ext_click_area(s_janela, 14);
    lv_obj_add_event_cb(s_janela, ao_janela_clique, LV_EVENT_CLICKED, NULL);
    s_luz = caixa(s_janela, 6, 6, 44, 44, 8, 0x1E2026);
    lv_obj_set_clickable(s_luz, false);
    s_aviso = ui_label(s_janela, &font_inter_36, 0xFA494F, "!");
    lv_obj_center(s_aviso);
    lv_obj_add_flag(s_aviso, LV_OBJ_FLAG_HIDDEN);

    for (int i = 0; i < HAB_N; i++) {
        s_mor[i] = caixa(pai, 0, 0, MORADOR, MORADOR, LV_RADIUS_CIRCLE, k_cor[i]);
        lv_obj_set_clickable(s_mor[i], true);
        lv_obj_set_ext_click_area(s_mor[i], 18);
        lv_obj_add_event_cb(s_mor[i], ao_morador_clique, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        char ini[2] = {k_ini[i], 0};
        lv_obj_t *l = ui_label(s_mor[i], &font_inter_36, 0x0D0E11, ini);
        lv_obj_center(l);
        s_nome[i] = ui_label(pai, &font_inter_20, 0xAAA6A0, k_nome[i]);
        lv_obj_set_width(s_nome[i], 116);
        lv_obj_set_style_text_align(s_nome[i], LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_clickable(s_nome[i], true);
        lv_obj_add_event_cb(s_nome[i], ao_morador_clique, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        s_marca[i] = ui_label(pai, &font_inter_36, 0xE99A3D, "*");
        lv_obj_add_flag(s_marca[i], LV_OBJ_FLAG_HIDDEN);
    }

    s_toast = lv_obj_create(pai);
    lv_obj_remove_style_all(s_toast);
    lv_obj_set_size(s_toast, 240, 34);
    lv_obj_set_pos(s_toast, 120, embutida ? 80 : 52);
    lv_obj_set_scrollable(s_toast, false);
    lv_obj_set_style_radius(s_toast, 17, 0);
    lv_obj_set_style_bg_color(s_toast, lv_color_hex(0x21190F), 0);
    lv_obj_set_style_bg_opa(s_toast, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_toast, 1, 0);
    lv_obj_set_style_border_color(s_toast, lv_color_hex(0xE99A3D), 0);
    s_toast_lbl = ui_label(s_toast, &font_inter_20, 0xE99A3D, "");
    lv_obj_center(s_toast_lbl);
    lv_obj_add_flag(s_toast, LV_OBJ_FLAG_HIDDEN);

    if (embutida) {
        s_uso_btn = lv_obj_create(pai);
        lv_obj_remove_style_all(s_uso_btn);
        lv_obj_set_size(s_uso_btn, 432, 34);
        lv_obj_set_pos(s_uso_btn, 24, 404);
        lv_obj_set_scrollable(s_uso_btn, false);
        lv_obj_set_clickable(s_uso_btn, true);
        lv_obj_set_style_radius(s_uso_btn, 10, 0);
        lv_obj_set_style_bg_color(s_uso_btn, lv_color_hex(0x0D0E11), 0);
        lv_obj_set_style_bg_opa(s_uso_btn, LV_OPA_COVER, 0);
        lv_obj_add_event_cb(s_uso_btn, ao_uso_clique, LV_EVENT_CLICKED, NULL);
        s_uso_lbl = ui_label(s_uso_btn, &font_inter_20, COL_MUTED, "");
        lv_obj_center(s_uso_lbl);
    } else {
        s_uso_btn = NULL;
        s_uso_lbl = NULL;
    }

    casa_ui_tick();
}

void casa_ui_embutir(lv_obj_t *pai)
{
    casa_ui_close();
    if (!pai) return;
    construir(pai, true);
}

void casa_ui_open(void)
{
    casa_ui_close();
    s_painel = ui_panel_fullscreen(lv_layer_top());
    construir(s_painel, false);
    s_timer = lv_timer_create(tick_timer, 100, NULL);
}

void casa_ui_close(void)
{
    if (s_timer) lv_timer_delete(s_timer);
    s_timer = NULL;
    if (s_painel) lv_obj_delete(s_painel);
    s_painel = NULL;
    s_raiz = NULL;
    s_status = s_status_btn = s_toast = s_toast_lbl = s_uso_btn = s_uso_lbl = NULL;
    s_embutida = false;
}

bool casa_ui_is_open(void) { return s_painel != NULL; }
int casa_ui_cena(void) { return s_cena; }
bool casa_ui_atencao_ativa(void)
{
    for (int i = 0; i < HAB_N; i++) if (s_m[i].janela) return true;
    return false;
}
