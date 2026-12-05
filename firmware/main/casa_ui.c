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
static int s_anim_ms = 100;  // intervalo mínimo entre quadros animados
static int64_t s_ultimo_quadro_ms;

void casa_ui_definir_intervalo(int ms) { s_anim_ms = ms < 50 ? 50 : ms; }
static lv_obj_t *s_gal_painel;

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
    static const char *const k_curto[HAB_N] = {"Claude", "Codex", "Antigrav."};
    static hub_usage_t u;
    bool tem = hub_usage_snapshot(&u);
    char b[80];
    if (tem && u.has_data) {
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
        return;
    }

    hist_registro_t ult;
    if (hist_ag_ultimas_encerradas(&ult, 1) > 0) {
        const char *nome = ult.provedor < HAB_N ? k_curto[ult.provedor] : "Agente";
        if (ult.fim >= 1700000000) {
            time_t ts = (time_t)ult.fim;
            struct tm tm_;
            localtime_r(&ts, &tm_);
            snprintf(b, sizeof b, "Último: %s · %02d:%02d", nome, tm_.tm_hour, tm_.tm_min);
        } else {
            snprintf(b, sizeof b, "Último: %s terminou", nome);
        }
        if (strcmp(lv_label_get_text(s_uso_lbl), b)) lv_label_set_text(s_uso_lbl, b);
        lv_obj_set_style_text_color(s_uso_lbl, lv_color_hex(DES_PANEL_FG), 0);
        return;
    }

    hab_resumo_t hr;
    if (habitat_obter(&hr, NULL) == ORBIT_ATUAL) {
        for (int i = 0; i < HAB_N; i++) {
            if (hr.a[i].atencao == 1) {
                snprintf(b, sizeof b, "Atenção: %s", k_curto[i]);
                if (strcmp(lv_label_get_text(s_uso_lbl), b)) lv_label_set_text(s_uso_lbl, b);
                lv_obj_set_style_text_color(s_uso_lbl, lv_color_hex(DES_AMBER), 0);
                return;
            }
        }
        for (int i = 0; i < HAB_N; i++) {
            if (hr.a[i].trabalhando == 1) {
                snprintf(b, sizeof b, "Ativo agora: %s", k_curto[i]);
                if (strcmp(lv_label_get_text(s_uso_lbl), b)) lv_label_set_text(s_uso_lbl, b);
                lv_obj_set_style_text_color(s_uso_lbl, lv_color_hex(DES_PANEL_FG), 0);
                return;
            }
        }
    }

    snprintf(b, sizeof b, "Uso · Indisponível");
    if (strcmp(lv_label_get_text(s_uso_lbl), b)) lv_label_set_text(s_uso_lbl, b);
    lv_obj_set_style_text_color(s_uso_lbl, lv_color_hex(COL_MUTED), 0);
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
        char mid[24] = "";
        habitat_obter_morador(i, mid, sizeof mid);
        int a_idx = casa_artes_ator_por_id(mid);
        am->ator = (int16_t)(a_idx >= 0 ? a_idx : i);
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

    bool visivel = !s_gal_painel && (!s_embutida || (nav_current() == NAV_DESCANSO && !nav_in_detail()));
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
        bool mudou = !s_quadro_estatico_ok || memcmp(&est, &s_ultimo_est, sizeof est) != 0;
        if (mudou || (animando && agora - s_ultimo_quadro_ms >= s_anim_ms)) {
            s_ultimo_quadro_ms = agora;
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
        lv_obj_set_size(s_status_btn, 320, 34);
        lv_obj_set_pos(s_status_btn, 80, 42);
        lv_obj_set_scrollable(s_status_btn, false);
        lv_obj_set_clickable(s_status_btn, true);
        lv_obj_set_ext_click_area(s_status_btn, 6);
        lv_obj_add_event_cb(s_status_btn, ao_status_clique, LV_EVENT_CLICKED, NULL);
        s_status = ui_label(s_status_btn, &font_inter_20, COL_MUTED, "");
        lv_obj_set_clickable(s_status, false);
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
        est.mor[i].ator = (int16_t)i;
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
    s_quadro_estatico_ok = false;
    memset(&s_ultimo_est, 0, sizeof s_ultimo_est);
    s_ultimo_tick_ms = 0;
}

// ---------- Seletor visual de Habitat e Habitantes ----------

static lv_obj_t *s_gal_img, *s_gal_aba_btn[2], *s_gal_aba_lbl[2];
static lv_obj_t *s_gal_pil[HAB_N], *s_gal_pil_lbl[HAB_N], *s_gal_dica, *s_gal_nome, *s_gal_salvar_btn, *s_gal_salvar_lbl;
static lv_timer_t *s_gal_timer;
static bool s_gal_bloq, s_gal_pushed, s_gal_dragged;
static lv_point_t s_gal_press;
static int s_gal_aba;        // 0=Habitat, 1=Habitantes
static int s_gal_agente;     // 0..2
static int s_gal_tema;       // 0..CASA_TEMAS_N-1
static int s_gal_mor[HAB_N]; // índice em casa_artes_atores_total()

static void galeria_voltar(void);

static bool galeria_tem_alteracoes(void)
{
    if (s_gal_tema != habitat_obter_tema()) return true;
    for (int i = 0; i < HAB_N; i++) {
        char mid[24] = "";
        habitat_obter_morador(i, mid, sizeof mid);
        int cur = casa_artes_ator_por_id(mid);
        if (cur < 0) cur = i;
        if (s_gal_mor[i] != cur) return true;
    }
    return false;
}

static void galeria_desenhar(void)
{
    if (!s_gal_img) return;
    int64_t agora = esp_timer_get_time() / 1000;
    casa_artes_estado_t est;
    memset(&est, 0, sizeof est);
    est.tema = s_gal_tema;
    est.noite = false;
    est.luz_acesa = true;
    est.fumaca = true;
    est.porta = 0;
    for (int i = 0; i < HAB_N; i++) {
        est.mor[i].visivel = true;
        est.mor[i].estacao_ativa = true;
        est.mor[i].ator = (int16_t)s_gal_mor[i];
        est.mor[i].clip = (s_gal_aba == 1 && i == s_gal_agente) ? CASA_CLIP_WORK : CASA_CLIP_IDLE;
        casa_artes_estacao_pos(est.tema, i, &est.mor[i].x_1x, &est.mor[i].y_1x);
    }
    if (casa_artes_desenhar(&est, agora)) lv_obj_invalidate(s_gal_img);
}

static void galeria_atualizar_ui(void)
{
    if (!s_gal_painel) return;
    for (int a = 0; a < 2; a++) {
        bool sel = (a == s_gal_aba);
        lv_obj_set_style_border_color(s_gal_aba_btn[a], lv_color_hex(sel ? DES_AMBER : DES_OUTLINE), 0);
        lv_obj_set_style_border_width(s_gal_aba_btn[a], sel ? 2 : 1, 0);
        lv_obj_set_style_text_color(s_gal_aba_lbl[a], lv_color_hex(sel ? DES_PANEL_FG : COL_MUTED), 0);
    }
    for (int i = 0; i < HAB_N; i++) {
        lv_obj_set_hidden(s_gal_pil[i], s_gal_aba != 1);
        bool sel = (i == s_gal_agente);
        lv_obj_set_style_border_color(s_gal_pil[i], lv_color_hex(sel ? DES_AMBER : DES_OUTLINE), 0);
        lv_obj_set_style_border_width(s_gal_pil[i], sel ? 2 : 1, 0);
        lv_obj_set_style_text_color(s_gal_pil_lbl[i], lv_color_hex(sel ? DES_PANEL_FG : COL_MUTED), 0);
    }
    lv_obj_set_hidden(s_gal_dica, s_gal_aba != 0);

    char buf[72];
    if (s_gal_aba == 0) {
        snprintf(buf, sizeof buf, "Deslize o cenário · %d/%d", s_gal_tema + 1, CASA_TEMAS_N);
        lv_label_set_text(s_gal_dica, buf);
        lv_label_set_text(s_gal_nome, casa_artes_tema_nome(s_gal_tema));
    } else {
        int tot = casa_artes_atores_total();
        int idx = s_gal_mor[s_gal_agente];
        if (idx < 0 || idx >= tot) idx = 0;
        const char *nm = casa_artes_ator_nome(idx);
        const char *sd = casa_artes_ator_no_sd(idx) ? " (SD)" : "";
        snprintf(buf, sizeof buf, "%s%s · %d/%d", nm, sd, idx + 1, tot);
        lv_label_set_text(s_gal_nome, buf);
    }

    bool sujo = galeria_tem_alteracoes();
    lv_obj_set_style_border_color(s_gal_salvar_btn, lv_color_hex(sujo ? DES_AMBER : DES_OUTLINE), 0);
    lv_obj_set_style_text_color(s_gal_salvar_lbl, lv_color_hex(sujo ? DES_AMBER : COL_MUTED), 0);
    lv_label_set_text(s_gal_salvar_lbl, sujo ? "Salvar" : "Salvo");
    galeria_desenhar();
}

static void galeria_passo(int dir)
{
    if (s_gal_aba == 0) {
        s_gal_tema = ((s_gal_tema + dir) % CASA_TEMAS_N + CASA_TEMAS_N) % CASA_TEMAS_N;
    } else {
        int tot = casa_artes_atores_total();
        if (tot < 1) tot = 1;
        s_gal_mor[s_gal_agente] = ((s_gal_mor[s_gal_agente] + dir) % tot + tot) % tot;
    }
    audio_beep();
    galeria_atualizar_ui();
}

static void on_gal_aba(lv_event_t *e)
{
    s_gal_aba = (int)(intptr_t)lv_event_get_user_data(e);
    galeria_atualizar_ui();
}

static void on_gal_agente(lv_event_t *e)
{
    s_gal_agente = (int)(intptr_t)lv_event_get_user_data(e);
    s_gal_aba = 1;
    galeria_atualizar_ui();
}

static void on_gal_estacao_clique(lv_event_t *e)
{
    if (s_gal_dragged) return;
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i >= 0 && i < HAB_N) {
        s_gal_agente = i;
        s_gal_aba = 1;
        galeria_atualizar_ui();
    }
}

static void on_gal_passo(lv_event_t *e)
{
    int dir = (int)(intptr_t)lv_event_get_user_data(e);
    galeria_passo(dir);
}

static void on_gal_palco_touch(lv_event_t *e)
{
    lv_indev_t *indev = lv_indev_active();
    if (!indev) return;
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED) {
        lv_indev_get_point(indev, &s_gal_press);
        s_gal_dragged = false;
    } else if (code == LV_EVENT_PRESSING && !s_gal_dragged) {
        lv_point_t pt;
        lv_indev_get_point(indev, &pt);
        int dx = pt.x - s_gal_press.x;
        int dy = pt.y - s_gal_press.y;
        if (abs(dx) >= 48 && abs(dx) > abs(dy)) {
            s_gal_dragged = true;
            galeria_passo(dx < 0 ? 1 : -1);
        }
    }
}

static void on_gal_salvar(lv_event_t *e)
{
    (void)e;
    habitat_definir_tema(s_gal_tema);
    for (int i = 0; i < HAB_N; i++) {
        habitat_definir_morador(i, casa_artes_ator_id(s_gal_mor[i]));
    }
    audio_beep();
    galeria_atualizar_ui();
}

static void on_gal_voltar(lv_event_t *e)
{
    (void)e;
    casa_ui_galeria_fechar();
}

static void on_gal_timer(lv_timer_t *t)
{
    (void)t;
    galeria_desenhar();
}

static void galeria_voltar(void)
{
    casa_ui_galeria_fechar();
}

void casa_ui_galeria_abrir(void)
{
    casa_ui_galeria_fechar();
    casa_artes_recarregar_sd();

    s_gal_tema = habitat_obter_tema();
    for (int i = 0; i < HAB_N; i++) {
        char mid[24] = "";
        habitat_obter_morador(i, mid, sizeof mid);
        int idx = casa_artes_ator_por_id(mid);
        s_gal_mor[i] = idx >= 0 ? idx : i;
    }
    s_gal_aba = 0;
    s_gal_agente = 0;

    s_gal_painel = ui_panel_fullscreen(lv_layer_top());
    lv_obj_set_clickable(s_gal_painel, true);
    lv_obj_set_scrollable(s_gal_painel, false);
    s_gal_bloq = true;
    nav_block(true);
    s_gal_pushed = true;
    nav_push_back(galeria_voltar);

    static const char *const k_abas[2] = {"Habitat", "Habitantes"};
    for (int a = 0; a < 2; a++) {
        lv_obj_t *b = lv_obj_create(s_gal_painel);
        lv_obj_remove_style_all(b);
        lv_obj_set_size(b, 210, 40);
        lv_obj_set_pos(b, a ? 246 : 24, 12);
        lv_obj_set_scrollable(b, false);
        lv_obj_set_clickable(b, true);
        lv_obj_set_style_radius(b, 12, 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(DES_PANEL_BG), 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(b, 1, 0);
        lv_obj_add_event_cb(b, on_gal_aba, LV_EVENT_CLICKED, (void *)(intptr_t)a);
        s_gal_aba_lbl[a] = ui_label(b, &font_inter_20, DES_PANEL_FG, k_abas[a]);
        lv_obj_center(s_gal_aba_lbl[a]);
        s_gal_aba_btn[a] = b;
    }

    const lv_image_dsc_t *dsc = casa_artes_dsc();
    s_gal_img = lv_image_create(s_gal_painel);
    lv_obj_set_pos(s_gal_img, 0, 58);
    lv_obj_set_size(s_gal_img, CASA_FB_W, CASA_FB_H);
    if (dsc) lv_image_set_src(s_gal_img, dsc);
    lv_obj_set_clickable(s_gal_img, true);
    lv_obj_add_event_cb(s_gal_img, on_gal_palco_touch, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_gal_img, on_gal_palco_touch, LV_EVENT_PRESSING, NULL);

    for (int i = 0; i < HAB_N; i++) {
        lv_obj_t *hz = lv_obj_create(s_gal_painel);
        lv_obj_remove_style_all(hz);
        lv_obj_set_pos(hz, i * 160, 58 + 148);
        lv_obj_set_size(hz, 160, 140);
        lv_obj_set_clickable(hz, true);
        lv_obj_add_event_cb(hz, on_gal_palco_touch, LV_EVENT_PRESSED, NULL);
        lv_obj_add_event_cb(hz, on_gal_palco_touch, LV_EVENT_PRESSING, NULL);
        lv_obj_add_event_cb(hz, on_gal_estacao_clique, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }

    static const char *const k_curto[HAB_N] = {"Claude", "Codex", "Antigrav."};
    const int pw = 138, gap = 9;
    for (int i = 0; i < HAB_N; i++) {
        lv_obj_t *p = lv_obj_create(s_gal_painel);
        lv_obj_remove_style_all(p);
        lv_obj_set_size(p, pw, 30);
        lv_obj_set_pos(p, 24 + i * (pw + gap), 350);
        lv_obj_set_scrollable(p, false);
        lv_obj_set_clickable(p, true);
        lv_obj_set_style_radius(p, 10, 0);
        lv_obj_set_style_bg_color(p, lv_color_hex(DES_PANEL_BG), 0);
        lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(p, 1, 0);
        lv_obj_add_event_cb(p, on_gal_agente, LV_EVENT_CLICKED, (void *)(intptr_t)i);

        lv_obj_t *dot = lv_obj_create(p);
        lv_obj_remove_style_all(dot);
        lv_obj_set_size(dot, 8, 8);
        lv_obj_set_pos(dot, 10, 11);
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(dot, lv_color_hex(k_cor[i]), 0);
        lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
        lv_obj_set_clickable(dot, false);

        s_gal_pil_lbl[i] = ui_label(p, &font_inter_20, COL_MUTED, k_curto[i]);
        lv_obj_set_pos(s_gal_pil_lbl[i], 24, 3);
        lv_obj_set_clickable(s_gal_pil_lbl[i], false);
        s_gal_pil[i] = p;
    }

    s_gal_dica = ui_label(s_gal_painel, &font_inter_20, COL_MUTED, "");
    lv_obj_set_width(s_gal_dica, 432);
    lv_obj_set_style_text_align(s_gal_dica, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(s_gal_dica, 24, 353);

    lv_obj_t *b_prev = ui_button(s_gal_painel, 56, 40, 12, DES_PANEL_BG, DES_OUTLINE, 1,
                                 &font_inter_24, DES_PANEL_FG, "<", on_gal_passo, (void *)(intptr_t)-1);
    lv_obj_set_pos(b_prev, 24, 384);
    lv_obj_t *b_next = ui_button(s_gal_painel, 56, 40, 12, DES_PANEL_BG, DES_OUTLINE, 1,
                                 &font_inter_24, DES_PANEL_FG, ">", on_gal_passo, (void *)(intptr_t)1);
    lv_obj_set_pos(b_next, 400, 384);

    s_gal_nome = ui_label(s_gal_painel, &font_inter_20, DES_PANEL_FG, "");
    lv_obj_set_width(s_gal_nome, 304);
    lv_label_set_long_mode(s_gal_nome, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_align(s_gal_nome, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(s_gal_nome, 88, 392);

    lv_obj_t *b_voltar = ui_button(s_gal_painel, 148, 40, 12, DES_PANEL_BG, DES_OUTLINE, 1,
                                   &font_inter_20, COL_MUTED, "Voltar", on_gal_voltar, NULL);
    lv_obj_set_pos(b_voltar, 24, 430);

    s_gal_salvar_btn = ui_button(s_gal_painel, 272, 40, 12, DES_PANEL_BG, DES_OUTLINE, 1,
                                 &font_inter_20, COL_MUTED, "Salvo", on_gal_salvar, NULL);
    lv_obj_set_pos(s_gal_salvar_btn, 184, 430);
    s_gal_salvar_lbl = lv_obj_get_child(s_gal_salvar_btn, 0);

    s_gal_timer = lv_timer_create(on_gal_timer, 100, NULL);
    galeria_atualizar_ui();
}

void casa_ui_galeria_fechar(void)
{
    if (s_gal_timer) lv_timer_delete(s_gal_timer);
    s_gal_timer = NULL;
    if (s_gal_pushed) {
        s_gal_pushed = false;
        nav_pop_back(galeria_voltar);
    }
    if (s_gal_bloq) {
        s_gal_bloq = false;
        nav_block(false);
    }
    if (s_gal_painel) lv_obj_delete(s_gal_painel);
    s_gal_painel = s_gal_img = s_gal_dica = s_gal_nome = s_gal_salvar_btn = s_gal_salvar_lbl = NULL;
    memset(s_gal_aba_btn, 0, sizeof s_gal_aba_btn);
    memset(s_gal_aba_lbl, 0, sizeof s_gal_aba_lbl);
    memset(s_gal_pil, 0, sizeof s_gal_pil);
    memset(s_gal_pil_lbl, 0, sizeof s_gal_pil_lbl);
    s_quadro_estatico_ok = false;
    memset(&s_ultimo_est, 0, sizeof s_ultimo_est);
    s_ultimo_tick_ms = 0;
    casa_ui_tick();
}

bool casa_ui_galeria_aberta(void) { return s_gal_painel != NULL; }
