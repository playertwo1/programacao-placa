#pragma once
#include <stdint.h>
#include "esp_err.h"
#include "esp_event.h"

typedef struct esp_netif_obj esp_netif_t;

typedef struct { uint32_t addr; } esp_ip4_addr_t;
typedef struct { esp_ip4_addr_t ip; } esp_netif_ip_info_t;

#define IPSTR "%u.%u.%u.%u"
#define IP2STR(ipaddr) \
    (unsigned)((ipaddr)->addr & 0xFF), \
    (unsigned)(((ipaddr)->addr >> 8) & 0xFF), \
    (unsigned)(((ipaddr)->addr >> 16) & 0xFF), \
    (unsigned)(((ipaddr)->addr >> 24) & 0xFF)

extern esp_event_base_t IP_EVENT;
enum { IP_EVENT_STA_GOT_IP = 1, IP_EVENT_STA_LOST_IP = 2 };

esp_err_t esp_netif_init(void);
esp_netif_t *esp_netif_create_default_wifi_sta(void);
esp_netif_t *esp_netif_create_default_wifi_ap(void);
esp_err_t esp_netif_get_ip_info(esp_netif_t *netif, esp_netif_ip_info_t *info);
