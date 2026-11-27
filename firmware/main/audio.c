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
#define RECORD_MAX_SECS 30
#define REC_SAMPLES     (SAMPLE_RATE * RECORD_MAX_SECS)
#define SPK_VOLUME      70             // 0-100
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
    esp_codec_dev_write(s_spk, (void *)data, samples * sizeof(int16_t));
    s_state = AUDIO_IDLE;
}

static void do_beep(void)
{
    const int n = SAMPLE_RATE * 3 / 10;  // 300 ms
    int16_t *buf = heap_caps_malloc(n * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    if (!buf) return;
    for (int i = 0; i < n; i++) {
        // 880 Hz com rampa de entrada e saída para não estalar
        float env = fminf(1.0f, fminf(i, n - i) / 400.0f);
        buf[i] = (int16_t)(12000 * env * sinf(2.0f * (float)M_PI * 880.0f * i / SAMPLE_RATE));
    }
    play(buf, n);
    free(buf);
}

static void do_chime(void)
{
    static const float freqs[3] = {660.0f, 880.0f, 1100.0f};
    const int note = SAMPLE_RATE * 14 / 100;  // 140 ms por nota
    const int total = note * 3;
    int16_t *buf = heap_caps_malloc(total * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    if (!buf) return;
    for (int k = 0; k < 3; k++) {
        for (int i = 0; i < note; i++) {
            float env = fminf(1.0f, fminf(i, note - i) / 300.0f);
            buf[k * note + i] = (int16_t)(13500 * env * sinf(2.0f * (float)M_PI * freqs[k] * i / SAMPLE_RATE));
        }
    }
    play(buf, total);
    free(buf);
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
    esp_codec_dev_set_out_vol(s_spk, SPK_VOLUME);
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
    if (vol_0_100 > 100) vol_0_100 = 100;
    s_vol = vol_0_100;
    if (s_spk) esp_codec_dev_set_out_vol(s_spk, s_vol);
}

int audio_get_volume(void)
{
    return s_vol;
}
