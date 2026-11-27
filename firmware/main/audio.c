#include "audio.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "bsp/esp-bsp.h"
#include "esp_codec_dev.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#define SAMPLE_RATE     22050          // padrão do BSP: mono, 16 bits
#define CHUNK_SAMPLES   441            // 20 ms
#define FLUSH_SAMPLES   882            // 40 ms de silêncio para zerar o DMA I2S sem estalo
#define RECORD_MAX_SECS 30
#define REC_SAMPLES     (SAMPLE_RATE * RECORD_MAX_SECS)
#define SPK_VOLUME      150            // 0-150 (101-150 = boost digital com limitador suave)
#define SPK_VOL_MAX     150
#define MIC_GAIN_DB     30.0f

typedef enum { CMD_BEEP, CMD_CHIME, CMD_RECORD, CMD_RECORD_CB, CMD_PLAY_EXT } cmd_t;
static audio_recorded_cb s_rec_cb;

static const char *TAG = "audio";
static esp_codec_dev_handle_t s_spk, s_mic;
static QueueHandle_t s_cmds;
static volatile audio_state_t s_state;
static volatile int s_level;
static volatile int s_rec_samples;
static volatile bool s_stop_req;
static volatile bool s_rec_pending;
static int16_t *s_rec;  // PSRAM
static int16_t *s_ext_pcm;
static int s_ext_samples;
static int s_vol = SPK_VOLUME;
static const int16_t s_silence_flush[FLUSH_SAMPLES] = {0};

static int level_from_samples(const int16_t *x, int n)
{
    // Tira o nível DC e calcula RMS; 0 dB = fundo de escala.
    double mean = 0, acc = 0;
    for (int i = 0; i < n; i++) mean += x[i];
    mean /= n;
    for (int i = 0; i < n; i++) {
        double d = x[i] - mean;
        acc += d * d;
    }
    double rms = sqrt(acc / n);
    if (rms < 1) return 0;
    double db = 20.0 * log10(rms / 32768.0);  // -90 .. 0
    int lvl = (int)((db + 70.0) * (100.0 / 70.0));
    return lvl < 0 ? 0 : lvl > 100 ? 100 : lvl;
}

static void play(const int16_t *data, int samples)
{
    s_state = AUDIO_PLAYING;
    // Escreve em blocos de ~80 ms para nunca estourar o timeout interno do esp_codec_dev_write/I2S
    const int step = CHUNK_SAMPLES * 4;
    int off = 0;
    while (off < samples) {
        int n = samples - off;
        if (n > step) n = step;
        if (esp_codec_dev_write(s_spk, (void *)(data + off), n * sizeof(int16_t)) != ESP_CODEC_DEV_OK) {
            ESP_LOGW(TAG, "falha esp_codec_dev_write em %d/%d", off, samples);
            break;
        }
        off += n;
    }
    // Envia 40 ms de zeros para drenar o DMA I2S sem clique/estalo no alto-falante
    esp_codec_dev_write(s_spk, (void *)s_silence_flush, sizeof(s_silence_flush));
    s_state = AUDIO_IDLE;
}

// Mistura uma nota acústica suave (tipo marimba/sino quente) com ataque cosseno e decaimento exponencial
static void mix_warm_note(float *mix, int total_n, int start_idx,
                          float freq_hz, float dur_s, float amp, float decay_rate)
{
    const int dur_n = (int)(dur_s * SAMPLE_RATE);
    const int atk_n = (int)(0.007f * SAMPLE_RATE);  // 7 ms de ataque macio
    const float w1 = 2.0f * (float)M_PI * freq_hz / SAMPLE_RATE;
    const float w2 = w1 * 2.0f;
    const float w3 = w1 * 3.0f;

    for (int i = 0; i < dur_n; i++) {
        int idx = start_idx + i;
        if (idx < 0 || idx >= total_n) continue;
        float t = (float)i / (float)SAMPLE_RATE;
        float atk = (i < atk_n) ? 0.5f * (1.0f - cosf((float)M_PI * i / (float)atk_n)) : 1.0f;
        float env = atk * expf(-t * decay_rate);
        // Fecha suavemente nos últimos 12 ms para nunca cortar no meio do ciclo
        int rem = dur_n - 1 - i;
        if (rem < 264) {
            env *= (float)rem / 264.0f;
        }
        float s = sinf(w1 * i)
                + 0.22f * expf(-t * (decay_rate * 1.6f)) * sinf(w2 * i)
                + 0.06f * expf(-t * (decay_rate * 2.5f)) * sinf(w3 * i);
        mix[idx] += amp * env * s;
    }
}

static float current_boost_gain(void)
{
    if (s_vol <= 100) return 1.0f;
    // 100% -> 1.0x, 150% -> 2.15x de ganho com limitador suave tanh
    return 1.0f + ((float)(s_vol - 100) / 50.0f) * 1.15f;
}

static void play_float_mix(const float *mix, int total_n)
{
    int16_t *pcm = heap_caps_malloc((size_t)total_n * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    if (!pcm) return;
    const float drive = 1.45f * current_boost_gain();
    for (int i = 0; i < total_n; i++) {
        float v = tanhf(mix[i] * drive);
        pcm[i] = (int16_t)(v * 32400.0f);
    }
    play(pcm, total_n);
    free(pcm);
}

static void do_beep(void)
{
    // Toque curto na faixa mais eficiente do alto-falante (A5 -> E6 estilo marimba)
    const int total_n = (int)(0.26f * SAMPLE_RATE);
    float *mix = heap_caps_calloc((size_t)total_n, sizeof(float), MALLOC_CAP_SPIRAM);
    if (!mix) return;

    mix_warm_note(mix, total_n, (int)(0.008f * SAMPLE_RATE), 880.00f, 0.14f, 0.52f, 13.0f);   // A5
    mix_warm_note(mix, total_n, (int)(0.062f * SAMPLE_RATE), 1318.51f, 0.19f, 0.58f, 11.0f);  // E6

    play_float_mix(mix, total_n);
    free(mix);
}

static void do_chime(void)
{
    // Arpejo alto, limpo e musical na faixa de maior projeção do alto-falante (C6 -> E6 -> G6 -> C7)
    const int total_n = (int)(0.72f * SAMPLE_RATE);
    float *mix = heap_caps_calloc((size_t)total_n, sizeof(float), MALLOC_CAP_SPIRAM);
    if (!mix) return;

    mix_warm_note(mix, total_n, (int)(0.008f * SAMPLE_RATE), 1046.50f, 0.24f, 0.48f, 8.5f);   // C6
    mix_warm_note(mix, total_n, (int)(0.095f * SAMPLE_RATE), 1318.51f, 0.24f, 0.50f, 8.5f);   // E6
    mix_warm_note(mix, total_n, (int)(0.182f * SAMPLE_RATE), 1567.98f, 0.26f, 0.52f, 8.0f);   // G6
    mix_warm_note(mix, total_n, (int)(0.270f * SAMPLE_RATE), 2093.00f, 0.42f, 0.56f, 6.5f);   // C7
    // Corpo harmônico mais quente uma oitava abaixo
    mix_warm_note(mix, total_n, (int)(0.008f * SAMPLE_RATE), 523.25f,  0.34f, 0.22f, 7.0f);   // C5
    mix_warm_note(mix, total_n, (int)(0.270f * SAMPLE_RATE), 1046.50f, 0.42f, 0.26f, 6.5f);   // C6

    play_float_mix(mix, total_n);
    free(mix);
}

// Condicionamento DSP para alto-falante pequeno: remove graves/DC que fazem vibrar,
// aplica limitador suave para voz mais limpa e rampa anti-clique nas bordas.
static void condition_speaker_pcm16(int16_t *pcm, int n)
{
    if (!pcm || n <= 0) return;

    // Filtro passa-alta de 1ª ordem (~160 Hz em 22050 Hz): tira DC e sub-graves que distorcem no micro-falante
    const float alpha = 0.956f;
    float prev_x = 0.0f;
    float prev_y = 0.0f;
    const int fade_in = n < 110 ? n : 110;    // ~5 ms
    const int fade_out = n < 176 ? n : 176;   // ~8 ms

    for (int i = 0; i < n; i++) {
        float x = (float)pcm[i] / 32768.0f;
        float y = alpha * (prev_y + x - prev_x);
        prev_x = x;
        prev_y = y;

        // Ganho de presença escalado pelo boost (até 150%) + limitador suave (soft-knee)
        y = tanhf(y * (1.15f * current_boost_gain()));

        if (i < fade_in) {
            y *= 0.5f * (1.0f - cosf((float)M_PI * i / (float)fade_in));
        } else if (i >= n - fade_out) {
            int rem = n - 1 - i;
            y *= 0.5f * (1.0f - cosf((float)M_PI * rem / (float)fade_out));
        }

        int32_t out = (int32_t)(y * 32400.0f);
        if (out > 32767) out = 32767;
        if (out < -32768) out = -32768;
        pcm[i] = (int16_t)out;
    }
}

static void record_hold(void)
{
    s_state = AUDIO_RECORDING;
    s_rec_samples = 0;
    while (!s_stop_req && s_rec_samples + CHUNK_SAMPLES <= REC_SAMPLES) {
        int16_t *dst = s_rec + s_rec_samples;
        if (esp_codec_dev_read(s_mic, dst, CHUNK_SAMPLES * sizeof(int16_t)) != ESP_CODEC_DEV_OK) {
            ESP_LOGE(TAG, "falha ao ler o microfone");
            break;
        }
        s_level = level_from_samples(dst, CHUNK_SAMPLES);
        s_rec_samples += CHUNK_SAMPLES;
    }
    if (!s_stop_req && s_rec_samples + CHUNK_SAMPLES > REC_SAMPLES) {
        ESP_LOGW(TAG, "teto de seguranca da gravacao atingido (%d s)", RECORD_MAX_SECS);
    }
}

static void do_record_and_play(void)
{
    record_hold();
    s_rec_pending = false;
    if (s_rec_samples >= SAMPLE_RATE * 3 / 10) {
        condition_speaker_pcm16(s_rec, s_rec_samples);
        play(s_rec, s_rec_samples);
    }
    s_state = AUDIO_IDLE;
}

static void do_record_cb(void)
{
    record_hold();
    s_state = AUDIO_IDLE;
    s_rec_pending = false;
    if (s_rec_cb) {
        s_rec_cb(s_rec, s_rec_samples, SAMPLE_RATE);
    }
}

static void do_play_ext(void)
{
    int16_t *pcm = s_ext_pcm;
    int n = s_ext_samples;
    s_ext_pcm = NULL;
    s_ext_samples = 0;
    if (pcm && n > 0) {
        condition_speaker_pcm16(pcm, n);
        play(pcm, n);
    }
    free(pcm);
}

static void audio_task(void *arg)
{
    int16_t chunk[CHUNK_SAMPLES];
    for (;;) {
        cmd_t cmd;
        if (xQueueReceive(s_cmds, &cmd, 0) == pdTRUE) {
            if (cmd == CMD_BEEP) do_beep();
            else if (cmd == CMD_CHIME) do_chime();
            else if (cmd == CMD_PLAY_EXT) do_play_ext();
            else if (cmd == CMD_RECORD_CB) do_record_cb();
            else do_record_and_play();
            continue;
        }
        // Parado: só mede o volume para o medidor da tela.
        if (esp_codec_dev_read(s_mic, chunk, sizeof(chunk)) == ESP_CODEC_DEV_OK) {
            s_level = level_from_samples(chunk, CHUNK_SAMPLES);
        } else {
            vTaskDelay(pdMS_TO_TICKS(20));
        }
    }
}

bool audio_start(void)
{
    s_spk = bsp_audio_codec_speaker_init();
    s_mic = bsp_audio_codec_microphone_init();
    if (!s_spk || !s_mic) {
        ESP_LOGE(TAG, "codec não iniciou (alto-falante=%p, microfone=%p)", s_spk, s_mic);
        return false;
    }
    esp_codec_dev_sample_info_t fs = {
        .bits_per_sample = 16,
        .channel = 1,
        .channel_mask = 0,
        .sample_rate = SAMPLE_RATE,
    };
    if (esp_codec_dev_open(s_spk, &fs) != ESP_CODEC_DEV_OK ||
        esp_codec_dev_open(s_mic, &fs) != ESP_CODEC_DEV_OK) {
        ESP_LOGE(TAG, "não consegui abrir os codecs");
        return false;
    }
    esp_codec_dev_set_out_vol(s_spk, s_vol > 100 ? 100 : s_vol);
    esp_codec_dev_set_in_gain(s_mic, MIC_GAIN_DB);

    s_rec = heap_caps_malloc(REC_SAMPLES * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    s_cmds = xQueueCreate(2, sizeof(cmd_t));
    if (!s_rec || !s_cmds) {
        ESP_LOGE(TAG, "sem memória");
        return false;
    }
    if (xTaskCreateWithCaps(audio_task, "audio", 6144, NULL, 5, NULL,
                            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        ESP_LOGE(TAG, "sem PSRAM para tarefa de áudio");
        return false;
    }
    ESP_LOGI(TAG, "áudio pronto: %d Hz, mono, 16 bits", SAMPLE_RATE);
    return true;
}

static void send(cmd_t c)
{
    // Só aceita comando se estiver parado e sem outro na fila (evita gravar duas vezes num duplo toque).
    if (s_cmds && s_state == AUDIO_IDLE && !s_rec_pending && uxQueueMessagesWaiting(s_cmds) == 0) {
        xQueueSend(s_cmds, &c, 0);
    }
}

void audio_beep(void) { send(CMD_BEEP); }
void audio_chime(void) { send(CMD_CHIME); }

bool audio_record_start(audio_recorded_cb cb)
{
    if (!s_cmds || s_state == AUDIO_RECORDING || s_rec_pending || uxQueueMessagesWaiting(s_cmds) > 0) {
        return false;
    }
    s_rec_cb = cb;
    s_stop_req = false;
    s_rec_samples = 0;
    s_rec_pending = true;
    cmd_t c = cb ? CMD_RECORD_CB : CMD_RECORD;
    if (xQueueSend(s_cmds, &c, 0) != pdTRUE) {
        s_rec_pending = false;
        return false;
    }
    return true;
}

void audio_record_stop(void)
{
    s_stop_req = true;
}

int audio_record_max_ms(void)
{
    return RECORD_MAX_SECS * 1000;
}

audio_state_t audio_state(void)
{
    return (s_state == AUDIO_RECORDING || s_rec_pending) ? AUDIO_RECORDING : s_state;
}
int audio_level(void) { return s_level; }
int audio_record_ms(void) { return s_rec_samples * 1000 / SAMPLE_RATE; }

bool audio_play_pcm16(const int16_t *pcm, int samples, int sample_rate)
{
    if (!pcm || samples <= 0 || sample_rate < 8000 || sample_rate > 48000 || !s_cmds) {
        return false;
    }
    if (s_state != AUDIO_IDLE || s_rec_pending || uxQueueMessagesWaiting(s_cmds) > 0) {
        return false;
    }

    int dst_samples = (sample_rate == SAMPLE_RATE)
                          ? samples
                          : (int)((int64_t)samples * SAMPLE_RATE / sample_rate);
    if (dst_samples <= 0) return false;
    if (dst_samples > REC_SAMPLES) dst_samples = REC_SAMPLES;

    int16_t *dst = heap_caps_malloc((size_t)dst_samples * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    if (!dst) return false;

    if (sample_rate == SAMPLE_RATE) {
        memcpy(dst, pcm, (size_t)dst_samples * sizeof(int16_t));
    } else {
        for (int i = 0; i < dst_samples; i++) {
            double pos = (double)i * (double)sample_rate / (double)SAMPLE_RATE;
            int idx = (int)pos;
            double frac = pos - idx;
            int16_t a = pcm[idx < samples ? idx : samples - 1];
            int16_t b = pcm[(idx + 1) < samples ? idx + 1 : samples - 1];
            dst[i] = (int16_t)(a + (b - a) * frac);
        }
    }

    s_ext_pcm = dst;
    s_ext_samples = dst_samples;
    cmd_t c = CMD_PLAY_EXT;
    if (xQueueSend(s_cmds, &c, 0) != pdTRUE) {
        s_ext_pcm = NULL;
        s_ext_samples = 0;
        free(dst);
        return false;
    }
    return true;
}

void audio_set_volume(int vol_0_100)
{
    if (vol_0_100 < 0) vol_0_100 = 0;
    if (vol_0_100 > SPK_VOL_MAX) vol_0_100 = SPK_VOL_MAX;
    s_vol = vol_0_100;
    if (s_spk) esp_codec_dev_set_out_vol(s_spk, s_vol > 100 ? 100 : s_vol);
}

int audio_get_volume(void)
{
    return s_vol;
}
