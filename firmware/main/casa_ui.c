#include "casa_ui.h"
#include "casa_artes.h"
#include "casa_artes_dados.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "audio.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "fonts.h"
#include "habitat.h"
#include "historico_agentes.h"
#include "hub.h"
#include "nav.h"
#include "net.h"
#include "settings_ui.h"
#include "ui_common.h"
#include "ui_state.h"

// Tokens do docs/DESIGN.md do agent-habitat (Cozy Cottage Edition)
#define DES_PANEL_BG  0x24232A
#define DES_OUTLINE   0x302638
#define DES_PANEL_FG  0xF6EADB
#define DES_AMBER     0xFFC45C
#define DES_NIGHT     0x3C425C

static const char *const k_nome[HAB_N] = {"Claude", "Codex", "Antigravity"};
static const uint32_t k_cor[HAB_N] = {0xD97757, 0xA855F7, 0x3FB950};

static lv_obj_t *s_painel, *s_raiz, *s_img, *s_status, *s_status_btn;
static lv_obj_t *s_pil[HAB_N], *s_pil_dot[HAB_N], *s_pil_lbl[HAB_N];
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
static casa_artes_estado_t s_ultimo_est;
static bool s_quadro_estatico_ok;

static int lerp(int a, int b, int64_t t, int64_t dur)
{
    if (t < 0) t = 0;
    if (t > dur) t = dur;
    return a + (int)((b - a) * t / dur);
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
    if (!s_embutida && s_painel) casa_ui_close();
    settings_conexoes_open();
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
    lv_obj_set_style_text_color(s_uso_lbl, lv_color_hex(u.online ? DES_PANEL_FG : COL_MUTED), 0);
}

static void preencher_estado_artes(casa_artes_estado_t *est, int64_t agora, orbit_estado_t e)
{
    memset(est, 0, sizeof(*est));
    int tema = habitat_obter_tema();
    est->tema = tema;

    time_t agora_s = time(NULL);
    struct tm tm_now = {0};
    if (agora_s >= 1700000000) localtime_r(&agora_s, &tm_now);
    est->dia_yday = tm_now.tm_yday;
    bool hora_noite = net_time_synced() && (tm_now.tm_hour >= 20 || tm_now.tm_hour < 6);
    est->noite = (e != ORBIT_ATUAL) || hora_noite;

    unsigned cnt[3] = {0};
    bool tem_cnt = hub_contar_trabalhando(cnt);

    int16_t door_x = 160, door_y = 132;
    casa_artes_porta_pos(tema, &door_x, &door_y);

    bool trabalha_algum = false;
    bool atencao_alguma = false;
    bool porta_abrindo = false;
    bool porta_aberta = false;

    for (int i = 0; i < HAB_N; i++) {
        int16_t st_x = 160, st_y = 150;
        casa_artes_estacao_pos(tema, i, &st_x, &st_y);
        int64_t t = agora - s_m[i].desde_ms;
        casa_artes_morador_t *am = &est->mor[i];
        am->atencao = s_m[i].janela;
        atencao_alguma |= s_m[i].janela;
        am->ajudantes = (tem_cnt && cnt[i] > 1) ? (uint8_t)(cnt[i] - 1) : 0;

        switch (s_m[i].fase) {
        case CASA_EM_CASA:
            am->visivel = false;
            am->estacao_ativa = false;
            break;
        case CASA_SAINDO:
            am->visivel = true;
            am->estacao_ativa = true;
            am->clip = CASA_CLIP_WALK;
            am->x_1x = (int16_t)lerp(door_x, st_x, t, CASA_SAIDA_MS);
            am->y_1x = (int16_t)lerp(door_y, st_y, t, CASA_SAIDA_MS);
            trabalha_algum = true;
            if (t < 350) porta_abrindo = true;
            else porta_aberta = true;
            break;
        case CASA_TRABALHANDO:
            am->visivel = true;
            am->estacao_ativa = true;
            am->clip = s_m[i].janela ? CASA_CLIP_ATTN : (((agora / 16000 + i) % 2) ? CASA_CLIP_WORK2 : CASA_CLIP_WORK);
            am->x_1x = st_x + (int16_t)(sin((agora / 10000.0) * 6.28318 + i) * 3.0);
            am->y_1x = st_y;
            trabalha_algum = true;
            break;
        case CASA_COMEMORANDO:
            am->visivel = true;
            am->estacao_ativa = true;
            am->comemorando = true;
            am->comemorando_ms = (uint16_t)(t < 0 ? 0 : (t > 65000 ? 65000 : t));
            am->clip = CASA_CLIP_DONE;
            am->x_1x = st_x;
            am->y_1x = st_y;
            am->dy_pulo_1x = (int16_t)(-fabs(sin(t / 200.0)) * 5.0);
            break;
        case CASA_VOLTANDO:
            am->visivel = true;
            am->estacao_ativa = false;
            am->clip = CASA_CLIP_WALK;
            am->x_1x = (int16_t)lerp(st_x, door_x, t, CASA_VOLTA_MS);
            am->y_1x = (int16_t)lerp(st_y, door_y, t, CASA_VOLTA_MS);
            if (t >= CASA_VOLTA_MS - 350) porta_abrindo = true;
            else porta_aberta = true;
            break;
        }
    }
    est->luz_acesa = trabalha_algum || atencao_alguma;
    est->fumaca = trabalha_algum;
    est->porta = porta_abrindo ? 1 : porta_aberta ? 2 : 0;
}

void casa_ui_tick(void)
{
    if (!s_raiz || !s_img) return;
    int64_t agora = esp_timer_get_time() / 1000;
    if (s_embutida && s_ultimo_tick_ms && (agora - s_ultimo_tick_ms) < 90) return;
    s_ultimo_tick_ms = agora;

    hab_resumo_t r;
    time_t em = 0;
    orbit_estado_t e = habitat_obter(&r, &em);
    time_t agora_s = time(NULL);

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

        if (s_pil[i]) {
            bool trab_i = s_m[i].fase == CASA_TRABALHANDO || s_m[i].fase == CASA_SAINDO;
            uint32_t borda = s_m[i].janela ? COL_RED : trab_i ? DES_AMBER : DES_OUTLINE;
            lv_obj_set_style_border_color(s_pil[i], lv_color_hex(borda), 0);
            lv_obj_set_style_border_width(s_pil[i], (s_m[i].janela || trab_i) ? 2 : 1, 0);
            if (s_pil_dot[i]) {
                lv_obj_set_style_bg_opa(s_pil_dot[i], (e == ORBIT_ATUAL && (trab_i || s_m[i].janela)) ? LV_OPA_COVER : LV_OPA_40, 0);
            }
            if (s_pil_lbl[i]) {
                lv_obj_set_style_text_color(s_pil_lbl[i], lv_color_hex(trab_i || s_m[i].janela ? DES_PANEL_FG : COL_MUTED), 0);
            }
        }
    }
    s_estado_iniciado = true;
    s_cena = casa_cena(s_m);

    bool visivel = !s_embutida || (nav_current() == NAV_DESCANSO && !nav_in_detail());
    if (!visivel) {
        s_quadro_estatico_ok = false;
        s_ultimo_tick_ms = 0;
    } else {
        casa_artes_estado_t est;
        preencher_estado_artes(&est, agora, e);
        // Economia total em repouso (000): se não há movimento/fumaça/ajudantes e o estado
        // visual é idêntico ao quadro anterior, não recompõe nem invalida o canvas.
        bool animando = est.fumaca;
        for (int i = 0; i < HAB_N; i++) {
            if (s_m[i].fase != CASA_EM_CASA || est.mor[i].ajudantes > 0) {
                animando = true;
                break;
            }
        }
        if (animando || !s_quadro_estatico_ok || memcmp(&est, &s_ultimo_est, sizeof est) != 0) {
            if (casa_artes_desenhar(&est, agora)) {
                lv_obj_invalidate(s_img);
                s_ultimo_est = est;
                s_quadro_estatico_ok = !animando;
            }
        }
    }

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
    lv_obj_set_style_text_color(s_status, lv_color_hex(e == ORBIT_ATUAL ? COL_MUTED : DES_AMBER), 0);
    if (!s_embutida) lv_obj_align(s_status, LV_ALIGN_TOP_MID, 0, 14);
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
    memset(s_pil, 0, sizeof s_pil);
    memset(s_pil_dot, 0, sizeof s_pil_dot);
    memset(s_pil_lbl, 0, sizeof s_pil_lbl);
    s_estado_iniciado = false;
    s_toast_prov = -1;
    s_ultimo_tick_ms = 0;
    s_quadro_estatico_ok = false;

    int64_t agora = esp_timer_get_time() / 1000;
    for (int i = 0; i < HAB_N; i++) s_m[i].desde_ms = agora;

    if (embutida) {
        s_status_btn = lv_obj_create(pai);
        lv_obj_remove_style_all(s_status_btn);
        lv_obj_set_size(s_status_btn, 280, 30);
        lv_obj_set_pos(s_status_btn, 100, 44);
        lv_obj_set_scrollable(s_status_btn, false);
        lv_obj_set_clickable(s_status_btn, true);
        lv_obj_add_event_cb(s_status_btn, ao_status_clique, LV_EVENT_CLICKED, NULL);
        s_status = ui_label(s_status_btn, &font_inter_20, COL_MUTED, "");
        lv_obj_center(s_status);
    } else {
        s_status_btn = NULL;
        s_status = ui_label(pai, &font_inter_20, COL_MUTED, "");
    }

    int y_stage = embutida ? 76 : 60;
    const lv_image_dsc_t *dsc = casa_artes_dsc();
    s_img = lv_image_create(pai);
    lv_obj_set_pos(s_img, 0, y_stage);
    lv_obj_set_size(s_img, CASA_FB_W, CASA_FB_H);
    if (dsc) lv_image_set_src(s_img, dsc);

    // Zonas de toque transparentes sobre as 3 estações e a cabana no diorama 480x288
    lv_obj_t *hit_janela = lv_obj_create(pai);
    lv_obj_remove_style_all(hit_janela);
    lv_obj_set_pos(hit_janela, 170, y_stage + 18);
    lv_obj_set_size(hit_janela, 140, 124);
    lv_obj_set_clickable(hit_janela, true);
    lv_obj_add_event_cb(hit_janela, ao_janela_clique, LV_EVENT_CLICKED, NULL);

    for (int i = 0; i < HAB_N; i++) {
        lv_obj_t *hz = lv_obj_create(pai);
        lv_obj_remove_style_all(hz);
        lv_obj_set_pos(hz, i * 160, y_stage + 148);
        lv_obj_set_size(hz, 160, 140);
        lv_obj_set_clickable(hz, true);
        lv_obj_add_event_cb(hz, ao_morador_clique, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }

    // 3 pílulas de morador abaixo do diorama (toque fácil para Agentes filtrado)
    int y_pil = embutida ? 366 : 362;
    const int pw = 138, gap = 9;
    static const char *const k_curto[HAB_N] = {"Claude", "Codex", "Antigrav."};
    for (int i = 0; i < HAB_N; i++) {
        lv_obj_t *p = lv_obj_create(pai);
        lv_obj_remove_style_all(p);
        lv_obj_set_size(p, pw, 32);
        lv_obj_set_pos(p, 24 + i * (pw + gap), y_pil);
        lv_obj_set_scrollable(p, false);
        lv_obj_set_clickable(p, true);
        lv_obj_set_style_radius(p, 10, 0);
        lv_obj_set_style_bg_color(p, lv_color_hex(DES_PANEL_BG), 0);
        lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(p, 1, 0);
        lv_obj_set_style_border_color(p, lv_color_hex(DES_OUTLINE), 0);
        lv_obj_add_event_cb(p, ao_morador_clique, LV_EVENT_CLICKED, (void *)(intptr_t)i);

        lv_obj_t *dot = lv_obj_create(p);
        lv_obj_remove_style_all(dot);
        lv_obj_set_size(dot, 10, 10);
        lv_obj_set_pos(dot, 10, 10);
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(dot, lv_color_hex(k_cor[i]), 0);
        lv_obj_set_style_bg_opa(dot, LV_OPA_40, 0);
        lv_obj_set_clickable(dot, false);

        lv_obj_t *lbl = ui_label(p, &font_inter_20, COL_MUTED, k_curto[i]);
        lv_obj_set_pos(lbl, 26, 4);
        lv_obj_set_clickable(lbl, false);
        s_pil[i] = p;
        s_pil_dot[i] = dot;
        s_pil_lbl[i] = lbl;
    }

    s_toast = lv_obj_create(pai);
    lv_obj_remove_style_all(s_toast);
    lv_obj_set_size(s_toast, 240, 34);
    lv_obj_set_pos(s_toast, 120, y_stage + 4);
    lv_obj_set_scrollable(s_toast, false);
    lv_obj_set_style_radius(s_toast, 17, 0);
    lv_obj_set_style_bg_color(s_toast, lv_color_hex(DES_PANEL_BG), 0);
    lv_obj_set_style_bg_opa(s_toast, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_toast, 1, 0);
    lv_obj_set_style_border_color(s_toast, lv_color_hex(DES_AMBER), 0);
    s_toast_lbl = ui_label(s_toast, &font_inter_20, DES_AMBER, "");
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
        lv_obj_set_style_bg_color(s_uso_btn, lv_color_hex(DES_PANEL_BG), 0);
        lv_obj_set_style_bg_opa(s_uso_btn, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(s_uso_btn, 1, 0);
        lv_obj_set_style_border_color(s_uso_btn, lv_color_hex(DES_OUTLINE), 0);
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
    s_raiz = s_img = NULL;
    s_status = s_status_btn = s_toast = s_toast_lbl = s_uso_btn = s_uso_lbl = NULL;
    memset(s_pil, 0, sizeof s_pil);
    memset(s_pil_dot, 0, sizeof s_pil_dot);
    memset(s_pil_lbl, 0, sizeof s_pil_lbl);
    s_embutida = false;
    s_quadro_estatico_ok = false;
}

bool casa_ui_is_open(void) { return s_painel != NULL; }
int casa_ui_cena(void) { return s_cena; }
bool casa_ui_atencao_ativa(void)
{
    for (int i = 0; i < HAB_N; i++) if (s_m[i].janela) return true;
    return false;
}

void casa_ui_medir_fps(uint32_t *fps_x10, uint32_t *diram_livre, uint32_t *psram_livre)
{
    casa_artes_estado_t est;
    memset(&est, 0, sizeof est);
    est.tema = habitat_obter_tema();
    est.luz_acesa = true;
    est.fumaca = true;
    for (int i = 0; i < 3; i++) {
        est.mor[i].visivel = true;
        est.mor[i].estacao_ativa = true;
        est.mor[i].clip = CASA_CLIP_WORK;
        casa_artes_estacao_pos(est.tema, i, &est.mor[i].x_1x, &est.mor[i].y_1x);
    }
    // Aquece o cache de sprites antes de medir a renderização contínua
    casa_artes_desenhar(&est, 0);
    int64_t t0 = esp_timer_get_time();
    const int n = 20;
    for (int k = 0; k < n; k++) {
        casa_artes_desenhar(&est, k * 180);
    }
    int64_t dt_us = esp_timer_get_time() - t0;
    if (dt_us < 1) dt_us = 1;
    if (fps_x10) *fps_x10 = (uint32_t)(((int64_t)n * 10000000LL) / dt_us);
    if (diram_livre) *diram_livre = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    if (psram_livre) *psram_livre = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
}
