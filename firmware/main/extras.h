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

// V12.3: pesquisa web sem chave via Wikipedia PT / DuckDuckGo Instant Answer.
bool extras_web_search(const char *query, char *out_summary, size_t len);

// V12.1: controle de casa (Home Assistant REST API se configurado, senao estado local + orientação).
bool extras_home_control(const char *action, const char *device, char *out_reply, size_t len);

// V12.2: controle de musica/volume local + ponte opcional ao PC (/v1/media).
bool extras_music_control(const char *action, char *out_reply, size_t len);

void extras_music_ui_open(void);
void extras_home_ui_open(void);
void extras_web_ui_open(void);
void extras_ui_close_all(void);
bool extras_ui_is_open(void);

#ifdef CONFIG_APP_DEV_TOOLS
void extras_set_preview(int kind);  // 0=music, 1=home, 2=web
#endif

#ifdef __cplusplus
}
#endif
