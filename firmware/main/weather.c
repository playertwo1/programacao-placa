#include "weather.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ai.h"
#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "net.h"
#include "nvs.h"

#define NVS_NS              "clock"
#define CITY_MAX            64
#define HTTP_RESP_MAX       4096
#define REFRESH_OK_MS       (3600U * 1000U)
#define REFRESH_RETRY_MS    (60U * 1000U)

static const char *TAG = "weather";

static SemaphoreHandle_t s_lock;
static SemaphoreHandle_t s_fetch_lock;
static esp_timer_handle_t s_save_timer;
static TaskHandle_t s_task;

static char s_city[CITY_MAX] = "São Paulo";
static double s_lat = -23.5505;
static double s_lon = -46.6333;
static bool s_custom = false;
static bool s_geo_tried = false;

static bool s_has_forecast = false;
static int s_cur_temp = 0;
static int s_cur_code = -1;
static int s_tom_temp_max = 0;
static int s_tom_code = -1;

static char s_pending_city[CITY_MAX];
static bool s_has_pending_city = false;

static const char *wmo_to_pt(int code)
{
    if (code == 0) return "Limpo";
    if (code >= 1 && code <= 3) return "Nublado";
    if (code >= 45 && code <= 48) return "Névoa";
    if (code >= 51 && code <= 67) return "Chuva";
    if (code >= 71 && code <= 77) return "Neve";
    if (code >= 80 && code <= 82) return "Pancadas";
    if (code >= 95 && code <= 99) return "Tempestade";
    return "Variável";
}

static bool valid_coords(double lat, double lon)
{
    return isfinite(lat) && isfinite(lon) &&
           lat >= -90.0 && lat <= 90.0 &&
           lon >= -180.0 && lon <= 180.0;
}

static bool json_as_double(const cJSON *item, double *out)
{
    if (!item || !out) return false;
    if (cJSON_IsNumber(item)) {
        *out = item->valuedouble;
        return isfinite(*out);
    }
    if (cJSON_IsString(item) && item->valuestring && item->valuestring[0]) {
        char *end = NULL;
        double v = strtod(item->valuestring, &end);
        if (end != item->valuestring && *end == '\0' && isfinite(v)) {
            *out = v;
            return true;
        }
    }
    return false;
}

static void on_save_timer(void *arg)
{
    (void)arg;
    char city[CITY_MAX];
    double lat;
    double lon;
    bool custom;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(city, s_city, sizeof(city));
    lat = s_lat;
    lon = s_lon;
    custom = s_custom;
    xSemaphoreGive(s_lock);

    char lat_str[24];
    char lon_str[24];
    snprintf(lat_str, sizeof(lat_str), "%.4f", lat);
    snprintf(lon_str, sizeof(lon_str), "%.4f", lon);

    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_str(h, "city", city);
        nvs_set_str(h, "lat", lat_str);
        nvs_set_str(h, "lon", lon_str);
        nvs_set_i32(h, "custom", custom ? 1 : 0);
        nvs_commit(h);
        nvs_close(h);
    }
}

static void schedule_save(void)
{
    if (s_save_timer) {
        (void)esp_timer_stop(s_save_timer);
        esp_timer_start_once(s_save_timer, 50000);
    }
}

static void nvs_load(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) return;

    char city[CITY_MAX] = {0};
    size_t clen = sizeof(city);
    if (nvs_get_str(h, "city", city, &clen) == ESP_OK && city[0]) {
        strlcpy(s_city, city, sizeof(s_city));
    }

    char lat_str[24] = {0};
    char lon_str[24] = {0};
    size_t lat_len = sizeof(lat_str);
    size_t lon_len = sizeof(lon_str);
    if (nvs_get_str(h, "lat", lat_str, &lat_len) == ESP_OK &&
        nvs_get_str(h, "lon", lon_str, &lon_len) == ESP_OK) {
        char *e1 = NULL, *e2 = NULL;
        double lat = strtod(lat_str, &e1);
        double lon = strtod(lon_str, &e2);
        if (e1 != lat_str && *e1 == '\0' && e2 != lon_str && *e2 == '\0' &&
            valid_coords(lat, lon)) {
            s_lat = lat;
            s_lon = lon;
            s_geo_tried = true;
        }
    }

    int32_t custom = 0;
    if (nvs_get_i32(h, "custom", &custom) == ESP_OK) {
        s_custom = (custom != 0);
    }
    nvs_close(h);
}

static bool ai_is_idle(void)
{
    ai_state_t st = ai_state();
    return st != AI_TRANSCRIBING &&
           st != AI_THINKING &&
           st != AI_SPEAKING &&
           !ai_memory_busy();
}

static void wait_net_and_ai_idle(void)
{
    while (!net_connected()) {
        (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(5000));
    }
    while (!ai_is_idle()) {
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}

static char *http_get_psram(const char *url, int timeout_ms)
{
    esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_GET,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = timeout_ms,
        .buffer_size = 2048,
        .keep_alive_enable = false,
    };

    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) return NULL;

    char *buf = NULL;
    if (esp_http_client_open(c, 0) == ESP_OK) {
        if (esp_http_client_fetch_headers(c) >= 0) {
            int status = esp_http_client_get_status_code(c);
            if (status == 200) {
                buf = heap_caps_malloc(HTTP_RESP_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
                if (buf) {
                    int len = 0;
                    int n = 0;
                    while (len < HTTP_RESP_MAX - 1 &&
                           (n = esp_http_client_read(c, buf + len, HTTP_RESP_MAX - 1 - len)) > 0) {
                        len += n;
                    }
                    buf[len] = '\0';
                    if (n < 0 || len == 0) {
                        free(buf);
                        buf = NULL;
                    }
                }
            } else {
                ESP_LOGW(TAG, "HTTP %d em %s", status, url);
            }
        }
        esp_http_client_close(c);
    }
    esp_http_client_cleanup(c);
    return buf;
}

static void url_encode(const char *src, char *dst, size_t dst_len)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t o = 0;
    for (size_t i = 0; src[i] != '\0'; i++) {
        unsigned char ch = (unsigned char)src[i];
        bool unreserved = (ch >= 'A' && ch <= 'Z') ||
                          (ch >= 'a' && ch <= 'z') ||
                          (ch >= '0' && ch <= '9') ||
                          ch == '-' || ch == '_' || ch == '.' || ch == '~';
        if (unreserved) {
            if (o + 1 >= dst_len) break;
            dst[o++] = (char)ch;
        } else {
            if (o + 3 >= dst_len) break;
            dst[o++] = '%';
            dst[o++] = hex[(ch >> 4) & 0x0F];
            dst[o++] = hex[ch & 0x0F];
        }
    }
    if (dst_len > 0) dst[o] = '\0';
}

static void try_geoip(void)
{
    char *body = http_get_psram("https://get.geojs.io/v1/ip/geo.json", 6000);
    if (!body) return;

    cJSON *root = cJSON_Parse(body);
    free(body);
    if (!root) return;

    const cJSON *j_city = cJSON_GetObjectItemCaseSensitive(root, "city");
    double lat = 0.0, lon = 0.0;
    if (cJSON_IsString(j_city) && j_city->valuestring && j_city->valuestring[0] &&
        json_as_double(cJSON_GetObjectItemCaseSensitive(root, "latitude"), &lat) &&
        json_as_double(cJSON_GetObjectItemCaseSensitive(root, "longitude"), &lon) &&
        valid_coords(lat, lon)) {
        bool updated = false;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (!s_custom) {
            strlcpy(s_city, j_city->valuestring, sizeof(s_city));
            s_lat = lat;
            s_lon = lon;
            updated = true;
        }
        xSemaphoreGive(s_lock);
        if (updated) {
            ESP_LOGI(TAG, "GeoIP: %s (%.4f, %.4f)", j_city->valuestring, lat, lon);
            schedule_save();
        }
    }
    cJSON_Delete(root);
}

static bool geocode_city(const char *city_name)
{
    if (!city_name || !city_name[0]) return false;

    char encoded[CITY_MAX * 3];
    url_encode(city_name, encoded, sizeof(encoded));

    char url[320];
    snprintf(url, sizeof(url),
             "https://geocoding-api.open-meteo.com/v1/search?name=%s&count=1&language=pt&format=json",
             encoded);

    char *body = http_get_psram(url, 8000);
    if (!body) return false;

    cJSON *root = cJSON_Parse(body);
    free(body);
    if (!root) return false;

    bool ok = false;
    const cJSON *results = cJSON_GetObjectItemCaseSensitive(root, "results");
    if (cJSON_IsArray(results) && cJSON_GetArraySize(results) > 0) {
        const cJSON *first = cJSON_GetArrayItem(results, 0);
        const cJSON *j_name = cJSON_GetObjectItemCaseSensitive(first, "name");
        double lat = 0.0, lon = 0.0;
        if (cJSON_IsString(j_name) && j_name->valuestring && j_name->valuestring[0] &&
            json_as_double(cJSON_GetObjectItemCaseSensitive(first, "latitude"), &lat) &&
            json_as_double(cJSON_GetObjectItemCaseSensitive(first, "longitude"), &lon) &&
            valid_coords(lat, lon)) {
            xSemaphoreTake(s_lock, portMAX_DELAY);
            strlcpy(s_city, j_name->valuestring, sizeof(s_city));
            s_lat = lat;
            s_lon = lon;
            s_custom = true;
            xSemaphoreGive(s_lock);
            schedule_save();
            ok = true;
            ESP_LOGI(TAG, "Cidade definida: %s (%.4f, %.4f)", j_name->valuestring, lat, lon);
        }
    }
    cJSON_Delete(root);
    return ok;
}

static bool fetch_forecast(void)
{
    double lat, lon;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    lat = s_lat;
    lon = s_lon;
    xSemaphoreGive(s_lock);

    char url[256];
    snprintf(url, sizeof(url),
             "https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
             "&current=temperature_2m,weather_code&daily=temperature_2m_max,weather_code"
             "&timezone=America%%2FSao_Paulo&forecast_days=2",
             lat, lon);

    char *body = http_get_psram(url, 10000);
    if (!body) return false;

    cJSON *root = cJSON_Parse(body);
    free(body);
    if (!root) return false;

    bool ok = false;
    const cJSON *cur = cJSON_GetObjectItemCaseSensitive(root, "current");
    const cJSON *cur_t = cJSON_GetObjectItemCaseSensitive(cur, "temperature_2m");
    const cJSON *cur_c = cJSON_GetObjectItemCaseSensitive(cur, "weather_code");
    const cJSON *daily = cJSON_GetObjectItemCaseSensitive(root, "daily");
    const cJSON *d_tmax = cJSON_GetObjectItemCaseSensitive(daily, "temperature_2m_max");
    const cJSON *d_code = cJSON_GetObjectItemCaseSensitive(daily, "weather_code");

    if (cJSON_IsNumber(cur_t) && cJSON_IsNumber(cur_c) &&
        cJSON_IsArray(d_tmax) && cJSON_IsArray(d_code)) {
        int nt = cJSON_GetArraySize(d_tmax);
        int nc = cJSON_GetArraySize(d_code);
        if (nt > 0 && nc > 0) {
            const cJSON *tom_t = cJSON_GetArrayItem(d_tmax, nt >= 2 ? 1 : 0);
            const cJSON *tom_c = cJSON_GetArrayItem(d_code, nc >= 2 ? 1 : 0);
            if (cJSON_IsNumber(tom_t) && cJSON_IsNumber(tom_c)) {
                xSemaphoreTake(s_lock, portMAX_DELAY);
                s_cur_temp = (int)lround(cur_t->valuedouble);
                s_cur_code = (int)lround(cur_c->valuedouble);
                s_tom_temp_max = (int)lround(tom_t->valuedouble);
                s_tom_code = (int)lround(tom_c->valuedouble);
                s_has_forecast = true;
                xSemaphoreGive(s_lock);
                ok = true;
            }
        }
    }
    cJSON_Delete(root);
    return ok;
}

static void weather_task(void *arg)
{
    (void)arg;
    for (;;) {
        wait_net_and_ai_idle();

        char pending[CITY_MAX] = {0};
        bool do_pending = false;
        bool do_geoip = false;

        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (s_has_pending_city) {
            strlcpy(pending, s_pending_city, sizeof(pending));
            s_has_pending_city = false;
            do_pending = true;
        } else if (!s_custom && !s_geo_tried) {
            s_geo_tried = true;
            do_geoip = true;
        }
        xSemaphoreGive(s_lock);

        xSemaphoreTake(s_fetch_lock, portMAX_DELAY);
        if (do_pending) {
            wait_net_and_ai_idle();
            (void)geocode_city(pending);
        } else if (do_geoip) {
            wait_net_and_ai_idle();
            try_geoip();
        }
        wait_net_and_ai_idle();
        bool ok = fetch_forecast();
        xSemaphoreGive(s_fetch_lock);

        bool more_pending = false;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        more_pending = s_has_pending_city;
        xSemaphoreGive(s_lock);
        if (more_pending) continue;

        uint32_t wait_ms = ok ? REFRESH_OK_MS : REFRESH_RETRY_MS;
        (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(wait_ms));
    }
}

void weather_start(void)
{
    if (s_task) return;
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    if (!s_fetch_lock) s_fetch_lock = xSemaphoreCreateMutex();
    if (!s_save_timer) {
        const esp_timer_create_args_t args = {
            .callback = on_save_timer,
            .arg = NULL,
            .dispatch_method = ESP_TIMER_TASK,
            .name = "weather_save",
            .skip_unhandled_events = false,
        };
        esp_timer_create(&args, &s_save_timer);
    }

    nvs_load();

    BaseType_t ok = xTaskCreateWithCaps(
        weather_task, "weather", 8192, NULL, 2, &s_task,
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (ok != pdPASS) {
        ESP_LOGE(TAG, "falha ao criar task weather");
        s_task = NULL;
    }
}

bool weather_set_city_sync(const char *city_name, char *out_summary, size_t len)
{
    if (out_summary && len > 0) out_summary[0] = '\0';
    if (!s_lock || !s_fetch_lock || !city_name || !city_name[0]) return false;
    if (!net_connected()) return false;

    xSemaphoreTake(s_fetch_lock, portMAX_DELAY);
    bool ok = geocode_city(city_name);
    if (ok && net_connected()) {
        ok = fetch_forecast();
    }
    xSemaphoreGive(s_fetch_lock);

    if (ok && out_summary && len > 0) {
        weather_summary_idle(out_summary, len);
    }
    return ok;
}

void weather_request_city(const char *city_name)
{
    if (!s_lock || !city_name || !city_name[0]) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(s_pending_city, city_name, sizeof(s_pending_city));
    s_has_pending_city = true;
    xSemaphoreGive(s_lock);
    if (s_task) xTaskNotifyGive(s_task);
}

bool weather_summary_idle(char *buf, size_t len)
{
    if (!buf || len == 0) return false;
    if (!s_lock) {
        snprintf(buf, len, "Clima aguardando...");
        return false;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool ready = s_has_forecast;
    if (ready) {
        snprintf(buf, len, "%s · %d° %s · Am. %d° %s",
                 s_city, s_cur_temp, wmo_to_pt(s_cur_code),
                 s_tom_temp_max, wmo_to_pt(s_tom_code));
    } else {
        snprintf(buf, len, "Clima aguardando...");
    }
    xSemaphoreGive(s_lock);
    return ready;
}

void weather_format_for_prompt(char *buf, size_t len)
{
    if (!buf || len == 0) return;
    if (!s_lock) {
        buf[0] = '\0';
        return;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_has_forecast) {
        snprintf(buf, len,
                 "Clima em %s agora: %d°C (%s). Amanhã: máxima de %d°C (%s).",
                 s_city, s_cur_temp, wmo_to_pt(s_cur_code),
                 s_tom_temp_max, wmo_to_pt(s_tom_code));
    } else {
        snprintf(buf, len, "Cidade configurada: %s (previsão ainda indisponível).", s_city);
    }
    xSemaphoreGive(s_lock);
}

void weather_get_city(char *buf, size_t len)
{
    if (!buf || len == 0) return;
    if (!s_lock) {
        strlcpy(buf, s_city, len);
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(buf, s_city, len);
    xSemaphoreGive(s_lock);
}
