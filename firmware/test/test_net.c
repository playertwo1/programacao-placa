// Host unit tests for firmware/components/bento_core/net.c:
// verifies net_connect_known, net_forget_known, net_connect_cancel, NVS persistence,
// scan cache updates, and zero plaintext password logging.
#define _POSIX_C_SOURCE 200809L

#include <assert.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#include "../components/bento_core/net.c"
#pragma GCC diagnostic pop

// ---- Stubs & spies ----

esp_event_base_t WIFI_EVENT = "WIFI_EVENT";
esp_event_base_t IP_EVENT = "IP_EVENT";

static char g_logs[8192];
void sim_log(char nivel, const char *tag, const char *fmt, ...)
{
    size_t used = strlen(g_logs);
    if (used + 1 >= sizeof(g_logs)) return;
    int n = snprintf(g_logs + used, sizeof(g_logs) - used, "[%c %s] ", nivel, tag);
    if (n > 0) used += (size_t)n;
    if (used + 1 >= sizeof(g_logs)) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_logs + used, sizeof(g_logs) - used, fmt, ap);
    va_end(ap);
    used = strlen(g_logs);
    if (used + 2 < sizeof(g_logs)) {
        g_logs[used] = '\n';
        g_logs[used + 1] = '\0';
    }
}

// In-memory NVS blob for ("wifi", "known")
static uint8_t g_nvs_blob[sizeof(s_known)];
static size_t g_nvs_len = 0;
static bool g_nvs_has_blob = false;
static int g_nvs_erase_calls = 0;
static void (*g_debounce_cb)(void) = NULL;

esp_err_t nvs_open(const char *ns, nvs_open_mode_t m, nvs_handle_t *h)
{
    (void)ns; (void)m;
    *h = (nvs_handle_t)(uintptr_t)1;
    return ESP_OK;
}
void nvs_close(nvs_handle_t h) { (void)h; }
esp_err_t nvs_commit(nvs_handle_t h) { (void)h; return ESP_OK; }
esp_err_t nvs_get_blob(nvs_handle_t h, const char *k, void *out, size_t *len)
{
    (void)h;
    if (strcmp(k, "known") != 0 || !g_nvs_has_blob) return ESP_ERR_NVS_NOT_FOUND;
    if (*len < g_nvs_len) return ESP_FAIL;
    memcpy(out, g_nvs_blob, g_nvs_len);
    *len = g_nvs_len;
    return ESP_OK;
}
esp_err_t nvs_set_blob(nvs_handle_t h, const char *k, const void *v, size_t n)
{
    (void)h;
    if (strcmp(k, "known") != 0 || n > sizeof(g_nvs_blob)) return ESP_FAIL;
    memcpy(g_nvs_blob, v, n);
    g_nvs_len = n;
    g_nvs_has_blob = true;
    return ESP_OK;
}
esp_err_t nvs_erase_key(nvs_handle_t h, const char *k)
{
    (void)h;
    if (strcmp(k, "known") != 0) return ESP_ERR_NVS_NOT_FOUND;
    g_nvs_erase_calls++;
    g_nvs_has_blob = false;
    g_nvs_len = 0;
    memset(g_nvs_blob, 0, sizeof(g_nvs_blob));
    return ESP_OK;
}

void persist_debounce_init(persist_debounce_t *d, const char *name, void (*cb)(void))
{
    (void)name;
    d->t = (esp_timer_handle_t)(uintptr_t)1;
    g_debounce_cb = cb;
}
void persist_debounce_kick(persist_debounce_t *d)
{
    (void)d;
    if (g_debounce_cb) g_debounce_cb();
}

SemaphoreHandle_t xSemaphoreCreateMutex(void) { return (SemaphoreHandle_t)(uintptr_t)1; }
BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t t) { (void)s; (void)t; return pdTRUE; }
BaseType_t xSemaphoreGive(SemaphoreHandle_t s) { (void)s; return pdTRUE; }

esp_err_t esp_timer_create(const esp_timer_create_args_t *a, esp_timer_handle_t *out)
{
    (void)a;
    *out = (esp_timer_handle_t)(uintptr_t)2;
    return ESP_OK;
}
esp_err_t esp_timer_start_once(esp_timer_handle_t t, uint64_t us) { (void)t; (void)us; return ESP_OK; }
esp_err_t esp_timer_stop(esp_timer_handle_t t) { (void)t; return ESP_OK; }

static esp_event_handler_t g_wifi_handler = NULL;
static esp_event_handler_t g_ip_handler = NULL;
esp_err_t esp_netif_init(void) { return ESP_OK; }
esp_err_t esp_event_loop_create_default(void) { return ESP_OK; }
esp_netif_t *esp_netif_create_default_wifi_sta(void) { return (esp_netif_t *)(uintptr_t)1; }
esp_netif_t *esp_netif_create_default_wifi_ap(void) { return (esp_netif_t *)(uintptr_t)2; }
esp_err_t esp_netif_get_ip_info(esp_netif_t *n, esp_netif_ip_info_t *info)
{
    (void)n;
    info->ip.addr = 0x0A01A8C0U; // 192.168.1.10
    return ESP_OK;
}
esp_err_t esp_event_handler_register(esp_event_base_t base, int32_t id, esp_event_handler_t h, void *arg)
{
    (void)id; (void)arg;
    if (base == WIFI_EVENT) g_wifi_handler = h;
    else if (base == IP_EVENT) g_ip_handler = h;
    return ESP_OK;
}
esp_err_t esp_netif_sntp_init(const esp_sntp_config_t *c) { (void)c; return ESP_OK; }

static wifi_config_t g_last_cfg;
static int g_connect_calls = 0;
static int g_disconnect_calls = 0;
static wifi_ap_record_t g_fake_aps[4];
static uint16_t g_fake_ap_count = 0;

esp_err_t esp_wifi_init(const wifi_init_config_t *c) { (void)c; return ESP_OK; }
esp_err_t esp_wifi_set_storage(wifi_storage_t s) { (void)s; return ESP_OK; }
esp_err_t esp_wifi_set_mode(wifi_mode_t m) { (void)m; return ESP_OK; }
esp_err_t esp_wifi_start(void) { return ESP_OK; }
esp_err_t esp_wifi_set_config(wifi_interface_t iface, wifi_config_t *conf)
{
    if (iface == WIFI_IF_STA) g_last_cfg = *conf;
    return ESP_OK;
}
esp_err_t esp_wifi_connect(void) { g_connect_calls++; return ESP_OK; }
esp_err_t esp_wifi_disconnect(void) { g_disconnect_calls++; return ESP_OK; }
esp_err_t esp_wifi_scan_start(const wifi_scan_config_t *cfg, bool block) { (void)cfg; (void)block; return ESP_OK; }
esp_err_t esp_wifi_scan_get_ap_records(uint16_t *number, wifi_ap_record_t *ap_records)
{
    uint16_t n = g_fake_ap_count < *number ? g_fake_ap_count : *number;
    memcpy(ap_records, g_fake_aps, n * sizeof(wifi_ap_record_t));
    *number = n;
    return ESP_OK;
}
esp_err_t esp_wifi_sta_get_ap_info(wifi_ap_record_t *ap) { (void)ap; return ESP_FAIL; }

static void reset_env(void)
{
    memset(g_logs, 0, sizeof(g_logs));
    memset(g_nvs_blob, 0, sizeof(g_nvs_blob));
    g_nvs_len = 0;
    g_nvs_has_blob = false;
    g_nvs_erase_calls = 0;
    memset(&g_last_cfg, 0, sizeof(g_last_cfg));
    g_connect_calls = 0;
    g_disconnect_calls = 0;
    g_fake_ap_count = 0;
    s_connected = false;
    s_started = false;
    s_new_state = NET_NEW_NONE;
    s_known_n = 0;
    memset(s_known, 0, sizeof(s_known));
    memset(&s_new, 0, sizeof(s_new));
    s_cur_ssid[0] = '\0';
}

int main(void)
{
    reset_env();
    net_start();
    assert(g_wifi_handler != NULL && g_ip_handler != NULL);
    g_wifi_handler(NULL, WIFI_EVENT, WIFI_EVENT_STA_START, NULL);
    assert(s_started);

    // 1. Connecting to a new network and receiving GOT_IP saves credentials to NVS.
    const char *secret_a = "SuperSecretPassA!";
    net_connect_new("RedeCasa", secret_a);
    assert(net_new_state() == NET_NEW_TRYING);
    assert(strcmp((const char *)g_last_cfg.sta.ssid, "RedeCasa") == 0);
    assert(strcmp((const char *)g_last_cfg.sta.password, secret_a) == 0);

    g_ip_handler(NULL, IP_EVENT, IP_EVENT_STA_GOT_IP, NULL);
    assert(net_new_state() == NET_NEW_OK);
    assert(net_configured());
    assert(s_new.pass[0] == '\0');  // temporary buffer wiped

    // 2. net_connect_known reuses stored NVS password without re-entry.
    memset(&g_last_cfg, 0, sizeof(g_last_cfg));
    assert(net_connect_known("NaoExiste") == false);
    assert(net_connect_known("") == false);
    assert(net_connect_known(NULL) == false);
    assert(net_connect_known("RedeCasa") == true);
    assert(net_new_state() == NET_NEW_TRYING);
    assert(strcmp((const char *)g_last_cfg.sta.ssid, "RedeCasa") == 0);
    assert(strcmp((const char *)g_last_cfg.sta.password, secret_a) == 0);

    // 3. net_connect_cancel aborts in-progress connection cleanly and wipes s_new.
    int disc_before = g_disconnect_calls;
    net_connect_cancel();
    assert(net_new_state() == NET_NEW_NONE);
    assert(g_disconnect_calls == disc_before + 1);
    assert(s_new.pass[0] == '\0');
    assert(s_cur_ssid[0] == '\0');

    // Calling cancel again when idle is a safe no-op.
    net_connect_cancel();
    assert(g_disconnect_calls == disc_before + 1);

    // 4. Populate scan cache and verify known flag is true for RedeCasa.
    memset(g_fake_aps, 0, sizeof(g_fake_aps));
    test_strlcpy((char *)g_fake_aps[0].ssid, "RedeCasa", sizeof(g_fake_aps[0].ssid));
    g_fake_aps[0].rssi = -50;
    g_fake_aps[0].authmode = WIFI_AUTH_WPA2_PSK;
    test_strlcpy((char *)g_fake_aps[1].ssid, "Vizinho", sizeof(g_fake_aps[1].ssid));
    g_fake_aps[1].rssi = -70;
    g_fake_aps[1].authmode = WIFI_AUTH_WPA2_PSK;
    g_fake_ap_count = 2;
    g_wifi_handler(NULL, WIFI_EVENT, WIFI_EVENT_SCAN_DONE, NULL);

    net_ap_t res[4];
    int n = net_scan_results(res, 4);
    assert(n == 2);
    assert(strcmp(res[0].ssid, "RedeCasa") == 0 && res[0].known == true);
    assert(strcmp(res[1].ssid, "Vizinho") == 0 && res[1].known == false);

    // 5. Simulate failed known-network auth, complete background scan, then forget it.
    assert(net_connect_known("RedeCasa") == true);
    wifi_event_sta_disconnected_t disc_ev = {.reason = WIFI_REASON_AUTH_FAIL};
    g_wifi_handler(NULL, WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, &disc_ev);
    assert(net_new_state() == NET_NEW_FAILED);
    assert(s_new.pass[0] == '\0');
    g_wifi_handler(NULL, WIFI_EVENT, WIFI_EVENT_SCAN_DONE, NULL);

    assert(net_forget_known("NaoExiste") == false);
    assert(net_forget_known("RedeCasa") == true);
    assert(!net_configured());
    assert(g_nvs_erase_calls == 1);
    assert(net_connect_known("RedeCasa") == false);

    // Scan cache must immediately clear known=false for the forgotten SSID.
    n = net_scan_results(res, 4);
    assert(n == 2);
    assert(strcmp(res[0].ssid, "RedeCasa") == 0 && res[0].known == false);

    // 6. Plaintext password must NEVER appear in logs.
    assert(strstr(g_logs, secret_a) == NULL);

    printf("test_net: ALL PASSED\n");
    return 0;
}
