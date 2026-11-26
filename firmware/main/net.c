#include "net.h"
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_wifi.h"

#include "sdkconfig.h"

// Rede configurada em "idf.py menuconfig" > Rede Wi-Fi (fica em sdkconfig, fora do git).
#define HAVE_WIFI (sizeof(CONFIG_WIFI_SSID) > 1)

static const char *TAG = "net";
static volatile bool s_connected;
static esp_netif_t *s_netif;

static void on_time_sync(struct timeval *tv)
{
    ESP_LOGI(TAG, "hora sincronizada");
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        s_connected = false;
        ESP_LOGW(TAG, "Wi-Fi caiu, tentando de novo");
        esp_wifi_connect();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        s_connected = true;
        ESP_LOGI(TAG, "conectado");
    }
}

void net_start(void)
{
    // Horário de Brasília (UTC-3, sem horário de verão)
    setenv("TZ", "<-03>3", 1);
    tzset();
    if (!HAVE_WIFI) {
        ESP_LOGW(TAG, "nenhuma rede configurada: Wi-Fi desligado");
        return;
    }
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    s_netif = esp_netif_create_default_wifi_sta();

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL));

    wifi_config_t cfg = {0};
    strlcpy((char *)cfg.sta.ssid, CONFIG_WIFI_SSID, sizeof(cfg.sta.ssid));
    strlcpy((char *)cfg.sta.password, CONFIG_WIFI_PASSWORD, sizeof(cfg.sta.password));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &cfg));
    ESP_ERROR_CHECK(esp_wifi_start());

    esp_sntp_config_t sntp = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    sntp.sync_cb = on_time_sync;
    ESP_ERROR_CHECK(esp_netif_sntp_init(&sntp));
}

bool net_configured(void) { return HAVE_WIFI; }
bool net_connected(void) { return s_connected; }

bool net_time_synced(void)
{
    // Antes de sincronizar o relógio começa em 1970.
    return time(NULL) > 1700000000;
}

void net_ip(char *buf, size_t len)
{
    buf[0] = '\0';
    esp_netif_ip_info_t info;
    if (s_connected && s_netif && esp_netif_get_ip_info(s_netif, &info) == ESP_OK) {
        snprintf(buf, len, IPSTR, IP2STR(&info.ip));
    }
}
