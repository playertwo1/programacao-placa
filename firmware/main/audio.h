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

// Toca uma sequência curta de 3 tons para lembrete/alarme.
void audio_chime(void);

// Reproduz buffer PCM16 mono arbitrario no alto-falante (reamostra para 22050 Hz na PSRAM).
bool audio_play_pcm16(const int16_t *pcm, int samples, int sample_rate);

// Toca um WAV PCM16 (mono ou estéreo, 22050 Hz) do cartão, ex.: "/sdcard/tts_test.wav".
// Carrega na PSRAM e toca em seguida; o resultado sai no log ("wav OK"/"wav ERR").
bool audio_play_wav_file(const char *path);

// Ajusta/le o volume de saida do alto-falante (0-100).
void audio_set_volume(int vol_0_100);
int audio_get_volume(void);

// Grava enquanto segurar (até audio_record_max_ms()). Se cb != NULL, entrega o áudio
// ao callback (chamado na tarefa de áudio; o buffer só vale durante a chamada).
// Se cb == NULL, toca a gravação de volta no alto-falante. Retorna false se ocupado.
typedef void (*audio_recorded_cb)(const int16_t *pcm, int samples, int sample_rate);
bool audio_record_start(audio_recorded_cb cb);

// Sinaliza o fim da gravação ao soltar botão ou tela.
void audio_record_stop(void);

// Teto de segurança da gravação em milissegundos.
int audio_record_max_ms(void);

audio_state_t audio_state(void);
// Volume do microfone agora, de 0 a 100 (escala logarítmica, silêncio ~0).
int audio_level(void);
// Milissegundos gravados desde o aperto (sem o pré-roll), para a tela mostrar o progresso.
int audio_record_ms(void);
// Amostras de pré-roll (áudio de até 500 ms antes do aperto) no início da última gravação.
// O buffer entregue ao callback já começa com elas.
int audio_preroll_samples(void);
