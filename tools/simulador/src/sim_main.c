// Simulador do firmware: roda as telas reais (main.c, hub.c, nav.c...) numa janela SDL 480x480.
#define SDL_MAIN_HANDLED
#include <SDL2/SDL.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "lvgl.h"
#include "src/drivers/sdl/lv_sdl_mouse.h"
#include "src/drivers/sdl/lv_sdl_window.h"
#include "bsp/esp-bsp.h"
#include "alarms.h"
#include "harness.h"
#include "historico_agentes.h"
#include "hub.h"
#include "nav.h"
#include "notif_ui.h"
static inline bool trabalho_ui_is_open(void) { return false; }
static inline void trabalho_ui_open(void) {}
static inline void trabalho_ui_close(void) {}
static inline void trabalho_ui_ir(int p) { (void)p; }
static inline void trabalho_ui_teste(int p) { (void)p; }
#include "persist.h"
#include "settings_ui.h"
#include "troca.h"
#include "ui_common.h"
#include "ui_state.h"
#include "esp_ota_ops.h"
#include "nvs.h"

void firmware_app_main(void);  // app_main() do firmware, renomeado na compilação
extern int sim_botao_lateral, sim_botao_boot;
extern bool sim_pc_ligado;
extern int sim_orbit_envio_modo;
extern bool sim_orbit_falha_geracao;
void sim_fixtures_gravar_agenda(void);

static pthread_mutex_t s_lv_lock;
static lv_display_t *s_disp;
static lv_indev_t *s_mouse;
static volatile bool s_run_f1_f4_teste = false;
static volatile bool s_f1_f4_done = false;
static lv_indev_read_cb_t s_sdl_read;
static volatile bool s_vt_down;
static volatile int s_vt_x, s_vt_y, s_vt_rel;

static void sim_mouse_read(lv_indev_t *indev, lv_indev_data_t *data)
{
    if (s_vt_down) {
        data->point.x = s_vt_x;
        data->point.y = s_vt_y;
        data->state = LV_INDEV_STATE_PRESSED;
        return;
    }
    if (s_vt_rel > 0) {
        s_vt_rel--;
        data->point.x = s_vt_x;
        data->point.y = s_vt_y;
        data->state = LV_INDEV_STATE_RELEASED;
        return;
    }
    if (s_sdl_read) s_sdl_read(indev, data);
}

// ---- "BSP" ----
lv_display_t *bsp_display_start_with_config(const bsp_display_cfg_t *c)
{
    (void)c;
    s_disp = lv_sdl_window_create(BSP_LCD_H_RES, BSP_LCD_V_RES);
    lv_sdl_window_set_title(s_disp, "Bento — simulador do firmware");
    s_mouse = lv_sdl_mouse_create();
    s_sdl_read = lv_indev_get_read_cb(s_mouse);
    lv_indev_set_read_cb(s_mouse, sim_mouse_read);
    lv_indev_set_mode(s_mouse, LV_INDEV_MODE_TIMER);
    return s_disp;
}
lv_indev_t *bsp_display_get_input_dev(void) { return s_mouse; }
bool bsp_display_lock(int32_t t) { (void)t; pthread_mutex_lock(&s_lv_lock); return true; }
void bsp_display_unlock(void) { pthread_mutex_unlock(&s_lv_lock); }
esp_err_t esp_lv_adapter_lock(int32_t t) { return bsp_display_lock(t) ? ESP_OK : ESP_FAIL; }
void esp_lv_adapter_unlock(void) { bsp_display_unlock(); }
esp_err_t bsp_display_brightness_set(int p) { (void)p; return ESP_OK; }
void bsp_display_rotation_set(bsp_display_rotation_t r) { (void)r; }
i2c_master_bus_handle_t bsp_i2c_get_handle(void) { return NULL; }

// ---- atalhos de teclado (substituem os comandos do harness USB) ----
static unsigned s_agentes = 0;
static unsigned s_needs = 0;

static void ajuda(void)
{
    fprintf(stderr,
        "\nSimulador do firmware — atalhos\n"
        "  Páginas:  D descanso · U uso · G agentes · T tarefas · L alarmes · C agenda · S ajustes\n"
        "  Rosto:    1 repouso · 2 ouvindo · 3 pensando · 4 falando · 5 tarefa anotada · 6 lembrete · 0 normal\n"
        "  Agentes:  A alterna 0–3 agentes trabalhando · N pedido do agente (NEEDS YOU) · H histórico · R ritmo do uso\n"
        "  Orbit:    W abre/fecha a tela Trabalho · O troca a fixture do resumo\n"
        "  PC:       K liga/desliga o PC de mentira (Lumen: uso, agentes, histórico, agenda)\n"
        "  Outros:   P notificação · B botão lateral (segura) · F1 ajuda · Esc sai\n"
        "  Mouse:    clique e arraste = toque e deslize\n\n");
}

static int tecla_impl(SDL_Event *e);
static int tecla(void *u, SDL_Event *e)
{
    (void)u;
    pthread_mutex_lock(&s_lv_lock);
    int r = tecla_impl(e);
    pthread_mutex_unlock(&s_lv_lock);
    return r;
}

static int tecla_impl(SDL_Event *e)
{
    if (e->type == SDL_KEYUP && e->key.keysym.sym == SDLK_v) { sim_botao_boot = 1; return 0; }
    if (e->type == SDL_KEYUP && e->key.keysym.sym == SDLK_b) { sim_botao_lateral = 1; return 0; }
    if (e->type != SDL_KEYDOWN || e->key.repeat) return 0;
    switch (e->key.keysym.sym) {
    case SDLK_d: ui_close_all_overlays(); nav_goto(NAV_DESCANSO); break;
    case SDLK_u: nav_goto(NAV_USO); break;
    case SDLK_g: nav_goto(NAV_AGENTES); break;
    case SDLK_t: break;
    case SDLK_l: break;
    case SDLK_c: break;
    case SDLK_s: settings_ui_open(); break;
    case SDLK_w:
        if (trabalho_ui_is_open()) trabalho_ui_close(); else trabalho_ui_open();
        break;
    case SDLK_LEFT: case SDLK_RIGHT: {
        static int pg;
        pg += e->key.keysym.sym == SDLK_RIGHT ? 1 : -1;
        if (pg < 0) pg = 0;
        if (pg > 6) pg = 6;
        trabalho_ui_ir(pg);
        break;
    }
    case SDLK_o:
        break;
    case SDLK_1: ui_set_preview(UI_PREVIEW_IDLE); break;
    case SDLK_2: ui_set_preview(UI_PREVIEW_LISTENING); break;
    case SDLK_3: ui_set_preview(UI_PREVIEW_THINKING); break;
    case SDLK_4: ui_set_preview(UI_PREVIEW_SPEAKING); break;
    case SDLK_5: ui_set_preview(UI_PREVIEW_TASK_ADDED); break;
    case SDLK_6: ui_set_preview(UI_PREVIEW_REMINDER); break;
    case SDLK_0: ui_set_preview(UI_PREVIEW_NONE); break;
    case SDLK_a: s_agentes = (s_agentes + 1) % 4; hub_preview_agentes(s_agentes); break;
    case SDLK_n: s_needs = (s_needs + 1) % 4; hub_needs_you_preview(s_needs); break;
    case SDLK_h: hist_ag_previa(); break;
    case SDLK_r: hub_usage_ui_preview_ritmo(); break;
    case SDLK_p: notif_ui_set_preview(); break;
    case SDLK_b: sim_botao_lateral = 0; break;
    case SDLK_v: sim_botao_boot = 0; break;
    case SDLK_k:
        sim_pc_ligado = !sim_pc_ligado;
        fprintf(stderr, "PC (Lumen) %s\n", sim_pc_ligado ? "ligado" : "desligado");
        break;
    case SDLK_F1: ajuda(); break;
    case SDLK_ESCAPE: exit(0);
    default: break;
    }
    return 0;
}

void harness_start(lv_display_t *disp)
{
    (void)disp;
    SDL_AddEventWatch(tecla, NULL);
    ajuda();
}

// Grava a tela atual (480x480) em BMP 24 bits. Chamar com a trava do LVGL.
static bool salvar_bmp(const char *caminho)
{
    lv_draw_buf_t *buf = lv_display_get_buf_active(s_disp);
    if (!buf) return false;
    const int w = BSP_LCD_H_RES, h = BSP_LCD_V_RES;
    const uint32_t stride = buf->header.stride;
    FILE *f = fopen(caminho, "wb");
    if (!f) return false;
    uint32_t linha = (uint32_t)w * 3, pad = (4 - linha % 4) % 4, tam = 54 + (linha + pad) * (uint32_t)h;
    uint8_t cab[54] = {'B', 'M'};
    *(uint32_t *)(cab + 2) = tam; *(uint32_t *)(cab + 10) = 54; *(uint32_t *)(cab + 14) = 40;
    *(int32_t *)(cab + 18) = w; *(int32_t *)(cab + 22) = h; *(uint16_t *)(cab + 26) = 1; *(uint16_t *)(cab + 28) = 24;
    fwrite(cab, 1, 54, f);
    uint8_t *linha_bmp = calloc(1, linha + pad);
    for (int y = h - 1; y >= 0; y--) {
        const uint16_t *src = (const uint16_t *)((const uint8_t *)buf->data + (uint32_t)y * stride);
        for (int x = 0; x < w; x++) {
            uint16_t c = src[x];
            linha_bmp[x * 3 + 0] = (uint8_t)((c & 31) * 255 / 31);
            linha_bmp[x * 3 + 1] = (uint8_t)(((c >> 5) & 63) * 255 / 63);
            linha_bmp[x * 3 + 2] = (uint8_t)(((c >> 11) & 31) * 255 / 31);
        }
        fwrite(linha_bmp, 1, linha + pad, f);
    }
    free(linha_bmp);
    fclose(f);
    return true;
}

// Linhas na entrada padrão: "tecla X", "snap arquivo.bmp", "esperar ms", "sair".
static void *console_thread(void *arg)
{
    (void)arg;
    char l[300];
    while (fgets(l, sizeof l, stdin)) {
        for (size_t n = strlen(l); n && (l[n - 1] == 13 || l[n - 1] == 10); ) l[--n] = 0;
        if (!strncmp(l, "tecla ", 6)) {
            SDL_Keycode k = SDL_GetKeyFromName(l + 6);
            SDL_Event e;
            memset(&e, 0, sizeof e);  // {0} só zera o 1º membro da união: o resto (key.repeat) vinha com lixo da pilha
            e.type = SDL_KEYDOWN; e.key.keysym.sym = k; e.key.state = SDL_PRESSED;
            SDL_PushEvent(&e);
            e.type = SDL_KEYUP; e.key.state = SDL_RELEASED;
            SDL_PushEvent(&e);
        } else if (!strncmp(l, "botao ", 6)) {  // "botao boot" ou "botao lateral": aperta por 100 ms
            int *b = !strcmp(l + 6, "boot") ? &sim_botao_boot : &sim_botao_lateral;
            *b = 0; Sleep(100); *b = 1;
        } else if (!strncmp(l, "snap ", 5)) {
            pthread_mutex_lock(&s_lv_lock);
            bool ok = salvar_bmp(l + 5);
            pthread_mutex_unlock(&s_lv_lock);
            printf("%s %s\n", ok ? "OK snap" : "ERR snap", l + 5);
            fflush(stdout);
        } else if (!strncmp(l, "esperar ", 8)) {
            Sleep((DWORD)atoi(l + 8));
        } else if (!strncmp(l, "ui_teste ", 9)) {
            pthread_mutex_lock(&s_lv_lock);
            trabalho_ui_teste(atoi(l + 9));
            pthread_mutex_unlock(&s_lv_lock);
        } else if (!strncmp(l, "alarme ", 7)) {  // "alarme HH MM rótulo": cria alarme diário
            int h = 0, m = 0, off = 0;
            if (sscanf(l + 7, "%d %d %n", &h, &m, &off) >= 2) {
                char rot[64];
                snprintf(rot, sizeof rot, "%s", l + 7 + off);
                rot[strcspn(rot, "\r\n")] = 0;
                pthread_mutex_lock(&s_lv_lock);
                alarms_add(h, m, 0x7F, rot);
                pthread_mutex_unlock(&s_lv_lock);
            }
        } else if (!strncmp(l, "toque ", 6)) {  // "toque X Y": toque virtual na tela LVGL
            int x = 0, y = 0;
            sscanf(l + 6, "%d %d", &x, &y);
            s_vt_x = x; s_vt_y = y; s_vt_down = true;
            Sleep(90);
            s_vt_rel = 2; s_vt_down = false;
            Sleep(60);
        } else if (!strncmp(l, "arrastar ", 9)) {  // "arrastar X1 Y1 X2 Y2"
            int x1 = 0, y1 = 0, x2 = 0, y2 = 0;
            if (sscanf(l + 9, "%d %d %d %d", &x1, &y1, &x2, &y2) == 4) {
                for (int i = 0; i <= 8; i++) {
                    s_vt_x = x1 + ((x2 - x1) * i) / 8;
                    s_vt_y = y1 + ((y2 - y1) * i) / 8;
                    s_vt_down = true;
                    Sleep(25);
                }
                s_vt_rel = 2; s_vt_down = false;
                Sleep(60);
            }
        } else if (!strcmp(l, "f1_f4_teste")) {
            s_f1_f4_done = false;
            s_run_f1_f4_teste = true;
            while (!s_f1_f4_done) Sleep(5);
        } else if (!strcmp(l, "sair")) {
            exit(0);
        }
    }
    return NULL;
}

static uint32_t tick_ms(void) { return SDL_GetTicks(); }

static void executar_f1_f4_teste(void)
{
    int falhas = 0;
    // F1.1: configuracoes NVS com versao maior ficam somente leitura.
    settings_set_charger_pos(SETTINGS_CHARGER_LEFT);
    nvs_handle_t nh;
    int32_t v_lido = -1;
    if (nvs_open("ui", NVS_READWRITE, &nh) == ESP_OK) {
        nvs_get_i32(nh, "charger_pos", &v_lido);
        nvs_set_i32(nh, "cfg_v", PERSIST_FORMATO + 1);
        nvs_commit(nh);
        nvs_close(nh);
    }
    persist_ui_nvs_init();
    if (persist_ui_pode_gravar() || v_lido != (int32_t)SETTINGS_CHARGER_LEFT) falhas++;
    settings_set_charger_pos(SETTINGS_CHARGER_BOTTOM);
    int32_t v_apos = -1;
    if (nvs_open("ui", NVS_READWRITE, &nh) == ESP_OK) {
        nvs_get_i32(nh, "charger_pos", &v_apos);
        nvs_set_i32(nh, "cfg_v", PERSIST_FORMATO);
        nvs_commit(nh);
        nvs_close(nh);
    }
    if (v_apos != (int32_t)SETTINGS_CHARGER_LEFT) falhas++;
    persist_ui_nvs_init();
    settings_set_charger_pos(SETTINGS_CHARGER_RIGHT);
    printf("%s F1.1 nvs cfg_v\n", falhas ? "FAIL" : "OK  ");

    // F4.2: valida slot, produto inesperado, slot ausente e alarme em 2 min (D11).
    sim_ota_reset();
    sim_ota_set_modo(1);
    troca_info_t ti = {0};
    troca_consultar(&ti);
    if (ti.disponivel || ti.estado != TROCA_IMAGEM_INVALIDA) falhas++;
    char mot[80] = "";
    if (troca_executar(mot, sizeof mot) != TROCA_IMAGEM_INVALIDA || sim_ota_reinicios() != 0) falhas++;

    sim_ota_set_modo(2);
    troca_consultar(&ti);
    if (ti.disponivel || ti.estado != TROCA_PRODUTO_INESPERADO) falhas++;

    sim_ota_set_modo(3);
    troca_consultar(&ti);
    if (ti.disponivel || ti.estado != TROCA_SLOT_AUSENTE) falhas++;

    sim_ota_set_modo(0);
    time_t alvo_t = time(NULL) + 65;
    struct tm alvo_tm;
    localtime_r(&alvo_t, &alvo_tm);
    alarms_add(alvo_tm.tm_hour, alvo_tm.tm_min, 0, "f4_teste_2m");
    troca_consultar(&ti);
    if (ti.disponivel || ti.estado != TROCA_ALARME_EM_BREVE) falhas++;
    alarms_remove_match("f4_teste_2m");

    // F4.3 + F4.4: troca valida (inclui ota_2 Pokemon) e autoteste de boot (confirmacao e rollback).
    troca_consultar_alvo(TROCA_ALVO_POKEMON, &ti);
    if (!ti.disponivel || ti.estado != TROCA_OK) falhas++;
    if (troca_executar_alvo(TROCA_ALVO_POKEMON, mot, sizeof mot) != TROCA_OK ||
        sim_ota_boot_subtipo() != ESP_PARTITION_SUBTYPE_APP_OTA_2) falhas++;
    sim_ota_reset();
    sim_ota_set_modo(0);
    troca_consultar(&ti);
    if (!ti.disponivel || ti.estado != TROCA_OK) falhas++;
    if (troca_executar(mot, sizeof mot) != TROCA_OK || sim_ota_reinicios() != 1) falhas++;
    persist_init();
    sim_ota_set_modo(4);
    bool pend = false;
    if (!troca_autoteste_boot(true, &pend) || !pend || sim_ota_validados() != 1) falhas++;
    if (troca_autoteste_boot(false, &pend) || !pend || sim_ota_rollbacks() != 1) falhas++;
    sim_ota_reset();
    printf("%s F4 troca_autoteste\n", falhas ? "FAIL" : "OK  ");
    printf("%s\n", falhas ? "f1_f4_teste: FALHOU" : "f1_f4_teste: tudo certo");
    fflush(stdout);
}

int main(void)
{
    SetConsoleOutputCP(CP_UTF8);
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&s_lv_lock, &a);

    sim_fixtures_gravar_agenda();
    if (getenv("SIM_SEM_USO")) sim_pc_ligado = false;
    lv_init();
    lv_tick_set_cb(tick_ms);
    firmware_app_main();
    if (!getenv("SIM_SEM_USO")) {
        hub_set_urls("http://pc-sim:8737/api/tokens", "http://pc-sim:8787", "http://relay-sim", "chave-sim");
    }
    pthread_t th;
    pthread_create(&th, NULL, console_thread, NULL);
    pthread_detach(th);

    for (;;) {
        pthread_mutex_lock(&s_lv_lock);
        if (s_run_f1_f4_teste) {
            s_run_f1_f4_teste = false;
            executar_f1_f4_teste();
            s_f1_f4_done = true;
        }
        uint32_t espera = lv_timer_handler();
        pthread_mutex_unlock(&s_lv_lock);
        Sleep(espera > 15 ? 15 : (espera ? espera : 1));
    }
}
