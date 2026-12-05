#include "habblaud.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "fonts.h"
#include "http_util.h"
#include "miniz.h"
#include "net.h"
#include "nvs.h"
#include "ui_common.h"

static const char *TAG = "habblaud";

#define LADO 480
#define QUADRO_BYTES (LADO * LADO * 2)
#define COMPRIMIDO_MAX (256 * 1024)
#define ROTA "/api/placa/quadro"
#define INTERVALO_MS 250
#define ESPERA_MAX_MS 10000
#define TIMEOUT_MS 5000
#define AO_VIVO_US (15LL * 1000 * 1000)

static SemaphoreHandle_t s_lock;
static char s_url[160], s_chave[96];
static volatile bool s_acordar;

// Dois quadros na PSRAM: a tarefa escreve no que a tela não está mostrando e sinaliza s_pronto; a tarefa
// do LVGL troca (s_frente) e só então a coleta pode escrever no outro.
static uint8_t *s_buf[2];
static lv_image_dsc_t s_dsc[2];
static volatile int s_frente = -1;     // quadro na tela (-1 = nenhum)
static volatile int s_pronto = -1;     // quadro decodificado esperando a troca

static int s_ultimo_http = -1;
static time_t s_ultimo_ok_em;
static int64_t s_ultimo_ok_us;
static uint32_t s_quadros;

// UI (só na tarefa do LVGL)
static lv_obj_t *s_img, *s_aviso;

static void garantir_lock(void)
{
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
}

void habblaud_definir_acesso(const char *url, const char *chave)
{
    garantir_lock();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (url) {
        snprintf(s_url, sizeof s_url, "%s", url);
        size_t n = strlen(s_url);
        while (n > 0 && s_url[n - 1] == '/') s_url[--n] = 0;
    }
    if (chave) snprintf(s_chave, sizeof s_chave, "%s", chave);
    s_acordar = true;
    xSemaphoreGive(s_lock);
    nvs_handle_t h;
    if (nvs_open("habblaud", NVS_READWRITE, &h) == ESP_OK) {
        if (url) nvs_set_str(h, "url", s_url);
        if (chave) nvs_set_str(h, "key", chave);
        nvs_commit(h);
        nvs_close(h);
    }
}

void habblaud_obter_url(char *saida, size_t n)
{
    if (!saida || !n) return;
    garantir_lock();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    snprintf(saida, n, "%s", s_url);
    xSemaphoreGive(s_lock);
}

void habblaud_saude_obter(habblaud_saude_t *saida)
{
    if (!saida) return;
    garantir_lock();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *saida = (habblaud_saude_t){
        .configurado = s_url[0] != 0,
        .tem_chave = s_chave[0] != 0,
        .ao_vivo = s_ultimo_ok_us && esp_timer_get_time() - s_ultimo_ok_us < AO_VIVO_US,
        .ultimo_http = s_ultimo_http,
        .ultimo_ok_em = s_ultimo_ok_em,
        .quadros = s_quadros,
    };
    xSemaphoreGive(s_lock);
}

static bool descomprimir(tinfl_decompressor *d, const uint8_t *in, size_t n_in, uint8_t *out)
{
    tinfl_init(d);
    size_t ni = n_in, no = QUADRO_BYTES;
    tinfl_status st = tinfl_decompress(d, in, &ni, out, out, &no, TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
    if (st != TINFL_STATUS_DONE || no != QUADRO_BYTES) {
        ESP_LOGW(TAG, "quadro inválido (tinfl %d, %u bytes)", (int)st, (unsigned)no);
        return false;
    }
    return true;
}

static void esperar(int ms)
{
    for (int t = 0; t < ms && !s_acordar; t += 50) vTaskDelay(pdMS_TO_TICKS(50));
}

static void tarefa(void *arg)
{
    (void)arg;
    tinfl_decompressor *d = heap_caps_malloc(sizeof(tinfl_decompressor), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    http_sess_t *sess = http_sess_open();
    if (!d || !sess) {
        ESP_LOGE(TAG, "sem memória para a coleta");
        vTaskDelete(NULL);
        return;
    }
    char etag[40] = "";
    int espera = INTERVALO_MS;
    for (;;) {
        char url[160], chave[96];
        xSemaphoreTake(s_lock, portMAX_DELAY);
        snprintf(url, sizeof url, "%s", s_url);
        snprintf(chave, sizeof chave, "%s", s_chave);
        s_acordar = false;
        xSemaphoreGive(s_lock);

        if (!url[0] || !net_connected()) {
            esperar(1000);
            continue;
        }
        // O quadro anterior ainda não foi para a tela: não há buffer livre.
        if (s_pronto >= 0) {
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }

        char rota[200];
        snprintf(rota, sizeof rota, "%s%s", url, ROTA);
        char *resp = NULL;
        char novo_etag[40] = "";
        int st = http_request_psram_ex(rota, HTTP_METHOD_GET, chave, NULL, NULL, 0, TIMEOUT_MS, &resp,
                                       COMPRIMIDO_MAX, etag[0] ? etag : NULL, novo_etag, sizeof novo_etag, sess);
        size_t n = 0;
        // O corpo é binário: http_util termina com '\0' mas não informa o tamanho. Content-Length ficaria no
        // cliente; como o deflate cru se autodelimita, o tamanho do buffer basta para o tinfl.
        if (resp) n = COMPRIMIDO_MAX - 1;

        bool ok = false;
        if (st == 200 && resp) {
            int alvo = s_frente == 0 ? 1 : 0;
            if (descomprimir(d, (const uint8_t *)resp, n, s_buf[alvo])) {
                snprintf(etag, sizeof etag, "%s", novo_etag);
                s_pronto = alvo;
                ok = true;
            }
        } else if (st == 304) {
            ok = true;
        }
        free(resp);

        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_ultimo_http = st;
        if (ok) {
            s_ultimo_ok_us = esp_timer_get_time();
            time_t agora = time(NULL);
            s_ultimo_ok_em = agora > 1700000000 ? agora : 0;
        }
        xSemaphoreGive(s_lock);

        if (ok) {
            espera = INTERVALO_MS;
        } else {
            if (st != 200) ESP_LOGW(TAG, "consulta falhou (http %d)", st);
            etag[0] = 0;
            espera = espera < ESPERA_MAX_MS / 2 ? espera * 2 : ESPERA_MAX_MS;
        }
        esperar(espera);
    }
}

void habblaud_iniciar(void)
{
    garantir_lock();
    nvs_handle_t h;
    if (nvs_open("habblaud", NVS_READONLY, &h) == ESP_OK) {
        size_t n = sizeof s_url;
        nvs_get_str(h, "url", s_url, &n);
        n = sizeof s_chave;
        nvs_get_str(h, "key", s_chave, &n);
        nvs_close(h);
    }
    for (int i = 0; i < 2; i++) {
        s_buf[i] = heap_caps_aligned_alloc(64, QUADRO_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_buf[i]) {
            ESP_LOGE(TAG, "sem PSRAM para os quadros");
            return;
        }
        memset(s_buf[i], 0, QUADRO_BYTES);
        s_dsc[i] = (lv_image_dsc_t){
            .header = {
                .magic = LV_IMAGE_HEADER_MAGIC,
                .cf = LV_COLOR_FORMAT_RGB565,
                .w = LADO,
                .h = LADO,
                .stride = LADO * 2,
            },
            .data_size = QUADRO_BYTES,
            .data = s_buf[i],
        };
    }
    if (xTaskCreate(tarefa, "habblaud", 6144, NULL, 3, NULL) != pdPASS) ESP_LOGE(TAG, "falha ao criar a tarefa");
}

void habblaud_ui_embutir(lv_obj_t *pai)
{
    s_img = lv_image_create(pai);
    lv_obj_set_pos(s_img, 0, 0);
    lv_obj_set_size(s_img, LADO, LADO);
    lv_obj_move_to_index(s_img, 0);  // fica atrás da barra do topo
    lv_obj_set_clickable(s_img, false);

    s_aviso = ui_label(pai, &font_inter_20, COL_MUTED, "Habblaud · conectando…");
    lv_obj_align(s_aviso, LV_ALIGN_CENTER, 0, 0);
}

void habblaud_ui_tick(void)
{
    if (!s_img) return;
    int p = s_pronto;
    if (p >= 0) {
        // Cache de imagens do LVGL está desligado (LV_CACHE_DEF_SIZE 0): trocar a fonte basta.
        lv_image_set_src(s_img, &s_dsc[p]);
        lv_obj_invalidate(s_img);
        s_frente = p;
        s_pronto = -1;
        s_quadros++;
    }

    habblaud_saude_t s;
    habblaud_saude_obter(&s);
    const char *msg = NULL;
    if (!s.configurado) msg = "Habblaud não configurado";
    else if (s_frente < 0) msg = s.ultimo_http == 401 ? "Habblaud · chave recusada" : "Habblaud · conectando…";
    else if (!s.ao_vivo) msg = "Habblaud · sem conexão com o PC";
    if (msg) {
        if (strcmp(lv_label_get_text(s_aviso), msg)) lv_label_set_text(s_aviso, msg);
        lv_obj_align(s_aviso, s_frente < 0 ? LV_ALIGN_CENTER : LV_ALIGN_BOTTOM_MID, 0, s_frente < 0 ? 0 : -16);
    }
    lv_obj_set_hidden(s_aviso, msg == NULL);
}
