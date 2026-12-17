#pragma once
#include <stddef.h>
#include <string.h>

#define CONFIG_MQTT_BROKER_URI ""
#define CONFIG_MQTT_USER ""
#define CONFIG_MQTT_PASS ""
#define CONFIG_WIFI_SSID ""
#define CONFIG_WIFI_PASSWORD ""

static inline size_t test_strlcpy(char *d, const char *s, size_t n)
{
    size_t l = strlen(s);
    if (n) {
        size_t c = l >= n ? n - 1 : l;
        memcpy(d, s, c);
        d[c] = '\0';
    }
    return l;
}

#ifndef strlcpy
#define strlcpy test_strlcpy
#endif
