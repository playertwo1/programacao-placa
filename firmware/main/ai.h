#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Assistente pela assinatura do ChatGPT (D14): fala -> texto -> resposta em texto.
// Sem voz na resposta: a tela mostra o texto e toca um bipe (D17).

typedef enum {
    AI_OFF,           // sem token em menuconfig
    AI_IDLE,
    AI_TRANSCRIBING,
    AI_THINKING,
    AI_SPEAKING,
    AI_DONE,
    AI_ERROR,
} ai_state_t;

typedef struct {
    int seq;
    int speech_ms;
    int trans_ms;
    int first_ms;
    int total_ms;
} ai_timing_t;

// Copia os últimos registros de tempos (até max_out) em ordem cronológica.
int ai_timings_get(ai_timing_t *out, int max_out);

// Se a última resposta anotou alguma tarefa, copia o título e retorna true.
bool ai_last_added_task(char *out_title, size_t len);

// Indica se a tarefa está gerando/gravando o resumo pós-conversa.
bool ai_memory_busy(void);

// Liga a tarefa do assistente. Devolve false se não houver token configurado.
bool ai_start(void);

// Copia o áudio (PCM 16 bits mono) e começa a transcrever e responder.
// Devolve false se já estiver ocupado ou desligado.
bool ai_ask(const int16_t *pcm, int samples, int sample_rate);

// Envia uma pergunta em texto diretamente ao assistente (sem transcrição de áudio).
bool ai_ask_text(const char *prompt);

ai_state_t ai_state(void);

// Copia o que foi ouvido e a resposta (ou a mensagem de erro) até agora.
void ai_texts(char *heard, size_t heard_len, char *answer, size_t answer_len);
