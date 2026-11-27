#pragma once
#include <stdbool.h>
#include <stddef.h>

#define MEMORY_MAX_ITEMS    12
#define MEMORY_ITEM_MAX     140
#define MEMORY_CTX_MAX      1024
#define MEMORY_RECENT_TURNS 20
#define MEMORY_TURN_U_MAX   200
#define MEMORY_TURN_A_MAX   280

typedef struct {
    char user[MEMORY_TURN_U_MAX];
    char assistant[MEMORY_TURN_A_MAX];
} memory_turn_t;

void memory_init(void);
const char *persona_card_for(int char_idx);
int memory_count(void);
bool memory_add(const char *summary);
void memory_add_turn(const char *user_text, const char *assistant_text);
int memory_get_recent_turns(memory_turn_t *out, int max_turns);
void memory_format_for_prompt(char *buf, size_t len);
int memory_search(const char *query, char *out, size_t out_len);
int memory_dump_lines(char *buf, size_t len);
void memory_clear_all(void);
