#include "ai.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "alarms.h"
#include "cJSON.h"
#include "esp_attr.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "extras.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "hub.h"
#include "memory.h"
#include "mochi_ui.h"
#include "nvs.h"
#include "sdkconfig.h"
#include "sdcard_store.h"
#include "tasks_ui.h"
#include "weather.h"

// Mesmo login que a Segunda Mente usa (cliente do Codex). Portas não oficiais (D14).
#define CLIENT_ID      "app_EMoamEEZ73f0CkXaXp7hrann"
#define TOKEN_URL      "https://auth.openai.com/oauth/token"
#define TRANSCRIBE_URL "https://chatgpt.com/backend-api/transcribe"
#define RESPONSES_URL  "https://chatgpt.com/backend-api/codex/responses"
#define USER_AGENT     "esp32-assistente/0.1"
#define HAVE_TOKEN     (sizeof(CONFIG_CHATGPT_REFRESH_TOKEN) > 1)

#define TOKEN_MAX  4096
#define HEARD_MAX  512
#define ANSWER_MAX 2048
#define SSE_LINE_MAX   (32 * 1024)

static const char *TAG = "ai";

static SemaphoreHandle_t s_lock;
static TaskHandle_t s_task;
static volatile ai_state_t s_state = AI_OFF;
static volatile int64_t s_ask_t0_us;
static volatile int s_speech_ms;
static volatile bool s_mem_busy = false;
static volatile bool s_req_pending = false;
static EXT_RAM_BSS_ATTR char s_heard[HEARD_MAX], s_answer[ANSWER_MAX], s_added_task[96];
static EXT_RAM_BSS_ATTR ai_timing_t s_timings[16];
static int s_timing_total = 0;

static uint8_t *s_wav;  // PSRAM: cabeçalho WAV + PCM
static int s_wav_len;

static char *s_access, *s_refresh;  // PSRAM
static int64_t s_access_exp;        // segundos desde 1970; 0 = desconhecido

// ---------- textos compartilhados com a tela ----------

static void set_state(ai_state_t st) { s_state = st; }

static void set_heard(const char *t)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(s_heard, t, sizeof(s_heard));
    xSemaphoreGive(s_lock);
}

static void set_answer(const char *t)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(s_answer, t, sizeof(s_answer));
    xSemaphoreGive(s_lock);
}

static void append_answer(const char *t)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcat(s_answer, t, sizeof(s_answer));
    xSemaphoreGive(s_lock);
}

static void fail(const char *msg)
{
    ESP_LOGW(TAG, "%s", msg);
    set_answer(msg);
    set_state(AI_ERROR);
}

void ai_texts(char *heard, size_t hl, char *answer, size_t al)
{
    if (!s_lock) {
        heard[0] = answer[0] = '\0';
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(heard, s_heard, hl);
    strlcpy(answer, s_answer, al);
    xSemaphoreGive(s_lock);
}

ai_state_t ai_state(void) { return s_state; }

int ai_timings_get(ai_timing_t *out, int max_out)
{
    if (!out || max_out <= 0 || !s_lock) return 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int avail = s_timing_total < 16 ? s_timing_total : 16;
    int n = avail < max_out ? avail : max_out;
    int start = s_timing_total - n;
    for (int i = 0; i < n; i++) {
        out[i] = s_timings[(start + i) % 16];
    }
    xSemaphoreGive(s_lock);
    return n;
}

bool ai_last_added_task(char *out_title, size_t len)
{
    if (!out_title || len == 0 || !s_lock) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(out_title, s_added_task, len);
    xSemaphoreGive(s_lock);
    return out_title[0] != '\0';
}

bool ai_memory_busy(void) { return s_mem_busy; }

// ---------- tokens na NVS ----------
// "seed" guarda o token que veio do menuconfig. Se mudar (login novo), recomeça dele;
// se for o mesmo, usa o token renovado que a placa já guardou.

static bool nvs_get_str_buf(nvs_handle_t h, const char *key, char *buf, size_t len)
{
    size_t n = len;
    return nvs_get_str(h, key, buf, &n) == ESP_OK;
}

static void tokens_load(void)
{
    nvs_handle_t h;
    s_access[0] = s_refresh[0] = '\0';
    s_access_exp = 0;
    if (nvs_open("chatgpt", NVS_READWRITE, &h) != ESP_OK) {
        strlcpy(s_refresh, CONFIG_CHATGPT_REFRESH_TOKEN, TOKEN_MAX);
        return;
    }
    char *seed = heap_caps_calloc(1, TOKEN_MAX, MALLOC_CAP_SPIRAM);
    bool same = seed && nvs_get_str_buf(h, "seed", seed, TOKEN_MAX) &&
                strcmp(seed, CONFIG_CHATGPT_REFRESH_TOKEN) == 0;
    if (same && nvs_get_str_buf(h, "refresh", s_refresh, TOKEN_MAX)) {
        nvs_get_str_buf(h, "access", s_access, TOKEN_MAX);
        nvs_get_i64(h, "exp", &s_access_exp);
        ESP_LOGI(TAG, "token renovado lido da NVS");
    } else {
        strlcpy(s_refresh, CONFIG_CHATGPT_REFRESH_TOKEN, TOKEN_MAX);
        nvs_erase_all(h);
        nvs_set_str(h, "seed", CONFIG_CHATGPT_REFRESH_TOKEN);
        nvs_set_str(h, "refresh", s_refresh);
        nvs_commit(h);
        ESP_LOGI(TAG, "login novo do menuconfig");
    }
    free(seed);
    nvs_close(h);
}

static void tokens_save(void)
{
    nvs_handle_t h;
    if (nvs_open("chatgpt", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_str(h, "refresh", s_refresh);
    nvs_set_str(h, "access", s_access);
    nvs_set_i64(h, "exp", s_access_exp);
    nvs_commit(h);
    nvs_close(h);
}

// ---------- HTTP ----------

static esp_http_client_handle_t client_for(const char *url, int timeout_ms)
{
    esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = timeout_ms,
        .buffer_size = 4096,
        .buffer_size_tx = 4096,  // o cabeçalho Authorization tem ~1,9 KB
        .user_agent = USER_AGENT,
        .keep_alive_enable = false,
    };
    return esp_http_client_init(&cfg);
}

static void add_chatgpt_headers(esp_http_client_handle_t c)
{
    char *auth = heap_caps_malloc(TOKEN_MAX + 16, MALLOC_CAP_SPIRAM);
    snprintf(auth, TOKEN_MAX + 16, "Bearer %s", s_access);
    esp_http_client_set_header(c, "Authorization", auth);
    free(auth);  // set_header copia
    esp_http_client_set_header(c, "ChatGPT-Account-Id", CONFIG_CHATGPT_ACCOUNT_ID);
    esp_http_client_set_header(c, "originator", "codex_cli_rs");
}

// Lê a resposta inteira (até max-1 bytes) num buffer novo em PSRAM. Devolve o status HTTP ou -1.
static int read_all(esp_http_client_handle_t c, char **out, int max)
{
    *out = NULL;
    if (esp_http_client_fetch_headers(c) < 0) return -1;
    int status = esp_http_client_get_status_code(c);
    char *buf = heap_caps_malloc(max, MALLOC_CAP_SPIRAM);
    if (!buf) return -1;
    int len = 0, n;
    while (len < max - 1 && (n = esp_http_client_read(c, buf + len, max - 1 - len)) > 0) {
        len += n;
    }
    buf[len] = '\0';
    *out = buf;
    return status;
}

// ---------- renovação do token ----------

static bool token_refresh(void)
{
    cJSON *req = cJSON_CreateObject();
    cJSON_AddStringToObject(req, "client_id", CLIENT_ID);
    cJSON_AddStringToObject(req, "grant_type", "refresh_token");
    cJSON_AddStringToObject(req, "refresh_token", s_refresh);
    cJSON_AddStringToObject(req, "scope", "openid profile email");
    char *body = cJSON_PrintUnformatted(req);
    cJSON_Delete(req);

    esp_http_client_handle_t c = client_for(TOKEN_URL, 15000);
    esp_http_client_set_header(c, "Content-Type", "application/json");
    int status = -1;
    char *resp = NULL;
    if (esp_http_client_open(c, strlen(body)) == ESP_OK &&
        esp_http_client_write(c, body, strlen(body)) == (int)strlen(body)) {
        status = read_all(c, &resp, 16 * 1024);
    }
    esp_http_client_cleanup(c);
    free(body);

    bool ok = false;
    if (status == 200 && resp) {
        cJSON *j = cJSON_Parse(resp);
        const char *acc = cJSON_GetStringValue(cJSON_GetObjectItem(j, "access_token"));
        const char *ref = cJSON_GetStringValue(cJSON_GetObjectItem(j, "refresh_token"));
        cJSON *exp = cJSON_GetObjectItem(j, "expires_in");
        if (acc) {
            strlcpy(s_access, acc, TOKEN_MAX);
            if (ref) strlcpy(s_refresh, ref, TOKEN_MAX);
            int64_t now = time(NULL);
            s_access_exp = (now > 1700000000 && cJSON_IsNumber(exp)) ? now + (int64_t)exp->valuedouble : 0;
            tokens_save();
            ok = true;
            ESP_LOGI(TAG, "token renovado (novo token de renovação: %s)", ref ? "sim" : "não");
        }
        cJSON_Delete(j);
    } else {
        ESP_LOGW(TAG, "renovação do token falhou: HTTP %d", status);
    }
    free(resp);
    return ok;
}

static bool token_ensure(void)
{
    int64_t now = time(NULL);
    bool expired = s_access_exp && now > 1700000000 && now > s_access_exp - 300;
    if (s_access[0] && !expired) return true;
    return token_refresh();
}

// ---------- fala -> texto ----------

static void wav_header(uint8_t *h, int samples, int rate)
{
    int data = samples * 2;
    memcpy(h, "RIFF", 4);
    *(uint32_t *)(h + 4) = 36 + data;
    memcpy(h + 8, "WAVEfmt ", 8);
    *(uint32_t *)(h + 16) = 16;
    *(uint16_t *)(h + 20) = 1;  // PCM
    *(uint16_t *)(h + 22) = 1;  // mono
    *(uint32_t *)(h + 24) = rate;
    *(uint32_t *)(h + 28) = rate * 2;
    *(uint16_t *)(h + 32) = 2;
    *(uint16_t *)(h + 34) = 16;
    memcpy(h + 36, "data", 4);
    *(uint32_t *)(h + 40) = data;
}

#define BOUNDARY "----esp32assistenteboundary"

// Devolve o status HTTP (200 = ok) e grava o texto em s_heard.
static int transcribe(void)
{
    static const char pre[] = "--" BOUNDARY "\r\n"
                              "Content-Disposition: form-data; name=\"file\"; filename=\"audio.wav\"\r\n"
                              "Content-Type: audio/wav\r\n\r\n";
    static const char post[] = "\r\n--" BOUNDARY "--\r\n";
    int total = (sizeof(pre) - 1) + s_wav_len + (sizeof(post) - 1);

    esp_http_client_handle_t c = client_for(TRANSCRIBE_URL, 30000);
    add_chatgpt_headers(c);
    esp_http_client_set_header(c, "Content-Type", "multipart/form-data; boundary=" BOUNDARY);
    int status = -1;
    char *resp = NULL;
    if (esp_http_client_open(c, total) == ESP_OK) {
        bool ok = esp_http_client_write(c, pre, sizeof(pre) - 1) == (int)(sizeof(pre) - 1);
        for (int off = 0; ok && off < s_wav_len;) {
            int n = s_wav_len - off > 4096 ? 4096 : s_wav_len - off;
            int w = esp_http_client_write(c, (const char *)s_wav + off, n);
            if (w <= 0) ok = false;
            else off += w;
        }
        ok = ok && esp_http_client_write(c, post, sizeof(post) - 1) == (int)(sizeof(post) - 1);
        if (ok) status = read_all(c, &resp, 8 * 1024);
    }
    esp_http_client_cleanup(c);

    if (status == 200 && resp) {
        cJSON *j = cJSON_Parse(resp);
        const char *text = cJSON_GetStringValue(cJSON_GetObjectItem(j, "text"));
        set_heard(text ? text : "");
        cJSON_Delete(j);
    }
    free(resp);
    return status;
}

// ---------- texto -> resposta (SSE) ----------

static char *build_instructions(bool with_tools)
{
    char when[96] = "";
    time_t now = time(NULL);
    if (now > 1700000000) {
        struct tm tm;
        localtime_r(&now, &tm);
        strftime(when, sizeof(when), " Agora são %H:%M de %d/%m/%Y (horário de Brasília).", &tm);
    }
    char *tasks_ctx = heap_caps_malloc(640, MALLOC_CAP_SPIRAM);
    char *alarms_ctx = heap_caps_malloc(512, MALLOC_CAP_SPIRAM);
    char *weather_ctx = heap_caps_malloc(256, MALLOC_CAP_SPIRAM);
    char *mem_ctx = heap_caps_malloc(MEMORY_CTX_MAX, MALLOC_CAP_SPIRAM);
    char *instr = heap_caps_malloc(3200, MALLOC_CAP_SPIRAM);
    if (!tasks_ctx || !alarms_ctx || !weather_ctx || !mem_ctx || !instr) {
        free(tasks_ctx);
        free(alarms_ctx);
        free(weather_ctx);
        free(mem_ctx);
        free(instr);
        return NULL;
    }
    tasks_format_for_prompt(tasks_ctx, 640);
    alarms_format_for_prompt(alarms_ctx, 512);
    weather_format_for_prompt(weather_ctx, 256);
    memory_format_for_prompt(mem_ctx, MEMORY_CTX_MAX);
    const char *persona = persona_card_for(mochi_get_character());
    snprintf(instr, 3200,
             "%s Fale sempre em português do Brasil, em 1 a 3 frases curtas (no máximo 6 só quando "
             "o assunto realmente pedir), sem markdown, listas, asteriscos ou emojis.%s%s"
             "\n\nClima:\n%s\n\nTarefas atuais na placa:\n%s\n\nAlarmes:\n%s\n\nMemórias de conversas anteriores:\n%s",
             persona, when,
             with_tools
                 ? " Use sempre as ferramentas anotar_tarefa, listar_tarefas, concluir_tarefa, "
                   "agendar_lembrete, configurar_alarme, clima_cidade, trocar_personagem, "
                   "pesquisar_web, controlar_casa, controlar_musica e buscar_memoria quando o usuário pedir "
                   "ou perguntar sobre conversas e fatos antigos."
                 : "",
             weather_ctx, tasks_ctx, alarms_ctx, mem_ctx);
    free(tasks_ctx);
    free(alarms_ctx);
    free(weather_ctx);
    free(mem_ctx);
    return instr;
}

typedef struct {
    const char *name;
    const char *desc;
    bool req;
} tool_arg_t;

static void add_tool_schema_ex(cJSON *tools, const char *name, const char *desc,
                               const tool_arg_t *args, int nargs)
{
    cJSON *t = cJSON_CreateObject();
    cJSON_AddStringToObject(t, "type", "function");
    cJSON_AddStringToObject(t, "name", name);
    cJSON_AddStringToObject(t, "description", desc);
    cJSON *params = cJSON_AddObjectToObject(t, "parameters");
    cJSON_AddStringToObject(params, "type", "object");
    cJSON *props = cJSON_AddObjectToObject(params, "properties");
    cJSON *req = cJSON_AddArrayToObject(params, "required");
    for (int i = 0; i < nargs; i++) {
        cJSON *p = cJSON_AddObjectToObject(props, args[i].name);
        cJSON_AddStringToObject(p, "type", "string");
        cJSON_AddStringToObject(p, "description", args[i].desc);
        if (args[i].req) cJSON_AddItemToArray(req, cJSON_CreateString(args[i].name));
    }
    cJSON_AddBoolToObject(params, "additionalProperties", false);
    cJSON_AddItemToArray(tools, t);
}

static char *build_request_json(cJSON *input_arr, bool with_tools, const char *override_instr)
{
    char *alloc_instr = override_instr ? NULL : build_instructions(with_tools);
    const char *instr = override_instr ? override_instr : (alloc_instr ? alloc_instr : "");

    cJSON *req = cJSON_CreateObject();
    cJSON_AddStringToObject(req, "model", CONFIG_CHATGPT_MODEL);
    cJSON_AddStringToObject(req, "instructions", instr);
    cJSON_AddItemToObject(req, "input", cJSON_Duplicate(input_arr, 1));
    if (with_tools) {
        cJSON *tools = cJSON_AddArrayToObject(req, "tools");
        static const tool_arg_t a_add[] = {{"titulo", "Texto curto da tarefa, ex.: Comprar leite", true}};
        static const tool_arg_t a_done[] = {{"termo", "Parte do título ou número da tarefa", true}};
        static const tool_arg_t a_rem[] = {
            {"titulo", "O que lembrar, ex.: Ligar para João", true},
            {"quando", "Quando avisar: 'in:<minutos>' (ex.: 'in:2'), 'HH:MM' ou 'YYYY-MM-DD HH:MM'", true},
        };
        static const tool_arg_t a_alm[] = {
            {"acao", "'criar', 'listar' ou 'remover'", true},
            {"hora_hhmm", "Horário HH:MM ao criar, ou parte do nome/hora ao remover; vazio para listar", true},
            {"dias", "'todos', 'uteis', 'fim_de_semana', 'uma_vez' ou 'dom,seg...'; vazio se não aplicar", true},
            {"rotulo", "Nome curto do alarme, ex.: Acordar; vazio se padrão", true},
        };
        static const tool_arg_t a_cli[] = {
            {"cidade", "Nome da cidade para previsão/salvar, ou 'atual' para a configurada", true},
        };
        static const tool_arg_t a_per[] = {
            {"personagem", "Nome: Mochi, Sprout, Peach ou Nimbus", true},
        };
        static const tool_arg_t a_web[] = {
            {"consulta", "Termo ou pergunta objetiva para pesquisar", true},
        };
        static const tool_arg_t a_casa[] = {
            {"acao", "'listar', 'ligar', 'desligar' ou 'alternar'", true},
            {"aparelho", "Nome ou entidade do aparelho, ex.: luz da sala", true},
        };
        static const tool_arg_t a_mus[] = {
            {"acao", "'tocar', 'pausar', 'alternar', 'proxima', 'anterior', 'volume_mais' ou 'volume_menos'", true},
        };
        static const tool_arg_t a_mem[] = {
            {"termo", "Palavra-chave do assunto antigo para buscar", true},
        };
        add_tool_schema_ex(tools, "anotar_tarefa", "Anota uma nova tarefa pendente na lista da placa.", a_add, 1);
        add_tool_schema_ex(tools, "listar_tarefas", "Lista as tarefas atuais guardadas na placa.", NULL, 0);
        add_tool_schema_ex(tools, "concluir_tarefa", "Marca uma tarefa existente como concluída pelo nome ou número.", a_done, 1);
        add_tool_schema_ex(tools, "agendar_lembrete", "Cria uma tarefa com lembrete com hora marcada e aviso sonoro.", a_rem, 2);
        add_tool_schema_ex(tools, "configurar_alarme", "Cria, lista ou remove alarmes recorrentes na placa.", a_alm, 4);
        add_tool_schema_ex(tools, "clima_cidade", "Consulta o clima de agora/amanhã ou altera a cidade salva na placa.", a_cli, 1);
        add_tool_schema_ex(tools, "trocar_personagem", "Troca o personagem ativo na placa (Mochi, Sprout, Peach, Nimbus).", a_per, 1);
        add_tool_schema_ex(tools, "pesquisar_web", "Pesquisa informações gerais na web em português.", a_web, 1);
        add_tool_schema_ex(tools, "controlar_casa", "Lista ou aciona aparelhos da casa no Home Assistant.", a_casa, 2);
        add_tool_schema_ex(tools, "controlar_musica", "Controla reprodução de música/mídia ou volume do alto-falante.", a_mus, 1);
        add_tool_schema_ex(tools, "buscar_memoria", "Busca fatos e conversas antigas no histórico do cartão SD e da memória.", a_mem, 1);
    }
    cJSON_AddBoolToObject(req, "stream", true);
    cJSON_AddBoolToObject(req, "store", false);
    cJSON *reasoning = cJSON_AddObjectToObject(req, "reasoning");
    cJSON_AddStringToObject(reasoning, "effort", "low");
    char *body = cJSON_PrintUnformatted(req);
    cJSON_Delete(req);
    free(alloc_instr);
    return body;
}

static bool parse_quando(const char *quando, int64_t *out_ts, char *out_hhmm, size_t hhmm_len)
{
    time_t now = time(NULL);
    if (!quando || !quando[0] || now <= 1700000000) return false;
    time_t target = 0;
    int y = 0, mon = 0, d = 0, h = 0, m = 0;

    if (strncmp(quando, "in:", 3) == 0) {
        int mins = atoi(quando + 3);
        if (mins < 1) mins = 1;
        target = now + (time_t)mins * 60;
    } else if (sscanf(quando, "%d-%d-%d %d:%d", &y, &mon, &d, &h, &m) == 5) {
        struct tm tm;
        localtime_r(&now, &tm);
        tm.tm_year = y - 1900;
        tm.tm_mon = mon - 1;
        tm.tm_mday = d;
        tm.tm_hour = h;
        tm.tm_min = m;
        tm.tm_sec = 0;
        target = mktime(&tm);
    } else if (sscanf(quando, "%d:%d", &h, &m) == 2 && h >= 0 && h <= 23 && m >= 0 && m <= 59) {
        struct tm tm;
        localtime_r(&now, &tm);
        tm.tm_hour = h;
        tm.tm_min = m;
        tm.tm_sec = 0;
        target = mktime(&tm);
        if (target <= now) target += 86400;
    } else {
        return false;
    }
    if (target <= 1700000000) return false;
    *out_ts = (int64_t)target;
    struct tm out_tm;
    localtime_r(&target, &out_tm);
    snprintf(out_hhmm, hhmm_len, "%02d:%02d", out_tm.tm_hour, out_tm.tm_min);
    return true;
}

static uint8_t parse_days_mask(const char *dias)
{
    if (!dias || !dias[0]) return 0;
    char low[64];
    size_t i = 0;
    for (; dias[i] && i + 1 < sizeof(low); i++) low[i] = (char)tolower((unsigned char)dias[i]);
    low[i] = '\0';

    if (strstr(low, "todos") || strstr(low, "diar") || strstr(low, "0x7f")) return 0x7F;
    if (strstr(low, "uteis") || strstr(low, "úteis") || strstr(low, "seg a sex") ||
        (strstr(low, "semana") && !strstr(low, "fim"))) return 0x3E;
    if (strstr(low, "fim")) return 0x41;
    if (strstr(low, "uma")) return 0;

    uint8_t mask = 0;
    if (strstr(low, "dom")) mask |= (1u << 0);
    if (strstr(low, "seg")) mask |= (1u << 1);
    if (strstr(low, "ter")) mask |= (1u << 2);
    if (strstr(low, "qua")) mask |= (1u << 3);
    if (strstr(low, "qui")) mask |= (1u << 4);
    if (strstr(low, "sex")) mask |= (1u << 5);
    if (strstr(low, "sab") || strstr(low, "sáb")) mask |= (1u << 6);
    return mask;
}

typedef struct {
    int64_t *t_first;
    cJSON *out_items;
    cJSON *tool_outputs;
    int tool_calls;
    char fallback[256];
} sse_ctx_t;

static void append_fallback(sse_ctx_t *ctx, const char *txt)
{
    if (!txt || !txt[0]) return;
    if (ctx->fallback[0]) strlcat(ctx->fallback, " ", sizeof(ctx->fallback));
    strlcat(ctx->fallback, txt, sizeof(ctx->fallback));
}

static void exec_tool_call(sse_ctx_t *ctx, cJSON *item)
{
    const char *call_id = cJSON_GetStringValue(cJSON_GetObjectItem(item, "call_id"));
    const char *name = cJSON_GetStringValue(cJSON_GetObjectItem(item, "name"));
    const char *args_str = cJSON_GetStringValue(cJSON_GetObjectItem(item, "arguments"));
    if (!call_id || !name) return;

    cJSON *fc_copy = cJSON_CreateObject();
    cJSON_AddStringToObject(fc_copy, "type", "function_call");
    cJSON *id_item = cJSON_GetObjectItem(item, "id");
    if (cJSON_IsString(id_item) && id_item->valuestring[0]) {
        cJSON_AddStringToObject(fc_copy, "id", id_item->valuestring);
    }
    cJSON_AddStringToObject(fc_copy, "call_id", call_id);
    cJSON_AddStringToObject(fc_copy, "name", name);
    cJSON_AddStringToObject(fc_copy, "arguments", args_str ? args_str : "{}");
    cJSON_AddItemToArray(ctx->out_items, fc_copy);

    cJSON *args = cJSON_Parse(args_str ? args_str : "{}");
    cJSON *res = cJSON_CreateObject();
    char *list_buf = heap_caps_malloc(768, MALLOC_CAP_SPIRAM);

    if (strcmp(name, "anotar_tarefa") == 0) {
        const char *titulo = args ? cJSON_GetStringValue(cJSON_GetObjectItem(args, "titulo")) : NULL;
        bool ok = titulo && tasks_add(titulo);
        cJSON_AddBoolToObject(res, "ok", ok);
        if (ok) {
            xSemaphoreTake(s_lock, portMAX_DELAY);
            strlcpy(s_added_task, titulo, sizeof(s_added_task));
            xSemaphoreGive(s_lock);
            cJSON_AddStringToObject(res, "anotada", titulo);
            cJSON_AddNumberToObject(res, "pendentes", tasks_pending_count());
            char msg[128];
            snprintf(msg, sizeof(msg), "Anotado: %s.", titulo);
            append_fallback(ctx, msg);
            ESP_LOGI(TAG, "tool anotar_tarefa: ok (pendentes=%d)", tasks_pending_count());
        } else {
            append_fallback(ctx, "A lista de tarefas está cheia ou vazia.");
        }
    } else if (strcmp(name, "listar_tarefas") == 0) {
        if (list_buf) tasks_format_for_prompt(list_buf, 768);
        cJSON_AddBoolToObject(res, "ok", true);
        cJSON_AddStringToObject(res, "tarefas", list_buf ? list_buf : "Nenhuma tarefa cadastrada.");
        cJSON_AddNumberToObject(res, "pendentes", tasks_pending_count());
        append_fallback(ctx, list_buf ? list_buf : "Nenhuma tarefa cadastrada.");
        ESP_LOGI(TAG, "tool listar_tarefas: pendentes=%d", tasks_pending_count());
    } else if (strcmp(name, "concluir_tarefa") == 0) {
        const char *termo = args ? cJSON_GetStringValue(cJSON_GetObjectItem(args, "termo")) : NULL;
        char matched[96] = "";
        bool ok = termo && tasks_complete_match(termo, matched, sizeof(matched));
        cJSON_AddBoolToObject(res, "ok", ok);
        if (ok) {
            cJSON_AddStringToObject(res, "concluida", matched);
            cJSON_AddNumberToObject(res, "pendentes", tasks_pending_count());
            char msg[128];
            snprintf(msg, sizeof(msg), "Concluída: %s.", matched);
            append_fallback(ctx, msg);
            ESP_LOGI(TAG, "tool concluir_tarefa: ok (pendentes=%d)", tasks_pending_count());
        } else {
            append_fallback(ctx, "Não encontrei essa tarefa na lista.");
            ESP_LOGI(TAG, "tool concluir_tarefa: nao encontrada");
        }
    } else if (strcmp(name, "agendar_lembrete") == 0) {
        const char *titulo = args ? cJSON_GetStringValue(cJSON_GetObjectItem(args, "titulo")) : NULL;
        const char *quando = args ? cJSON_GetStringValue(cJSON_GetObjectItem(args, "quando")) : NULL;
        int64_t due_ts = 0;
        char hm[8] = "";
        bool ok = titulo && parse_quando(quando, &due_ts, hm, sizeof(hm)) &&
                  tasks_add_timed(titulo, due_ts);
        cJSON_AddBoolToObject(res, "ok", ok);
        if (ok) {
            xSemaphoreTake(s_lock, portMAX_DELAY);
            snprintf(s_added_task, sizeof(s_added_task), "%s · %s", hm, titulo);
            xSemaphoreGive(s_lock);
            cJSON_AddStringToObject(res, "horario", hm);
            cJSON_AddStringToObject(res, "titulo", titulo);
            char msg[128];
            snprintf(msg, sizeof(msg), "Lembrete marcado para %s: %s.", hm, titulo);
            append_fallback(ctx, msg);
            ESP_LOGI(TAG, "tool agendar_lembrete: %s", hm);
        } else {
            append_fallback(ctx, "Não consegui marcar o horário do lembrete.");
        }
    } else if (strcmp(name, "configurar_alarme") == 0) {
        const char *acao = args ? cJSON_GetStringValue(cJSON_GetObjectItem(args, "acao")) : NULL;
        const char *hora = args ? cJSON_GetStringValue(cJSON_GetObjectItem(args, "hora_hhmm")) : NULL;
        const char *dias = args ? cJSON_GetStringValue(cJSON_GetObjectItem(args, "dias")) : NULL;
        const char *rot = args ? cJSON_GetStringValue(cJSON_GetObjectItem(args, "rotulo")) : NULL;
        if (acao && strcmp(acao, "listar") == 0) {
            char *abuf = heap_caps_malloc(512, MALLOC_CAP_SPIRAM);
            if (abuf) alarms_format_for_prompt(abuf, 512);
            cJSON_AddBoolToObject(res, "ok", true);
            cJSON_AddStringToObject(res, "alarmes", abuf ? abuf : "Nenhum alarme cadastrado.");
            append_fallback(ctx, abuf ? abuf : "Nenhum alarme cadastrado.");
            free(abuf);
        } else if (acao && strcmp(acao, "remover") == 0) {
            bool ok = hora && alarms_remove_match(hora);
            cJSON_AddBoolToObject(res, "ok", ok);
            append_fallback(ctx, ok ? "Alarme removido." : "Não encontrei esse alarme.");
        } else {
            int hh = -1, mm = -1;
            bool ok = hora && sscanf(hora, "%d:%d", &hh, &mm) == 2 &&
                      alarms_add(hh, mm, parse_days_mask(dias), rot);
            cJSON_AddBoolToObject(res, "ok", ok);
            if (ok) {
                char msg[96];
                snprintf(msg, sizeof(msg), "Alarme definido para %02d:%02d.", hh, mm);
                append_fallback(ctx, msg);
                ESP_LOGI(TAG, "tool configurar_alarme: %02d:%02d", hh, mm);
            } else {
                append_fallback(ctx, "Não consegui criar o alarme.");
            }
        }
    } else if (strcmp(name, "clima_cidade") == 0) {
        const char *cidade = args ? cJSON_GetStringValue(cJSON_GetObjectItem(args, "cidade")) : NULL;
        char wsum[160] = "";
        bool ok = false;
        if (cidade && cidade[0] && strcasecmp(cidade, "atual") != 0) {
            ok = weather_set_city_sync(cidade, wsum, sizeof(wsum));
        } else {
            weather_format_for_prompt(wsum, sizeof(wsum));
            ok = wsum[0] != '\0';
        }
        cJSON_AddBoolToObject(res, "ok", ok);
        cJSON_AddStringToObject(res, "clima", wsum);
        append_fallback(ctx, ok ? wsum : "Não consegui consultar o clima dessa cidade.");
    } else if (strcmp(name, "trocar_personagem") == 0) {
        const char *per = args ? cJSON_GetStringValue(cJSON_GetObjectItem(args, "personagem")) : NULL;
        int idx = -1;
        if (per) {
            for (int i = 0; i < mochi_character_count(); i++) {
                if (strcasecmp(per, mochi_character_name(i)) == 0) {
                    idx = i;
                    break;
                }
            }
        }
        bool ok = (idx >= 0);
        if (ok) {
            mochi_set_character(idx);
            char msg[96];
            snprintf(msg, sizeof(msg), "Agora sou %s.", mochi_character_name(idx));
            cJSON_AddStringToObject(res, "personagem", mochi_character_name(idx));
            append_fallback(ctx, msg);
        } else {
            append_fallback(ctx, "Escolha entre Mochi, Sprout, Peach ou Nimbus.");
        }
        cJSON_AddBoolToObject(res, "ok", ok);
    } else if (strcmp(name, "pesquisar_web") == 0) {
        const char *q = args ? cJSON_GetStringValue(cJSON_GetObjectItem(args, "consulta")) : NULL;
        char *wbuf = heap_caps_malloc(512, MALLOC_CAP_SPIRAM);
        bool ok = wbuf && q && extras_web_search(q, wbuf, 512);
        cJSON_AddBoolToObject(res, "ok", ok);
        cJSON_AddStringToObject(res, "resumo", ok ? wbuf : "Não encontrei resumo na web.");
        append_fallback(ctx, ok ? wbuf : "Não encontrei resumo para essa pesquisa.");
        free(wbuf);
    } else if (strcmp(name, "controlar_casa") == 0) {
        const char *acao = args ? cJSON_GetStringValue(cJSON_GetObjectItem(args, "acao")) : NULL;
        const char *ap = args ? cJSON_GetStringValue(cJSON_GetObjectItem(args, "aparelho")) : NULL;
        char hbuf[160] = "";
        bool ok = extras_home_control(acao, ap, hbuf, sizeof(hbuf));
        cJSON_AddBoolToObject(res, "ok", ok);
        cJSON_AddStringToObject(res, "estado", hbuf);
        append_fallback(ctx, hbuf);
    } else if (strcmp(name, "controlar_musica") == 0) {
        const char *acao = args ? cJSON_GetStringValue(cJSON_GetObjectItem(args, "acao")) : NULL;
        char mbuf[128] = "";
        bool ok = extras_music_control(acao, mbuf, sizeof(mbuf));
        cJSON_AddBoolToObject(res, "ok", ok);
        cJSON_AddStringToObject(res, "musica", mbuf);
        append_fallback(ctx, mbuf);
    } else if (strcmp(name, "buscar_memoria") == 0) {
        const char *termo = args ? cJSON_GetStringValue(cJSON_GetObjectItem(args, "termo")) : NULL;
        char *mbuf = heap_caps_malloc(768, MALLOC_CAP_SPIRAM);
        int cnt = (mbuf && termo) ? memory_search(termo, mbuf, 768) : 0;
        cJSON_AddBoolToObject(res, "ok", cnt > 0);
        cJSON_AddStringToObject(res, "resultados", cnt > 0 ? mbuf : "Nada encontrado no histórico.");
        append_fallback(ctx, cnt > 0 ? mbuf : "Não encontrei nada sobre isso no histórico.");
        free(mbuf);
    } else {
        cJSON_AddBoolToObject(res, "ok", false);
        cJSON_AddStringToObject(res, "erro", "ferramenta desconhecida");
    }

    char *out_str = cJSON_PrintUnformatted(res);
    cJSON *fco = cJSON_CreateObject();
    cJSON_AddStringToObject(fco, "type", "function_call_output");
    cJSON_AddStringToObject(fco, "call_id", call_id);
    cJSON_AddStringToObject(fco, "output", out_str ? out_str : "{\"ok\":false}");
    cJSON_AddItemToArray(ctx->tool_outputs, fco);
    ctx->tool_calls++;

    free(out_str);
    free(list_buf);
    cJSON_Delete(res);
    cJSON_Delete(args);
}

// Uma linha "data: {...}" do fluxo. Devolve true quando a resposta terminou.
static bool handle_event(const char *json, sse_ctx_t *ctx)
{
    cJSON *ev = cJSON_Parse(json);
    if (!ev) return false;
    const char *type = cJSON_GetStringValue(cJSON_GetObjectItem(ev, "type"));
    bool done = false;
    if (type && strcmp(type, "response.output_text.delta") == 0) {
        const char *d = cJSON_GetStringValue(cJSON_GetObjectItem(ev, "delta"));
        if (d && d[0]) {
            if (ctx->t_first && !*ctx->t_first) {
                *ctx->t_first = esp_timer_get_time();
                set_state(AI_SPEAKING);
            }
            append_answer(d);
        }
    } else if (type && ctx->out_items && strcmp(type, "response.output_item.done") == 0) {
        cJSON *item = cJSON_GetObjectItem(ev, "item");
        const char *itype = cJSON_GetStringValue(cJSON_GetObjectItem(item, "type"));
        if (itype && strcmp(itype, "reasoning") == 0) {
            cJSON_AddItemToArray(ctx->out_items, cJSON_Duplicate(item, 1));
        } else if (itype && strcmp(itype, "function_call") == 0) {
            exec_tool_call(ctx, item);
        }
    } else if (type && (strcmp(type, "response.completed") == 0 || strcmp(type, "response.done") == 0)) {
        done = true;
    } else if (type && (strcmp(type, "response.failed") == 0 || strcmp(type, "error") == 0)) {
        ESP_LOGW(TAG, "evento de erro na resposta: %s", type);
        done = true;
    }
    cJSON_Delete(ev);
    return done;
}

static int stream_request(const char *body, int timeout_ms, sse_ctx_t *ctx, char *collect_buf, size_t collect_cap)
{
    esp_http_client_handle_t c = client_for(RESPONSES_URL, timeout_ms);
    add_chatgpt_headers(c);
    esp_http_client_set_header(c, "Content-Type", "application/json");
    esp_http_client_set_header(c, "Accept", "text/event-stream");
    int status = -1;

    if (esp_http_client_open(c, strlen(body)) == ESP_OK &&
        esp_http_client_write(c, body, strlen(body)) == (int)strlen(body) &&
        esp_http_client_fetch_headers(c) >= 0) {
        status = esp_http_client_get_status_code(c);
        if (status == 200) {
            char *line = heap_caps_malloc(SSE_LINE_MAX, MALLOC_CAP_SPIRAM);
            char chunk[1024];
            int len = 0, n;
            bool skipping = false, done = false;
            while (!done && line && (n = esp_http_client_read(c, chunk, sizeof(chunk))) > 0) {
                for (int i = 0; i < n && !done; i++) {
                    char ch = chunk[i];
                    if (ch == '\n') {
                        line[len] = '\0';
                        if (!skipping && len > 6 && strncmp(line, "data: ", 6) == 0) {
                            if (collect_buf) {
                                cJSON *ev = cJSON_Parse(line + 6);
                                if (ev) {
                                    const char *tp = cJSON_GetStringValue(cJSON_GetObjectItem(ev, "type"));
                                    if (tp && strcmp(tp, "response.output_text.delta") == 0) {
                                        const char *d = cJSON_GetStringValue(cJSON_GetObjectItem(ev, "delta"));
                                        if (d) strlcat(collect_buf, d, collect_cap);
                                    } else if (tp && (strcmp(tp, "response.completed") == 0 ||
                                                      strcmp(tp, "response.done") == 0 ||
                                                      strcmp(tp, "response.failed") == 0 ||
                                                      strcmp(tp, "error") == 0)) {
                                        done = true;
                                    }
                                    cJSON_Delete(ev);
                                }
                            } else {
                                done = handle_event(line + 6, ctx);
                            }
                        }
                        len = 0;
                        skipping = false;
                    } else if (ch != '\r' && !skipping) {
                        if (len < SSE_LINE_MAX - 1) line[len++] = ch;
                        else skipping = true;  // linha grande demais: ignora
                    }
                }
            }
            free(line);
        }
    }
    esp_http_client_cleanup(c);
    return status;
}

static void add_chat_msg(cJSON *input, const char *role, const char *part_type, const char *text)
{
    cJSON *msg = cJSON_CreateObject();
    cJSON_AddStringToObject(msg, "role", role);
    cJSON *content = cJSON_AddArrayToObject(msg, "content");
    cJSON *part = cJSON_CreateObject();
    cJSON_AddStringToObject(part, "type", part_type);
    cJSON_AddStringToObject(part, "text", text);
    cJSON_AddItemToArray(content, part);
    cJSON_AddItemToArray(input, msg);
}

static int respond(const char *heard, int64_t *t_first)
{
    cJSON *input = cJSON_CreateArray();
    memory_turn_t *recent = heap_caps_malloc(sizeof(memory_turn_t) * MEMORY_RECENT_TURNS, MALLOC_CAP_SPIRAM);
    if (recent) {
        int nturns = memory_get_recent_turns(recent, MEMORY_RECENT_TURNS);
        for (int i = 0; i < nturns; i++) {
            add_chat_msg(input, "user", "input_text", recent[i].user);
            add_chat_msg(input, "assistant", "output_text", recent[i].assistant);
        }
        free(recent);
    }
    add_chat_msg(input, "user", "input_text", heard);

    *t_first = 0;
    set_answer("");
    int status = -1;
    bool had_tool = false;
    char saved_fallback[256] = "";

    for (int pass = 0; pass < 2; pass++) {
        sse_ctx_t ctx = {
            .t_first = t_first,
            .out_items = cJSON_CreateArray(),
            .tool_outputs = cJSON_CreateArray(),
            .tool_calls = 0,
            .fallback = "",
        };
        char *body = build_request_json(input, true, NULL);
        status = body ? stream_request(body, 30000, &ctx, NULL, 0) : -1;
        free(body);

        if (status == 200 && ctx.tool_calls > 0) {
            had_tool = true;
            if (ctx.fallback[0]) strlcpy(saved_fallback, ctx.fallback, sizeof(saved_fallback));
            int no = cJSON_GetArraySize(ctx.out_items);
            for (int i = 0; i < no; i++) {
                cJSON_AddItemToArray(input, cJSON_Duplicate(cJSON_GetArrayItem(ctx.out_items, i), 1));
            }
            int nt = cJSON_GetArraySize(ctx.tool_outputs);
            for (int i = 0; i < nt; i++) {
                cJSON_AddItemToArray(input, cJSON_Duplicate(cJSON_GetArrayItem(ctx.tool_outputs, i), 1));
            }
            cJSON_Delete(ctx.out_items);
            cJSON_Delete(ctx.tool_outputs);
            continue;
        }
        cJSON_Delete(ctx.out_items);
        cJSON_Delete(ctx.tool_outputs);
        break;
    }

    if (had_tool) {
        char cur[ANSWER_MAX], unused[4];
        ai_texts(unused, sizeof(unused), cur, sizeof(cur));
        if ((status != 200 || !cur[0]) && saved_fallback[0]) {
            if (!*t_first) *t_first = esp_timer_get_time();
            set_answer(saved_fallback);
            status = 200;
        }
    }

    cJSON_Delete(input);
    return status;
}

static void summarize_conversation(const char *heard, const char *answer)
{
    if (!heard || !heard[0] || !answer || !answer[0]) return;

    char *prompt = heap_caps_malloc(HEARD_MAX + ANSWER_MAX + 64, MALLOC_CAP_SPIRAM);
    char *sum_buf = heap_caps_calloc(1, 256, MALLOC_CAP_SPIRAM);
    if (!prompt || !sum_buf) {
        free(prompt);
        free(sum_buf);
        return;
    }
    snprintf(prompt, HEARD_MAX + ANSWER_MAX + 64, "Usuário: %s\nAssistente: %s", heard, answer);

    cJSON *input = cJSON_CreateArray();
    cJSON *msg = cJSON_CreateObject();
    cJSON_AddStringToObject(msg, "role", "user");
    cJSON *content = cJSON_AddArrayToObject(msg, "content");
    cJSON *part = cJSON_CreateObject();
    cJSON_AddStringToObject(part, "type", "input_text");
    cJSON_AddStringToObject(part, "text", prompt);
    cJSON_AddItemToArray(content, part);
    cJSON_AddItemToArray(input, msg);

    static const char *sum_instr =
        "Resuma esta conversa em UMA frase curta em português do Brasil (máximo 110 caracteres) "
        "guardando fatos sobre o usuário, assuntos perguntados, pedidos, preferências ou contexto útil para lembrar depois. "
        "Só responda exatamente NADA se for apenas cumprimento vazio (ex.: oi) ou pergunta simples de horas.";
    char *body = build_request_json(input, false, sum_instr);
    cJSON_Delete(input);

    int st = body ? stream_request(body, 12000, NULL, sum_buf, 256) : -1;
    free(body);
    free(prompt);

    if (st == 200 && sum_buf[0]) {
        if (strcasecmp(sum_buf, "NADA") != 0 && strncmp(sum_buf, "NADA.", 5) != 0) {
            char tagged[MEMORY_ITEM_MAX];
            snprintf(tagged, sizeof(tagged), "[%s] %s",
                     mochi_character_name(mochi_get_character()), sum_buf);
            memory_add(tagged);
            ESP_LOGI(TAG, "resumo da conversa salvo (total=%d)", memory_count());
        } else {
            ESP_LOGI(TAG, "conversa trivial: nenhum resumo salvo");
        }
    } else {
        char fallback[MEMORY_ITEM_MAX];
        snprintf(fallback, sizeof(fallback), "[%s] %.45s -> %.45s",
                 mochi_character_name(mochi_get_character()), heard, answer);
        memory_add(fallback);
        ESP_LOGW(TAG, "resumo remoto falhou (HTTP %d); salvo resumo compacto local", st);
    }
    free(sum_buf);
}

// ---------- tarefa ----------

static const char *http_error_text(int status)
{
    switch (status) {
    case -1: return "Sem conexão com o ChatGPT.";
    case 401: case 403: return "Login do ChatGPT recusado. Refaça o login no PC.";
    case 429: return "Limite da assinatura atingido. Tente mais tarde.";
    default: return NULL;
    }
}

static void ai_task(void *arg)
{
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        s_req_pending = false;
        int64_t t0 = s_ask_t0_us ? s_ask_t0_us : esp_timer_get_time();
        int speech_ms = s_speech_ms;
        bool text_only = (s_wav == NULL || s_wav_len == 0);
        int64_t t1 = t0;
        int st;

        // Quando ha token do ChatGPT na placa, respond() preserva memoria de conversas,
        // turnos recentes e todas as ferramentas locais; a ponte Lumen fica como fallback sem token.
        if (!HAVE_TOKEN && hub_bridge_mode() == HUB_BRIDGE_LAN) {
            char *b_heard = heap_caps_calloc(1, HEARD_MAX, MALLOC_CAP_SPIRAM);
            char *b_ans = heap_caps_calloc(1, ANSWER_MAX, MALLOC_CAP_SPIRAM);
            bool used_bridge = false;
            if (b_heard && b_ans) {
                if (!text_only) {
                    set_heard("");
                    set_answer("");
                    set_state(AI_TRANSCRIBING);
                    used_bridge = hub_bridge_ask_wav(s_wav, s_wav_len, b_heard, HEARD_MAX, b_ans, ANSWER_MAX);
                    if (used_bridge && b_heard[0]) set_heard(b_heard);
                } else {
                    ai_texts(b_heard, HEARD_MAX, b_ans, ANSWER_MAX);
                    set_state(AI_THINKING);
                    used_bridge = hub_bridge_ask_text(b_heard, b_ans, ANSWER_MAX);
                }
                if (used_bridge && b_ans[0]) {
                    set_answer(b_ans);
                    set_state(AI_DONE);
                    memory_add_turn(b_heard, b_ans);
                    sdcard_store_append_turn(mochi_character_name(mochi_get_character()), b_heard, b_ans);
                    ESP_LOGI(TAG, "ponte Lumen respondeu em %d ms", (int)((esp_timer_get_time() - t0) / 1000));
                    free(b_heard);
                    free(b_ans);
                    continue;
                }
            }
            free(b_heard);
            free(b_ans);
        }

        if (!text_only) {
            set_heard("");
            set_answer("");
            set_state(AI_TRANSCRIBING);

            if (!token_ensure()) {
                fail("Não consegui renovar o login do ChatGPT. Refaça o login no PC.");
                continue;
            }
            st = transcribe();
            if (st == 401 && token_refresh()) st = transcribe();
            t1 = esp_timer_get_time();
            if (st != 200) {
                char msg[96];
                const char *t = http_error_text(st);
                snprintf(msg, sizeof(msg), "%s", t ? t : "Falha ao transcrever.");
                if (!t) snprintf(msg, sizeof(msg), "Falha ao transcrever (HTTP %d).", st);
                fail(msg);
                continue;
            }
        } else if (!token_ensure()) {
            fail("Não consegui renovar o login do ChatGPT. Refaça o login no PC.");
            continue;
        }
        char heard[HEARD_MAX], unused[4];
        ai_texts(heard, sizeof(heard), unused, sizeof(unused));
        if (!heard[0]) {
            fail("Não ouvi nada. Toque e fale de novo.");
            continue;
        }

        set_state(AI_THINKING);
        int64_t t_first;
        st = respond(heard, &t_first);
        if (st == 401 && token_refresh()) st = respond(heard, &t_first);
        int64_t t2 = esp_timer_get_time();
        if (st != 200) {
            char msg[96];
            const char *t = http_error_text(st);
            if (t) snprintf(msg, sizeof(msg), "%s", t);
            else snprintf(msg, sizeof(msg), "Falha na resposta (HTTP %d).", st);
            fail(msg);
            continue;
        }
        int trans_ms = (int)((t1 - t0) / 1000);
        int first_ms = t_first ? (int)((t_first - t0) / 1000) : -1;
        int total_ms = (int)((t2 - t0) / 1000);
        xSemaphoreTake(s_lock, portMAX_DELAY);
        int seq = ++s_timing_total;
        s_timings[(seq - 1) % 16] = (ai_timing_t){
            .seq = seq,
            .speech_ms = speech_ms,
            .trans_ms = trans_ms,
            .first_ms = first_ms,
            .total_ms = total_ms,
        };
        xSemaphoreGive(s_lock);
        // Tempos sem conteúdo: fala, transcrição, primeiro pedaço da resposta (desde o fim da fala), total.
        ESP_LOGI(TAG, "tempos #%d: fala %d ms, transcricao %d ms, primeiro_texto %d ms, total %d ms",
                 seq, speech_ms, trans_ms, first_ms, total_ms);
        ESP_LOGI(TAG, "memoria interna: livre %u, minima desde o boot %u",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
        set_state(AI_DONE);

        char *ans_copy = heap_caps_malloc(ANSWER_MAX, MALLOC_CAP_SPIRAM);
        if (ans_copy) {
            ai_texts(heard, sizeof(heard), ans_copy, ANSWER_MAX);
            memory_add_turn(heard, ans_copy);
            sdcard_store_append_turn(mochi_character_name(mochi_get_character()), heard, ans_copy);
            if (!s_req_pending) {
                s_mem_busy = true;
                summarize_conversation(heard, ans_copy);
                s_mem_busy = false;
            }
            free(ans_copy);
        }
    }
}

bool ai_start(void)
{
    if (!HAVE_TOKEN) {
        ESP_LOGW(TAG, "sem token do ChatGPT no menuconfig: assistente desligado");
        return false;
    }
    s_lock = xSemaphoreCreateMutex();
    s_access = heap_caps_calloc(1, TOKEN_MAX, MALLOC_CAP_SPIRAM);
    s_refresh = heap_caps_calloc(1, TOKEN_MAX, MALLOC_CAP_SPIRAM);
    if (!s_lock || !s_access || !s_refresh) return false;
    tokens_load();
    // TLS + HTTP precisam de pilha folgada.
    if (xTaskCreate(ai_task, "ai", 12 * 1024, NULL, 4, &s_task) != pdPASS) return false;
    set_state(AI_IDLE);
    return true;
}

bool ai_ask(const int16_t *pcm, int samples, int rate)
{
    ai_state_t st = s_state;
    if (st == AI_OFF || st == AI_TRANSCRIBING || st == AI_THINKING || st == AI_SPEAKING || samples <= 0) return false;
    free(s_wav);
    s_wav_len = 44 + samples * 2;
    s_wav = heap_caps_malloc(s_wav_len, MALLOC_CAP_SPIRAM);
    if (!s_wav) return false;
    wav_header(s_wav, samples, rate);
    memcpy(s_wav + 44, pcm, samples * 2);
    s_ask_t0_us = esp_timer_get_time();
    s_speech_ms = (rate > 0) ? (int)((int64_t)samples * 1000 / rate) : 0;
    s_req_pending = true;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_added_task[0] = '\0';
    xSemaphoreGive(s_lock);
    set_state(AI_TRANSCRIBING);
    xTaskNotifyGive(s_task);
    return true;
}

bool ai_ask_text(const char *prompt)
{
    ai_state_t st = s_state;
    if (st == AI_OFF || st == AI_TRANSCRIBING || st == AI_THINKING || st == AI_SPEAKING || !prompt || !prompt[0]) return false;
    free(s_wav);
    s_wav = NULL;
    s_wav_len = 0;
    s_ask_t0_us = esp_timer_get_time();
    s_speech_ms = 0;
    s_req_pending = true;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_added_task[0] = '\0';
    xSemaphoreGive(s_lock);
    set_heard(prompt);
    set_answer("");
    set_state(AI_THINKING);
    xTaskNotifyGive(s_task);
    return true;
}
