#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "esp_event.h"

extern esp_event_base_t WIFI_EVENT;

enum {
    WIFI_EVENT_STA_START = 1,
    WIFI_EVENT_SCAN_DONE = 2,
    WIFI_EVENT_STA_CONNECTED = 3,
    WIFI_EVENT_STA_DISCONNECTED = 4,
};

enum {
    WIFI_AUTH_OPEN = 0,
    WIFI_AUTH_WPA2_PSK = 3,
};

enum {
    WIFI_REASON_AUTH_EXPIRE = 2,
    WIFI_REASON_ASSOC_LEAVE = 8,
    WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT = 15,
    WIFI_REASON_AUTH_FAIL = 202,
    WIFI_REASON_HANDSHAKE_TIMEOUT = 204,
    WIFI_REASON_CONNECTION_FAIL = 205,
};

typedef enum { WIFI_MODE_STA = 1, WIFI_MODE_APSTA = 3 } wifi_mode_t;
typedef enum { WIFI_IF_STA = 0, WIFI_IF_AP = 1 } wifi_interface_t;
typedef enum { WIFI_STORAGE_RAM = 1 } wifi_storage_t;

typedef struct {
    uint8_t ssid[33];
    int8_t rssi;
    int authmode;
    uint8_t primary;
} wifi_ap_record_t;

typedef struct {
    bool show_hidden;
} wifi_scan_config_t;

typedef struct {
    uint8_t reason;
} wifi_event_sta_disconnected_t;

typedef struct {
    struct {
        uint8_t ssid[32];
        uint8_t password[64];
    } sta;
    struct {
        uint8_t ssid[32];
        uint8_t ssid_len;
        uint8_t channel;
        uint8_t max_connection;
        int authmode;
        uint8_t password[64];
    } ap;
} wifi_config_t;

typedef struct { int dummy; } wifi_init_config_t;
#define WIFI_INIT_CONFIG_DEFAULT() { 0 }

esp_err_t esp_wifi_init(const wifi_init_config_t *config);
esp_err_t esp_wifi_set_storage(wifi_storage_t storage);
esp_err_t esp_wifi_set_mode(wifi_mode_t mode);
esp_err_t esp_wifi_start(void);
esp_err_t esp_wifi_set_config(wifi_interface_t iface, wifi_config_t *conf);
esp_err_t esp_wifi_connect(void);
esp_err_t esp_wifi_disconnect(void);
esp_err_t esp_wifi_scan_start(const wifi_scan_config_t *cfg, bool block);
esp_err_t esp_wifi_scan_get_ap_records(uint16_t *number, wifi_ap_record_t *ap_records);
esp_err_t esp_wifi_sta_get_ap_info(wifi_ap_record_t *ap);
