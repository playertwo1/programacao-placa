#pragma once
#include <stdbool.h>
#include <stddef.h>

// Conecta no Wi-Fi de wifi_secrets.h e acerta o relógio pela internet (SNTP).
// Sem wifi_secrets.h não faz nada.
void net_start(void);

bool net_configured(void);
bool net_connected(void);
bool net_time_synced(void);
// IP atual em texto, ou "" sem conexão.
void net_ip(char *buf, size_t len);
