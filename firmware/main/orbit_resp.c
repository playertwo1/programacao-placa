#include "orbit_int.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "http_util.h"

static const char *TAG = "orbit_resp";

#define MAX_RESP_BYTES 10240

typedef struct {
    orbit_resp_estado_t estado;
    uint32_t geracao;  // muda a cada geração/cancelamento: tarefas antigas percebem e saem
    char ref[17], job[17];
    char erro[8];
    char texto[ORBIT_RESP_TEXTO_MAX];
    int n_opcoes, sel;
    struct {
        char titulo[ORBIT_RESP_TITULO_MAX];
        char texto[ORBIT_RESP_TEXTO_MAX];
    } opcoes[ORBIT_RESP_OPCOES_MAX];
} resp_t;

typedef struct {
    char estado[12], job[17], erro[8];
    char texto[ORBIT_RESP_TEXTO_MAX];
    int n_opcoes;
    struct {
        char titulo[ORBIT_RESP_TITULO_MAX];
        char texto[ORBIT_RESP_TEXTO_MAX];
    } opcoes[ORBIT_RESP_OPCOES_MAX];
} resp_res_t;

static resp_t *s_resp;

static resp_t *resp_get(void)  // com lock
{
    if (!s_resp) s_resp = orbit_aloc(sizeof *s_resp);
    return s_resp;
}

static void resp_mudar(orbit_resp_estado_t e, const char *erro)  // com lock
{
    s_resp->estado = e;
    snprintf(s_resp->erro, sizeof s_resp->erro, "%s", erro ? erro : "");
    orbit_bump_versao();
}

// SHA-256 mínimo (FIPS 180-4), sem depender de mbedtls: o mesmo código roda na placa e no simulador.
static uint32_t rotd(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

static void sha256_bloco(uint32_t h[8], const uint8_t *p)
{
    static const uint32_t K[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
        0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
    uint32_t w[64];
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = rotd(w[i - 15], 7) ^ rotd(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotd(w[i - 2], 17) ^ rotd(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], cc = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = hh + (rotd(e, 6) ^ rotd(e, 11) ^ rotd(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
        uint32_t t2 = (rotd(a, 2) ^ rotd(a, 13) ^ rotd(a, 22)) + ((a & b) ^ (a & cc) ^ (b & cc));
        hh = g; g = f; f = e; e = d + t1; d = cc; cc = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += cc; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

void orbit_resp_sha(const char *texto, char *sha17)
{
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    const uint8_t *m = (const uint8_t *)(texto ? texto : "");
    size_t n = strlen((const char *)m), i = 0;
    for (; i + 64 <= n; i += 64) sha256_bloco(h, m + i);
    uint8_t fim[128] = {0};
    size_t resto = n - i;
    memcpy(fim, m + i, resto);
    fim[resto] = 0x80;
    size_t total = resto + 1 + 8 <= 64 ? 64 : 128;
    uint64_t bits = (uint64_t)n * 8;
    for (int k = 0; k < 8; k++) fim[total - 1 - k] = (uint8_t)(bits >> (8 * k));
    sha256_bloco(h, fim);
    if (total == 128) sha256_bloco(h, fim + 64);
    snprintf(sha17, 17, "%08x%08x", (unsigned)h[0], (unsigned)h[1]);
}

// Lê a resposta de .../draft (até 3 opções diferentes ou texto único).
static bool resp_ler_json(const char *json, resp_res_t *out)
{
    memset(out, 0, sizeof *out);
    if (!json || strlen(json) > MAX_RESP_BYTES) return false;
    cJSON *j = cJSON_Parse(json);
    if (!cJSON_IsObject(j)) { cJSON_Delete(j); return false; }
    const cJSON *st = cJSON_GetObjectItemCaseSensitive(j, "state");
    const cJSON *jb = cJSON_GetObjectItemCaseSensitive(j, "job");
    const cJSON *tx = cJSON_GetObjectItemCaseSensitive(j, "text");
    const cJSON *op = cJSON_GetObjectItemCaseSensitive(j, "options");
    const cJSON *er = cJSON_GetObjectItemCaseSensitive(j, "error");
    bool ok = cJSON_IsString(st) && st->valuestring && strlen(st->valuestring) < sizeof out->estado;
    if (ok) snprintf(out->estado, sizeof out->estado, "%s", st->valuestring);
    if (ok && cJSON_IsString(jb) && jb->valuestring && strlen(jb->valuestring) <= 16)
        snprintf(out->job, sizeof out->job, "%s", jb->valuestring);
    if (ok && cJSON_IsArray(op)) {
        const cJSON *item;
        cJSON_ArrayForEach(item, op) {
            if (out->n_opcoes >= ORBIT_RESP_OPCOES_MAX) break;
            if (!cJSON_IsObject(item)) continue;
            const cJSON *ot = cJSON_GetObjectItemCaseSensitive(item, "title");
            const cJSON *ox = cJSON_GetObjectItemCaseSensitive(item, "text");
            if (!cJSON_IsString(ox) || !ox->valuestring || !ox->valuestring[0]) continue;
            int idx = out->n_opcoes++;
            orbit_copiar_utf8(out->opcoes[idx].titulo, sizeof out->opcoes[idx].titulo,
                              (cJSON_IsString(ot) && ot->valuestring) ? ot->valuestring : "");
            orbit_copiar_utf8(out->opcoes[idx].texto, sizeof out->opcoes[idx].texto, ox->valuestring);
        }
    }
    if (ok && cJSON_IsString(tx) && tx->valuestring && tx->valuestring[0]) {
        orbit_copiar_utf8(out->texto, sizeof out->texto, tx->valuestring);
    } else if (ok && out->n_opcoes > 0) {
        orbit_copiar_utf8(out->texto, sizeof out->texto, out->opcoes[0].texto);
    }
    if (ok && cJSON_IsString(er) && er->valuestring)
        snprintf(out->erro, sizeof out->erro, "%s", er->valuestring);
    cJSON_Delete(j);
    return ok && strcmp(out->estado, "none") != 0;
}

static void resp_gerar_tarefa(void *arg)
{
    uint32_t geracao = (uint32_t)(uintptr_t)arg;
    char base[160], chave[96], url[240];
    orbit_acesso(base, sizeof base, chave, sizeof chave);
    orbit_lock();
    snprintf(url, sizeof url, "%s/api/device/messages/%s/draft", base, s_resp->ref);
    orbit_unlock();
    char *resp = NULL;
    int st = http_request_psram(url, HTTP_METHOD_POST, chave, "application/json", "{}", 2, 10000, &resp, MAX_RESP_BYTES + 1);
    resp_res_t *res = orbit_aloc(sizeof *res);
    bool ok = res && (st == 200 || st == 202) && resp_ler_json(resp, res);
    free(resp);
    if (!res) {
        orbit_lock();
        if (s_resp->geracao == geracao) resp_mudar(ORBIT_RESP_FALHOU, "rede");
        orbit_unlock();
        vTaskDelete(NULL);
        return;
    }
    if (!ok) {
        orbit_lock();
        if (s_resp->geracao == geracao) resp_mudar(ORBIT_RESP_FALHOU, st == 404 ? "mudou" : st == 429 ? "ocupado" : "rede");
        orbit_unlock();
        free(res);
        vTaskDelete(NULL);
        return;
    }
    for (int tent = 0; tent < 40 && !strcmp(res->estado, "running"); tent++) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        orbit_lock();
        bool viva = s_resp->geracao == geracao;
        orbit_unlock();
        if (!viva) break;
        resp = NULL;
        st = http_request_psram(url, HTTP_METHOD_GET, chave, NULL, NULL, 0, 8000, &resp, MAX_RESP_BYTES + 1);
        ok = st == 200 && resp_ler_json(resp, res);
        free(resp);
        if (!ok) { strcpy(res->estado, "failed"); strcpy(res->erro, st == 404 ? "mudou" : "rede"); break; }
    }
    if (!strcmp(res->estado, "running")) { strcpy(res->estado, "failed"); strcpy(res->erro, "tempo"); }

    orbit_lock();
    if (s_resp->geracao == geracao) {
        if (!strcmp(res->estado, "ready")) {
            snprintf(s_resp->job, sizeof s_resp->job, "%s", res->job);
            s_resp->n_opcoes = res->n_opcoes;
            s_resp->sel = 0;
            for (int i = 0; i < res->n_opcoes && i < ORBIT_RESP_OPCOES_MAX; i++) {
                snprintf(s_resp->opcoes[i].titulo, sizeof s_resp->opcoes[i].titulo, "%s", res->opcoes[i].titulo);
                snprintf(s_resp->opcoes[i].texto, sizeof s_resp->opcoes[i].texto, "%s", res->opcoes[i].texto);
            }
            snprintf(s_resp->texto, sizeof s_resp->texto, "%s", res->texto);
            resp_mudar(ORBIT_RESP_PRONTA, NULL);
        } else {
            resp_mudar(ORBIT_RESP_FALHOU, res->erro[0] ? res->erro : "ia");
        }
    }
    orbit_unlock();
    free(res);
    vTaskDelete(NULL);
}

bool orbit_resp_gerar(const char *ref)
{
    if (!ref || strlen(ref) != 16) return false;
    orbit_garantir_lock();
    orbit_lock();
    resp_t *r = resp_get();
    bool pode = r && r->estado != ORBIT_RESP_ENVIANDO && orbit_url_da_rede_locked()[0];
    uint32_t geracao = 0;
    if (pode) {
        geracao = ++r->geracao;
        memcpy(r->ref, ref, 17);
        r->job[0] = 0;
        r->texto[0] = 0;
        r->n_opcoes = 0;
        r->sel = 0;
        resp_mudar(ORBIT_RESP_GERANDO, NULL);
    }
    orbit_unlock();
    if (!pode) return false;
    if (xTaskCreate(resp_gerar_tarefa, "orbit_rg", 6144, (void *)(uintptr_t)geracao, 3, NULL) != pdPASS) {
        orbit_lock();
        resp_mudar(ORBIT_RESP_FALHOU, "rede");
        orbit_unlock();
        return false;
    }
    return true;
}

static void resp_enviar_tarefa(void *arg)
{
    uint32_t geracao = (uint32_t)(uintptr_t)arg;
    char base[160], chave[96], url[240], corpo[80], sha[17];
    orbit_acesso(base, sizeof base, chave, sizeof chave);
    if (!base[0]) {
        orbit_lock();
        if (s_resp->geracao == geracao && s_resp->estado == ORBIT_RESP_ENVIANDO) resp_mudar(ORBIT_RESP_NAO_ENVIADO, "rede");
        orbit_unlock();
        vTaskDelete(NULL);
        return;
    }
    orbit_lock();
    snprintf(url, sizeof url, "%s/api/device/messages/%s/send", base, s_resp->ref);
    orbit_resp_sha(s_resp->texto, sha);
    snprintf(corpo, sizeof corpo, "{\"job\":\"%s\",\"sha\":\"%s\"}", s_resp->job, sha);
    orbit_unlock();
    char *resp = NULL;
    int st = http_request_psram(url, HTTP_METHOD_POST, chave, "application/json", corpo, (int)strlen(corpo), 70000, &resp, 512);
    orbit_resp_estado_t novo = ORBIT_RESP_INCERTO;
    if (st > 0 && resp) {
        cJSON *j = cJSON_Parse(resp);
        if (cJSON_IsObject(j)) {
            const cJSON *sent = cJSON_GetObjectItemCaseSensitive(j, "sent");
            const cJSON *inc = cJSON_GetObjectItemCaseSensitive(j, "uncertain");
            if (st == 200 && cJSON_IsTrue(sent)) novo = ORBIT_RESP_ENVIADO;
            else if (cJSON_IsTrue(inc)) novo = ORBIT_RESP_INCERTO;
            else if (cJSON_IsFalse(sent)) novo = ORBIT_RESP_NAO_ENVIADO;
        }
        cJSON_Delete(j);
    }
    free(resp);
    if (novo != ORBIT_RESP_ENVIADO) ESP_LOGW(TAG, "resposta: envio sem confirmação (http %d, estado %d)", st, (int)novo);
    orbit_lock();
    if (s_resp->geracao == geracao && s_resp->estado == ORBIT_RESP_ENVIANDO) resp_mudar(novo, NULL);
    orbit_unlock();
    if (novo == ORBIT_RESP_ENVIADO) orbit_sincronizar_agora();
    vTaskDelete(NULL);
}

bool orbit_resp_enviar(void)
{
    orbit_garantir_lock();
    orbit_lock();
    resp_t *r = resp_get();
    bool pode = r && (r->estado == ORBIT_RESP_PRONTA || r->estado == ORBIT_RESP_NAO_ENVIADO) && r->job[0] && orbit_url_da_rede_locked()[0];
    uint32_t geracao = 0;
    if (pode) {
        geracao = r->geracao;
        resp_mudar(ORBIT_RESP_ENVIANDO, NULL);
    }
    orbit_unlock();
    if (!pode) return false;
    if (xTaskCreate(resp_enviar_tarefa, "orbit_rs", 5120, (void *)(uintptr_t)geracao, 3, NULL) != pdPASS) {
        orbit_lock();
        resp_mudar(ORBIT_RESP_NAO_ENVIADO, NULL);
        orbit_unlock();
        return false;
    }
    return true;
}

void orbit_resp_cancelar(void)
{
    orbit_garantir_lock();
    orbit_lock();
    resp_t *r = resp_get();
    if (r && r->estado != ORBIT_RESP_ENVIANDO) {
        r->geracao++;
        r->texto[0] = 0;
        r->job[0] = 0;
        r->n_opcoes = 0;
        r->sel = 0;
        resp_mudar(ORBIT_RESP_NENHUMA, NULL);
    }
    orbit_unlock();
}

int orbit_resp_opcoes_qtd(void)
{
    orbit_garantir_lock();
    orbit_lock();
    resp_t *r = resp_get();
    int n = r ? r->n_opcoes : 0;
    orbit_unlock();
    return n;
}

int orbit_resp_selecionada(void)
{
    orbit_garantir_lock();
    orbit_lock();
    resp_t *r = resp_get();
    int s = r ? r->sel : 0;
    orbit_unlock();
    return s;
}

size_t orbit_resp_opcao(int idx, char *titulo, size_t nt, char *texto, size_t nx)
{
    if (titulo && nt) titulo[0] = 0;
    if (texto && nx) texto[0] = 0;
    orbit_garantir_lock();
    orbit_lock();
    resp_t *r = resp_get();
    size_t k = 0;
    if (r && idx >= 0 && idx < r->n_opcoes) {
        if (titulo && nt) snprintf(titulo, nt, "%s", r->opcoes[idx].titulo);
        if (texto && nx) {
            snprintf(texto, nx, "%s", r->opcoes[idx].texto);
            k = strlen(texto);
        }
    }
    orbit_unlock();
    return k;
}

bool orbit_resp_selecionar(int idx)
{
    orbit_garantir_lock();
    orbit_lock();
    resp_t *r = resp_get();
    bool ok = r && (r->estado == ORBIT_RESP_PRONTA || r->estado == ORBIT_RESP_NAO_ENVIADO) &&
              idx >= 0 && idx < r->n_opcoes;
    if (ok) {
        r->sel = idx;
        snprintf(r->texto, sizeof r->texto, "%s", r->opcoes[idx].texto);
        orbit_bump_versao();
    }
    orbit_unlock();
    return ok;
}

orbit_resp_estado_t orbit_resp_estado(char *erro, size_t erro_n)
{
    orbit_garantir_lock();
    orbit_lock();
    resp_t *r = resp_get();
    orbit_resp_estado_t e = r ? r->estado : ORBIT_RESP_NENHUMA;
    if (erro && erro_n) snprintf(erro, erro_n, "%s", r ? r->erro : "");
    orbit_unlock();
    return e;
}

size_t orbit_resp_texto(char *dst, size_t n)
{
    orbit_garantir_lock();
    orbit_lock();
    resp_t *r = resp_get();
    if (r && n) snprintf(dst, n, "%s", r->texto); else if (n) dst[0] = 0;
    size_t k = n ? strlen(dst) : 0;
    orbit_unlock();
    return k;
}

// ---- Histórico da conversa aberta ----
typedef struct {
    orbit_hist_estado_t estado;
    uint32_t geracao;
    char ref[17];
    int qtd;
    char texto[ORBIT_HIST_TEXTO_MAX];
} hist_t;

static hist_t *s_hist;

static hist_t *hist_get(void)  // com lock
{
    if (!s_hist) s_hist = orbit_aloc(sizeof *s_hist);
    return s_hist;
}

static bool hist_ler_json(const char *json, char *dst, size_t cap, int *qtd)
{
    if (qtd) *qtd = 0;
    if (cap) dst[0] = 0;
    if (!json || !dst || !cap || strlen(json) > MAX_RESP_BYTES) return false;
    cJSON *j = cJSON_Parse(json);
    if (!cJSON_IsObject(j)) { cJSON_Delete(j); return false; }
    const cJSON *itens = cJSON_GetObjectItemCaseSensitive(j, "items");
    if (!cJSON_IsArray(itens)) { cJSON_Delete(j); return false; }
    size_t off = 0;
    int n = 0;
    const cJSON *it;
    cJSON_ArrayForEach(it, itens) {
        if (!cJSON_IsObject(it)) continue;
        const cJSON *fr = cJSON_GetObjectItemCaseSensitive(it, "from");
        const cJSON *tm = cJSON_GetObjectItemCaseSensitive(it, "time");
        const cJSON *tx = cJSON_GetObjectItemCaseSensitive(it, "text");
        if (!cJSON_IsString(tx) || !tx->valuestring || !tx->valuestring[0]) continue;
        const char *quem = (cJSON_IsString(fr) && fr->valuestring && !strcmp(fr->valuestring, "me")) ? "Você" : "Cliente";
        const char *hora = (cJSON_IsString(tm) && tm->valuestring && tm->valuestring[0]) ? tm->valuestring : "";
        char hdr[40];
        if (hora[0]) snprintf(hdr, sizeof hdr, "%s · %s:", hora, quem);
        else snprintf(hdr, sizeof hdr, "%s:", quem);
        char *corpo = orbit_aloc(260);
        if (!corpo) { cJSON_Delete(j); return false; }
        orbit_copiar_utf8(corpo, 260, tx->valuestring);
        int w = snprintf(dst + off, cap - off, "%s%s\n%s", n > 0 ? "\n\n" : "", hdr, corpo);
        free(corpo);
        if (w < 0 || (size_t)w >= cap - off) {
            dst[off] = 0;
            break;
        }
        off += (size_t)w;
        n++;
    }
    if (n == 0) snprintf(dst, cap, "(sem mensagens anteriores)");
    if (qtd) *qtd = n;
    cJSON_Delete(j);
    return true;
}

static void hist_tarefa(void *arg)
{
    uint32_t geracao = (uint32_t)(uintptr_t)arg;
    char base[160], chave[96], url[240];
    orbit_acesso(base, sizeof base, chave, sizeof chave);
    orbit_lock();
    snprintf(url, sizeof url, "%s/api/device/messages/%s/history", base, s_hist->ref);
    orbit_unlock();
    char *resp = NULL;
    int st = http_request_psram(url, HTTP_METHOD_GET, chave, NULL, NULL, 0, 8000, &resp, MAX_RESP_BYTES + 1);
    char *fmt = orbit_aloc(ORBIT_HIST_TEXTO_MAX);
    int qtd = 0;
    bool ok = st == 200 && resp && fmt && hist_ler_json(resp, fmt, ORBIT_HIST_TEXTO_MAX, &qtd);
    free(resp);
    orbit_lock();
    if (s_hist && s_hist->geracao == geracao) {
        if (ok) {
            snprintf(s_hist->texto, sizeof s_hist->texto, "%s", fmt);
            s_hist->qtd = qtd;
            s_hist->estado = ORBIT_HIST_PRONTA;
        } else {
            s_hist->estado = ORBIT_HIST_FALHOU;
        }
        orbit_bump_versao();
    }
    orbit_unlock();
    free(fmt);
    vTaskDelete(NULL);
}

bool orbit_msg_hist_carregar(const char *ref)
{
    if (!ref || strlen(ref) != 16) return false;
    orbit_garantir_lock();
    orbit_lock();
    hist_t *h = hist_get();
    if (h && !strcmp(h->ref, ref) && (h->estado == ORBIT_HIST_CARREGANDO || h->estado == ORBIT_HIST_PRONTA)) {
        orbit_unlock();
        return true;
    }
    bool pode = h && orbit_url_da_rede_locked()[0];
    uint32_t geracao = 0;
    if (pode) {
        geracao = ++h->geracao;
        memcpy(h->ref, ref, 17);
        h->qtd = 0;
        h->texto[0] = 0;
        h->estado = ORBIT_HIST_CARREGANDO;
        orbit_bump_versao();
    }
    orbit_unlock();
    if (!pode) {
        orbit_lock();
        if (s_hist) { s_hist->estado = ORBIT_HIST_FALHOU; orbit_bump_versao(); }
        orbit_unlock();
        return false;
    }
    if (xTaskCreate(hist_tarefa, "orbit_hs", 6144, (void *)(uintptr_t)geracao, 2, NULL) != pdPASS) {
        orbit_lock();
        if (s_hist && s_hist->geracao == geracao) { s_hist->estado = ORBIT_HIST_FALHOU; orbit_bump_versao(); }
        orbit_unlock();
        return false;
    }
    return true;
}

void orbit_msg_hist_limpar(void)
{
    orbit_garantir_lock();
    orbit_lock();
    hist_t *h = hist_get();
    if (h) {
        h->geracao++;
        h->ref[0] = 0;
        h->qtd = 0;
        h->texto[0] = 0;
        h->estado = ORBIT_HIST_NENHUMA;
    }
    orbit_unlock();
}

orbit_hist_estado_t orbit_msg_hist_estado(int *qtd)
{
    orbit_garantir_lock();
    orbit_lock();
    hist_t *h = hist_get();
    orbit_hist_estado_t e = h ? h->estado : ORBIT_HIST_NENHUMA;
    if (qtd) *qtd = h ? h->qtd : 0;
    orbit_unlock();
    return e;
}

size_t orbit_msg_hist_texto(char *dst, size_t n)
{
    orbit_garantir_lock();
    orbit_lock();
    hist_t *h = hist_get();
    if (h && n) snprintf(dst, n, "%s", h->texto); else if (n) dst[0] = 0;
    size_t k = n ? strlen(dst) : 0;
    orbit_unlock();
    return k;
}
