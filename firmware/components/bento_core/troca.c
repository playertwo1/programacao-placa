#include "troca.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "alarms.h"
#include "esp_app_desc.h"
#include "esp_image_format.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "persist.h"
#include "produto.h"
#include "sdkconfig.h"
#include "sdcard_store.h"
#include "tasks_ui.h"

#ifdef ESP_PLATFORM
#include "esp_memory_utils.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#endif

static const char *TAG = "troca";

#ifdef ESP_PLATFORM
typedef struct {
    void (*fn)(void *);
    void *arg;
    SemaphoreHandle_t done;
} troca_job_t;

static void troca_worker_task(void *p)
{
    troca_job_t *j = (troca_job_t *)p;
    void (*fn)(void *) = j->fn;
    void *arg = j->arg;
    SemaphoreHandle_t done = j->done;
    fn(arg);
    xSemaphoreGive(done);
    vTaskDelete(NULL);
}

// Operações de flash/OTA congelam o cache SPI; a pilha da tarefa chamadora precisa estar em DRAM interna
// (nunca em PSRAM, como na tarefa do LVGL).
static void rodar_em_stack_interna(void (*fn)(void *), void *arg)
{
    volatile int sonda = 0;
    if (esp_ptr_internal((const void *)&sonda)) {
        fn(arg);
        return;
    }
    SemaphoreHandle_t done = xSemaphoreCreateBinary();
    if (!done) {
        fn(arg);
        return;
    }
    troca_job_t job = { .fn = fn, .arg = arg, .done = done };
    if (xTaskCreate(troca_worker_task, "troca_io", 6144, &job, 5, NULL) == pdPASS) {
        xSemaphoreTake(done, portMAX_DELAY);
    } else {
        ESP_LOGE(TAG, "falha ao criar tarefa troca_io em RAM interna");
    }
    vSemaphoreDelete(done);
}
#else
static void rodar_em_stack_interna(void (*fn)(void *), void *arg) { fn(arg); }
#endif

static const esp_partition_t *resolver_alvo(troca_alvo_t pedido, char *em_uso, size_t ne,
                                            char *alvo_nome, size_t na, char *prod_esperado,
                                            size_t np, const char **prod_alt)
{
    if (prod_alt) *prod_alt = NULL;
#ifdef CONFIG_APP_TRABALHO
    snprintf(em_uso, ne, "Trabalho");
    if (pedido == TROCA_ALVO_PADRAO) pedido = TROCA_ALVO_PROGRAMACAO;
#elif defined(CONFIG_APP_PROGRAMACAO)
    snprintf(em_uso, ne, "Programação");
    if (pedido == TROCA_ALVO_PADRAO) pedido = TROCA_ALVO_TRABALHO;
#else
    snprintf(em_uso, ne, "Legado");
    snprintf(alvo_nome, na, "Outro firmware");
    if (np) prod_esperado[0] = '\0';
    return NULL;
#endif
    switch (pedido) {
    case TROCA_ALVO_TRABALHO:
        snprintf(alvo_nome, na, "Trabalho");
        snprintf(prod_esperado, np, "bento_trabalho");
        return esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, NULL);
    case TROCA_ALVO_PROGRAMACAO:
        snprintf(alvo_nome, na, "Programação");
        snprintf(prod_esperado, np, "bento_programacao");
        return esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_1, NULL);
    case TROCA_ALVO_POKEMON:
        snprintf(alvo_nome, na, "Pokémon");
        snprintf(prod_esperado, np, "arduino-lib-builder");
        if (prod_alt) *prod_alt = "TamaPoke";
        return esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_2, NULL);
    default:
        snprintf(alvo_nome, na, "Outro firmware");
        if (np) prod_esperado[0] = '\0';
        return NULL;
    }
}

static const esp_partition_t *validar_slot_alvo(troca_alvo_t pedido, troca_info_t *info)
{
    const esp_app_desc_t *atual = esp_app_get_description();
    snprintf(info->versao_uso, sizeof(info->versao_uso), "%s", atual ? atual->version : "?");

    char esperado[32] = "";
    const char *prod_alt = NULL;
    const esp_partition_t *alvo = resolver_alvo(pedido, info->em_uso, sizeof(info->em_uso),
                                                info->alvo_nome, sizeof(info->alvo_nome),
                                                esperado, sizeof(esperado), &prod_alt);
    if (!esperado[0]) {
        info->estado = TROCA_SEM_SUPORTE;
        snprintf(info->motivo, sizeof(info->motivo), "Troca disponível só em Trabalho/Programação");
        return NULL;
    }
    if (!alvo) {
        info->estado = TROCA_SLOT_AUSENTE;
        snprintf(info->motivo, sizeof(info->motivo), "Slot de %s ausente na flash", info->alvo_nome);
        return NULL;
    }
    const esp_partition_t *rodando = esp_ota_get_running_partition();
    if (rodando && rodando->address == alvo->address) {
        info->estado = TROCA_MESMO_SLOT;
        snprintf(info->motivo, sizeof(info->motivo), "Este firmware já ocupa o slot de destino");
        return NULL;
    }

    esp_app_desc_t desc = {0};
    if (esp_ota_get_partition_description(alvo, &desc) != ESP_OK ||
        desc.magic_word != ESP_APP_DESC_MAGIC_WORD) {
        info->estado = TROCA_IMAGEM_INVALIDA;
        snprintf(info->motivo, sizeof(info->motivo), "Slot de %s vazio ou inválido", info->alvo_nome);
        return NULL;
    }
    snprintf(info->alvo_versao, sizeof(info->alvo_versao), "%s", desc.version);

    bool nome_ok = (strcmp(desc.project_name, esperado) == 0) ||
                   (prod_alt && strcmp(desc.project_name, prod_alt) == 0);
    if (!nome_ok) {
        info->estado = TROCA_PRODUTO_INESPERADO;
        snprintf(info->motivo, sizeof(info->motivo), "Produto inesperado no slot: %.32s", desc.project_name);
        return NULL;
    }

    esp_partition_pos_t pos = { .offset = alvo->address, .size = alvo->size };
    esp_image_metadata_t meta = {0};
    if (esp_image_verify(ESP_IMAGE_VERIFY, &pos, &meta) != ESP_OK) {
        info->estado = TROCA_IMAGEM_INVALIDA;
        snprintf(info->motivo, sizeof(info->motivo), "Imagem de %s falhou na verificação", info->alvo_nome);
        return NULL;
    }
    return alvo;
}

static void consultar_local(troca_alvo_t pedido, troca_info_t *out)
{
    memset(out, 0, sizeof(*out));
    const esp_partition_t *alvo = validar_slot_alvo(pedido, out);
    if (!alvo) return;

    if (produto()->alarme_tocando && produto()->alarme_tocando()) {
        out->estado = TROCA_ALARME_TOCANDO;
        snprintf(out->motivo, sizeof(out->motivo), "Há um alarme ou aviso tocando agora");
        return;
    }
    if (alarms_tem_em_breve(time(NULL), 120)) {
        out->estado = TROCA_ALARME_EM_BREVE;
        snprintf(out->motivo, sizeof(out->motivo), "Alarme previsto nos próximos 2 min");
        return;
    }
    if (persist_gravacao_ativa() || sdcard_ocupado()) {
        out->estado = TROCA_GRAVACAO_ATIVA;
        snprintf(out->motivo, sizeof(out->motivo), "Gravação em andamento; aguarde");
        return;
    }

    out->disponivel = true;
    out->estado = TROCA_OK;
    snprintf(out->motivo, sizeof(out->motivo), "Pronto · v%.24s", out->alvo_versao);
}

typedef struct {
    troca_alvo_t alvo;
    troca_info_t info;
} consultar_ctx_t;

static void consultar_job(void *arg)
{
    consultar_ctx_t *ctx = (consultar_ctx_t *)arg;
    consultar_local(ctx->alvo, &ctx->info);
}

void troca_consultar_alvo(troca_alvo_t alvo, troca_info_t *out)
{
    if (!out) return;
    consultar_ctx_t ctx = { .alvo = alvo };
    rodar_em_stack_interna(consultar_job, &ctx);
    *out = ctx.info;
}

void troca_consultar(troca_info_t *out) { troca_consultar_alvo(TROCA_ALVO_PADRAO, out); }

typedef struct {
    troca_alvo_t alvo;
    troca_estado_t st;
    char motivo[80];
} exec_ctx_t;

static void executar_job(void *arg)
{
    exec_ctx_t *ctx = (exec_ctx_t *)arg;
    troca_info_t info;
    consultar_local(ctx->alvo, &info);
    if (!info.disponivel) {
        snprintf(ctx->motivo, sizeof(ctx->motivo), "%s", info.motivo);
        ctx->st = info.estado;
        ESP_LOGW(TAG, "troca recusada: %s", info.motivo);
        return;
    }

    const esp_partition_t *alvo = validar_slot_alvo(ctx->alvo, &info);
    if (!alvo) {
        snprintf(ctx->motivo, sizeof(ctx->motivo), "%s", info.motivo);
        ctx->st = info.estado;
        return;
    }

    // F4.2 + F1.3: pausa novas gravações agendadas, salva estado pendente e fecha arquivos.
    alarms_preparar_reinicio();
    tasks_preparar_reinicio();
    persist_fechar_para_reinicio();
    sdcard_fechar_para_reinicio();

    esp_err_t err = esp_ota_set_boot_partition(alvo);
    if (err != ESP_OK) {
        persist_pausar(false);
        snprintf(ctx->motivo, sizeof(ctx->motivo), "Falha ao selecionar slot (%s)", esp_err_to_name(err));
        ctx->st = TROCA_FALHA_OTA;
        ESP_LOGE(TAG, "esp_ota_set_boot_partition falhou: %s", esp_err_to_name(err));
        return;
    }

    ESP_LOGI(TAG, "reiniciando de %s (%s) para %s (%s)",
             info.em_uso, info.versao_uso, info.alvo_nome, info.alvo_versao);
    ctx->st = TROCA_OK;
    esp_restart();
}

troca_estado_t troca_executar_alvo(troca_alvo_t alvo, char *motivo, size_t n)
{
    exec_ctx_t ctx = { .alvo = alvo, .st = TROCA_FALHA_OTA, .motivo = "" };
    rodar_em_stack_interna(executar_job, &ctx);
    if (motivo && n) snprintf(motivo, n, "%s", ctx.motivo);
    return ctx.st;
}

troca_estado_t troca_executar(char *motivo, size_t n) { return troca_executar_alvo(TROCA_ALVO_PADRAO, motivo, n); }

typedef struct {
    bool tela_ok;
    bool pendente;
    bool passou;
} autoteste_ctx_t;

static void autoteste_job(void *arg)
{
    autoteste_ctx_t *ctx = (autoteste_ctx_t *)arg;
    bool armaz_ok = persist_esta_montada();
    bool alarmes_ok = alarms_pronto();
    bool passou = ctx->tela_ok && armaz_ok && alarmes_ok;
    ctx->passou = passou;

    const esp_partition_t *rodando = esp_ota_get_running_partition();
    esp_ota_img_states_t st = ESP_OTA_IMG_UNDEFINED;
    bool pendente = rodando && esp_ota_get_state_partition(rodando, &st) == ESP_OK &&
                    st == ESP_OTA_IMG_PENDING_VERIFY;
    ctx->pendente = pendente;

    if (pendente) {
        if (passou) {
            esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
            ESP_LOGI(TAG, "autoteste OK (tela=%d dados=%d alarmes=%d); rollback cancelado (%s)",
                     ctx->tela_ok ? 1 : 0, armaz_ok ? 1 : 0, alarmes_ok ? 1 : 0, esp_err_to_name(err));
        } else {
            ESP_LOGE(TAG, "autoteste FALHOU (tela=%d dados=%d alarmes=%d); voltando ao slot anterior",
                     ctx->tela_ok ? 1 : 0, armaz_ok ? 1 : 0, alarmes_ok ? 1 : 0);
            esp_ota_mark_app_invalid_rollback_and_reboot();
        }
    } else {
        ESP_LOGI(TAG, "autoteste de boot: tela=%d dados=%d alarmes=%d (ota_state=%d)",
                 ctx->tela_ok ? 1 : 0, armaz_ok ? 1 : 0, alarmes_ok ? 1 : 0, (int)st);
    }
}

bool troca_autoteste_boot(bool tela_ok, bool *rollback_pendente)
{
    autoteste_ctx_t ctx = { .tela_ok = tela_ok, .pendente = false, .passou = false };
    rodar_em_stack_interna(autoteste_job, &ctx);
    if (rollback_pendente) *rollback_pendente = ctx.pendente;
    return ctx.passou;
}
