#pragma once
#include <stdbool.h>
#include <stddef.h>

#define MEMORY_MAX_ITEMS 12
#define MEMORY_ITEM_MAX  140
#define MEMORY_CTX_MAX   1024

void memory_init(void);
const char *persona_card_for(int char_idx);
int memory_count(void);
bool memory_add(const char *summary);
void memory_format_for_prompt(char *buf, size_t len);
int memory_dump_lines(char *buf, size_t len);
void memory_clear_all(void);
