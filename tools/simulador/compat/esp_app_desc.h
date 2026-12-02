#pragma once
typedef struct { const char *version; const char *project_name; const char *date; const char *time; } esp_app_desc_t;
static inline const esp_app_desc_t *esp_app_get_description(void)
{
    static const esp_app_desc_t d = {"sim", "simulador", __DATE__, __TIME__};
    return &d;
}
