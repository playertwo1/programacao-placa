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
#include "habitat.h"
#include "casa_ui.h"
#include "nav.h"
#include "notif_ui.h"
#include "orbit.h"
#include "trabalho_ui.h"
#include "settings_ui.h"
#include "ui_state.h"

void firmware_app_main(void);  // app_main() do firmware, renomeado na compilação
extern int sim_botao_lateral, sim_botao_boot;
extern bool sim_pc_ligado;
extern int sim_orbit_envio_modo;
extern bool sim_orbit_falha_geracao;
void sim_fixtures_gravar_agenda(void);

static pthread_mutex_t s_lv_lock;
static lv_display_t *s_disp;
static lv_indev_t *s_mouse;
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
static unsigned s_orbit = 0;

// Fixtures do contrato orbit.summary (tools/fixtures/orbit_summary/). 0 = nunca recebeu.
static const char *const k_orbit_fixtures[] = {
    "completo", "espera", "dia-vazio", "espera-zero", "parcial-sem-radar", "saude-com-falha",
};

static bool orbit_carregar(const char *nome)
{
    char caminho[200], json[2048];
    snprintf(caminho, sizeof caminho, "../../tools/fixtures/orbit_summary/%s.json", nome);
    FILE *f = fopen(caminho, "rb");
    if (!f) { fprintf(stderr, "fixture não encontrada: %s\n", caminho); return false; }
    size_t n = fread(json, 1, sizeof json - 1, f);
    fclose(f);
    json[n] = 0;
    bool ok = orbit_injetar(json);
    fprintf(stderr, "Orbit: fixture %s %s\n", nome, ok ? "aceita" : "RECUSADA");
    return ok;
}

static void orbit_tarefas_carregar(const char *nome)
{
    char caminho[200], json[6200];
    snprintf(caminho, sizeof caminho, "../../tools/fixtures/orbit_tasks/%s.json", nome);
    FILE *f = fopen(caminho, "rb");
    if (!f) { fprintf(stderr, "fixture não encontrada: %s\n", caminho); return; }
    size_t n = fread(json, 1, sizeof json - 1, f);
    fclose(f);
    json[n] = 0;
    fprintf(stderr, "Orbit tarefas: %s %s\n", nome, orbit_tarefas_injetar(json) ? "aceita" : "RECUSADA");
}

// Última mensagem sem resposta (orbit.message v1): fixture sintética, sem dado de cliente real.
static void orbit_mensagem_carregar(const char *nome)
{
    char caminho[200], json[1700];
    snprintf(caminho, sizeof caminho, "../../tools/fixtures/orbit_message/%s.json", nome);
    FILE *f = fopen(caminho, "rb");
    if (!f) { printf("ERR fixture %s\n", caminho); fflush(stdout); return; }
    size_t n = fread(json, 1, sizeof json - 1, f);
    fclose(f);
    json[n] = 0;
    printf("%s orbit_msg %s\n", orbit_mensagem_injetar(json) ? "OK" : "ERR", nome);
    fflush(stdout);
}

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
    case SDLK_d: nav_goto(NAV_DESCANSO); break;
    case SDLK_u: nav_goto(NAV_USO); break;
    case SDLK_g: nav_goto(NAV_AGENTES); break;
    case SDLK_t: nav_goto(NAV_TAREFAS); break;
    case SDLK_l: nav_goto(NAV_ALARMES); break;
    case SDLK_c: nav_goto(NAV_AGENDA); break;
    case SDLK_s: settings_ui_open(); break;
    case SDLK_w:
        if (trabalho_ui_is_open()) trabalho_ui_close(); else trabalho_ui_open();
        break;
    case SDLK_LEFT: case SDLK_RIGHT: {
        static int pg;
        pg += e->key.keysym.sym == SDLK_RIGHT ? 1 : -1;
        if (pg < 0) pg = 0;
        if (pg > 5) pg = 5;
        trabalho_ui_ir(pg);
        break;
    }
    case SDLK_o:
        // cada toque troca a fixture: completo, dia vazio, parcial, com falha, e por fim "nunca recebeu"
        if (s_orbit < sizeof k_orbit_fixtures / sizeof k_orbit_fixtures[0]) orbit_carregar(k_orbit_fixtures[s_orbit++]);
        else { orbit_esquecer(); s_orbit = 0; fprintf(stderr, "Orbit: sem resumo (Indisponível)\n"); }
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

// Confere os leitores em C contra as fixtures dos contratos: as válidas entram, as inválidas são recusadas.
// tipo 0 = orbit.summary, 1 = orbit.tasks (v1/v2), 2 = orbit.message.
static bool orbit_aceita(int tipo, const char *json)
{
    if (tipo == 0) { orbit_resumo_t r; return orbit_ler(json, &r); }
    if (tipo == 1) {
        orbit_tarefas_t *t = orbit_tarefas_novo();
        bool ok = t && orbit_tarefas_ler(json, t);
        free(t);
        return ok;
    }
    orbit_mensagem_t m;
    return orbit_mensagem_ler(json, &m);
}

static int orbit_teste(void)
{
    static const struct { const char *pasta; int tipo; int valido; } pastas[] = {
        {"../../tools/fixtures/orbit_summary", 0, 1}, {"../../tools/fixtures/orbit_summary/invalidos", 0, 0},
        {"../../tools/fixtures/orbit_tasks", 1, 1}, {"../../tools/fixtures/orbit_tasks/invalidos", 1, 0},
        {"../../tools/fixtures/orbit_message", 2, 1}, {"../../tools/fixtures/orbit_message/invalidos", 2, 0}};
    int falhas = 0;
    for (unsigned v = 0; v < sizeof pastas / sizeof pastas[0]; v++) {
        char padrao[260];
        snprintf(padrao, sizeof padrao, "%s/*.json", pastas[v].pasta);
        WIN32_FIND_DATAA fd;
        HANDLE h = FindFirstFileA(padrao, &fd);
        if (h == INVALID_HANDLE_VALUE) { printf("ERR pasta %s\n", pastas[v].pasta); return 1; }
        do {
            char caminho[300], json[6300];
            snprintf(caminho, sizeof caminho, "%s/%s", pastas[v].pasta, fd.cFileName);
            FILE *f = fopen(caminho, "rb");
            if (!f) { falhas++; continue; }
            size_t n = fread(json, 1, sizeof json - 1, f);
            fclose(f);
            json[n] = 0;
            bool aceito = orbit_aceita(pastas[v].tipo, json);
            bool certo = pastas[v].valido ? aceito : !aceito;
            printf("%s %s %s/%s\n", certo ? "OK  " : "FALHA", pastas[v].valido ? "valido  " : "invalido",
                   pastas[v].tipo == 0 ? "summary" : pastas[v].tipo == 1 ? "tasks" : "message", fd.cFileName);
            falhas += !certo;
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    printf("%s\n", falhas ? "orbit_teste: FALHOU" : "orbit_teste: tudo certo");
    fflush(stdout);
    return falhas;
}

// Casa Viva: leitor do habitat.summary contra as fixtures e máquina de estados com um dia sintético.
static int habitat_teste(void)
{
    static const char *const pastas[2] = {"../../tools/fixtures/habitat_summary", "../../tools/fixtures/habitat_summary/invalidos"};
    int falhas = 0;
    for (int v = 0; v < 2; v++) {
        char padrao[260];
        snprintf(padrao, sizeof padrao, "%s/*.json", pastas[v]);
        WIN32_FIND_DATAA fd;
        HANDLE h = FindFirstFileA(padrao, &fd);
        if (h == INVALID_HANDLE_VALUE) { printf("ERR pasta %s\n", pastas[v]); return 1; }
        do {
            char caminho[300], json[2048];
            snprintf(caminho, sizeof caminho, "%s/%s", pastas[v], fd.cFileName);
            FILE *f = fopen(caminho, "rb");
            if (!f) { falhas++; continue; }
            size_t n = fread(json, 1, sizeof json - 1, f);
            fclose(f);
            json[n] = 0;
            hab_resumo_t r;
            bool aceito = habitat_ler(json, &r);
            bool certo = v == 0 ? aceito : !aceito;
            printf("%s %s %s\n", certo ? "OK  " : "FALHA", v == 0 ? "valido  " : "invalido", fd.cFileName);
            falhas += !certo;
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    // Máquina: casa -> saindo -> trabalhando -> comemorando -> voltando -> casa; ausente não muda nada.
    casa_morador_t m = {0};
    struct { int64_t t; int trab; casa_fase_t esperado; } passos[] = {
        {0, 0, CASA_EM_CASA}, {100, 1, CASA_SAINDO}, {1700, 1, CASA_TRABALHANDO}, {5000, HAB_AUSENTE, CASA_TRABALHANDO},
        {6000, 0, CASA_COMEMORANDO}, {9100, 0, CASA_VOLTANDO}, {10700, 0, CASA_EM_CASA}};
    for (unsigned i = 0; i < sizeof passos / sizeof passos[0]; i++) {
        casa_passo(&m, passos[i].trab, HAB_AUSENTE, passos[i].t);
        bool certo = m.fase == passos[i].esperado;
        printf("%s casa t=%lld fase=%d esperado=%d\n", certo ? "OK  " : "FALHA", (long long)passos[i].t, m.fase, passos[i].esperado);
        falhas += !certo;
    }
    casa_morador_t tres[HAB_N] = {{CASA_TRABALHANDO, 0, false}, {CASA_EM_CASA, 0, false}, {CASA_SAINDO, 0, false}};
    char nome[4];
    casa_cena_nome(casa_cena(tres), nome);
    bool certo = !strcmp(nome, "101");
    printf("%s cena %s (esperado 101)\n", certo ? "OK  " : "FALHA", nome);
    falhas += !certo;
    // Deduplicação de 60 s do histórico vindo do Habitat por provedor
    uint32_t ts0 = 1733160000u;
    bool d1 = hist_ag_registrar_habitat(0, ts0);
    bool d2 = !hist_ag_registrar_habitat(0, ts0 + 30);
    bool d3 = hist_ag_registrar_habitat(0, ts0 + 65);
    bool d4 = hist_ag_registrar_habitat(1, ts0 + 10);
    printf("%s dedup_60s (%d,%d,%d,%d)\n", (d1 && d2 && d3 && d4) ? "OK  " : "FALHA", d1, d2, d3, d4);
    falhas += !(d1 && d2 && d3 && d4);
    printf("%s\n", falhas ? "habitat_teste: FALHOU" : "habitat_teste: tudo certo");
    fflush(stdout);
    return falhas;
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
        } else if (!strncmp(l, "orbit_concluir ", 15)) {
            orbit_tarefa_concluir((uint32_t)atoi(l + 15));
        } else if (!strcmp(l, "habitat_teste")) {
            habitat_teste();
        } else if (!strncmp(l, "habitat ", 8)) {  // "habitat nome-da-fixture": injeta o resumo (sem .json)
            char caminho[300], json[2048], nm[100];
            snprintf(nm, sizeof nm, "%s", l + 8);
            nm[strcspn(nm, "\r\n")] = 0;
            snprintf(caminho, sizeof caminho, "../../tools/fixtures/habitat_summary/%s.json", nm);
            FILE *f = fopen(caminho, "rb");
            if (f) {
                size_t n = fread(json, 1, sizeof json - 1, f);
                fclose(f);
                json[n] = 0;
                // a hora do resumo vira "agora" para ele valer como atual
                time_t agora = time(NULL);
                struct tm g;
                gmtime_s(&g, &agora);
                char iso[24];
                strftime(iso, sizeof iso, "%Y-%m-%dT%H:%M:%SZ", &g);
                char *p = strstr(json, "2026-12-02T17:42:00Z");
                if (p) memcpy(p, iso, 20);
                printf("%s habitat %s\n", habitat_injetar(json) ? "OK" : "ERR", nm);
            } else printf("ERR fixture %s\n", nm);
            fflush(stdout);
        } else if (!strcmp(l, "casa")) {
            pthread_mutex_lock(&s_lv_lock);
            if (casa_ui_is_open()) casa_ui_close(); else casa_ui_open();
            pthread_mutex_unlock(&s_lv_lock);
        } else if (!strncmp(l, "casa_tocar ", 11)) {
            pthread_mutex_lock(&s_lv_lock);
            if (!strcmp(l + 11, "janela")) casa_ui_tocar_janela();
            else if (!strcmp(l + 11, "status")) settings_conexoes_open();
            else casa_ui_tocar_morador(atoi(l + 11));
            pthread_mutex_unlock(&s_lv_lock);
        } else if (!strncmp(l, "casa_tema ", 10)) {
            habitat_definir_tema(atoi(l + 10));
            pthread_mutex_lock(&s_lv_lock);
            casa_ui_tick();
            pthread_mutex_unlock(&s_lv_lock);
        } else if (!strcmp(l, "casa_bench")) {
            uint32_t fps10 = 0, diram = 0, psram = 0;
            pthread_mutex_lock(&s_lv_lock);
            casa_ui_medir_fps(&fps10, &diram, &psram);
            pthread_mutex_unlock(&s_lv_lock);
            printf("OK casa_bench fps=%u.%u diram_livre=%u psram_livre=%u\n",
                   (unsigned)(fps10 / 10), (unsigned)(fps10 % 10),
                   (unsigned)diram, (unsigned)psram);
            fflush(stdout);
        } else if (!strncmp(l, "orbit_msg ", 10)) {  // "orbit_msg nome-da-fixture": última mensagem sem resposta
            char nm[100];
            snprintf(nm, sizeof nm, "%s", l + 10);
            nm[strcspn(nm, "\r\n")] = 0;
            orbit_mensagem_carregar(nm);
        } else if (!strncmp(l, "orbit_tarefas ", 14)) {  // "orbit_tarefas nome-da-fixture": lista do Meu Dia
            char nm[100];
            snprintf(nm, sizeof nm, "%s", l + 14);
            nm[strcspn(nm, "\r\n")] = 0;
            orbit_tarefas_carregar(nm);
        } else if (!strncmp(l, "rolar ", 6)) {  // "rolar N": rola a lista (ou o texto aberto) N px para baixo (negativo sobe)
            pthread_mutex_lock(&s_lv_lock);
            trabalho_ui_rolar(atoi(l + 6));
            pthread_mutex_unlock(&s_lv_lock);
        } else if (!strncmp(l, "orbit_falha_envio ", 18)) {  // 0 = enviado, 1 = "Não enviado", 2 = "Envio incerto" (D74)
            sim_orbit_envio_modo = atoi(l + 18);
        } else if (!strcmp(l, "sha_teste")) {  // SHA-256 de "abc" = ba7816bf8f01cfea...
            char sh[17];
            orbit_resp_sha("abc", sh);
            printf("%s sha_teste %s\n", !strcmp(sh, "ba7816bf8f01cfea") ? "OK" : "ERR", sh);
            fflush(stdout);
        } else if (!strncmp(l, "orbit_falha_geracao ", 20)) {  // 1 = a IA falha ao gerar o rascunho
            sim_orbit_falha_geracao = atoi(l + 20) != 0;
        } else if (!strcmp(l, "orbit_teste")) {
            orbit_teste();
        } else if (!strcmp(l, "sair")) {
            exit(0);
        }
    }
    return NULL;
}

static uint32_t tick_ms(void) { return SDL_GetTicks(); }

int main(void)
{
    SetConsoleOutputCP(CP_UTF8);
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&s_lv_lock, &a);

    sim_fixtures_gravar_agenda();
    lv_init();
    lv_tick_set_cb(tick_ms);
    firmware_app_main();
    const char *ou = getenv("ORBIT_SIM_URL"), *ok_ = getenv("ORBIT_SIM_KEY");
    if (ou && ok_) orbit_definir_acesso(ou, ok_);  // Orbit de verdade
    else {
    orbit_carregar(k_orbit_fixtures[s_orbit++]);
    orbit_tarefas_carregar("completo");
    orbit_mensagem_carregar("ultima");
    orbit_definir_acesso("http://orbit-sim", "chave-sim");  // só para a resposta pela placa (ver sim_fixtures.c)
    }
    const char *hu = getenv("HABITAT_SIM_URL"), *hk = getenv("HABITAT_SIM_KEY");
    if (hu && hk) habitat_definir_acesso(hu, hk);
    hub_set_urls("http://pc-sim:8737/api/tokens", "http://pc-sim:8787", "http://relay-sim", "chave-sim");
    pthread_t th;
    pthread_create(&th, NULL, console_thread, NULL);
    pthread_detach(th);

    for (;;) {
        pthread_mutex_lock(&s_lv_lock);
        uint32_t espera = lv_timer_handler();
        pthread_mutex_unlock(&s_lv_lock);
        Sleep(espera > 15 ? 15 : (espera ? espera : 1));
    }
}
