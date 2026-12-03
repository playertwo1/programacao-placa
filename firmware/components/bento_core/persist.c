#include "persist.h"
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_vfs_fat.h"
#include "nvs.h"
#include "sdcard_store.h"
#include "wear_levelling.h"

#define MOUNT_PATH "/data"

static const char *TAG = "persist";
static bool s_mounted = false;
static wl_handle_t s_wl = WL_INVALID_HANDLE;
static volatile int s_gravando = 0;
static volatile bool s_pausado = false;
static bool s_ui_nvs_somente_leitura = false;

void persist_ui_nvs_init(void)
{
    s_ui_nvs_somente_leitura = false;
    nvs_handle_t h;
    if (nvs_open("ui", NVS_READWRITE, &h) != ESP_OK) return;
    int32_t v = 0;
    esp_err_t err = nvs_get_i32(h, "cfg_v", &v);
    if (err == ESP_OK && v > PERSIST_FORMATO) {
        s_ui_nvs_somente_leitura = true;
        ESP_LOGW(TAG, "NVS ui é do formato %ld (este firmware entende %d): leitura só", (long)v, PERSIST_FORMATO);
    } else if (err == ESP_ERR_NVS_NOT_FOUND || (err == ESP_OK && v < PERSIST_FORMATO)) {
        if (nvs_set_i32(h, "cfg_v", PERSIST_FORMATO) == ESP_OK) nvs_commit(h);
    }
    nvs_close(h);
}

bool persist_ui_pode_gravar(void)
{
    return !s_ui_nvs_somente_leitura && !__atomic_load_n(&s_pausado, __ATOMIC_RELAXED);
}

bool persist_esta_montada(void) { return s_mounted; }

bool persist_gravacao_ativa(void)
{
    return __atomic_load_n(&s_gravando, __ATOMIC_RELAXED) > 0;
}

void persist_pausar(bool pausar)
{
    __atomic_store_n(&s_pausado, pausar, __ATOMIC_RELEASE);
}

void persist_fechar_para_reinicio(void)
{
    persist_pausar(true);
    if (s_mounted) {
        esp_vfs_fat_spiflash_unmount_rw_wl(MOUNT_PATH, s_wl);
        s_mounted = false;
        s_wl = WL_INVALID_HANDLE;
    }
}

static char *load_file(const char *name, size_t max_len);

static void recuperar_fat_sem_espaco(const char *label)
{
    static const char *const nomes[] = {
        "tasks", "alarms", "memory", "cache-orbit", "cache-habitat", "max-tracker",
    };
    enum { N_ARQS = sizeof(nomes) / sizeof(nomes[0]) };
    char *copias[N_ARQS] = {0};
    for (int i = 0; i < N_ARQS; i++) copias[i] = load_file(nomes[i], 32768);

    ESP_LOGW(TAG, "FAT %s com 0 livre (FAT1 corrompida?); reformatando preservando dados", MOUNT_PATH);
    esp_err_t ferr = esp_vfs_fat_spiflash_format_rw_wl(MOUNT_PATH, label);
    if (ferr != ESP_OK) {
        ESP_LOGE(TAG, "falha ao reformatar %s: %s", MOUNT_PATH, esp_err_to_name(ferr));
    } else {
        for (int i = 0; i < N_ARQS; i++) {
            if (!copias[i]) continue;
            char dst[48];
            snprintf(dst, sizeof(dst), MOUNT_PATH "/%s.json", nomes[i]);
            FILE *f = fopen(dst, "wb");
            if (f) {
                size_t len = strlen(copias[i]);
                fwrite(copias[i], 1, len, f);
                fflush(f);
                fsync(fileno(f));
                fclose(f);
            }
        }
        uint64_t total = 0, free_b = 0;
        if (esp_vfs_fat_info(MOUNT_PATH, &total, &free_b) == ESP_OK) {
            ESP_LOGI(TAG, "FAT %s recuperada: livre %llu KB / total %llu KB", MOUNT_PATH,
                     (unsigned long long)(free_b / 1024), (unsigned long long)(total / 1024));
        }
    }
    for (int i = 0; i < N_ARQS; i++) free(copias[i]);
}

bool persist_init(void)
{
    persist_ui_nvs_init();
    if (s_mounted) return true;
    const esp_vfs_fat_mount_config_t cfg = {
        .format_if_mount_failed = true,
        .max_files = 4,
        .allocation_unit_size = 4096,
    };
    // A tabela real da placa (decisão de 02/12/2026) chama a partição de dados de "ffat"; o mapa antigo
    // do repositório usava "storage". Usa a que existir.
    const char *label = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_FAT, "storage")
                            ? "storage" : "ffat";
    esp_err_t err = esp_vfs_fat_spiflash_mount_rw_wl(MOUNT_PATH, label, &cfg, &s_wl);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "falha ao montar FAT '%s' em %s: %s", label, MOUNT_PATH, esp_err_to_name(err));
        return false;
    }
    s_mounted = true;
    uint64_t total = 0, free_b = 0;
    if (esp_vfs_fat_info(MOUNT_PATH, &total, &free_b) == ESP_OK) {
        ESP_LOGI(TAG, "FAT %s montada: livre %llu KB / total %llu KB", MOUNT_PATH,
                 (unsigned long long)(free_b / 1024), (unsigned long long)(total / 1024));
        if (total >= 1024ULL * 1024ULL && free_b < 4096ULL) {
            recuperar_fat_sem_espaco(label);
        }
    }
    return true;
}

static char *load_file(const char *name, size_t max_len)
{
    char path[48];
    snprintf(path, sizeof(path), MOUNT_PATH "/%s.json", name);
    struct stat st;
    if (stat(path, &st) != 0) {
        // Queda de energia entre o unlink e o rename de persist_save: o .tmp já está completo
        // (só é renomeado depois do fsync), então vale como a cópia atual.
        snprintf(path, sizeof(path), MOUNT_PATH "/%s.tmp", name);
        if (stat(path, &st) != 0) return NULL;
        ESP_LOGW(TAG, "%s.json ausente; usando %s", name, path);
    }
    if (st.st_size <= 1 || (size_t)st.st_size > max_len) {
        ESP_LOGW(TAG, "%s ignorado (tamanho %ld, max %u)", path, (long)st.st_size, (unsigned)max_len);
        return NULL;
    }
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    size_t n = (size_t)st.st_size;
    char *buf = heap_caps_malloc(n + 1, MALLOC_CAP_SPIRAM);
    if (buf && fread(buf, 1, n, f) == n) {
        buf[n] = '\0';
    } else {
        free(buf);
        buf = NULL;
    }
    fclose(f);
    return buf;
}

static char *load_nvs_key(nvs_handle_t h, const char *key, bool is_blob, size_t max_len)
{
    size_t len = 0;
    esp_err_t e = is_blob ? nvs_get_blob(h, key, NULL, &len) : nvs_get_str(h, key, NULL, &len);
    if (e != ESP_OK || len <= 1 || len > max_len + 1) return NULL;
    char *buf = heap_caps_malloc(len + 1, MALLOC_CAP_SPIRAM);
    if (!buf) return NULL;
    e = is_blob ? nvs_get_blob(h, key, buf, &len) : nvs_get_str(h, key, buf, &len);
    if (e != ESP_OK) {
        free(buf);
        return NULL;
    }
    buf[len] = '\0';
    return buf;
}

char *persist_load(const char *name, size_t max_len, const persist_legacy_t *legacy)
{
    char *json = s_mounted ? load_file(name, max_len) : NULL;
    if (json) return json;

    if (legacy && legacy->ns && legacy->key) {
        nvs_handle_t h;
        if (nvs_open(legacy->ns, NVS_READONLY, &h) == ESP_OK) {
            json = load_nvs_key(h, legacy->key, legacy->is_blob, max_len);
            if (!json && legacy->key_alt) json = load_nvs_key(h, legacy->key_alt, false, max_len);
            nvs_close(h);
        }
        if (json) {
            ESP_LOGI(TAG, "%s migrado do NVS (%s/%s)", name, legacy->ns, legacy->key);
            // Migra na hora: grava na FAT e so entao libera o espaco no NVS.
            if (persist_save(name, json)) persist_drop_legacy(legacy);
            return json;
        }
    }

    char *sd = heap_caps_malloc(max_len + 1, MALLOC_CAP_SPIRAM);
    if (sd && sdcard_store_load_json(name, sd, max_len + 1)) {
        ESP_LOGI(TAG, "%s restaurado do SD", name);
        return sd;
    }
    free(sd);
    return NULL;
}

bool persist_save(const char *name, const char *json)
{
    if (!name || !json || __atomic_load_n(&s_pausado, __ATOMIC_ACQUIRE)) return false;
    __atomic_add_fetch(&s_gravando, 1, __ATOMIC_RELAXED);
    if (!s_mounted) {
        ESP_LOGW(TAG, "FAT nao montada; %s so no SD", name);
        sdcard_store_save_json(name, json);
        __atomic_sub_fetch(&s_gravando, 1, __ATOMIC_RELEASE);
        return false;
    }
    char tmp[48], dst[48];
    snprintf(tmp, sizeof(tmp), MOUNT_PATH "/%s.tmp", name);
    snprintf(dst, sizeof(dst), MOUNT_PATH "/%s.json", name);

    size_t len = strlen(json);
    bool ok = false;
    FILE *f = fopen(tmp, "wb");
    if (!f) {
        ESP_LOGW(TAG, "fopen %s falhou: errno %d", tmp, errno);
    } else {
        bool w = fwrite(json, 1, len, f) == len;
        w = (fflush(f) == 0) && w;
        w = (fsync(fileno(f)) == 0) && w;
        fclose(f);
        if (!w) {
            ESP_LOGW(TAG, "escrita de %s falhou (%u bytes): errno %d", tmp, (unsigned)len, errno);
            unlink(tmp);
        } else {
            unlink(dst);  // FatFS nao sobrescreve no rename
            if (rename(tmp, dst) != 0) {
                ESP_LOGW(TAG, "rename %s falhou: errno %d", name, errno);
            } else {
                ok = true;
            }
        }
    }
    sdcard_store_save_json(name, json);  // backup no SD (resultado ignorado)
    __atomic_sub_fetch(&s_gravando, 1, __ATOMIC_RELEASE);
    return ok;
}

void persist_drop_legacy(const persist_legacy_t *legacy)
{
    if (!legacy || !legacy->ns || !legacy->key) return;
    nvs_handle_t h;
    if (nvs_open(legacy->ns, NVS_READWRITE, &h) != ESP_OK) return;
    bool changed = false;
    if (nvs_erase_key(h, legacy->key) == ESP_OK) changed = true;
    if (legacy->key_alt && nvs_erase_key(h, legacy->key_alt) == ESP_OK) changed = true;
    if (changed) {
        nvs_commit(h);
        ESP_LOGI(TAG, "chave legada %s/%s removida do NVS", legacy->ns, legacy->key);
    }
    nvs_close(h);
}

static void debounce_tramp(void *arg)
{
    void (*cb)(void) = (void (*)(void))arg;
    if (cb) cb();
}

void persist_debounce_init(persist_debounce_t *d, const char *name, void (*cb)(void))
{
    if (!d || d->t) return;
    const esp_timer_create_args_t args = {
        .callback = debounce_tramp,
        .arg = (void *)cb,
        .dispatch_method = ESP_TIMER_TASK,
        .name = name,
        .skip_unhandled_events = false,
    };
    esp_timer_create(&args, &d->t);
}

void persist_debounce_kick(persist_debounce_t *d)
{
    if (d && d->t && !__atomic_load_n(&s_pausado, __ATOMIC_RELAXED)) {
        (void)esp_timer_stop(d->t);
        esp_timer_start_once(d->t, 80000);
    }
}

void persist_debounce_cancelar(persist_debounce_t *d)
{
    if (d && d->t) (void)esp_timer_stop(d->t);
}
