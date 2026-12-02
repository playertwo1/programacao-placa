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
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "http_util.h"
#include "mqtt_link.h"
#include "net.h"
#include "persist.h"
#include "portal.h"
#include "sdcard_store.h"
#include "weather.h"
#include "driver/gpio.h"

// ---- botão lateral: solto (nível 1) ----
int sim_botao_lateral = 1;
int gpio_get_level(int pin) { (void)pin; return sim_botao_lateral; }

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
int http_request_psram(const char *u, esp_http_client_method_t m, const char *b, const char *c, const char *body, int bl, int t, char **o, size_t mx)
{
    (void)u; (void)m; (void)b; (void)c; (void)body; (void)bl; (void)t; (void)mx;
    if (o) *o = NULL;
    return -1;
}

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
bool persist_init(void) { _mkdir("sim-data"); return true; }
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
    if (!d->t) return;
    esp_timer_stop(d->t);
    esp_timer_start_once(d->t, 80000);
}
