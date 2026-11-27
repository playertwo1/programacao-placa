#pragma once
#include <stdbool.h>
#include <stddef.h>

void weather_start(void);
bool weather_set_city_sync(const char *city_name, char *out_summary, size_t len);
void weather_request_city(const char *city_name);
bool weather_summary_idle(char *buf, size_t len);
void weather_format_for_prompt(char *buf, size_t len);
void weather_get_city(char *buf, size_t len);
