#include "ai.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "cJSON.h"
#include "esp_attr.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mochi_ui.h"
#include "nvs.h"
#include "sdkconfig.h"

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
static EXT_RAM_BSS_ATTR char s_heard[HEARD_MAX], s_answer[ANSWER_MAX];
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

static char *build_request(const char *heard)
{
    char when[96] = "";
    time_t now = time(NULL);
    if (now > 1700000000) {
        struct tm tm;
        localtime_r(&now, &tm);
        strftime(when, sizeof(when), " Agora são %H:%M de %d/%m/%Y (horário de Brasília).", &tm);
    }
    char instr[640];
    const char *persona = mochi_character_name(mochi_get_character());
    snprintf(instr, sizeof(instr),
             "Você é %s, assistente de voz na tela quadrada da mesa do usuário, inspirado nas personas da Segunda Mente. "
             "Fale sempre em português do Brasil, com tom simpático, natural e direto, sem enrolação. "
             "Responda como fala curta: 1 a 3 frases (no máximo 6 só quando o assunto realmente pedir), "
             "sem markdown, listas, asteriscos ou emojis.%s",
             persona, when);

    cJSON *req = cJSON_CreateObject();
    cJSON_AddStringToObject(req, "model", CONFIG_CHATGPT_MODEL);
    cJSON_AddStringToObject(req, "instructions", instr);
    cJSON *input = cJSON_AddArrayToObject(req, "input");
    cJSON *msg = cJSON_CreateObject();
    cJSON_AddStringToObject(msg, "role", "user");
    cJSON *content = cJSON_AddArrayToObject(msg, "content");
    cJSON *part = cJSON_CreateObject();
    cJSON_AddStringToObject(part, "type", "input_text");
    cJSON_AddStringToObject(part, "text", heard);
    cJSON_AddItemToArray(content, part);
    cJSON_AddItemToArray(input, msg);
    cJSON_AddBoolToObject(req, "stream", true);
    cJSON_AddBoolToObject(req, "store", false);
    cJSON *reasoning = cJSON_AddObjectToObject(req, "reasoning");
    cJSON_AddStringToObject(reasoning, "effort", "low");
    char *body = cJSON_PrintUnformatted(req);
    cJSON_Delete(req);
    return body;
}

// Uma linha "data: {...}" do fluxo. Devolve true quando a resposta terminou.
static bool handle_event(const char *json, int64_t t0, int64_t *t_first)
{
    cJSON *ev = cJSON_Parse(json);
    if (!ev) return false;
    const char *type = cJSON_GetStringValue(cJSON_GetObjectItem(ev, "type"));
    bool done = false;
    if (type && strcmp(type, "response.output_text.delta") == 0) {
        const char *d = cJSON_GetStringValue(cJSON_GetObjectItem(ev, "delta"));
        if (d && d[0]) {
            if (!*t_first) {
                *t_first = esp_timer_get_time();
                set_state(AI_SPEAKING);
            }
            append_answer(d);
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

static int respond(const char *heard, int64_t *t_first)
{
    char *body = build_request(heard);
    esp_http_client_handle_t c = client_for(RESPONSES_URL, 30000);
    add_chatgpt_headers(c);
    esp_http_client_set_header(c, "Content-Type", "application/json");
    esp_http_client_set_header(c, "Accept", "text/event-stream");
    int status = -1;
    int64_t t0 = esp_timer_get_time();
    *t_first = 0;

    if (esp_http_client_open(c, strlen(body)) == ESP_OK &&
        esp_http_client_write(c, body, strlen(body)) == (int)strlen(body) &&
        esp_http_client_fetch_headers(c) >= 0) {
        status = esp_http_client_get_status_code(c);
        if (status == 200) {
            set_answer("");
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
                            done = handle_event(line + 6, t0, t_first);
                        }
                        len = 0;
                        skipping = false;
                    } else if (ch != '\r' && !skipping) {
                        if (len < SSE_LINE_MAX - 1) line[len++] = ch;
                        else skipping = true;  // linha grande demais (ex.: response.completed): ignora
                    }
                }
            }
            free(line);
        }
    }
    esp_http_client_cleanup(c);
    free(body);
    return status;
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
        int64_t t0 = s_ask_t0_us ? s_ask_t0_us : esp_timer_get_time();
        int speech_ms = s_speech_ms;
        bool text_only = (s_wav == NULL || s_wav_len == 0);
        int64_t t1 = t0;
        int st;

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
    set_heard(prompt);
    set_answer("");
    set_state(AI_THINKING);
    xTaskNotifyGive(s_task);
    return true;
}
