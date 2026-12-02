#pragma once
/* Configuração do simulador: espelha o firmware com ferramentas de desenvolvimento ligadas (prévias). */
#define CONFIG_APP_DEV_TOOLS 1
#ifndef CONFIG_APP_PRODUTO
#define CONFIG_APP_PRODUTO "simulador"
#endif
#define CONFIG_WIFI_SSID ""
#define CONFIG_WIFI_PASSWORD ""
#define CONFIG_CHATGPT_REFRESH_TOKEN ""
#define CONFIG_CHATGPT_ACCOUNT_ID ""
#define CONFIG_CHATGPT_MODEL "gpt-6-luna"
#define CONFIG_HUB_USAGE_URL ""
#define CONFIG_HUB_BRIDGE_URL ""
#define CONFIG_HUB_RELAY_URL ""
#define CONFIG_HUB_RELAY_KEY ""
#define CONFIG_MQTT_BROKER_URI ""
#define CONFIG_MQTT_USER ""
#define CONFIG_MQTT_PASS ""

/* Funções do ESP-IDF/BSD que o MinGW não traz. */
#ifndef SIM_COMPAT_LIBC
#define SIM_COMPAT_LIBC
#include <string.h>
#include <time.h>
#ifdef __cplusplus
extern "C" {
#endif
static inline size_t strlcpy(char *d, const char *s, size_t n)
{
    size_t l = strlen(s);
    if (n) { size_t c = l >= n ? n - 1 : l; memcpy(d, s, c); d[c] = 0; }
    return l;
}
static inline size_t strlcat(char *d, const char *s, size_t n)
{
    size_t dl = strnlen(d, n);
    if (dl == n) return n + strlen(s);
    return dl + strlcpy(d + dl, s, n - dl);
}
#ifdef __cplusplus
}
#endif
#define localtime_r(t, r) (localtime_s((r), (t)) == 0 ? (r) : NULL)
#define gmtime_r(t, r) (gmtime_s((r), (t)) == 0 ? (r) : NULL)
#endif
