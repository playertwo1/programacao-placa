#pragma once

#include "sdkconfig.h"
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

void extras_init(void);

void extras_set_ha(const char *url, const char *token);
void extras_get_ha_url(char *buf, size_t len);
bool extras_has_ha_token(void);

// V12.3: pesquisa web sem chave via Wikipedia PT / DuckDuckGo Instant Answer.
bool extras_web_search(const char *query, char *out_summary, size_t len);

// V12.1: controle de casa (Home Assistant REST API se configurado, senao estado local + orientação).
bool extras_home_control(const char *action, const char *device, char *out_reply, size_t len);

#ifdef __cplusplus
}
#endif
