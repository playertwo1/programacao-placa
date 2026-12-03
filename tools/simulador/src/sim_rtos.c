// FreeRTOS, esp_timer, heap_caps e NVS emulados com pthreads e memória do PC.
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <windows.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_log.h"
#include "nvs.h"

// ---- log ----
static pthread_mutex_t s_log = PTHREAD_MUTEX_INITIALIZER;
void sim_log(char nivel, const char *tag, const char *fmt, ...)
{
    pthread_mutex_lock(&s_log);
    fprintf(stderr, "%c (%s) ", nivel, tag);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    pthread_mutex_unlock(&s_log);
}

// ---- tempo ----
static int64_t agora_us(void)
{
    static LARGE_INTEGER f, t0;
    LARGE_INTEGER n;
    if (!f.QuadPart) { QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t0); }
    QueryPerformanceCounter(&n);
    return (int64_t)((n.QuadPart - t0.QuadPart) * 1000000 / f.QuadPart) + 1000000;
}
int64_t esp_timer_get_time(void) { return agora_us(); }
TickType_t xTaskGetTickCount(void) { return (TickType_t)(agora_us() / 1000); }

// ---- seção crítica global ----
static pthread_mutex_t s_crit = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t s_crit_rec;
static pthread_once_t s_crit_once = PTHREAD_ONCE_INIT;
static void crit_init(void)
{
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&s_crit_rec, &a);
}
void sim_critical_enter(void) { pthread_once(&s_crit_once, crit_init); pthread_mutex_lock(&s_crit_rec); }
void sim_critical_exit(void) { pthread_mutex_unlock(&s_crit_rec); }

// ---- semáforos ----
struct sim_sem { pthread_mutex_t m; pthread_cond_t c; int n, max; };
static SemaphoreHandle_t sem_novo(int ini, int max)
{
    struct sim_sem *s = calloc(1, sizeof *s);
    pthread_mutex_init(&s->m, NULL);
    pthread_cond_init(&s->c, NULL);
    s->n = ini; s->max = max;
    return s;
}
SemaphoreHandle_t xSemaphoreCreateMutex(void) { return sem_novo(1, 1); }
SemaphoreHandle_t xSemaphoreCreateBinary(void) { return sem_novo(0, 1); }
SemaphoreHandle_t xSemaphoreCreateCounting(UBaseType_t max, UBaseType_t ini) { return sem_novo((int)ini, (int)max); }
BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t t)
{
    if (!s) return pdFALSE;
    pthread_mutex_lock(&s->m);
    if (s->n == 0 && t != 0) {
        if (t == portMAX_DELAY) {
            while (s->n == 0) pthread_cond_wait(&s->c, &s->m);
        } else {
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_sec += t / 1000;
            ts.tv_nsec += (long)(t % 1000) * 1000000L;
            if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
            while (s->n == 0 && pthread_cond_timedwait(&s->c, &s->m, &ts) == 0) {}
        }
    }
    BaseType_t ok = s->n > 0;
    if (ok) s->n--;
    pthread_mutex_unlock(&s->m);
    return ok ? pdTRUE : pdFALSE;
}
BaseType_t xSemaphoreGive(SemaphoreHandle_t s)
{
    if (!s) return pdFALSE;
    pthread_mutex_lock(&s->m);
    BaseType_t ok = s->n < s->max;
    if (ok) s->n++;
    pthread_cond_signal(&s->c);
    pthread_mutex_unlock(&s->m);
    return ok ? pdTRUE : pdFALSE;
}
void vSemaphoreDelete(SemaphoreHandle_t s) { (void)s; }

// ---- tarefas ----
struct sim_task { pthread_t th; TaskFunction_t fn; void *arg; };
static void *task_tramp(void *p)
{
    struct sim_task *t = p;
    t->fn(t->arg);
    return NULL;
}
BaseType_t xTaskCreate(TaskFunction_t fn, const char *name, uint32_t stack, void *arg, UBaseType_t prio, TaskHandle_t *h)
{
    (void)name; (void)stack; (void)prio;
    struct sim_task *t = calloc(1, sizeof *t);
    t->fn = fn; t->arg = arg;
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 1024 * 1024);
    int r = pthread_create(&t->th, &a, task_tramp, t);
    if (r == 0) pthread_detach(t->th);
    if (h) *h = t;
    return r == 0 ? pdPASS : pdFAIL;
}
BaseType_t xTaskCreatePinnedToCore(TaskFunction_t fn, const char *n, uint32_t s, void *a, UBaseType_t p, TaskHandle_t *h, BaseType_t c)
{
    (void)c;
    return xTaskCreate(fn, n, s, a, p, h);
}
void vTaskDelay(TickType_t t)
{
    if (t == portMAX_DELAY) for (;;) Sleep(100000);
    Sleep(t ? t : 1);
}
void vTaskDelete(TaskHandle_t h)
{
    if (h == NULL) pthread_exit(NULL);
}

// ---- esp_timer ----
struct sim_esp_timer {
    esp_timer_cb_t cb; void *arg;
    pthread_mutex_t m; pthread_cond_t c;
    int64_t disparo_us; int64_t periodo_us; int gen; bool ativo, viva;
    pthread_t th;
};
static void *timer_loop(void *p)
{
    struct sim_esp_timer *t = p;
    pthread_mutex_lock(&t->m);
    while (t->viva) {
        if (!t->ativo) { pthread_cond_wait(&t->c, &t->m); continue; }
        int64_t falta = t->disparo_us - agora_us();
        if (falta > 0) {
            pthread_mutex_unlock(&t->m);
            Sleep((DWORD)(falta / 1000) + 1);
            pthread_mutex_lock(&t->m);
            continue;
        }
        int gen = t->gen;
        if (t->periodo_us > 0) t->disparo_us += t->periodo_us; else t->ativo = false;
        pthread_mutex_unlock(&t->m);
        t->cb(t->arg);
        pthread_mutex_lock(&t->m);
        (void)gen;
    }
    pthread_mutex_unlock(&t->m);
    return NULL;
}
esp_err_t esp_timer_create(const esp_timer_create_args_t *a, esp_timer_handle_t *h)
{
    struct sim_esp_timer *t = calloc(1, sizeof *t);
    t->cb = a->callback; t->arg = a->arg; t->viva = true;
    pthread_mutex_init(&t->m, NULL);
    pthread_cond_init(&t->c, NULL);
    pthread_create(&t->th, NULL, timer_loop, t);
    pthread_detach(t->th);
    *h = t;
    return ESP_OK;
}
static esp_err_t timer_start(esp_timer_handle_t t, uint64_t us, int64_t periodo)
{
    pthread_mutex_lock(&t->m);
    t->disparo_us = agora_us() + (int64_t)us; t->periodo_us = periodo; t->ativo = true; t->gen++;
    pthread_cond_signal(&t->c);
    pthread_mutex_unlock(&t->m);
    return ESP_OK;
}
esp_err_t esp_timer_start_once(esp_timer_handle_t t, uint64_t us) { return timer_start(t, us, 0); }
esp_err_t esp_timer_start_periodic(esp_timer_handle_t t, uint64_t us) { return timer_start(t, us, (int64_t)us); }
esp_err_t esp_timer_stop(esp_timer_handle_t t)
{
    pthread_mutex_lock(&t->m);
    t->ativo = false;
    pthread_mutex_unlock(&t->m);
    return ESP_OK;
}
esp_err_t esp_timer_delete(esp_timer_handle_t t)
{
    pthread_mutex_lock(&t->m);
    t->viva = false; t->ativo = false;
    pthread_cond_signal(&t->c);
    pthread_mutex_unlock(&t->m);
    return ESP_OK;
}

// ---- heap ----
void *heap_caps_malloc(size_t n, uint32_t c) { (void)c; return malloc(n); }
void *heap_caps_calloc(size_t n, size_t s, uint32_t c) { (void)c; return calloc(n, s); }
void *heap_caps_realloc(void *p, size_t n, uint32_t c) { (void)c; return realloc(p, n); }
void *heap_caps_aligned_alloc(size_t al, size_t n, uint32_t c) { (void)c; return _aligned_malloc(n, al); }
void heap_caps_free(void *p) { free(p); }
size_t heap_caps_get_free_size(uint32_t c) { return (c & MALLOC_CAP_INTERNAL) ? 120000 : 6000000; }
size_t heap_caps_get_largest_free_block(uint32_t c) { return heap_caps_get_free_size(c) / 2; }
size_t heap_caps_get_minimum_free_size(uint32_t c) { return heap_caps_get_free_size(c) / 2; }
extern bool sim_ota_on_restart(void);
void esp_restart(void)
{
    if (sim_ota_on_restart()) return;
    fprintf(stderr, "esp_restart: encerrando o simulador\n");
    exit(0);
}
void esp_system_abort(const char *m) { fprintf(stderr, "abort: %s\n", m); abort(); }
uint32_t esp_get_free_heap_size(void) { return 6000000; }
uint32_t esp_get_minimum_free_heap_size(void) { return 5000000; }

// ---- NVS em memória (some ao fechar) ----
#define NVS_MAX 256
typedef struct { char ns[16], k[16]; void *v; size_t n; } nvs_ent_t;
static nvs_ent_t s_nvs[NVS_MAX];
static pthread_mutex_t s_nvs_m = PTHREAD_MUTEX_INITIALIZER;
struct sim_nvs { char ns[16]; };
esp_err_t nvs_flash_init(void) { return ESP_OK; }
esp_err_t nvs_flash_erase(void) { return ESP_OK; }
esp_err_t nvs_open(const char *ns, nvs_open_mode_t m, nvs_handle_t *h)
{
    (void)m;
    *h = calloc(1, sizeof **h);
    snprintf((*h)->ns, sizeof (*h)->ns, "%s", ns);
    return ESP_OK;
}
void nvs_close(nvs_handle_t h) { free(h); }
esp_err_t nvs_commit(nvs_handle_t h) { (void)h; return ESP_OK; }
static nvs_ent_t *nvs_find(nvs_handle_t h, const char *k, bool criar)
{
    nvs_ent_t *livre = NULL;
    for (int i = 0; i < NVS_MAX; i++) {
        if (!s_nvs[i].k[0]) { if (!livre) livre = &s_nvs[i]; continue; }
        if (!strcmp(s_nvs[i].ns, h->ns) && !strcmp(s_nvs[i].k, k)) return &s_nvs[i];
    }
    if (criar && livre) {
        snprintf(livre->ns, sizeof livre->ns, "%s", h->ns);
        snprintf(livre->k, sizeof livre->k, "%s", k);
        return livre;
    }
    return NULL;
}
static esp_err_t nvs_put(nvs_handle_t h, const char *k, const void *v, size_t n)
{
    pthread_mutex_lock(&s_nvs_m);
    nvs_ent_t *e = nvs_find(h, k, true);
    if (e) { free(e->v); e->v = malloc(n ? n : 1); memcpy(e->v, v, n); e->n = n; }
    pthread_mutex_unlock(&s_nvs_m);
    return e ? ESP_OK : ESP_ERR_NO_MEM;
}
static esp_err_t nvs_getb(nvs_handle_t h, const char *k, void *out, size_t *len)
{
    pthread_mutex_lock(&s_nvs_m);
    nvs_ent_t *e = nvs_find(h, k, false);
    esp_err_t r = ESP_ERR_NVS_NOT_FOUND;
    if (e) {
        if (!out) { *len = e->n; r = ESP_OK; }
        else if (*len < e->n) r = ESP_ERR_INVALID_SIZE;
        else { memcpy(out, e->v, e->n); *len = e->n; r = ESP_OK; }
    }
    pthread_mutex_unlock(&s_nvs_m);
    return r;
}
esp_err_t nvs_erase_key(nvs_handle_t h, const char *k)
{
    pthread_mutex_lock(&s_nvs_m);
    nvs_ent_t *e = nvs_find(h, k, false);
    if (e) { free(e->v); memset(e, 0, sizeof *e); }
    pthread_mutex_unlock(&s_nvs_m);
    return ESP_OK;
}
esp_err_t nvs_erase_all(nvs_handle_t h) { (void)h; return ESP_OK; }
esp_err_t nvs_set_str(nvs_handle_t h, const char *k, const char *v) { return nvs_put(h, k, v, strlen(v) + 1); }
esp_err_t nvs_get_str(nvs_handle_t h, const char *k, char *o, size_t *l) { return nvs_getb(h, k, o, l); }
esp_err_t nvs_set_blob(nvs_handle_t h, const char *k, const void *v, size_t n) { return nvs_put(h, k, v, n); }
esp_err_t nvs_get_blob(nvs_handle_t h, const char *k, void *o, size_t *l) { return nvs_getb(h, k, o, l); }
#define NVS_NUM(T, nome) \
    esp_err_t nvs_set_##nome(nvs_handle_t h, const char *k, T v) { return nvs_put(h, k, &v, sizeof v); } \
    esp_err_t nvs_get_##nome(nvs_handle_t h, const char *k, T *v) { size_t l = sizeof *v; return nvs_getb(h, k, v, &l); }
NVS_NUM(int32_t, i32) NVS_NUM(uint8_t, u8) NVS_NUM(uint32_t, u32) NVS_NUM(int64_t, i64)

// ---- base64 ----
static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
int mbedtls_base64_encode(unsigned char *d, size_t dl, size_t *ol, const unsigned char *s, size_t sl)
{
    size_t need = (sl + 2) / 3 * 4;
    *ol = need;
    if (dl < need + 1) return -0x002A;
    size_t o = 0;
    for (size_t i = 0; i < sl; i += 3) {
        uint32_t v = s[i] << 16 | (i + 1 < sl ? s[i + 1] << 8 : 0) | (i + 2 < sl ? s[i + 2] : 0);
        d[o++] = B64[v >> 18 & 63]; d[o++] = B64[v >> 12 & 63];
        d[o++] = i + 1 < sl ? B64[v >> 6 & 63] : '='; d[o++] = i + 2 < sl ? B64[v & 63] : '=';
    }
    d[o] = 0;
    return 0;
}
int mbedtls_base64_decode(unsigned char *d, size_t dl, size_t *ol, const unsigned char *s, size_t sl)
{
    size_t o = 0; uint32_t acc = 0; int bits = 0;
    for (size_t i = 0; i < sl; i++) {
        const char *p = s[i] == '=' ? NULL : strchr(B64, s[i]);
        if (!p || !s[i]) { if (s[i] == '=' || s[i] == '\n' || s[i] == '\r') continue; return -0x002C; }
        acc = acc << 6 | (uint32_t)(p - B64); bits += 6;
        if (bits >= 8) { bits -= 8; if (o >= dl) { *ol = o; return -0x002A; } d[o++] = (unsigned char)(acc >> bits & 255); }
    }
    *ol = o;
    return 0;
}
