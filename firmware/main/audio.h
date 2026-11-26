#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    AUDIO_IDLE,
    AUDIO_RECORDING,
    AUDIO_PLAYING,
} audio_state_t;

// Liga o codec do alto-falante (ES8311) e do microfone (ES7210) e começa a medir o volume.
// Devolve false se algum dos dois não iniciar.
bool audio_start(void);

// Toca um bipe curto no alto-falante.
void audio_beep(void);

// Grava 4 segundos do microfone e toca de volta. Ignorado se já estiver ocupado.
void audio_record_and_play(void);

// Grava 4 segundos e entrega o áudio ao callback (chamado na tarefa de áudio; o buffer
// só vale durante a chamada). Ignorado se já estiver ocupado.
typedef void (*audio_recorded_cb)(const int16_t *pcm, int samples, int sample_rate);
void audio_record(audio_recorded_cb cb);

audio_state_t audio_state(void);
// Volume do microfone agora, de 0 a 100 (escala logarítmica, silêncio ~0).
int audio_level(void);
// Segundos já gravados / total, para a tela mostrar o progresso.
int audio_record_ms(void);
