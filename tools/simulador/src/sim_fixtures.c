// "PC de mentira": responde no lugar do Lumen e do Worker, com dados de teste que mudam com o relógio.
// O hub do firmware consulta estas rotas pelo mesmo caminho HTTP de sempre.
#include <direct.h>
#include <stdbool.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <windows.h>
#include "esp_http_client.h"
#ifndef CONFIG_APP_PROGRAMACAO
#include "orbit.h"
#endif
#include "http_util.h"

bool sim_pc_ligado = true;  // tecla K: desliga o "PC" (Lumen fora do ar)

static int tempo_s(void) { return (int)time(NULL); }

static char *copiar(const char *s) { return strdup(s); }

// Uso: porcentagens sobem devagar durante a execução; renovação em minutos.
static char *json_uso(void)
{
    int t = tempo_s() % 3600;
    int cl5 = 38 + t / 240, cx5 = 12 + t / 400;
    char b[1500];
    snprintf(b, sizeof b,
        "{\"claudeSessionPct\":%d,\"claudeSessionResetMin\":%d,\"claudeWeekPct\":63,\"claudeWeekResetMin\":3120,"
        "\"codexSessionPct\":%d,\"codexSessionResetMin\":212,\"codexWeekPct\":27,\"codexWeekResetMin\":6240,"
        "\"antigravitySessionPct\":55,\"antigravitySessionResetMin\":96,\"antigravityWeekPct\":34,\"antigravityWeekResetMin\":4800,"
        "\"claudeModelWeekPct\":71,\"claudeModelWeekResetMin\":3120,\"claudeModelWeekLabel\":\"Opus\","
        "\"claudeForecastState\":\"exhausts\",\"claudeForecastAt\":%d,\"claudeForecastOffsetMin\":-52,"
        "\"codexForecastState\":\"at_reset\",\"codexForecastPctAtReset\":58,\"codexForecastPaceFactor\":0.8}",
        cl5 > 99 ? 99 : cl5, 115 - t / 60 % 100, cx5 > 99 ? 99 : cx5, tempo_s() + 3600);
    return copiar(b);
}

// Agentes: 2 do Claude, 2 do Codex (um esperando), 1 do Antigravity.
static char *json_agentes(void)
{
    char b[2200];
    snprintf(b, sizeof b,
        "{\"v\":2,\"seq\":%d,\"agents\":{"
        "\"claude\":{\"active_count\":2,\"jobs\":["
        "{\"task_id\":\"c1\",\"state\":\"working\",\"project\":\"esp32-s3-amoled\",\"activity\":\"Editando hub.c\",\"model\":\"claude-opus-4\",\"effort\":\"alto\",\"updated_ms\":1200},"
        "{\"task_id\":\"c2\",\"state\":\"working\",\"project\":\"segundamente\",\"activity\":\"Lendo o roadmap\",\"model\":\"claude-sonnet-4\",\"effort\":\"medio\",\"updated_ms\":4000}]},"
        "\"codex\":{\"active_count\":2,\"jobs\":["
        "{\"task_id\":\"x1\",\"state\":\"working\",\"project\":\"coucou\",\"activity\":\"Rodando testes\",\"model\":\"gpt-6\",\"effort\":\"alto\",\"updated_ms\":2500},"
        "{\"task_id\":\"x2\",\"state\":\"waiting\",\"project\":\"orbit\",\"activity\":\"Esperando resposta\",\"model\":\"gpt-6\",\"effort\":\"medio\",\"updated_ms\":9000}]},"
        "\"antigravity\":{\"active_count\":1,\"jobs\":["
        "{\"task_id\":\"a1\",\"state\":\"working\",\"project\":\"lumen\",\"activity\":\"Compilando\",\"model\":\"gemini\",\"effort\":\"\",\"updated_ms\":3000}]}}}",
        tempo_s());
    return copiar(b);
}

// Histórico das últimas 20 semanas (7 dias cada), padrão pseudoaleatório fixo.
static void hist_provedor(char *o, size_t n, unsigned semente, int ritmo)
{
    size_t k = 0;
    k += snprintf(o + k, n - k, "{\"maxWeeks\":%d,\"maxDays\":%d,\"avgPeakPct\":%d,\"days\":[", 14, 31, 58);
    for (int i = 0; i < 140; i++) {
        semente = semente * 1103515245u + 12345u;
        int r = (int)((semente >> 16) % 100);
        int pico = r < ritmo ? 20 + (int)((semente >> 8) % 80) : -1;
        int ativ = pico < 0 ? 0 : (pico > 70 ? 2 : 1);
        k += snprintf(o + k, n - k, "%s[%d,%d]", i ? "," : "", pico, ativ);
    }
    snprintf(o + k, n - k, "]}");
}
static char *json_historico(void)
{
    static char c[4000], x[4000], b[8200];
    hist_provedor(c, sizeof c, 7, 80);
    hist_provedor(x, sizeof x, 99, 55);
    snprintf(b, sizeof b, "{\"v\":1,\"weeks\":20,\"codingStreakDays\":12,\"stale\":false,\"claude\":%s,\"codex\":%s}", c, x);
    return copiar(b);
}

static char *json_agenda_hub(void)
{
    return copiar("{\"events\":[{\"time\":\"09:30\",\"title\":\"Daily do time\"},{\"time\":\"11:00\",\"title\":\"Revisão do firmware\"},"
               "{\"time\":\"15:30\",\"title\":\"Reunião ESP32\"},{\"time\":\"18:00\",\"title\":\"Academia\"}]}");
}

static volatile LONG s_http_seq;

// Rotas /api/device/* do Orbit de verdade: usa o curl do MSYS2 (só no simulador).
static int http_real(const char *url, int post, const char *bearer, const char *body, char **out)
{
    char tmp_path[MAX_PATH] = "";
    char body_arg[MAX_PATH + 32] = "";
    if (body) {
        char tmp_dir[MAX_PATH];
        DWORD td = GetTempPathA(sizeof tmp_dir, tmp_dir);
        if (td == 0 || td >= sizeof tmp_dir) snprintf(tmp_dir, sizeof tmp_dir, ".");
        LONG seq = InterlockedIncrement(&s_http_seq);
        snprintf(tmp_path, sizeof tmp_path, "%sbento_http_%lu_%ld.json",
                 tmp_dir, (unsigned long)GetCurrentProcessId(), (long)seq);
        FILE *f = fopen(tmp_path, "wb");
        if (!f) return -1;
        size_t len = strlen(body);
        size_t wr = len ? fwrite(body, 1, len, f) : 0;
        fclose(f);
        if (wr != len) {
            DeleteFileA(tmp_path);
            return -1;
        }
        snprintf(body_arg, sizeof body_arg, "--data-binary \"@%s\"", tmp_path);
    }
    char cmd[1024];
    snprintf(cmd, sizeof cmd,
             "curl -s -m 4 -X %s -H \"Authorization: Bearer %s\" -H \"Content-Type: application/json\" %s -i \"%s\"",
             post ? "POST" : "GET", bearer ? bearer : "", body_arg, url);
    FILE *p = _popen(cmd, "r");
    if (!p) {
        if (tmp_path[0]) DeleteFileA(tmp_path);
        return -1;
    }
    char *buf = calloc(1, 8192);
    size_t n = buf ? fread(buf, 1, 8191, p) : 0;
    _pclose(p);
    if (tmp_path[0]) DeleteFileA(tmp_path);
    if (!buf) return -1;
    buf[n] = 0;
    int st = strncmp(buf, "HTTP/", 5) == 0 ? atoi(buf + 9) : -1;
    char *corpo = strstr(buf, "\n\n");  // _popen em modo texto troca CRLF por LF
    if (corpo) memmove(buf, corpo + 2, strlen(corpo + 2) + 1);
    if (out) *out = buf; else free(buf);
    return st > 0 ? st : -1;
}

// Orbit "de mentira" (http://orbit-sim) só para a resposta pela placa: gera o rascunho em ~4 s e cria o
// envio (D74). Nada sai da máquina. `orbit_falha_envio N`: 0 = enviado, 1 = "Não enviado", 2 = "Envio incerto".
// O envio leva ~3 s (dá tempo de ver "Enviando…") e só vale se o corpo traz o `job` e o `sha` do texto mostrado;
// qualquer outro corpo, ou chamada fora de /draft e /send, falha como o Orbit real (409/404).
int sim_orbit_envio_modo;
bool sim_orbit_falha_geracao;
static time_t s_sim_envio_t0;
static const char *SIM_RASCUNHO =
    "Olá, Maria! Tudo bem? Vou revisar o contrato com as cláusulas que você citou e envio ainda hoje, até o fim da tarde."
    "\n\n"
    "Se der, confirmo também o horário da reunião de amanhã com o time jurídico para alinharmos os pontos em aberto. "
    "Qualquer ajuste que você queira antes disso, é só me avisar por aqui."
    "\n\n"
    "Um abraço!";
static time_t s_sim_rascunho_t0;
static int orbit_sim(const char *url, int post, const char *body, char **out)
{
    if (post && strstr(url, "/api/device/review/")) {  // Revisar: aprovar/rejeitar/depois
        if (out) *out = copiar("{\"ok\":true}");
        return 200;
    }
    const char *r = strstr(url, "/api/device/messages/");
    if (!r) return 404;
    const char *resp = NULL;
    int st = 404;
    if (strstr(r, "/history")) {
        resp = "{\"schema\":1,\"ref\":\"0123456789abcdef\",\"name\":\"Maria Souza Exemplo\",\"items\":["
               "{\"from\":\"them\",\"time\":\"09:12\",\"text\":\"Bom dia! Tudo bem? Gostaria de revisar o contrato.\"},"
               "{\"from\":\"me\",\"time\":\"09:18\",\"text\":\"Bom dia, Maria! Claro, me mande os pontos que quer ajustar.\"},"
               "{\"from\":\"them\",\"time\":\"09:24\",\"text\":\"Oi, consegue me mandar o contrato hoje com a clausula nova?\"}"
               "]}";
        st = 200;
    } else if (strstr(r, "/draft")) {
        if (post) {
            s_sim_rascunho_t0 = time(NULL);
            resp = "{\"state\":\"running\",\"job\":\"0123456789abcdef\",\"name\":\"Maria Souza Exemplo\"}";
            st = 202;
        } else if (sim_orbit_falha_geracao) {
            resp = "{\"state\":\"failed\",\"job\":\"0123456789abcdef\",\"error\":\"ia\"}";
            st = 200;
        } else if (time(NULL) - s_sim_rascunho_t0 < 4) {
            resp = "{\"state\":\"running\",\"job\":\"0123456789abcdef\",\"name\":\"Maria Souza Exemplo\"}";
            st = 200;
        } else {
            resp = "{\"state\":\"ready\",\"job\":\"0123456789abcdef\",\"name\":\"Maria Souza Exemplo\",\"text\":"
                   "\"Olá, Maria! Tudo bem? Vou revisar o contrato com as cláusulas que você citou e envio ainda hoje, até o fim da tarde.\\n\\n"
                   "Se der, confirmo também o horário da reunião de amanhã com o time jurídico para alinharmos os pontos em aberto. "
                   "Qualquer ajuste que você queira antes disso, é só me avisar por aqui.\\n\\nUm abraço!\"}";
            st = 200;
        }
    } else if (strstr(r, "/send")) {
#ifndef CONFIG_APP_PROGRAMACAO
        char sha[17], esperado[80];
        orbit_resp_sha(SIM_RASCUNHO, sha);
        snprintf(esperado, sizeof esperado, "{\"job\":\"0123456789abcdef\",\"sha\":\"%s\"}", sha);
        if (!post || !body || strcmp(body, esperado) != 0) {
            resp = "{\"error\":\"Não enviado\",\"sent\":false,\"conflict\":true}";
            st = 409;
        } else {
            if (!s_sim_envio_t0) s_sim_envio_t0 = time(NULL);
            while (time(NULL) - s_sim_envio_t0 < 3) Sleep(100);
            s_sim_envio_t0 = 0;
            if (sim_orbit_envio_modo == 1) { resp = "{\"error\":\"Não enviado\",\"sent\":false}"; st = 502; }
            else if (sim_orbit_envio_modo == 2) {
                resp = "{\"ok\":false,\"sent\":false,\"uncertain\":true,\"state\":\"uncertain\",\"error\":\"Envio incerto\"}";
                st = 200;
            } else { resp = "{\"ok\":true,\"sent\":true,\"state\":\"sent\"}"; st = 200; }
        }
#else
        resp = "{\"error\":\"Indisponível\",\"sent\":false}";
        st = 404;
#endif
    }
    if (out && resp) *out = copiar(resp);
    return st;
}

int http_request_psram(const char *url, esp_http_client_method_t m, const char *bearer, const char *ctype,
                       const char *body, int body_len, int timeout_ms, char **out, size_t max)
{
    (void)ctype; (void)body_len; (void)timeout_ms; (void)max;
    if (out) *out = NULL;
    if (strstr(url, "//orbit-sim")) return orbit_sim(url, m == HTTP_METHOD_POST, body, out);
    if (strstr(url, "/api/device/")) return http_real(url, m == HTTP_METHOD_POST, bearer, body, out);
    if (!sim_pc_ligado) return -1;
    char *resp = NULL;
    if (strstr(url, "/v1/ping")) resp = copiar("{\"ok\":true,\"service\":\"lumen-sim\"}");
    else if (strstr(url, "/api/tokens") || strstr(url, "/v1/usage")) resp = json_uso();
    else if (strstr(url, "/api/agent-status")) resp = json_agentes();
    else if (strstr(url, "/api/max-tracker")) resp = json_historico();
    else if (strstr(url, "/v1/agenda")) resp = json_agenda_hub();
    if (!resp) return 404;
    if (out) *out = resp; else free(resp);
    return 200;
}

http_sess_t *http_sess_open(void) { return NULL; }
void http_sess_close(http_sess_t *sess) { (void)sess; }
int http_request_psram_ex(const char *url, esp_http_client_method_t m, const char *bearer, const char *ctype,
                          const char *body, int body_len, int timeout_ms, char **out, size_t max,
                          const char *if_none_match, char *out_etag, size_t out_etag_n,
                          http_sess_t *sess)
{
    (void)if_none_match; (void)sess;
    if (out_etag && out_etag_n) out_etag[0] = '\0';
    if (out) *out = NULL;
    return http_request_psram(url, m, bearer, ctype, body, body_len, timeout_ms, out, max);
}

// Calendário da tela Agenda: compromissos de hoje e dos próximos dias, relativos à hora atual.
void sim_fixtures_gravar_agenda(void)
{
    time_t agora = time(NULL);
    struct tm t;
    localtime_s(&t, &agora);
    t.tm_hour = 0; t.tm_min = 0; t.tm_sec = 0; t.tm_isdst = -1;
    long long dia0 = (long long)mktime(&t);
    static const struct { int dia, h, m, dur; const char *titulo, *cal, *desc; } ev[] = {
        {0, 9, 30, 30, "Daily do time", "trabalho", "Meet"},
        {0, 11, 0, 60, "Revisão do firmware", "trabalho", "Telas v2 do Bento"},
        {0, 15, 30, 90, "Reunião ESP32", "principal", ""},
        {0, 18, 0, 60, "Academia", "pessoal", ""},
        {1, 10, 0, 45, "Dentista", "pessoal", "Rua das Flores, 120"},
        {1, 14, 0, 60, "Planejamento da semana", "trabalho", ""},
        {2, 19, 30, 120, "Jantar com a família", "pessoal", ""},
        {4, 9, 0, 480, "Workshop de firmware", "trabalho", "Dia todo"},
    };
    FILE *f;
    _mkdir("sim-data");
    f = fopen("sim-data/agenda.json", "wb");
    if (!f) return;
    fprintf(f, "{\"prefs\":{\"def_cal\":\"principal\"},\"items\":[");
    for (unsigned i = 0; i < sizeof ev / sizeof ev[0]; i++) {
        long long st = dia0 + ev[i].dia * 86400LL + ev[i].h * 3600 + ev[i].m * 60;
        fprintf(f, "%s{\"u\":\"sim-%u\",\"t\":\"%s\",\"cal\":\"%s\",\"d\":\"%s\",\"st\":%lld,\"et\":%lld,\"lead\":15}",
                i ? "," : "", i, ev[i].titulo, ev[i].cal, ev[i].desc, st, st + ev[i].dur * 60LL);
    }
    fprintf(f, "],\"tomb\":[]}");
    fclose(f);
}
