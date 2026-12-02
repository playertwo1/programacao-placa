#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    AUDIO_IDLE,
    AUDIO_RECORDING,
    AUDIO_PLAYING,
} audio_state_t;

typedef enum {
    AUDIO_CAT_TAREFAS = 0,
    AUDIO_CAT_ALARMES,
    AUDIO_CAT_AGENDA,
    AUDIO_CAT_COUNT
} audio_category_t;

#define AUDIO_BEEP_COUNT 5

// Liga o codec do alto-falante (ES8311) e do microfone (ES7210) e começa a medir o volume.
// Devolve false se algum dos dois não iniciar.
bool audio_start(void);

// Toca um bipe curto no alto-falante.
void audio_beep(void);

// Toca uma sequência curta de tons para lembrete/alarme.
void audio_chime(void);

// Toca um bipe específico (0 a 4) com ganho em porcentagem (ex.: 100 para 100%, 200 para 200%).
// Ganho acima de 100% aplica saturação segura em PCM16.
void audio_play_beep_tone(int tone_id, int gain_percent);

// Toca o som configurado para a categoria dada usando suas preferências (tom e volume/ganho).
void audio_play_category(audio_category_t cat);

// Configuração por categoria (persistida na NVS):
// som_id: 0 a 4 (5 bipes distintos)
// vol_percent: Tarefas e Alarmes: 0 a 200%. Agenda: 0 a 100%.
void audio_set_cat_sound(audio_category_t cat, int sound_id);
int audio_get_cat_sound(audio_category_t cat);

void audio_set_cat_volume(audio_category_t cat, int vol_percent);
int audio_get_cat_volume(audio_category_t cat);

const char *audio_get_beep_name(int beep_id);

// Reproduz buffer PCM16 mono arbitrario no alto-falante (reamostra para 22050 Hz na PSRAM).
bool audio_play_pcm16(const int16_t *pcm, int samples, int sample_rate);

// Toca um WAV PCM16 (mono ou estéreo, 22050 Hz) do cartão, ex.: "/sdcard/tts_test.wav".
// Carrega na PSRAM e toca em seguida; o resultado sai no log ("wav OK"/"wav ERR").
bool audio_play_wav_file(const char *path);

// Ajusta/le o volume geral de saida do alto-falante (0-100).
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

#ifdef __cplusplus
}
#endif
