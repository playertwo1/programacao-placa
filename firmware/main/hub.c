// Hub unificado em tarefa unica na PSRAM:
// - Painel de uso (Claude/Codex 5h e semana, LAN ou Relay, U1/U2)
// - Painel de agentes ("Sua vez" e aprovacao segura com hold 2s, V8)
// - Ponte com Lumen (pareamento 6 digitos, sync de tarefas sem duplicar, voz WAV, V6)
// - Agenda do dia via Relay (V9.4/V9.5)
#include "hub.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "ai.h"
#include "audio.h"
#include "cJSON.h"
#include "esp_attr.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "fonts.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "mbedtls/base64.h"
#include "psa/crypto.h"
#include "net.h"
#include "nvs.h"
#include "portal.h"
#include "sdkconfig.h"
#include "tasks_ui.h"

#define NVS_NS           "hub"
#define HTTP_SMALL_MAX   4096
#define HTTP_VOICE_MAX   (96 * 1024)
#define APPROVAL_TTL_US  (115LL * 1000000LL)
#define DANGER_HOLD_MS   2000

static const char *TAG = "hub";

typedef struct {
    char time[16];
    char title[64];
} agenda_ev_t;

static EXT_RAM_BSS_ATTR char s_usage_url[128];
static EXT_RAM_BSS_ATTR char s_bridge_url[128];
static EXT_RAM_BSS_ATTR char s_bridge_key[80];
static EXT_RAM_BSS_ATTR char s_relay_url[128];
static EXT_RAM_BSS_ATTR char s_relay_key[128];
static EXT_RAM_BSS_ATTR char s_room[32];
static EXT_RAM_BSS_ATTR char s_pair_code[8];

static EXT_RAM_BSS_ATTR hub_usage_t s_usage;
static EXT_RAM_BSS_ATTR agenda_ev_t s_agenda[6];
static int s_agenda_count = 0;

static EXT_RAM_BSS_ATTR struct {
    bool your_turn;
    uint32_t turn_seq;
    uint32_t seen_turn_seq;
    char turn_agent[32];
    char turn_project[64];
    bool has_approval;
    char app_id[64];
    char seen_app_id[64];
    char app_agent[32];
    char app_tool[32];
    char app_cmd[512];
    bool app_dangerous;
    int64_t app_seen_us;
} s_agent;

static volatile hub_bridge_mode_t s_bridge_mode = HUB_BRIDGE_ALONE;
static volatile bool s_open_agent_req = false;
static SemaphoreHandle_t s_lock = NULL;
static esp_timer_handle_t s_save_timer = NULL;

// Telas LVGL
static lv_obj_t *s_usage_panel = NULL;
static lv_obj_t *s_agent_panel = NULL;
static lv_obj_t *s_pair_panel = NULL;
static lv_obj_t *s_hold_bar = NULL;
static lv_obj_t *s_hold_btn_lbl = NULL;
static lv_timer_t *s_hold_timer = NULL;
static bool s_hold_active = false;
static int64_t s_hold_start_us = 0;
static bool s_agent_is_preview = false;
static bool s_preview_app = false;
static bool s_preview_danger = false;
static volatile int s_pending_decision = 0;  // 0=nenhuma, 1=allow, 2=deny

static void on_save_timer(void *arg)
{
    (void)arg;
    char *u = heap_caps_malloc(128, MALLOC_CAP_SPIRAM);
    char *b = heap_caps_malloc(128, MALLOC_CAP_SPIRAM);
    char *bk = heap_caps_malloc(80, MALLOC_CAP_SPIRAM);
    char *r = heap_caps_malloc(128, MALLOC_CAP_SPIRAM);
    char *rk = heap_caps_malloc(128, MALLOC_CAP_SPIRAM);
    char rm[32];
    if (!u || !b || !bk || !r || !rk) {
        free(u); free(b); free(bk); free(r); free(rk);
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(u, s_usage_url, 128);
    strlcpy(b, s_bridge_url, 128);
    strlcpy(bk, s_bridge_key, 80);
    strlcpy(r, s_relay_url, 128);
    strlcpy(rk, s_relay_key, 128);
    strlcpy(rm, s_room, sizeof(rm));
    xSemaphoreGive(s_lock);

    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_str(h, "u_url", u);
        nvs_set_str(h, "b_url", b);
        nvs_set_str(h, "b_key", bk);
        nvs_set_str(h, "r_url", r);
        nvs_set_str(h, "r_key", rk);
        nvs_set_str(h, "room", rm);
        nvs_commit(h);
        nvs_close(h);
    }
    free(u); free(b); free(bk); free(r); free(rk);
}

static void schedule_save(void)
{
    if (s_save_timer) {
        (void)esp_timer_stop(s_save_timer);
        esp_timer_start_once(s_save_timer, 80000);
    }
}

static void reset_usage_locked(void)
{
    s_usage.claude_5h_pct = -1;
    s_usage.claude_5h_min = -1;
    s_usage.claude_wk_pct = -1;
    s_usage.claude_wk_min = -1;
    s_usage.codex_5h_pct = -1;
    s_usage.codex_5h_min = -1;
    s_usage.codex_wk_pct = -1;
    s_usage.codex_wk_min = -1;
    s_usage.claude_stale = true;
    s_usage.codex_stale = true;
    s_usage.has_data = false;
    s_usage.online = false;
    s_usage.via_relay = false;
}

static bool contains_ci(const char *hay, const char *needle)
{
    if (!hay || !needle || !needle[0]) return false;
    size_t nl = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < nl && p[i] &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nl) return true;
    }
    return false;
}

bool hub_command_is_dangerous(const char *tool, const char *cmd)
{
    static const char *const k_pats[] = {
        "rm ", "del ", "remove-item", "git push", "wrangler deploy",
        "publish", "format", "--force", "reset --hard",
    };
    for (size_t i = 0; i < sizeof(k_pats) / sizeof(k_pats[0]); i++) {
        if ((cmd && contains_ci(cmd, k_pats[i])) ||
            (tool && contains_ci(tool, k_pats[i]))) {
            return true;
        }
    }
    return false;
}

bool hub_approval_gate_allows(bool dangerous, int held_ms)
{
    return !dangerous || held_ms >= DANGER_HOLD_MS;
}

static int http_req_psram(const char *url, esp_http_client_method_t method,
                          const char *bearer, const char *ctype,
                          const char *body, int body_len,
                          int timeout_ms, char **out_buf, size_t max_buf)
{
    if (out_buf) *out_buf = NULL;
    bool is_https = strncmp(url, "https://", 8) == 0;
    esp_http_client_config_t cfg = {
        .url = url,
        .method = method,
        .crt_bundle_attach = is_https ? esp_crt_bundle_attach : NULL,
        .timeout_ms = timeout_ms,
        .buffer_size = 2048,
        .buffer_size_tx = 1024,
        .user_agent = "esp32-assistente/0.1",
        .keep_alive_enable = false,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) return -1;
    if (bearer && bearer[0]) {
        char *hdr = heap_caps_malloc(192, MALLOC_CAP_SPIRAM);
        if (hdr) {
            snprintf(hdr, 192, "Bearer %s", bearer);
            esp_http_client_set_header(c, "Authorization", hdr);
            free(hdr);
        }
    }
    if (ctype && ctype[0]) esp_http_client_set_header(c, "Content-Type", ctype);

    int status = -1;
    if (esp_http_client_open(c, body ? body_len : 0) == ESP_OK) {
        bool wr_ok = true;
        if (body && body_len > 0) {
            int off = 0;
            while (off < body_len) {
                int w = esp_http_client_write(c, body + off, body_len - off);
                if (w <= 0) { wr_ok = false; break; }
                off += w;
            }
        }
        if (wr_ok && esp_http_client_fetch_headers(c) >= 0) {
            status = esp_http_client_get_status_code(c);
            if (out_buf) {
                char *buf = heap_caps_malloc(max_buf, MALLOC_CAP_SPIRAM);
                if (buf) {
                    size_t len = 0;
                    int n;
                    while (len + 1 < max_buf &&
                           (n = esp_http_client_read(c, buf + len, (int)(max_buf - 1 - len))) > 0) {
                        len += (size_t)n;
                    }
                    buf[len] = '\0';
                    *out_buf = buf;
                }
            }
        }
    }
    esp_http_client_cleanup(c);
    return status;
}

static int json_opt_int(cJSON *obj, const char *key)
{
    cJSON *it = cJSON_GetObjectItem(obj, key);
    return cJSON_IsNumber(it) ? it->valueint : -1;
}

static bool parse_usage_json(const char *json_str, bool via_relay)
{
    cJSON *j = cJSON_Parse(json_str);
    if (!j || !cJSON_IsObject(j)) {
        cJSON_Delete(j);
        return false;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_usage.claude_5h_pct = json_opt_int(j, "claudeSessionPct");
    s_usage.claude_5h_min = json_opt_int(j, "claudeSessionResetMin");
    s_usage.claude_wk_pct = json_opt_int(j, "claudeWeekPct");
    s_usage.claude_wk_min = json_opt_int(j, "claudeWeekResetMin");
    s_usage.codex_5h_pct = json_opt_int(j, "codexSessionPct");
    s_usage.codex_5h_min = json_opt_int(j, "codexSessionResetMin");
    s_usage.codex_wk_pct = json_opt_int(j, "codexWeekPct");
    s_usage.codex_wk_min = json_opt_int(j, "codexWeekResetMin");
    s_usage.ag_5h_pct = json_opt_int(j, "antigravitySessionPct");
    s_usage.ag_5h_min = json_opt_int(j, "antigravitySessionResetMin");
    s_usage.ag_wk_pct = json_opt_int(j, "antigravityWeekPct");
    s_usage.ag_wk_min = json_opt_int(j, "antigravityWeekResetMin");
    s_usage.claude_stale = cJSON_IsTrue(cJSON_GetObjectItem(j, "claudeStale"));
    s_usage.codex_stale = cJSON_IsTrue(cJSON_GetObjectItem(j, "codexStale"));
    s_usage.ag_stale = (s_usage.ag_5h_pct < 0) || cJSON_IsTrue(cJSON_GetObjectItem(j, "antigravityStale"));
    s_usage.has_data = true;
    s_usage.online = true;
    s_usage.via_relay = via_relay;
    xSemaphoreGive(s_lock);
    cJSON_Delete(j);
    return true;
}

static void derive_url_from_usage(const char *usage_url, const char *suffix, char *out, size_t len)
{
    const char *pos = strstr(usage_url, "/api/tokens");
    if (pos) {
        size_t prefix = (size_t)(pos - usage_url);
        if (prefix >= len) prefix = len - 1;
        memcpy(out, usage_url, prefix);
        out[prefix] = '\0';
        strlcat(out, suffix, len);
    } else {
        snprintf(out, len, "%s%s", usage_url, suffix);
    }
}

static void poll_usage(void)
{
    char u_url[160], b_url[128], r_url[128], r_key[128];
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(u_url, s_usage_url, sizeof(u_url));
    strlcpy(b_url, s_bridge_url, sizeof(b_url));
    strlcpy(r_url, s_relay_url, sizeof(r_url));
    strlcpy(r_key, s_relay_key, sizeof(r_key));
    xSemaphoreGive(s_lock);
    if (!u_url[0] && b_url[0]) {
        snprintf(u_url, sizeof(u_url), "%s/api/tokens", b_url);
    }

    bool ok = false;
    if (u_url[0]) {
        char *resp = NULL;
        int st = http_req_psram(u_url, HTTP_METHOD_GET, NULL, NULL, NULL, 0, 2200, &resp, HTTP_SMALL_MAX);
        if (st == 200 && resp) ok = parse_usage_json(resp, false);
        free(resp);
    }
    if (!ok && r_url[0] && r_key[0]) {
        char url[160];
        snprintf(url, sizeof(url), "%s/v1/usage", r_url);
        char *resp = NULL;
        int st = http_req_psram(url, HTTP_METHOD_GET, r_key, NULL, NULL, 0, 3000, &resp, HTTP_SMALL_MAX);
        if (st == 200 && resp) ok = parse_usage_json(resp, true);
        free(resp);
    }
    if (!ok) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_usage.online = false;
        xSemaphoreGive(s_lock);
    }
}

static void poll_agents(void)
{
    char u_url[160], b_url[128];
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(u_url, s_usage_url, sizeof(u_url));
    strlcpy(b_url, s_bridge_url, sizeof(b_url));
    xSemaphoreGive(s_lock);
    if (!u_url[0] && b_url[0]) {
        snprintf(u_url, sizeof(u_url), "%s/api/tokens", b_url);
    }
    if (!u_url[0]) return;

    char url[160];
    derive_url_from_usage(u_url, "/api/agents", url, sizeof(url));

    char *resp = NULL;
    int st = http_req_psram(url, HTTP_METHOD_GET, NULL, NULL, NULL, 0, 1800, &resp, HTTP_SMALL_MAX);
    if (st != 200 || !resp) {
        free(resp);
        return;
    }

    cJSON *j = cJSON_Parse(resp);
    free(resp);
    if (!j) return;

    bool yt = cJSON_IsTrue(cJSON_GetObjectItem(j, "yourTurn"));
    cJSON *tseq_j = cJSON_GetObjectItem(j, "turnSeq");
    uint32_t tseq = cJSON_IsNumber(tseq_j) ? (uint32_t)tseq_j->valuedouble : 0;
    const char *ag = cJSON_GetStringValue(cJSON_GetObjectItem(j, "agent"));
    const char *pr = cJSON_GetStringValue(cJSON_GetObjectItem(j, "project"));
    cJSON *pa = cJSON_GetObjectItem(j, "pendingApproval");

    bool trigger = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_agent.your_turn = yt;
    s_agent.turn_seq = tseq;
    strlcpy(s_agent.turn_agent, ag ? ag : "Agente", sizeof(s_agent.turn_agent));
    strlcpy(s_agent.turn_project, pr ? pr : "", sizeof(s_agent.turn_project));

    if (cJSON_IsObject(pa)) {
        const char *aid = cJSON_GetStringValue(cJSON_GetObjectItem(pa, "id"));
        const char *aag = cJSON_GetStringValue(cJSON_GetObjectItem(pa, "agent"));
        const char *atl = cJSON_GetStringValue(cJSON_GetObjectItem(pa, "tool"));
        const char *acm = cJSON_GetStringValue(cJSON_GetObjectItem(pa, "command"));
        bool adng = cJSON_IsTrue(cJSON_GetObjectItem(pa, "dangerous")) ||
                    hub_command_is_dangerous(atl, acm);
        if (aid && aid[0]) {
            if (strcmp(s_agent.app_id, aid) != 0) {
                s_agent.app_seen_us = esp_timer_get_time();
            }
            s_agent.has_approval = true;
            strlcpy(s_agent.app_id, aid, sizeof(s_agent.app_id));
            strlcpy(s_agent.app_agent, aag ? aag : "Agente", sizeof(s_agent.app_agent));
            strlcpy(s_agent.app_tool, atl ? atl : "Tool", sizeof(s_agent.app_tool));
            strlcpy(s_agent.app_cmd, acm ? acm : "", sizeof(s_agent.app_cmd));
            s_agent.app_dangerous = adng;
            if (strcmp(s_agent.seen_app_id, aid) != 0) {
                strlcpy(s_agent.seen_app_id, aid, sizeof(s_agent.seen_app_id));
                trigger = true;
            }
        }
    } else {
        s_agent.has_approval = false;
        s_agent.app_id[0] = '\0';
    }

    if (yt && tseq > 0 && tseq != s_agent.seen_turn_seq) {
        s_agent.seen_turn_seq = tseq;
        trigger = true;
    }
    xSemaphoreGive(s_lock);
    cJSON_Delete(j);

    if (trigger) s_open_agent_req = true;
}

static void send_agent_decision_now(const char *decision)
{
    char u_url[160], b_url[128], aid[64];
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(u_url, s_usage_url, sizeof(u_url));
    strlcpy(b_url, s_bridge_url, sizeof(b_url));
    strlcpy(aid, s_agent.app_id, sizeof(aid));
    if (!u_url[0] && b_url[0]) {
        snprintf(u_url, sizeof(u_url), "%s/api/tokens", b_url);
    }
    int64_t age = esp_timer_get_time() - s_agent.app_seen_us;
    if (!aid[0] || age > APPROVAL_TTL_US) {
        s_agent.has_approval = false;
        xSemaphoreGive(s_lock);
        return;
    }
    s_agent.has_approval = false;
    xSemaphoreGive(s_lock);

    if (!u_url[0]) return;
    char url[160];
    derive_url_from_usage(u_url, "/api/agents/decide", url, sizeof(url));
    char body[160];
    snprintf(body, sizeof(body), "{\"id\":\"%s\",\"decision\":\"%s\"}", aid, decision);
    char *resp = NULL;
    http_req_psram(url, HTTP_METHOD_POST, NULL, "application/json", body, (int)strlen(body), 2000, &resp, 512);
    free(resp);
}

static void poll_agenda(void)
{
    char r_url[128], r_key[128];
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(r_url, s_relay_url, sizeof(r_url));
    strlcpy(r_key, s_relay_key, sizeof(r_key));
    xSemaphoreGive(s_lock);
    if (!r_url[0] || !r_key[0]) return;

    char url[160];
    snprintf(url, sizeof(url), "%s/v1/agenda", r_url);
    char *resp = NULL;
    int st = http_req_psram(url, HTTP_METHOD_GET, r_key, NULL, NULL, 0, 3500, &resp, HTTP_SMALL_MAX);
    if (st == 200 && resp) {
        cJSON *j = cJSON_Parse(resp);
        cJSON *evs = j ? cJSON_GetObjectItem(j, "events") : NULL;
        if (cJSON_IsArray(evs)) {
            int n = cJSON_GetArraySize(evs);
            if (n > 6) n = 6;
            xSemaphoreTake(s_lock, portMAX_DELAY);
            s_agenda_count = 0;
            for (int i = 0; i < n; i++) {
                cJSON *e = cJSON_GetArrayItem(evs, i);
                const char *tm = cJSON_GetStringValue(cJSON_GetObjectItem(e, "time"));
                const char *tl = cJSON_GetStringValue(cJSON_GetObjectItem(e, "title"));
                if (tl && tl[0]) {
                    strlcpy(s_agenda[s_agenda_count].time, tm ? tm : "", 16);
                    strlcpy(s_agenda[s_agenda_count].title, tl, 64);
                    s_agenda_count++;
                }
            }
            xSemaphoreGive(s_lock);
        }
        cJSON_Delete(j);
    }
    free(resp);
}

static void apply_sync_envelopes(const char *arr_json)
{
    cJSON *root = cJSON_Parse(arr_json);
    cJSON *envs = cJSON_IsArray(root) ? root : cJSON_GetObjectItem(root, "envelopes");
    if (cJSON_IsArray(envs)) {
        int n = cJSON_GetArraySize(envs);
        for (int i = 0; i < n; i++) {
            cJSON *e = cJSON_GetArrayItem(envs, i);
            const char *eid = cJSON_GetStringValue(cJSON_GetObjectItem(e, "entity_id"));
            cJSON *pl = cJSON_GetObjectItem(e, "payload");
            const char *txt = pl ? cJSON_GetStringValue(cJSON_GetObjectItem(pl, "text")) : NULL;
            bool done = pl && cJSON_IsTrue(cJSON_GetObjectItem(pl, "done"));
            cJSON *due = pl ? cJSON_GetObjectItem(pl, "due_ts") : NULL;
            int64_t due_ts = cJSON_IsNumber(due) ? (int64_t)due->valuedouble : 0;
            if (txt && txt[0]) {
                tasks_upsert_remote(eid, txt, done, due_ts, TASK_SYNC_LUMEN);
            }
        }
    }
    cJSON_Delete(root);
}

static bool encrypt_for_bridge(const char *plain, char *out_json, size_t cap)
{
    char key_str[80];
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(key_str, s_bridge_key, sizeof(key_str));
    xSemaphoreGive(s_lock);
    if (!key_str[0]) return false;

    if (psa_crypto_init() != PSA_SUCCESS) return false;

    uint8_t aes_key[32];
    size_t hlen = 0;
    if (psa_hash_compute(PSA_ALG_SHA_256, (const uint8_t *)key_str, strlen(key_str),
                         aes_key, sizeof(aes_key), &hlen) != PSA_SUCCESS) {
        return false;
    }

    size_t plen = strlen(plain);
    uint8_t iv[12];
    esp_fill_random(iv, sizeof(iv));
    uint8_t *ct = heap_caps_malloc(plen + 16, MALLOC_CAP_SPIRAM);
    if (!ct) return false;

    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attr, PSA_KEY_TYPE_AES);
    psa_set_key_bits(&attr, 256);
    psa_set_key_algorithm(&attr, PSA_ALG_GCM);
    psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_ENCRYPT);
    mbedtls_svc_key_id_t kid = MBEDTLS_SVC_KEY_ID_INIT;
    size_t out_len = 0;
    psa_status_t st = psa_import_key(&attr, aes_key, sizeof(aes_key), &kid);
    if (st == PSA_SUCCESS) {
        st = psa_aead_encrypt(kid, PSA_ALG_GCM, iv, sizeof(iv), NULL, 0,
                              (const uint8_t *)plain, plen, ct, plen + 16, &out_len);
        psa_destroy_key(kid);
    }
    if (st != PSA_SUCCESS || out_len < 16) {
        free(ct);
        return false;
    }
    size_t ct_only = out_len - 16;

    unsigned char iv_b64[32], tag_b64[32];
    size_t ivl = 0, tgl = 0, ctl = 0;
    size_t ct_cap = ((ct_only + 2) / 3) * 4 + 8;
    unsigned char *ct_b64 = heap_caps_malloc(ct_cap, MALLOC_CAP_SPIRAM);
    if (!ct_b64) { free(ct); return false; }

    mbedtls_base64_encode(iv_b64, sizeof(iv_b64), &ivl, iv, sizeof(iv));
    mbedtls_base64_encode(tag_b64, sizeof(tag_b64), &tgl, ct + ct_only, 16);
    mbedtls_base64_encode(ct_b64, ct_cap, &ctl, ct, ct_only);
    free(ct);

    snprintf(out_json, cap, "{\"iv\":\"%s\",\"ct\":\"%s\",\"tag\":\"%s\"}",
             (char *)iv_b64, (char *)ct_b64, (char *)tag_b64);
    free(ct_b64);
    return true;
}

static void sync_tasks_lan(const char *b_url, const char *b_key)
{
    char *arr = heap_caps_malloc(2560, MALLOC_CAP_SPIRAM);
    char *body = heap_caps_malloc(2620, MALLOC_CAP_SPIRAM);
    if (!arr || !body) { free(arr); free(body); return; }

    int n = tasks_collect_sync_json(TASK_SYNC_LUMEN, arr, 2560, 12, true);
    if (n > 0) {
        snprintf(body, 2620, "{\"envelopes\":%s}", arr);
        char url[160];
        snprintf(url, sizeof(url), "%s/v1/tasks/sync", b_url);
        char *resp = NULL;
        int st = http_req_psram(url, HTTP_METHOD_POST, b_key, "application/json",
                                body, (int)strlen(body), 2200, &resp, HTTP_SMALL_MAX);
        if (st == 401) {
            xSemaphoreTake(s_lock, portMAX_DELAY);
            s_bridge_key[0] = '\0';
            s_bridge_mode = HUB_BRIDGE_ALONE;
            xSemaphoreGive(s_lock);
            schedule_save();
        } else if (st == 200 && resp) {
            cJSON *sent = cJSON_Parse(arr);
            int sn = cJSON_GetArraySize(sent);
            for (int i = 0; i < sn; i++) {
                const char *eid = cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetArrayItem(sent, i), "entity_id"));
                if (eid) tasks_mark_synced(eid, TASK_SYNC_LUMEN);
            }
            cJSON_Delete(sent);
            apply_sync_envelopes(resp);
        }
        free(resp);
    }
    free(arr);
    free(body);
}

static void poll_bridge(void)
{
    char b_url[128], b_key[80], r_url[128], r_key[128], room[32];
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(b_url, s_bridge_url, sizeof(b_url));
    strlcpy(b_key, s_bridge_key, sizeof(b_key));
    strlcpy(r_url, s_relay_url, sizeof(r_url));
    strlcpy(r_key, s_relay_key, sizeof(r_key));
    strlcpy(room, s_room, sizeof(room));
    xSemaphoreGive(s_lock);

    if (!b_key[0]) {
        if (b_url[0] && s_pair_code[0]) {
            char url[160], pbody[96], *resp = NULL;
            snprintf(url, sizeof(url), "%s/v1/pair", b_url);
            snprintf(pbody, sizeof(pbody), "{\"code\":\"%s\",\"device_id\":\"esp32-s3\"}", s_pair_code);
            int st = http_req_psram(url, HTTP_METHOD_POST, NULL, "application/json",
                                    pbody, (int)strlen(pbody), 1800, &resp, 512);
            if (st == 200 && resp) {
                cJSON *j = cJSON_Parse(resp);
                const char *k = j ? cJSON_GetStringValue(cJSON_GetObjectItem(j, "key")) : NULL;
                if (j && cJSON_IsTrue(cJSON_GetObjectItem(j, "ok")) && k && k[0]) {
                    xSemaphoreTake(s_lock, portMAX_DELAY);
                    strlcpy(s_bridge_key, k, sizeof(s_bridge_key));
                    s_bridge_mode = HUB_BRIDGE_LAN;
                    xSemaphoreGive(s_lock);
                    schedule_save();
                    ESP_LOGI(TAG, "pareamento com Lumen concluido");
                    cJSON_Delete(j);
                    free(resp);
                    return;
                }
                cJSON_Delete(j);
            }
            free(resp);
        }
        s_bridge_mode = HUB_BRIDGE_ALONE;
        return;
    }

    if (b_url[0]) {
        char url[160], *resp = NULL;
        snprintf(url, sizeof(url), "%s/v1/ping", b_url);
        int st = http_req_psram(url, HTTP_METHOD_GET, NULL, NULL, NULL, 0, 1200, &resp, 256);
        free(resp);
        if (st == 200) {
            s_bridge_mode = HUB_BRIDGE_LAN;
            sync_tasks_lan(b_url, b_key);
            return;
        }
    }

    if (r_url[0] && r_key[0] && room[0]) {
        char url[192], *resp = NULL;
        snprintf(url, sizeof(url), "%s/v1/bridge/%s", r_url, room);
        int st = http_req_psram(url, HTTP_METHOD_GET, r_key, NULL, NULL, 0, 2200, &resp, HTTP_SMALL_MAX);
        free(resp);
        if (st == 200) {
            s_bridge_mode = HUB_BRIDGE_RELAY;
            char *arr = heap_caps_malloc(1024, MALLOC_CAP_SPIRAM);
            char *enc = heap_caps_malloc(1800, MALLOC_CAP_SPIRAM);
            if (arr && enc && tasks_collect_sync_json(TASK_SYNC_LUMEN, arr, 1024, 4, true) > 0 &&
                encrypt_for_bridge(arr, enc, 1800)) {
                char *p_resp = NULL;
                int pst = http_req_psram(url, HTTP_METHOD_POST, r_key, "application/json",
                                         enc, (int)strlen(enc), 2200, &p_resp, 256);
                if (pst == 200) {
                    cJSON *sent = cJSON_Parse(arr);
                    int sn = cJSON_GetArraySize(sent);
                    for (int i = 0; i < sn; i++) {
                        const char *eid = cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetArrayItem(sent, i), "entity_id"));
                        if (eid) tasks_mark_synced(eid, TASK_SYNC_LUMEN);
                    }
                    cJSON_Delete(sent);
                }
                free(p_resp);
            }
            free(arr);
            free(enc);
            return;
        }
    }
    s_bridge_mode = HUB_BRIDGE_ALONE;
}

static void hub_task(void *arg)
{
    (void)arg;
    int64_t last_usage = -999999999LL;
    int64_t last_agent = 0;
    int64_t last_bridge = 0;
    int64_t last_agenda = -999999999LL;

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        int dec = s_pending_decision;
        if (dec != 0) {
            s_pending_decision = 0;
            send_agent_decision_now(dec == 1 ? "allow" : "deny");
        }

        if (!net_connected() || portal_active()) continue;
        ai_state_t ast = ai_state();
        if (ast == AI_TRANSCRIBING || ast == AI_THINKING || ast == AI_SPEAKING) continue;

        int64_t now = esp_timer_get_time();
        if (now - last_agent >= 5000000LL) {
            last_agent = now;
            poll_agents();
        }
        if (now - last_bridge >= 15000000LL) {
            last_bridge = now;
            poll_bridge();
        }
        if (now - last_usage >= 30000000LL) {
            last_usage = now;
            poll_usage();
        }
        if (now - last_agenda >= 900000000LL) {
            last_agenda = now;
            poll_agenda();
        }
    }
}

void hub_init(void)
{
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    if (!s_save_timer) {
        const esp_timer_create_args_t args = {
            .callback = on_save_timer,
            .arg = NULL,
            .dispatch_method = ESP_TIMER_TASK,
            .name = "hub_save",
            .skip_unhandled_events = false,
        };
        esp_timer_create(&args, &s_save_timer);
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    reset_usage_locked();
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        size_t l = sizeof(s_usage_url);  nvs_get_str(h, "u_url", s_usage_url, &l);
        l = sizeof(s_bridge_url);        nvs_get_str(h, "b_url", s_bridge_url, &l);
        l = sizeof(s_bridge_key);        nvs_get_str(h, "b_key", s_bridge_key, &l);
        l = sizeof(s_relay_url);         nvs_get_str(h, "r_url", s_relay_url, &l);
        l = sizeof(s_relay_key);         nvs_get_str(h, "r_key", s_relay_key, &l);
        l = sizeof(s_room);              nvs_get_str(h, "room", s_room, &l);
        nvs_close(h);
    }
    if (!s_usage_url[0] && CONFIG_HUB_USAGE_URL[0]) strlcpy(s_usage_url, CONFIG_HUB_USAGE_URL, sizeof(s_usage_url));
    if (!s_bridge_url[0] && CONFIG_HUB_BRIDGE_URL[0]) strlcpy(s_bridge_url, CONFIG_HUB_BRIDGE_URL, sizeof(s_bridge_url));
    if (!s_relay_url[0] && CONFIG_HUB_RELAY_URL[0]) strlcpy(s_relay_url, CONFIG_HUB_RELAY_URL, sizeof(s_relay_url));
    if (!s_relay_key[0] && CONFIG_HUB_RELAY_KEY[0]) strlcpy(s_relay_key, CONFIG_HUB_RELAY_KEY, sizeof(s_relay_key));
    bool save_room = false;
    if (!s_room[0]) {
        snprintf(s_room, sizeof(s_room), "pl-%08lx%08lx",
                 (unsigned long)esp_random(), (unsigned long)esp_random());
        save_room = true;
    }
    snprintf(s_pair_code, sizeof(s_pair_code), "%06lu", (unsigned long)(esp_random() % 1000000u));
    xSemaphoreGive(s_lock);
    if (save_room) schedule_save();

    if (xTaskCreateWithCaps(hub_task, "hub", 8192, NULL, 3, NULL,
                            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        ESP_LOGW(TAG, "sem PSRAM para tarefa hub");
    }
}

void hub_set_urls(const char *usage_url, const char *bridge_url,
                  const char *relay_url, const char *relay_key)
{
    if (!s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (usage_url) strlcpy(s_usage_url, usage_url, sizeof(s_usage_url));
    if (bridge_url) strlcpy(s_bridge_url, bridge_url, sizeof(s_bridge_url));
    if (relay_url) strlcpy(s_relay_url, relay_url, sizeof(s_relay_url));
    if (relay_key && relay_key[0]) strlcpy(s_relay_key, relay_key, sizeof(s_relay_key));
    xSemaphoreGive(s_lock);
    schedule_save();
}

void hub_get_urls(char *usage_url, size_t ulen,
                  char *bridge_url, size_t blen,
                  char *relay_url, size_t rlen)
{
    if (!s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (usage_url && ulen) strlcpy(usage_url, s_usage_url, ulen);
    if (bridge_url && blen) strlcpy(bridge_url, s_bridge_url, blen);
    if (relay_url && rlen) strlcpy(relay_url, s_relay_url, rlen);
    xSemaphoreGive(s_lock);
}

void hub_get_bridge_url(char *buf, size_t len)
{
    if (!buf || !len) return;
    buf[0] = '\0';
    if (!s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(buf, s_bridge_url, len);
    xSemaphoreGive(s_lock);
}

void hub_get_bridge_key(char *buf, size_t len)
{
    if (!buf || !len) return;
    buf[0] = '\0';
    if (!s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(buf, s_bridge_key, len);
    xSemaphoreGive(s_lock);
}

void hub_get_room(char *buf, size_t len)
{
    if (!buf || !len) return;
    buf[0] = '\0';
    if (!s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(buf, s_room, len);
    xSemaphoreGive(s_lock);
}

hub_bridge_mode_t hub_bridge_mode(void) { return s_bridge_mode; }

const char *hub_bridge_mode_label(void)
{
    if (s_bridge_mode == HUB_BRIDGE_LAN) return "Lumen LAN";
    if (s_bridge_mode == HUB_BRIDGE_RELAY) return "Lumen Relay";
    return "Sozinha";
}

bool hub_is_paired(void)
{
    if (!s_lock) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool ok = s_bridge_key[0] != '\0';
    xSemaphoreGive(s_lock);
    return ok;
}

const char *hub_pair_code(void) { return s_pair_code; }

void hub_regen_pair_code(void)
{
    if (!s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    snprintf(s_pair_code, sizeof(s_pair_code), "%06lu", (unsigned long)(esp_random() % 1000000u));
    xSemaphoreGive(s_lock);
}

void hub_revoke_pairing(void)
{
    if (!s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_bridge_key[0] = '\0';
    s_bridge_mode = HUB_BRIDGE_ALONE;
    xSemaphoreGive(s_lock);
    schedule_save();
}

static bool play_wav_from_b64(const char *wav_b64, int fallback_sr)
{
    if (!wav_b64 || !wav_b64[0]) return false;
    size_t blen = strlen(wav_b64);
    size_t max_raw = (blen * 3) / 4 + 16;
    uint8_t *raw = heap_caps_malloc(max_raw, MALLOC_CAP_SPIRAM);
    if (!raw) return false;
    size_t raw_len = 0;
    int rc = mbedtls_base64_decode(raw, max_raw, &raw_len,
                                   (const unsigned char *)wav_b64, blen);
    if (rc != 0 || raw_len <= 44) {
        free(raw);
        return false;
    }
    int sr = fallback_sr > 0 ? fallback_sr : 22050;
    int offset = 0;
    if (memcmp(raw, "RIFF", 4) == 0 && memcmp(raw + 8, "WAVE", 4) == 0) {
        uint32_t hdr_sr = (uint32_t)raw[24] | ((uint32_t)raw[25] << 8) |
                          ((uint32_t)raw[26] << 16) | ((uint32_t)raw[27] << 24);
        if (hdr_sr >= 8000 && hdr_sr <= 48000) sr = (int)hdr_sr;
        offset = 44;
    }
    int samples = (int)((raw_len - (size_t)offset) / 2);
    bool played = audio_play_pcm16((const int16_t *)(raw + offset), samples, sr);
    free(raw);
    return played;
}

static bool bridge_voice_request(const char *ctype, const char *body, int body_len,
                                 char *out_heard, size_t hl,
                                 char *out_ans, size_t al)
{
    if (s_bridge_mode != HUB_BRIDGE_LAN) return false;
    char b_url[128], b_key[80];
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(b_url, s_bridge_url, sizeof(b_url));
    strlcpy(b_key, s_bridge_key, sizeof(b_key));
    xSemaphoreGive(s_lock);
    if (!b_url[0] || !b_key[0]) return false;

    char url[160];
    snprintf(url, sizeof(url), "%s/v1/voice", b_url);
    char *resp = NULL;
    int st = http_req_psram(url, HTTP_METHOD_POST, b_key, ctype,
                            body, body_len, 12000, &resp, HTTP_VOICE_MAX);
    if (st != 200 || !resp) {
        free(resp);
        s_bridge_mode = HUB_BRIDGE_ALONE;
        return false;
    }

    cJSON *j = cJSON_Parse(resp);
    free(resp);
    if (!j) return false;
    bool ok = cJSON_IsTrue(cJSON_GetObjectItem(j, "ok"));
    const char *hd = cJSON_GetStringValue(cJSON_GetObjectItem(j, "heard"));
    const char *an = cJSON_GetStringValue(cJSON_GetObjectItem(j, "answer"));
    const char *wb = cJSON_GetStringValue(cJSON_GetObjectItem(j, "wav_b64"));
    cJSON *sr_j = cJSON_GetObjectItem(j, "sample_rate");
    int sr = cJSON_IsNumber(sr_j) ? sr_j->valueint : 22050;
    if (ok && an && an[0]) {
        if (out_heard && hl && hd && hd[0]) strlcpy(out_heard, hd, hl);
        if (out_ans && al) strlcpy(out_ans, an, al);
        if (wb && wb[0]) play_wav_from_b64(wb, sr);
        cJSON_Delete(j);
        return true;
    }
    cJSON_Delete(j);
    return false;
}

bool hub_bridge_ask_wav(const uint8_t *wav, int wav_len,
                        char *out_heard, size_t hl,
                        char *out_ans, size_t al)
{
    return wav && wav_len > 44 &&
           bridge_voice_request("audio/wav", (const char *)wav, wav_len, out_heard, hl, out_ans, al);
}

bool hub_bridge_ask_text(const char *prompt, char *out_ans, size_t al)
{
    if (!prompt || !prompt[0]) return false;
    cJSON *req = cJSON_CreateObject();
    cJSON_AddStringToObject(req, "text", prompt);
    char *body = cJSON_PrintUnformatted(req);
    cJSON_Delete(req);
    if (!body) return false;
    bool ok = bridge_voice_request("application/json", body, (int)strlen(body), NULL, 0, out_ans, al);
    free(body);
    return ok;
}

bool hub_usage_snapshot(hub_usage_t *out)
{
    if (!out || !s_lock) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_usage;
    xSemaphoreGive(s_lock);
    if (!out->has_data) {
        out->claude_5h_pct = out->claude_5h_min = out->claude_wk_pct = out->claude_wk_min = -1;
        out->codex_5h_pct = out->codex_5h_min = out->codex_wk_pct = out->codex_wk_min = -1;
        out->ag_5h_pct = out->ag_5h_min = out->ag_wk_pct = out->ag_wk_min = -1;
    }
    return out->has_data;
}

bool hub_agenda_idle(char *buf, size_t len)
{
    if (!buf || !len) return false;
    buf[0] = '\0';
    if (!s_lock) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_agenda_count > 0) {
        if (s_agenda[0].time[0]) snprintf(buf, len, "Agenda · %s %s", s_agenda[0].time, s_agenda[0].title);
        else snprintf(buf, len, "Agenda · %s", s_agenda[0].title);
    }
    bool has = (s_agenda_count > 0);
    xSemaphoreGive(s_lock);
    return has;
}

bool hub_alert_active(void) { return s_agent_panel != NULL; }

// ---------- UI LVGL ----------

static lv_obj_t *make_lbl(lv_obj_t *parent, const lv_font_t *font, uint32_t hex, const char *txt)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(hex), 0);
    lv_label_set_text(l, txt);
    return l;
}

static void add_back_btn(lv_obj_t *parent, lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, 108, 42);
    lv_obj_align(b, LV_ALIGN_TOP_RIGHT, -22, 12);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x1C1B19), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(0x33312E), 0);
    lv_obj_set_style_radius(b, 21, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = make_lbl(b, &font_inter_20, 0xE99A3D, "Voltar");
    lv_obj_center(l);
}

static void fmt_reset(int mins, char *out, size_t len)
{
    if (mins < 0) strlcpy(out, "zera em —", len);
    else if (mins >= 1440) snprintf(out, len, "zera em %dd %dh", mins / 1440, (mins % 1440) / 60);
    else if (mins >= 60) snprintf(out, len, "zera em %dh %02dmin", mins / 60, mins % 60);
    else snprintf(out, len, "zera em %dmin", mins);
}

static void add_segmented_bar(lv_obj_t *card, int pct, int y)
{
    enum { K_SEGS = 40, K_W = 7, K_GAP = 3 };
    int clamped = pct < 0 ? 0 : (pct > 100 ? 100 : pct);
    int filled = (clamped * K_SEGS + 50) / 100;
    for (int i = 0; i < K_SEGS; i++) {
        lv_obj_t *seg = lv_obj_create(card);
        lv_obj_remove_style_all(seg);
        lv_obj_set_size(seg, K_W, 8);
        lv_obj_set_pos(seg, 16 + i * (K_W + K_GAP), y);
        lv_obj_set_style_radius(seg, 2, 0);
        lv_obj_set_style_bg_opa(seg, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(
            seg,
            lv_color_hex(i < filled ? 0xE99A3D : 0x050505),
            0);
    }
}

static void add_quota_row(lv_obj_t *card, const char *lbl, int pct, int reset_min, int y)
{
    char pstr[16], rstr[32];
    if (pct >= 0) snprintf(pstr, sizeof(pstr), "%d%%", pct > 100 ? 100 : pct);
    else strlcpy(pstr, "—", sizeof(pstr));
    fmt_reset(reset_min, rstr, sizeof(rstr));

    lv_obj_t *l = make_lbl(card, &font_inter_20, 0xF3EEE6, lbl);
    lv_obj_set_pos(l, 16, y);

    lv_obj_t *r = make_lbl(card, &font_inter_20, 0xAAA6A0, rstr);
    lv_obj_set_pos(r, 88, y);

    lv_obj_t *pv = make_lbl(card, &font_inter_20, pct >= 0 ? 0xE99A3D : 0xAAA6A0, pstr);
    lv_obj_align(pv, LV_ALIGN_TOP_RIGHT, -16, y);

    add_segmented_bar(card, pct, y + 25);
}

static void on_usage_back(lv_event_t *e) { (void)e; hub_usage_ui_close(); }
static void on_open_pair(lv_event_t *e) { (void)e; hub_usage_ui_close(); hub_pair_ui_open(); }

static void add_provider_card(lv_obj_t *parent, const char *name, bool stale,
                              int p5h, int m5h, int pwk, int mwk, int y)
{
    lv_obj_t *card = lv_obj_create(parent);
    lv_obj_remove_style_all(card);
    lv_obj_set_size(card, 432, 114);
    lv_obj_set_pos(card, 24, y);
    lv_obj_set_style_radius(card, 14, 0);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x161412), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(0x33312E), 0);

    lv_obj_t *hdr = make_lbl(card, &font_inter_24, 0xF3EEE6, name);
    lv_obj_set_pos(hdr, 16, 6);
    const char *badge = (p5h < 0 && pwk < 0) ? "SEM DADO" : (stale ? "CACHED" : "AO VIVO");
    lv_obj_t *sh = make_lbl(card, &font_inter_20, 0x85817B, badge);
    lv_obj_align(sh, LV_ALIGN_TOP_RIGHT, -16, 8);

    add_quota_row(card, "5 h", p5h, m5h, 35);
    add_quota_row(card, "Sem.", pwk, mwk, 73);
}

void hub_usage_ui_open(void)
{
    if (s_usage_panel) hub_usage_ui_close();
    hub_usage_t u;
    hub_usage_snapshot(&u);

    s_usage_panel = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_usage_panel);
    lv_obj_set_size(s_usage_panel, 480, 480);
    lv_obj_set_style_bg_color(s_usage_panel, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_usage_panel, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_usage_panel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_usage_panel, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *t = make_lbl(s_usage_panel, &font_inter_36, 0xF3EEE6, "Uso");
    lv_obj_set_pos(t, 24, 8);

    const char *st_txt = !u.has_data ? "Sem dados do PC"
                         : !u.online ? "Offline · Cache"
                         : u.via_relay ? "Via relay"
                                       : "PC na rede";
    lv_obj_t *sub = make_lbl(s_usage_panel, &font_inter_20, u.online ? 0xE99A3D : 0xAAA6A0, st_txt);
    lv_obj_set_pos(sub, 24, 52);
    add_back_btn(s_usage_panel, on_usage_back);

    add_provider_card(s_usage_panel, "Claude", u.claude_stale,
                      u.claude_5h_pct, u.claude_5h_min, u.claude_wk_pct, u.claude_wk_min, 84);
    add_provider_card(s_usage_panel, "Codex", u.codex_stale,
                      u.codex_5h_pct, u.codex_5h_min, u.codex_wk_pct, u.codex_wk_min, 206);
    add_provider_card(s_usage_panel, "Antigravity", u.ag_stale,
                      u.ag_5h_pct, u.ag_5h_min, u.ag_wk_pct, u.ag_wk_min, 328);

    lv_obj_t *pbtn = lv_button_create(s_usage_panel);
    lv_obj_remove_style_all(pbtn);
    lv_obj_set_size(pbtn, 300, 32);
    lv_obj_align(pbtn, LV_ALIGN_BOTTOM_LEFT, 24, -6);
    lv_obj_add_event_cb(pbtn, on_open_pair, LV_EVENT_CLICKED, NULL);
    char bbuf[64];
    snprintf(bbuf, sizeof(bbuf), "Ponte: %s · Parear", hub_bridge_mode_label());
    make_lbl(pbtn, &font_inter_20, 0xAAA6A0, bbuf);
}

void hub_usage_ui_close(void)
{
    if (s_usage_panel) lv_obj_delete(s_usage_panel);
    s_usage_panel = NULL;
}

bool hub_usage_ui_is_open(void) { return s_usage_panel != NULL; }

static void stop_hold_timer(void)
{
    if (s_hold_timer) lv_timer_delete(s_hold_timer);
    s_hold_timer = NULL;
    s_hold_active = false;
}

static void on_agent_close(lv_event_t *e) { (void)e; hub_agent_ui_close(); }
static void on_agent_quota(lv_event_t *e) { (void)e; hub_agent_ui_close(); hub_usage_ui_open(); }
static void on_agent_deny(lv_event_t *e)
{
    (void)e;
    if (!s_agent_is_preview) s_pending_decision = 2;
    hub_agent_ui_close();
}

static void on_hold_tick(lv_timer_t *t)
{
    (void)t;
    if (!s_hold_active || !s_agent_panel) {
        stop_hold_timer();
        return;
    }
    int elapsed_ms = (int)((esp_timer_get_time() - s_hold_start_us) / 1000);
    if (s_hold_bar) {
        int pct = elapsed_ms * 100 / DANGER_HOLD_MS;
        lv_bar_set_value(s_hold_bar, pct > 100 ? 100 : pct, LV_ANIM_OFF);
    }
    if (hub_approval_gate_allows(true, elapsed_ms)) {
        stop_hold_timer();
        if (!s_agent_is_preview) s_pending_decision = 1;
        hub_agent_ui_close();
    }
}

static void on_approve_press(lv_event_t *e)
{
    (void)e;
    bool danger = s_agent_is_preview ? s_preview_danger : s_agent.app_dangerous;
    if (!danger) return;
    s_hold_active = true;
    s_hold_start_us = esp_timer_get_time();
    if (!s_hold_timer) s_hold_timer = lv_timer_create(on_hold_tick, 40, NULL);
    if (s_hold_btn_lbl) lv_label_set_text(s_hold_btn_lbl, "Segurando...");
}

static void on_approve_release(lv_event_t *e)
{
    (void)e;
    bool danger = s_agent_is_preview ? s_preview_danger : s_agent.app_dangerous;
    if (!danger) {
        if (!s_agent_is_preview) s_pending_decision = 1;
        hub_agent_ui_close();
        return;
    }
    if (s_hold_active) {
        stop_hold_timer();
        if (s_hold_bar) lv_bar_set_value(s_hold_bar, 0, LV_ANIM_OFF);
        if (s_hold_btn_lbl) lv_label_set_text(s_hold_btn_lbl, "Segure 2 s");
    }
}

static void open_agent_panel_impl(void)
{
    if (s_agent_panel) hub_agent_ui_close();

    bool is_app = s_agent_is_preview ? s_preview_app : s_agent.has_approval;
    bool danger = s_agent_is_preview ? s_preview_danger : s_agent.app_dangerous;
    char ag[32], sub[64], cmd[512];
    if (s_agent_is_preview) {
        strlcpy(ag, "Claude Code", sizeof(ag));
        strlcpy(sub, is_app ? "Bash · esp32-s3-amoled-2-16" : "esp32-s3-amoled-2-16", sizeof(sub));
        strlcpy(cmd, "git push origin main --force", sizeof(cmd));
    } else {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        strlcpy(ag, is_app ? s_agent.app_agent : s_agent.turn_agent, sizeof(ag));
        strlcpy(sub, is_app ? s_agent.app_tool : s_agent.turn_project, sizeof(sub));
        strlcpy(cmd, s_agent.app_cmd, sizeof(cmd));
        xSemaphoreGive(s_lock);
    }

    s_agent_panel = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_agent_panel);
    lv_obj_set_size(s_agent_panel, 480, 480);
    lv_obj_set_style_bg_color(s_agent_panel, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_agent_panel, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_agent_panel, 3, 0);
    lv_obj_set_style_border_color(s_agent_panel, lv_color_hex(0xE99A3D), 0);
    lv_obj_add_flag(s_agent_panel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_agent_panel, LV_OBJ_FLAG_SCROLLABLE);

    make_lbl(s_agent_panel, &font_inter_20, 0xE99A3D,
             is_app ? (danger ? "Ação perigosa" : "Aprovar ação") : "Sua vez");
    lv_obj_set_pos(lv_obj_get_child(s_agent_panel, 0), 26, 22);
    add_back_btn(s_agent_panel, on_agent_close);

    lv_obj_t *t = make_lbl(s_agent_panel, &font_inter_36, 0xF3EEE6, ag);
    lv_obj_set_pos(t, 26, 56);
    lv_obj_t *s = make_lbl(s_agent_panel, &font_inter_20, 0xAAA6A0, sub);
    lv_obj_set_pos(s, 26, 104);

    if (is_app) {
        lv_obj_t *box = lv_obj_create(s_agent_panel);
        lv_obj_remove_style_all(box);
        lv_obj_set_size(box, 428, 224);
        lv_obj_set_pos(box, 26, 140);
        lv_obj_set_style_radius(box, 16, 0);
        lv_obj_set_style_bg_color(box, lv_color_hex(0x1C1B19), 0);
        lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
        lv_obj_set_style_pad_all(box, 16, 0);
        lv_obj_set_scroll_dir(box, LV_DIR_VER);

        lv_obj_t *cl = make_lbl(box, &font_inter_20, 0xF3EEE6, cmd);
        lv_obj_set_width(cl, 392);
        lv_label_set_long_mode(cl, LV_LABEL_LONG_MODE_WRAP);

        s_hold_bar = lv_bar_create(s_agent_panel);
        lv_obj_set_size(s_hold_bar, 428, 8);
        lv_obj_set_pos(s_hold_bar, 26, 376);
        lv_bar_set_range(s_hold_bar, 0, 100);
        lv_bar_set_value(s_hold_bar, 0, LV_ANIM_OFF);
        lv_obj_set_style_bg_color(s_hold_bar, lv_color_hex(0x1C1B19), LV_PART_MAIN);
        lv_obj_set_style_bg_color(s_hold_bar, lv_color_hex(0xE99A3D), LV_PART_INDICATOR);

        lv_obj_t *b_ok = lv_button_create(s_agent_panel);
        lv_obj_set_size(b_ok, 232, 64);
        lv_obj_set_pos(b_ok, 26, 396);
        lv_obj_set_style_radius(b_ok, 18, 0);
        lv_obj_set_style_bg_color(b_ok, lv_color_hex(0xE99A3D), 0);
        lv_obj_set_style_bg_opa(b_ok, LV_OPA_COVER, 0);
        lv_obj_set_style_shadow_width(b_ok, 0, 0);
        lv_obj_add_event_cb(b_ok, on_approve_press, LV_EVENT_PRESSED, NULL);
        lv_obj_add_event_cb(b_ok, on_approve_release, LV_EVENT_RELEASED, NULL);
        lv_obj_add_event_cb(b_ok, on_approve_release, LV_EVENT_PRESS_LOST, NULL);
        s_hold_btn_lbl = make_lbl(b_ok, &font_inter_20, 0x000000, danger ? "Segure 2 s" : "Aprovar");
        lv_obj_center(s_hold_btn_lbl);

        lv_obj_t *b_no = lv_button_create(s_agent_panel);
        lv_obj_set_size(b_no, 180, 64);
        lv_obj_set_pos(b_no, 274, 396);
        lv_obj_set_style_radius(b_no, 18, 0);
        lv_obj_set_style_bg_color(b_no, lv_color_hex(0x1C1B19), 0);
        lv_obj_set_style_bg_opa(b_no, LV_OPA_COVER, 0);
        lv_obj_set_style_shadow_width(b_no, 0, 0);
        lv_obj_add_event_cb(b_no, on_agent_deny, LV_EVENT_CLICKED, NULL);
        lv_obj_t *nl = make_lbl(b_no, &font_inter_20, 0xF3EEE6, "Negar");
        lv_obj_center(nl);
    } else {
        lv_obj_t *msg = make_lbl(s_agent_panel, &font_inter_24, 0xF3EEE6,
                                 "O agente terminou a rodada e aguarda você no PC.");
        lv_obj_set_width(msg, 420);
        lv_label_set_long_mode(msg, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_pos(msg, 26, 176);

        lv_obj_t *bq = lv_button_create(s_agent_panel);
        lv_obj_set_size(bq, 206, 68);
        lv_obj_set_pos(bq, 26, 386);
        lv_obj_set_style_radius(bq, 18, 0);
        lv_obj_set_style_bg_color(bq, lv_color_hex(0x1C1B19), 0);
        lv_obj_set_style_bg_opa(bq, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(bq, 1, 0);
        lv_obj_set_style_border_color(bq, lv_color_hex(0x33312E), 0);
        lv_obj_set_style_shadow_width(bq, 0, 0);
        lv_obj_add_event_cb(bq, on_agent_quota, LV_EVENT_CLICKED, NULL);
        lv_obj_t *bql = make_lbl(bq, &font_inter_20, 0xF3EEE6, "Ver cota");
        lv_obj_center(bql);

        lv_obj_t *bd = lv_button_create(s_agent_panel);
        lv_obj_set_size(bd, 206, 68);
        lv_obj_set_pos(bd, 248, 386);
        lv_obj_set_style_radius(bd, 18, 0);
        lv_obj_set_style_bg_color(bd, lv_color_hex(0xE99A3D), 0);
        lv_obj_set_style_bg_opa(bd, LV_OPA_COVER, 0);
        lv_obj_set_style_shadow_width(bd, 0, 0);
        lv_obj_add_event_cb(bd, on_agent_close, LV_EVENT_CLICKED, NULL);
        lv_obj_t *bdl = make_lbl(bd, &font_inter_20, 0x000000, "Dispensar");
        lv_obj_center(bdl);
    }
}

void hub_agent_ui_open(void) { s_agent_is_preview = false; open_agent_panel_impl(); }

void hub_agent_ui_preview(bool approval, bool dangerous)
{
    s_agent_is_preview = true;
    s_preview_app = approval;
    s_preview_danger = dangerous;
    open_agent_panel_impl();
}

void hub_agent_ui_close(void)
{
    stop_hold_timer();
    if (s_agent_panel) lv_obj_delete(s_agent_panel);
    s_agent_panel = NULL;
    s_hold_bar = NULL;
    s_hold_btn_lbl = NULL;
}

bool hub_agent_ui_is_open(void) { return s_agent_panel != NULL; }

static void on_pair_close(lv_event_t *e) { (void)e; hub_pair_ui_close(); }
static void on_pair_new(lv_event_t *e) { (void)e; hub_regen_pair_code(); hub_pair_ui_open(); }
static void on_pair_rev(lv_event_t *e) { (void)e; hub_revoke_pairing(); hub_pair_ui_open(); }

void hub_pair_ui_open(void)
{
    if (s_pair_panel) hub_pair_ui_close();
    s_pair_panel = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_pair_panel);
    lv_obj_set_size(s_pair_panel, 480, 480);
    lv_obj_set_style_bg_color(s_pair_panel, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_pair_panel, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_pair_panel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_pair_panel, LV_OBJ_FLAG_SCROLLABLE);

    make_lbl(s_pair_panel, &font_inter_36, 0xF3EEE6, "Pareamento");
    lv_obj_set_pos(lv_obj_get_child(s_pair_panel, 0), 26, 20);
    add_back_btn(s_pair_panel, on_pair_close);

    lv_obj_t *code = make_lbl(s_pair_panel, &font_inter_80, 0xE99A3D, s_pair_code);
    lv_obj_align(code, LV_ALIGN_TOP_MID, 0, 128);

    char msg[128];
    snprintf(msg, sizeof(msg), "Estado: %s\nLumen %s",
             hub_bridge_mode_label(), hub_is_paired() ? "pareado" : "aguardando código");
    lv_obj_t *ml = make_lbl(s_pair_panel, &font_inter_20, 0xAAA6A0, msg);
    lv_obj_set_style_text_align(ml, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(ml, LV_ALIGN_TOP_MID, 0, 240);

    lv_obj_t *bn = lv_button_create(s_pair_panel);
    lv_obj_set_size(bn, 206, 64);
    lv_obj_set_pos(bn, 26, 388);
    lv_obj_set_style_radius(bn, 18, 0);
    lv_obj_set_style_bg_color(bn, lv_color_hex(0x1C1B19), 0);
    lv_obj_set_style_bg_opa(bn, LV_OPA_COVER, 0);
    lv_obj_set_style_shadow_width(bn, 0, 0);
    lv_obj_add_event_cb(bn, on_pair_new, LV_EVENT_CLICKED, NULL);
    lv_obj_t *bnl = make_lbl(bn, &font_inter_20, 0xF3EEE6, "Novo código");
    lv_obj_center(bnl);

    lv_obj_t *br = lv_button_create(s_pair_panel);
    lv_obj_set_size(br, 206, 64);
    lv_obj_set_pos(br, 248, 388);
    lv_obj_set_style_radius(br, 18, 0);
    lv_obj_set_style_bg_color(br, lv_color_hex(0x1C1B19), 0);
    lv_obj_set_style_bg_opa(br, LV_OPA_COVER, 0);
    lv_obj_set_style_shadow_width(br, 0, 0);
    lv_obj_add_event_cb(br, on_pair_rev, LV_EVENT_CLICKED, NULL);
    lv_obj_t *brl = make_lbl(br, &font_inter_20, 0xE99A3D, "Revogar");
    lv_obj_center(brl);
}

void hub_pair_ui_close(void)
{
    if (s_pair_panel) lv_obj_delete(s_pair_panel);
    s_pair_panel = NULL;
}

bool hub_pair_ui_is_open(void) { return s_pair_panel != NULL; }

void hub_tick_lvgl(void)
{
    if (s_open_agent_req) {
        s_open_agent_req = false;
        hub_agent_ui_open();
    }
}

// ---------- Auto-teste loopback em 127.0.0.1:18737 (!hub test) ----------

static httpd_handle_t s_test_srv = NULL;
static bool s_test_decided = false;

static esp_err_t h_tokens(httpd_req_t *r)
{
    httpd_resp_set_type(r, "application/json");
    httpd_resp_sendstr(r, "{\"claudeSessionPct\":42,\"claudeSessionResetMin\":115,"
                          "\"claudeWeekPct\":18,\"claudeWeekResetMin\":4200,"
                          "\"codexSessionPct\":28,\"codexSessionResetMin\":206,"
                          "\"codexWeekPct\":70,\"codexWeekResetMin\":7673,"
                          "\"claudeStale\":false,\"codexStale\":false}");
    return ESP_OK;
}

static esp_err_t h_agents(httpd_req_t *r)
{
    httpd_resp_set_type(r, "application/json");
    httpd_resp_sendstr(r, "{\"yourTurn\":true,\"turnSeq\":7,\"agent\":\"Claude Code\","
                          "\"project\":\"esp32-s3-amoled-2-16\",\"pendingApproval\":{"
                          "\"id\":\"app-1\",\"agent\":\"Claude Code\",\"tool\":\"Bash\","
                          "\"command\":\"git push --force\",\"dangerous\":true}}");
    return ESP_OK;
}

static esp_err_t h_decide(httpd_req_t *r)
{
    char b[128] = {0};
    int n = httpd_req_recv(r, b, sizeof(b) - 1);
    if (n > 0 && strstr(b, "allow")) s_test_decided = true;
    httpd_resp_set_type(r, "application/json");
    httpd_resp_sendstr(r, "{\"ok\":true}");
    return ESP_OK;
}

static esp_err_t h_agenda(httpd_req_t *r)
{
    httpd_resp_set_type(r, "application/json");
    httpd_resp_sendstr(r, "{\"events\":[{\"time\":\"15:30\",\"title\":\"Reunião ESP32\"}]}");
    return ESP_OK;
}

static esp_err_t h_ping(httpd_req_t *r)
{
    httpd_resp_set_type(r, "application/json");
    httpd_resp_sendstr(r, "{\"ok\":true,\"service\":\"lumen-mock\"}");
    return ESP_OK;
}

static esp_err_t h_pair(httpd_req_t *r)
{
    httpd_resp_set_type(r, "application/json");
    httpd_resp_sendstr(r, "{\"ok\":true,\"key\":\"mockkey_0123456789abcdef0123456789abcd\"}");
    return ESP_OK;
}

static esp_err_t h_tsync(httpd_req_t *r)
{
    char *b = heap_caps_malloc(1024, MALLOC_CAP_SPIRAM);
    if (b) {
        httpd_req_recv(r, b, 1023);
        free(b);
    }
    httpd_resp_set_type(r, "application/json");
    httpd_resp_sendstr(r, "{\"ok\":true,\"envelopes\":[{\"entity_id\":\"lm-100\","
                          "\"payload\":{\"text\":\"Tarefa via Lumen\",\"done\":false,\"due_ts\":0}}]}");
    return ESP_OK;
}

static esp_err_t h_voice(httpd_req_t *r)
{
    char *b = heap_caps_malloc(512, MALLOC_CAP_SPIRAM);
    if (b) { httpd_req_recv(r, b, 511); free(b); }

    // Gera WAV PCM16 22050 Hz de 80 ms na PSRAM para testar audio_play_pcm16().
    const int ns = 1764;
    size_t wlen = 44 + (size_t)ns * 2;
    uint8_t *w = heap_caps_malloc(wlen, MALLOC_CAP_SPIRAM);
    char *b64 = heap_caps_malloc(8192, MALLOC_CAP_SPIRAM);
    char *resp = heap_caps_malloc(9000, MALLOC_CAP_SPIRAM);
    if (!w || !b64 || !resp) {
        free(w); free(b64); free(resp);
        httpd_resp_send_err(r, HTTPD_500_INTERNAL_SERVER_ERROR, "mem");
        return ESP_OK;
    }
    uint32_t data = (uint32_t)(ns * 2);
    memcpy(w, "RIFF", 4); *(uint32_t *)(w + 4) = 36 + data; memcpy(w + 8, "WAVEfmt ", 8);
    *(uint32_t *)(w + 16) = 16; *(uint16_t *)(w + 20) = 1; *(uint16_t *)(w + 22) = 1;
    *(uint32_t *)(w + 24) = 22050; *(uint32_t *)(w + 28) = 44100;
    *(uint16_t *)(w + 32) = 2; *(uint16_t *)(w + 34) = 16;
    memcpy(w + 36, "data", 4); *(uint32_t *)(w + 40) = data;
    int16_t *pcm = (int16_t *)(w + 44);
    for (int i = 0; i < ns; i++) pcm[i] = (int16_t)(9000 * sinf(2.0f * (float)M_PI * 880.0f * i / 22050.0f));
    size_t olen = 0;
    mbedtls_base64_encode((unsigned char *)b64, 8192, &olen, w, wlen);
    free(w);
    snprintf(resp, 9000, "{\"ok\":true,\"heard\":\"oi\",\"answer\":\"Resposta Lumen\",\"sample_rate\":22050,\"wav_b64\":\"%s\"}", b64);
    free(b64);
    httpd_resp_set_type(r, "application/json");
    httpd_resp_sendstr(r, resp);
    free(resp);
    return ESP_OK;
}

bool hub_run_self_test(char *report, size_t len)
{
    if (portal_active()) {
        snprintf(report, len, "ERR portal_active");
        return false;
    }
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.server_port = 18737;
    cfg.ctrl_port = 32769;
    cfg.stack_size = 6144;
    if (httpd_start(&s_test_srv, &cfg) != ESP_OK) {
        snprintf(report, len, "ERR httpd_start");
        return false;
    }
    static const httpd_uri_t uris[] = {
        {"/api/tokens", HTTP_GET, h_tokens, NULL},
        {"/api/agents", HTTP_GET, h_agents, NULL},
        {"/api/agents/decide", HTTP_POST, h_decide, NULL},
        {"/v1/agenda", HTTP_GET, h_agenda, NULL},
        {"/v1/ping", HTTP_GET, h_ping, NULL},
        {"/v1/pair", HTTP_POST, h_pair, NULL},
        {"/v1/tasks/sync", HTTP_POST, h_tsync, NULL},
        {"/v1/voice", HTTP_POST, h_voice, NULL},
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        httpd_register_uri_handler(s_test_srv, &uris[i]);
    }

    char prev_u[128], prev_b[128], prev_bk[80], prev_r[128], prev_rk[128];
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(prev_u, s_usage_url, sizeof(prev_u));
    strlcpy(prev_b, s_bridge_url, sizeof(prev_b));
    strlcpy(prev_bk, s_bridge_key, sizeof(prev_bk));
    strlcpy(prev_r, s_relay_url, sizeof(prev_r));
    strlcpy(prev_rk, s_relay_key, sizeof(prev_rk));
    strlcpy(s_usage_url, "http://127.0.0.1:18737/api/tokens", sizeof(s_usage_url));
    strlcpy(s_bridge_url, "http://127.0.0.1:18737", sizeof(s_bridge_url));
    strlcpy(s_relay_url, "http://127.0.0.1:18737", sizeof(s_relay_url));
    strlcpy(s_relay_key, "test_relay_key_0123456789", sizeof(s_relay_key));
    xSemaphoreGive(s_lock);

    s_test_decided = false;
    bool gate_ok = hub_command_is_dangerous("Bash", "git push --force") &&
                   !hub_approval_gate_allows(true, 900) &&
                   hub_approval_gate_allows(true, 2000);

    char *presp = NULL;
    int pst = http_req_psram("http://127.0.0.1:18737/v1/pair", HTTP_METHOD_POST, NULL,
                             "application/json", "{\"code\":\"123456\",\"device_id\":\"esp32\"}",
                             39, 1500, &presp, 512);
    bool pair_ok = false;
    if (pst == 200 && presp) {
        cJSON *pj = cJSON_Parse(presp);
        const char *k = cJSON_GetStringValue(cJSON_GetObjectItem(pj, "key"));
        if (k && k[0]) {
            xSemaphoreTake(s_lock, portMAX_DELAY);
            strlcpy(s_bridge_key, k, sizeof(s_bridge_key));
            xSemaphoreGive(s_lock);
            pair_ok = true;
        }
        cJSON_Delete(pj);
    }
    free(presp);

    poll_usage();
    poll_agents();
    send_agent_decision_now("allow");
    s_open_agent_req = false;
    poll_agenda();
    poll_bridge();

    hub_usage_t us;
    hub_usage_snapshot(&us);
    char abuf[96] = "";
    hub_agenda_idle(abuf, sizeof(abuf));

    int before_tot = tasks_total_count();
    tasks_add("Tarefa local hub");
    sync_tasks_lan("http://127.0.0.1:18737", s_bridge_key);
    int mid_tot = tasks_total_count();
    // Segunda chamada com mesmo UID nao pode duplicar a tarefa recebida.
    tasks_upsert_remote("lm-100", "Tarefa via Lumen", false, 0, TASK_SYNC_LUMEN);
    int after_tot = tasks_total_count();
    bool dedup_ok = (mid_tot == before_tot + 2) && (after_tot == mid_tot);
    char unused_m[64];
    tasks_complete_match("Tarefa local hub", unused_m, sizeof(unused_m));
    tasks_complete_match("Tarefa via Lumen", unused_m, sizeof(unused_m));
    if (before_tot == 0) tasks_clear_all();

    char vans[128] = "";
    bool voice_ok = hub_bridge_ask_text("Oi", vans, sizeof(vans)) && strstr(vans, "Lumen") != NULL;

    httpd_stop(s_test_srv);
    s_test_srv = NULL;

    poll_usage();
    hub_usage_t us_off;
    hub_usage_snapshot(&us_off);
    bool off_ok = !us_off.online;
    bool fb_ok = !hub_bridge_ask_text("Oi", vans, sizeof(vans));

    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(s_usage_url, prev_u, sizeof(s_usage_url));
    strlcpy(s_bridge_url, prev_b, sizeof(s_bridge_url));
    strlcpy(s_bridge_key, prev_bk, sizeof(s_bridge_key));
    strlcpy(s_relay_url, prev_r, sizeof(s_relay_url));
    strlcpy(s_relay_key, prev_rk, sizeof(s_relay_key));
    reset_usage_locked();
    s_agenda_count = 0;
    s_agent.has_approval = false;
    s_agent.your_turn = false;
    s_open_agent_req = false;
    s_bridge_mode = HUB_BRIDGE_ALONE;
    xSemaphoreGive(s_lock);

    snprintf(report, len,
             "gate=%d pair=%d usage=%d agenda=%d decide=%d dedup=%d voice=%d off=%d fb=%d bridge=%s",
             gate_ok ? 1 : 0, pair_ok ? 1 : 0, (us.claude_5h_pct == 42 && us.codex_wk_pct == 70) ? 1 : 0,
             strstr(abuf, "15:30") != NULL ? 1 : 0, s_test_decided ? 1 : 0, dedup_ok ? 1 : 0,
             voice_ok ? 1 : 0, off_ok ? 1 : 0, fb_ok ? 1 : 0, vans);
    return gate_ok && pair_ok && (us.claude_5h_pct == 42) && s_test_decided && dedup_ok && voice_ok && off_ok && fb_ok;
}
