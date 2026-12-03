// Módulos de hardware e rede substituídos por versões de mesa. A interface é a dos .h do firmware.
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <direct.h>
#include "audio.h"
#include "ai.h"
#include "battery.h"
#include "crypto_box.h"
#include "esp_app_desc.h"
#include "esp_http_client.h"
#include "esp_image_format.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_timer.h"
#include "http_util.h"
#include "mqtt_link.h"
#include "net.h"
#include "nvs.h"
#include "persist.h"
#include "portal.h"
#include "sdcard_store.h"
#include "weather.h"
#include "driver/gpio.h"

// ---- botão lateral: solto (nível 1) ----
int sim_botao_lateral = 1, sim_botao_boot = 1;
int gpio_get_level(int pin) { return pin == 0 ? sim_botao_boot : sim_botao_lateral; }

// ---- bateria ----
esp_err_t battery_init(i2c_master_bus_handle_t b) { (void)b; return ESP_OK; }
esp_err_t battery_read(battery_status_t *o)
{
    o->battery_present = true; o->usb_present = true; o->charging = false;
    o->percent = 78; o->voltage_mv = 3980;
    return ESP_OK;
}

// ---- rede ----
void net_start(void) {}
bool net_configured(void) { return true; }
bool net_connected(void) { return true; }
bool net_time_synced(void) { return true; }
void net_ip(char *b, size_t l) { snprintf(b, l, "192.168.0.50"); }
void net_ssid(char *b, size_t l) { snprintf(b, l, "CasaSim"); }
void net_scan(void) {}
int net_scan_results(net_ap_t *o, int max)
{
    static const char *n[] = {"CasaSim", "Vizinho 5G", "Cafe Aberto"};
    int c = max < 3 ? max : 3;
    for (int i = 0; i < c; i++) {
        memset(&o[i], 0, sizeof o[i]);
        snprintf(o[i].ssid, sizeof o[i].ssid, "%s", n[i]);
        o[i].rssi = -45 - 15 * i; o[i].secure = i != 2; o[i].known = i == 0;
    }
    return c;
}
void net_connect_new(const char *s, const char *p) { (void)s; (void)p; }
net_new_state_t net_new_state(void) { return NET_NEW_NONE; }
bool net_ap_start(const char *s, const char *p) { (void)s; (void)p; return false; }
void net_ap_stop(void) {}
bool net_ap_active(void) { return false; }

// ---- MQTT ----
void mqtt_link_start(void) {}
bool mqtt_link_connected(void) { return false; }
bool mqtt_link_has_broker(void) { return false; }
void mqtt_link_status(mqtt_link_status_t *o) { memset(o, 0, sizeof *o); snprintf(o->last_error, sizeof o->last_error, "simulador"); }
bool mqtt_link_publish_sealed(const char *s, const char *j, bool r) { (void)s; (void)j; (void)r; return false; }
bool mqtt_link_get_pair_json(char *b, size_t l) { snprintf(b, l, "{\"t\":\"sm-mqtt\",\"sala\":\"sim\"}"); return true; }
void mqtt_link_room(char *b, size_t l) { snprintf(b, l, "sim"); }
void mqtt_link_revoke(void) {}
void mqtt_link_set_broker(const char *u, const char *n, const char *p) { (void)u; (void)n; (void)p; }
void mqtt_link_get_broker(char *u, size_t ul, char *n, size_t nl) { if (ul) u[0] = 0; if (nl) n[0] = 0; }
const char *mqtt_link_state_text(void) { return "Simulador (sem broker)"; }
void mqtt_link_key(char *b, size_t l) { snprintf(b, l, "chave-simulador"); }
bool mqtt_link_publish_conflict(const char *a, const char *b, const char *c) { (void)a; (void)b; (void)c; return false; }
unsigned mqtt_link_testar_hmac_pedido(void) { return 0; }
unsigned mqtt_link_testar_pc(void) { return 0; }

// ---- cripto e HTTP: sempre falham (sem rede no simulador) ----
bool sm_seal(const char *k, const char *f, const char *p, char *o, size_t c) { (void)k; (void)f; (void)p; (void)o; (void)c; return false; }
bool sm_open(const char *k, const char *e, char *o, size_t c, char *f, size_t fc) { (void)k; (void)e; (void)o; (void)c; (void)f; (void)fc; return false; }
void sm_hmac_hex(const char *k, const char *m, char o[65]) { (void)k; (void)m; memset(o, '0', 64); o[64] = 0; }
struct sim_http { int x; };
esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *c) { (void)c; return calloc(1, sizeof(struct sim_http)); }
esp_err_t esp_http_client_set_header(esp_http_client_handle_t h, const char *k, const char *v) { (void)h; (void)k; (void)v; return ESP_OK; }
esp_err_t esp_http_client_open(esp_http_client_handle_t h, int n) { (void)h; (void)n; return ESP_FAIL; }
int esp_http_client_write(esp_http_client_handle_t h, const char *d, int n) { (void)h; (void)d; (void)n; return -1; }
int esp_http_client_fetch_headers(esp_http_client_handle_t h) { (void)h; return -1; }
int esp_http_client_read(esp_http_client_handle_t h, char *b, int n) { (void)h; (void)b; (void)n; return -1; }
int esp_http_client_get_status_code(esp_http_client_handle_t h) { (void)h; return 0; }
esp_err_t esp_http_client_perform(esp_http_client_handle_t h) { (void)h; return ESP_FAIL; }
esp_err_t esp_http_client_set_post_field(esp_http_client_handle_t h, const char *d, int n) { (void)h; (void)d; (void)n; return ESP_OK; }
esp_err_t esp_http_client_close(esp_http_client_handle_t h) { (void)h; return ESP_OK; }
esp_err_t esp_http_client_cleanup(esp_http_client_handle_t h) { free(h); return ESP_OK; }

// ---- portal ----
bool portal_start(bool s) { (void)s; return false; }
void portal_stop(void) {}
bool portal_active(void) { return false; }
const char *portal_ap_pass(void) { return "simulador"; }
const char *portal_code(void) { return "000000"; }

// ---- tempo / clima ----
void weather_start(void) {}
bool weather_set_city_sync(const char *c, char *o, size_t l) { (void)c; snprintf(o, l, "24°C, nublado"); return true; }
void weather_request_city(const char *c) { (void)c; }
bool weather_summary_idle(char *b, size_t l) { snprintf(b, l, "24°"); return true; }
void weather_format_for_prompt(char *b, size_t l) { snprintf(b, l, "24°C, nublado"); }
void weather_get_city(char *b, size_t l) { snprintf(b, l, "São Paulo"); }

// ---- cartão SD: ausente ----
bool sdcard_store_init(void) { return false; }
bool sdcard_store_rescan(void) { return false; }
bool sdcard_format_fat32(void) { return false; }
bool sdcard_raw_read_sectors(uint32_t a, uint32_t c, uint8_t *d) { (void)a; (void)c; (void)d; return false; }
void sdcard_raw_close(void) {}
bool sdcard_is_present(void) { return false; }
bool sdcard_is_mounted(void) { return false; }
bool sdcard_ocupado(void) { return false; }
void sdcard_fechar_para_reinicio(void) {}
const char *sdcard_status_short(void) { return "sem cartão"; }
void sdcard_get_probe_info(char *f, size_t fl, char *n, size_t nl, uint64_t *c) { if (fl) f[0] = 0; if (nl) n[0] = 0; *c = 0; }
bool sdcard_store_save_json(const char *n, const char *j) { (void)n; (void)j; return false; }
bool sdcard_store_load_json(const char *n, char *b, size_t c) { (void)n; (void)b; (void)c; return false; }
bool sdcard_store_append_turn(const char *p, const char *h, const char *a) { (void)p; (void)h; (void)a; return false; }
int sdcard_store_search_turns(const char *q, char *o, size_t l) { (void)q; (void)o; (void)l; return 0; }
void sdcard_ui_open(void) {}
void sdcard_ui_close(void) {}
bool sdcard_ui_is_open(void) { return false; }

// ---- IA e áudio: desligados (a placa real fala; o simulador só mostra) ----
bool ai_start(void) { return false; }
bool ai_ask(const int16_t *p, int s, int r) { (void)p; (void)s; (void)r; return false; }
bool ai_ask_text(const char *p) { (void)p; return false; }
ai_state_t ai_state(void) { return AI_OFF; }
void ai_texts(char *h, size_t hl, char *a, size_t al) { if (hl) h[0] = 0; if (al) a[0] = 0; }
int ai_timings_get(ai_timing_t *o, int m) { (void)o; (void)m; return 0; }
bool ai_last_added_task(char *o, size_t l) { (void)o; (void)l; return false; }
bool ai_memory_busy(void) { return false; }

static int s_vol = 90, s_cat_som[AUDIO_CAT_COUNT], s_cat_vol[AUDIO_CAT_COUNT] = {90, 90, 90};
bool audio_start(void) { return true; }
void audio_beep(void) { ESP_LOGI("audio", "bipe"); }
void audio_chime(void) { ESP_LOGI("audio", "sino"); }
void audio_play_beep_tone(int t, int g) { ESP_LOGI("audio", "tom %d ganho %d", t, g); }
void audio_play_category(audio_category_t c) { ESP_LOGI("audio", "categoria %d", (int)c); }
void audio_set_cat_sound(audio_category_t c, int s) { s_cat_som[c] = s; }
int audio_get_cat_sound(audio_category_t c) { return s_cat_som[c]; }
void audio_set_cat_volume(audio_category_t c, int v) { s_cat_vol[c] = v; }
int audio_get_cat_volume(audio_category_t c) { return s_cat_vol[c]; }
const char *audio_get_beep_name(int id) { static const char *n[] = {"Suave", "Claro", "Duplo", "Gota", "Sino"}; return n[(unsigned)id % 5]; }
bool audio_play_pcm16(const int16_t *p, int s, int r) { (void)p; (void)s; (void)r; return true; }
bool audio_play_wav_file(const char *p) { (void)p; return false; }
void audio_set_volume(int v) { s_vol = v; }
int audio_get_volume(void) { return s_vol; }
bool audio_record_start(audio_recorded_cb cb) { (void)cb; return false; }
void audio_record_stop(void) {}
int audio_record_max_ms(void) { return 8000; }
audio_state_t audio_state(void) { return AUDIO_IDLE; }
int audio_level(void) { return 0; }
int audio_record_ms(void) { return 0; }
int audio_preroll_samples(void) { return 0; }

// ---- persistência: arquivos em sim-data/ (sobrevivem entre execuções) ----
static void caminho(char *o, size_t l, const char *name) { snprintf(o, l, "sim-data/%s.json", name); }
static bool s_sim_persist_montada = false;
static bool s_sim_persist_pausada = false;
static bool s_sim_ui_readonly = false;

void persist_ui_nvs_init(void)
{
    s_sim_ui_readonly = false;
    nvs_handle_t h;
    if (nvs_open("ui", NVS_READWRITE, &h) != ESP_OK) return;
    int32_t v = 0;
    esp_err_t err = nvs_get_i32(h, "cfg_v", &v);
    if (err == ESP_OK && v > PERSIST_FORMATO) {
        s_sim_ui_readonly = true;
    } else if (err == ESP_ERR_NVS_NOT_FOUND || (err == ESP_OK && v < PERSIST_FORMATO)) {
        if (nvs_set_i32(h, "cfg_v", PERSIST_FORMATO) == ESP_OK) nvs_commit(h);
    }
    nvs_close(h);
}
bool persist_ui_pode_gravar(void) { return !s_sim_ui_readonly && !s_sim_persist_pausada; }
bool persist_esta_montada(void) { return s_sim_persist_montada; }
bool persist_gravacao_ativa(void) { return false; }
void persist_pausar(bool pausar) { s_sim_persist_pausada = pausar; }
void persist_fechar_para_reinicio(void) { s_sim_persist_pausada = true; s_sim_persist_montada = false; }

bool persist_init(void)
{
    _mkdir("sim-data");
    s_sim_persist_pausada = false;
    s_sim_persist_montada = true;
    persist_ui_nvs_init();
    return true;
}
char *persist_load(const char *name, size_t max, const persist_legacy_t *lg)
{
    (void)lg;
    char p[160]; caminho(p, sizeof p, name);
    FILE *f = fopen(p, "rb");
    if (!f) return NULL;
    char *b = malloc(max + 1);
    size_t n = fread(b, 1, max, f);
    fclose(f);
    if (n == 0) { free(b); return NULL; }
    b[n] = 0;
    return b;
}
bool persist_save(const char *name, const char *json)
{
    if (s_sim_persist_pausada) return false;
    char p[160]; caminho(p, sizeof p, name);
    FILE *f = fopen(p, "wb");
    if (!f) return false;
    fputs(json, f);
    fclose(f);
    return true;
}
void persist_drop_legacy(const persist_legacy_t *lg) { (void)lg; }
static void deb_cb(void *arg)
{
    void (*cb)(void) = (void (*)(void))arg;
    cb();
}
void persist_debounce_init(persist_debounce_t *d, const char *name, void (*cb)(void))
{
    const esp_timer_create_args_t a = {.callback = deb_cb, .arg = (void *)cb, .name = name};
    esp_timer_create(&a, &d->t);
}
void persist_debounce_kick(persist_debounce_t *d)
{
    if (!d->t || s_sim_persist_pausada) return;
    esp_timer_stop(d->t);
    esp_timer_start_once(d->t, 80000);
}
void persist_debounce_cancelar(persist_debounce_t *d)
{
    if (d && d->t) esp_timer_stop(d->t);
}

// ---- OTA / partições (F4 no simulador) ----
static const esp_partition_t s_sim_ota0 = {
    ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, 0x10000, 0x300000, "app0"
};
static const esp_partition_t s_sim_ota1 = {
    ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_1, 0x310000, 0x300000, "app1"
};
static const esp_partition_t s_sim_ota2 = {
    ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_2, 0x610000, 0x300000, "app2"
};
static int s_ota_modo = 0; // 0=OK, 1=slot invalido, 2=produto errado, 3=slot ausente, 4=pending_verify
static int s_ota_reinicios = 0;
static int s_ota_boot_subtipo = -1;
static int s_ota_validados = 0;
static int s_ota_rollbacks = 0;
static bool s_ota_interceptar = false;

const esp_app_desc_t *esp_app_get_description(void)
{
#ifdef CONFIG_APP_TRABALHO
    static const esp_app_desc_t d = {ESP_APP_DESC_MAGIC_WORD, "sim", "bento_trabalho", __DATE__, __TIME__};
#elif defined(CONFIG_APP_PROGRAMACAO)
    static const esp_app_desc_t d = {ESP_APP_DESC_MAGIC_WORD, "sim", "bento_programacao", __DATE__, __TIME__};
#else
    static const esp_app_desc_t d = {ESP_APP_DESC_MAGIC_WORD, "sim", "amoled_base", __DATE__, __TIME__};
#endif
    return &d;
}

void sim_ota_reset(void)
{
    s_ota_modo = 0;
    s_ota_reinicios = 0;
    s_ota_boot_subtipo = -1;
    s_ota_validados = 0;
    s_ota_rollbacks = 0;
    s_ota_interceptar = false;
}
void sim_ota_set_modo(int modo) { s_ota_modo = modo; s_ota_interceptar = true; }
int sim_ota_reinicios(void) { return s_ota_reinicios; }
int sim_ota_boot_subtipo(void) { return s_ota_boot_subtipo; }
int sim_ota_validados(void) { return s_ota_validados; }
int sim_ota_rollbacks(void) { return s_ota_rollbacks; }
bool sim_ota_on_restart(void)
{
    if (!s_ota_interceptar) return false;
    s_ota_reinicios++;
    return true;
}

const esp_partition_t *esp_partition_find_first(esp_partition_type_t type,
                                                esp_partition_subtype_t subtype,
                                                const char *label)
{
    (void)label;
    if (type != ESP_PARTITION_TYPE_APP) return NULL;
    if (s_ota_modo == 3) return NULL;
    if (subtype == ESP_PARTITION_SUBTYPE_APP_OTA_0) return &s_sim_ota0;
    if (subtype == ESP_PARTITION_SUBTYPE_APP_OTA_1) return &s_sim_ota1;
    if (subtype == ESP_PARTITION_SUBTYPE_APP_OTA_2) return &s_sim_ota2;
    return NULL;
}

const esp_partition_t *esp_ota_get_running_partition(void)
{
#ifdef CONFIG_APP_PROGRAMACAO
    return &s_sim_ota1;
#else
    return &s_sim_ota0;
#endif
}

esp_err_t esp_ota_get_partition_description(const esp_partition_t *partition, esp_app_desc_t *app_desc)
{
    if (!partition || !app_desc) return ESP_ERR_INVALID_ARG;
    memset(app_desc, 0, sizeof(*app_desc));
    if (s_ota_modo == 1) return ESP_ERR_NOT_FOUND;
    app_desc->magic_word = ESP_APP_DESC_MAGIC_WORD;
    snprintf(app_desc->version, sizeof(app_desc->version), "sim-2");
    if (s_ota_modo == 2) {
        snprintf(app_desc->project_name, sizeof(app_desc->project_name), "outro_produto");
    } else if (partition->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_0) {
        snprintf(app_desc->project_name, sizeof(app_desc->project_name), "bento_trabalho");
    } else if (partition->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_1) {
        snprintf(app_desc->project_name, sizeof(app_desc->project_name), "bento_programacao");
    } else {
        snprintf(app_desc->project_name, sizeof(app_desc->project_name), "arduino-lib-builder");
    }
    return ESP_OK;
}

esp_err_t esp_image_verify(esp_image_verify_mode_t mode, const esp_partition_pos_t *part,
                           esp_image_metadata_t *data)
{
    (void)mode; (void)part;
    if (data) data->image_len = 2300000;
    return s_ota_modo == 1 ? ESP_FAIL : ESP_OK;
}

esp_err_t esp_ota_set_boot_partition(const esp_partition_t *partition)
{
    if (!partition) return ESP_ERR_INVALID_ARG;
    s_ota_boot_subtipo = (int)partition->subtype;
    return ESP_OK;
}

esp_err_t esp_ota_get_state_partition(const esp_partition_t *partition, esp_ota_img_states_t *ota_state)
{
    if (!partition || !ota_state) return ESP_ERR_INVALID_ARG;
    *ota_state = (s_ota_modo == 4) ? ESP_OTA_IMG_PENDING_VERIFY : ESP_OTA_IMG_VALID;
    return ESP_OK;
}

esp_err_t esp_ota_mark_app_valid_cancel_rollback(void)
{
    s_ota_validados++;
    return ESP_OK;
}

esp_err_t esp_ota_mark_app_invalid_rollback_and_reboot(void)
{
    s_ota_rollbacks++;
    return ESP_OK;
}
