#pragma once
#include <stdlib.h>
#include <stddef.h>
#include <stdint.h>
#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_INTERNAL 2
#define MALLOC_CAP_DMA 4
#define MALLOC_CAP_8BIT 8
#define MALLOC_CAP_DEFAULT 16
#ifdef __cplusplus
extern "C" {
#endif
void *heap_caps_malloc(size_t n, uint32_t caps);
void *heap_caps_calloc(size_t n, size_t sz, uint32_t caps);
void *heap_caps_realloc(void *p, size_t n, uint32_t caps);
void *heap_caps_aligned_alloc(size_t al, size_t n, uint32_t caps);
void heap_caps_free(void *p);
size_t heap_caps_get_free_size(uint32_t caps);
size_t heap_caps_get_largest_free_block(uint32_t caps);
size_t heap_caps_get_minimum_free_size(uint32_t caps);
#ifdef __cplusplus
}
#endif
