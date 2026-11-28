// Alocador do LVGL na PSRAM (LV_USE_CUSTOM_MALLOC).
// Com CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=2048, o malloc comum mandava cada objeto
// do LVGL (quase todos < 2 KB) para a RAM interna: abrir Tarefas com 28 itens
// consumia ~67 KB e deixava o minimo livre em 7,8 KB. Os buffers de desenho nao
// passam por aqui (o adaptador os aloca na RAM interna com DMA).
#include "lvgl.h"

// sdkconfig: CONFIG_LV_USE_CUSTOM_MALLOC=y (sem isso o LVGL usa o proprio e este arquivo duplica simbolos)
#include <stdlib.h>
#include "esp_heap_caps.h"

#define CAPS_PSRAM (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)

void lv_mem_init(void) {}

void lv_mem_deinit(void) {}

lv_mem_pool_t lv_mem_add_pool(void *mem, size_t bytes)
{
    LV_UNUSED(mem);
    LV_UNUSED(bytes);
    return NULL;
}

void lv_mem_remove_pool(lv_mem_pool_t pool)
{
    LV_UNUSED(pool);
}

void *lv_malloc_core(size_t size)
{
    void *p = heap_caps_malloc(size, CAPS_PSRAM);
    return p ? p : malloc(size);
}

void *lv_realloc_core(void *p, size_t new_size)
{
    void *n = heap_caps_realloc(p, new_size, CAPS_PSRAM);
    return n ? n : realloc(p, new_size);
}

void lv_free_core(void *p)
{
    free(p);  // o free do IDF libera tanto PSRAM quanto RAM interna
}

void lv_mem_monitor_core(lv_mem_monitor_t *mon_p)
{
    LV_UNUSED(mon_p);
}

lv_result_t lv_mem_test_core(void)
{
    return LV_RESULT_OK;
}

