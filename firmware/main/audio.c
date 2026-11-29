#include "audio.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bsp/esp-bsp.h"
#include "esp_codec_dev.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nvs.h"

#define SAMPLE_RATE     22050          // padrão do BSP: mono, 16 bits
#define CHUNK_SAMPLES   441            // 20 ms
#define FLUSH_SAMPLES   882            // 40 ms de silêncio para zerar o DMA I2S sem estalo
#define RECORD_MAX_SECS 30
#define REC_SAMPLES     (SAMPLE_RATE * RECORD_MAX_SECS)
#define SPK_VOLUME      90             // padrão de fábrica; o usuário muda e fica salvo na NVS
#define SPK_VOL_MAX     100            // sem boost digital: acima disso o som estourava
// Teto da saída do DSP (-1 dBFS) e início do limitador suave: abaixo do joelho o som passa intacto.
#define OUT_CEIL        0.89f
#define OUT_KNEE        0.60f
#define MIC_GAIN_DB     30.0f
// Pré-roll: o laço ocioso guarda os últimos 500 ms do microfone e a gravação começa com eles,
// para não cortar a primeira palavra de quem fala junto com o aperto (ideia do Wisp, Apache-2.0).
// 11025 = 25 blocos de 441 amostras, então um bloco nunca dá a volta no anel.
#define PREROLL_SAMPLES (CHUNK_SAMPLES * 25)

typedef enum {
    CMD_BEEP,
    CMD_CHIME,
    CMD_PLAY_TONE,
    CMD_RECORD,
    CMD_RECORD_CB,
    CMD_PLAY_EXT,
    CMD_PLAY_FILE
} cmd_t;

typedef struct {
    cmd_t cmd;
    int tone_id;
    int gain_percent;
} audio_cmd_msg_t;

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
static int16_t *s_pre;  // PSRAM, anel do pré-roll (só a tarefa de áudio mexe)
static int s_pre_pos;   // próxima posição de escrita no anel
static int s_pre_fill;  // amostras válidas no anel
static volatile int s_preroll;  // amostras de pré-roll no início da gravação atual
static int16_t *s_ext_pcm;
static int s_ext_samples;
static int s_vol = SPK_VOLUME;
static char s_file_path[96];
#define WAV_MAX_BYTES (6 * 1024 * 1024)  // ~140 s a 22050 Hz mono
static const int16_t s_silence_flush[FLUSH_SAMPLES] = {0};

static const char *const s_beep_names[AUDIO_BEEP_COUNT] = {
    "Plim", "Arpejo", "Sino suave", "Gota d’água", "Pulso duplo"
};

typedef struct {
    int sound_id;
    int volume;
} cat_audio_cfg_t;

static cat_audio_cfg_t s_cat_cfg[AUDIO_CAT_COUNT] = {
    [AUDIO_CAT_TAREFAS] = {.sound_id = 0, .volume = 100},
    [AUDIO_CAT_ALARMES] = {.sound_id = 1, .volume = 120},
    [AUDIO_CAT_AGENDA]  = {.sound_id = 2, .volume = 90},
};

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

// Devolve quantas amostras foram de fato entregues ao codec (== samples quando não houve erro).
static int s_last_lag_ms;  // pior atraso do último play(): >0 = o DMA I2S secou (picote audível)

static int play(const int16_t *data, int samples)
{
    s_state = AUDIO_PLAYING;
    // Escreve em blocos de ~80 ms para nunca estourar o timeout interno do esp_codec_dev_write/I2S
    const int step = CHUNK_SAMPLES * 4;
    int off = 0;
    int64_t t0 = esp_timer_get_time();
    int64_t worst = INT64_MIN;
    while (off < samples) {
        int n = samples - off;
        if (n > step) n = step;
        // Tempo decorrido menos o áudio já entregue: se passar de zero, o alto-falante ficou sem dados.
        int64_t lag = (esp_timer_get_time() - t0) - (int64_t)off * 1000000 / SAMPLE_RATE;
        if (off > 0 && lag > worst) worst = lag;
        int rc = esp_codec_dev_write(s_spk, (void *)(data + off), n * sizeof(int16_t));
        if (rc != ESP_CODEC_DEV_OK) {
            ESP_LOGE(TAG, "falha esp_codec_dev_write rc=%d em %d/%d", rc, off, samples);
            break;
        }
        off += n;
    }
    // Envia 40 ms de zeros para drenar o DMA I2S sem clique/estalo no alto-falante
    esp_codec_dev_write(s_spk, (void *)s_silence_flush, sizeof(s_silence_flush));
    s_last_lag_ms = worst == INT64_MIN ? 0 : (int)(worst / 1000);
    s_state = AUDIO_IDLE;
    return off;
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

// Limitador suave: linear até o joelho, depois curva tanh que nunca passa do teto.
static inline float soft_limit(float y)
{
    float a = fabsf(y);
    if (a <= OUT_KNEE) return y;
    const float room = OUT_CEIL - OUT_KNEE;
    float l = OUT_KNEE + room * tanhf((a - OUT_KNEE) / room);
    return y < 0 ? -l : l;
}

// Saturação segura e simétrica em int16_t
static inline int16_t saturate_pcm16(int32_t sample)
{
    if (sample > 32767) return 32767;
    if (sample < -32768) return -32768;
    return (int16_t)sample;
}

// Toca uma mistura de notas com ganho em porcentagem (0-200%).
// Para ganho até 100%, normaliza suavemente. Acima de 100%, aplica ganho adicional com limitador suave/saturação segura.
static void play_float_mix_gain(const float *mix, int total_n, float base_peak, int gain_percent)
{
    int16_t *pcm = heap_caps_malloc((size_t)total_n * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    if (!pcm) return;
    float peak = 0.0f;
    for (int i = 0; i < total_n; i++) {
        float a = fabsf(mix[i]);
        if (a > peak) peak = a;
    }
    if (gain_percent < 0) gain_percent = 0;
    if (gain_percent > 200) gain_percent = 200;

    // Normalização padrão para 100% de volume relativo
    const float k_base = peak > 0.0f ? base_peak / peak : 0.0f;
    const float gain_mult = (float)gain_percent / 100.0f;

    for (int i = 0; i < total_n; i++) {
        float val = mix[i] * k_base * gain_mult;
        // Limitador suave nos picos se ultrapassar
        val = soft_limit(val);
        pcm[i] = saturate_pcm16((int32_t)lroundf(val * 32767.0f));
    }
    play(pcm, total_n);
    free(pcm);
}

// Toca uma mistura de notas normalizada pelo pico (sem saturar): o volume vem só do codec.
static void play_float_mix(const float *mix, int total_n, float peak_target)
{
    play_float_mix_gain(mix, total_n, peak_target, 100);
}

// Gera o som específico de acordo com tone_id (0 a 4) e reproduz com gain_percent (0-200%)
static void do_play_tone(int tone_id, int gain_percent)
{
    switch (tone_id) {
    case 0: { // 0: Plim clássico (C6 -> G6)
        const int total_n = (int)(0.21f * SAMPLE_RATE);
        float *mix = heap_caps_calloc((size_t)total_n, sizeof(float), MALLOC_CAP_SPIRAM);
        if (!mix) return;
        mix_warm_note(mix, total_n, (int)(0.004f * SAMPLE_RATE), 1046.50f, 0.085f, 0.50f, 26.0f);  // C6
        mix_warm_note(mix, total_n, (int)(0.058f * SAMPLE_RATE), 1567.98f, 0.150f, 0.46f, 18.0f);  // G6
        play_float_mix_gain(mix, total_n, 0.70f, gain_percent);
        free(mix);
        break;
    }
    case 1: { // 1: Arpejo ascendente musical (C6 -> E6 -> G6 -> C7)
        const int total_n = (int)(0.72f * SAMPLE_RATE);
        float *mix = heap_caps_calloc((size_t)total_n, sizeof(float), MALLOC_CAP_SPIRAM);
        if (!mix) return;
        mix_warm_note(mix, total_n, (int)(0.008f * SAMPLE_RATE), 1046.50f, 0.24f, 0.48f, 8.5f);   // C6
        mix_warm_note(mix, total_n, (int)(0.095f * SAMPLE_RATE), 1318.51f, 0.24f, 0.50f, 8.5f);   // E6
        mix_warm_note(mix, total_n, (int)(0.182f * SAMPLE_RATE), 1567.98f, 0.26f, 0.52f, 8.0f);   // G6
        mix_warm_note(mix, total_n, (int)(0.270f * SAMPLE_RATE), 2093.00f, 0.42f, 0.56f, 6.5f);   // C7
        mix_warm_note(mix, total_n, (int)(0.008f * SAMPLE_RATE), 523.25f,  0.34f, 0.22f, 7.0f);   // C5
        mix_warm_note(mix, total_n, (int)(0.270f * SAMPLE_RATE), 1046.50f, 0.42f, 0.26f, 6.5f);   // C6
        play_float_mix_gain(mix, total_n, 0.85f, gain_percent);
        free(mix);
        break;
    }
    case 2: { // 2: Sino suave (A5 harmônico com sustentação macia)
        const int total_n = (int)(0.50f * SAMPLE_RATE);
        float *mix = heap_caps_calloc((size_t)total_n, sizeof(float), MALLOC_CAP_SPIRAM);
        if (!mix) return;
        mix_warm_note(mix, total_n, (int)(0.006f * SAMPLE_RATE), 880.00f,  0.45f, 0.60f, 7.0f);   // A5
        mix_warm_note(mix, total_n, (int)(0.006f * SAMPLE_RATE), 1760.00f, 0.35f, 0.30f, 10.0f);  // A6
        mix_warm_note(mix, total_n, (int)(0.050f * SAMPLE_RATE), 1320.00f, 0.38f, 0.25f, 9.0f);   // E6
        play_float_mix_gain(mix, total_n, 0.75f, gain_percent);
        free(mix);
        break;
    }
    case 3: { // 3: Gota d’água (inflexão rápida de frequência E6 -> B6)
        const int total_n = (int)(0.25f * SAMPLE_RATE);
        float *mix = heap_caps_calloc((size_t)total_n, sizeof(float), MALLOC_CAP_SPIRAM);
        if (!mix) return;
        mix_warm_note(mix, total_n, (int)(0.005f * SAMPLE_RATE), 1318.51f, 0.08f, 0.35f, 22.0f);  // E6
        mix_warm_note(mix, total_n, (int)(0.040f * SAMPLE_RATE), 1975.53f, 0.18f, 0.55f, 12.0f);  // B6
        play_float_mix_gain(mix, total_n, 0.75f, gain_percent);
        free(mix);
        break;
    }
    case 4: default: { // 4: Pulso duplo (dois bipes secos e rápidos D6 + D6)
        const int total_n = (int)(0.30f * SAMPLE_RATE);
        float *mix = heap_caps_calloc((size_t)total_n, sizeof(float), MALLOC_CAP_SPIRAM);
        if (!mix) return;
        mix_warm_note(mix, total_n, (int)(0.005f * SAMPLE_RATE), 1174.66f, 0.09f, 0.50f, 24.0f);  // D6
        mix_warm_note(mix, total_n, (int)(0.120f * SAMPLE_RATE), 1174.66f, 0.12f, 0.55f, 20.0f);  // D6
        play_float_mix_gain(mix, total_n, 0.75f, gain_percent);
        free(mix);
        break;
    }
    }
}

static void do_beep(void)
{
    do_play_tone(0, 100);
}

static void do_chime(void)
{
    do_play_tone(1, 100);
}

// Condicionamento DSP para alto-falante pequeno: remove graves/DC que fazem vibrar,
// aplica limitador suave para voz mais limpa e rampa anti-clique nas bordas.
static void condition_speaker_pcm16(int16_t *pcm, int n)
{
    if (!pcm || n <= 0) return;

    // Filtro passa-alta de 1ª ordem (~160 Hz em 22050 Hz): tira DC e sub-graves que distorcem no micro-falante
    const float alpha = 0.956f;
    const float gain = 1.10f;  // leve presença; o volume de verdade é o do codec
    float prev_x = 0.0f;
    float prev_y = 0.0f;
    const int fade_in = n < 110 ? n : 110;    // ~5 ms
    const int fade_out = n < 176 ? n : 176;   // ~8 ms

    for (int i = 0; i < n; i++) {
        float x = (float)pcm[i] / 32768.0f;
        float y = alpha * (prev_y + x - prev_x);
        prev_x = x;
        prev_y = y;

        // Limitador só nos picos: a voz normal passa linear, sem a distorção da tanh contínua.
        y = soft_limit(y * gain);

        if (i < fade_in) {
            y *= 0.5f * (1.0f - cosf((float)M_PI * i / (float)fade_in));
        } else if (i >= n - fade_out) {
            int rem = n - 1 - i;
            y *= 0.5f * (1.0f - cosf((float)M_PI * rem / (float)fade_out));
        }

        pcm[i] = (int16_t)(y * 32767.0f);
    }
}

static void record_hold(void)
{
    s_state = AUDIO_RECORDING;
    // Começa com o pré-roll, do mais antigo para o mais novo.
    int pre = s_pre ? s_pre_fill : 0;
    int start = (s_pre_pos - pre + PREROLL_SAMPLES) % PREROLL_SAMPLES;
    int first = pre < PREROLL_SAMPLES - start ? pre : PREROLL_SAMPLES - start;
    if (pre > 0) {
        memcpy(s_rec, s_pre + start, first * sizeof(int16_t));
        memcpy(s_rec + first, s_pre, (pre - first) * sizeof(int16_t));
    }
    s_pre_fill = 0;
    s_preroll = pre;
    s_rec_samples = pre;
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
    if (s_rec_samples - s_preroll >= SAMPLE_RATE * 3 / 10) {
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

static uint32_t rd_le32(const uint8_t *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint16_t rd_le16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }

// Carrega um WAV PCM16 inteiro do SD para a PSRAM e toca dali: nenhuma leitura de cartão
// acontece durante a reprodução, então o DMA I2S (~65 ms) nunca fica sem dados.
static void do_play_file(void)
{
    int64_t t0 = esp_timer_get_time();
    FILE *f = fopen(s_file_path, "rb");
    if (!f) {
        ESP_LOGE(TAG, "wav ERR nao abriu %s", s_file_path);
        return;
    }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size < 44 || size > WAV_MAX_BYTES) {
        ESP_LOGE(TAG, "wav ERR tamanho %ld", size);
        fclose(f);
        return;
    }
    uint8_t *buf = heap_caps_malloc((size_t)size, MALLOC_CAP_SPIRAM);
    // O SDMMC só faz DMA em RAM interna: ler direto para a PSRAM vira 1 setor por vez (~80 KB/s).
    uint8_t *bounce = heap_caps_malloc(4096, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!buf || !bounce) {
        ESP_LOGE(TAG, "wav ERR sem memoria para %ld bytes", size);
        free(buf);
        free(bounce);
        fclose(f);
        return;
    }
    size_t got = 0;
    while (got < (size_t)size) {
        size_t want = (size_t)size - got;
        if (want > 4096) want = 4096;
        size_t r = fread(bounce, 1, want, f);
        if (r == 0) break;
        memcpy(buf + got, bounce, r);
        got += r;
    }
    free(bounce);
    fclose(f);
    int64_t t_read = esp_timer_get_time();
    if (got != (size_t)size || memcmp(buf, "RIFF", 4) || memcmp(buf + 8, "WAVE", 4)) {
        ESP_LOGE(TAG, "wav ERR leitura/cabecalho got=%u", (unsigned)got);
        free(buf);
        return;
    }
    int rate = 0, chans = 0, bits = 0, fmt = 0;
    uint8_t *data = NULL;
    uint32_t data_len = 0;
    for (size_t off = 12; off + 8 <= got;) {
        uint32_t clen = rd_le32(buf + off + 4);
        uint8_t *body = buf + off + 8;
        if (!memcmp(buf + off, "fmt ", 4) && clen >= 16) {
            fmt = rd_le16(body);
            chans = rd_le16(body + 2);
            rate = (int)rd_le32(body + 4);
            bits = rd_le16(body + 14);
        } else if (!memcmp(buf + off, "data", 4)) {
            data = body;
            data_len = clen;
            if (data + data_len > buf + got) data_len = (uint32_t)(buf + got - data);
            break;
        }
        off += 8 + clen + (clen & 1);
    }
    if (!data || fmt != 1 || bits != 16 || chans < 1 || chans > 2 || rate != SAMPLE_RATE) {
        ESP_LOGE(TAG, "wav ERR formato fmt=%d bits=%d ch=%d rate=%d (precisa PCM16 %d Hz)",
                 fmt, bits, chans, rate, SAMPLE_RATE);
        free(buf);
        return;
    }
    // Copia alinhado (o chunk data pode começar em offset ímpar) e faz downmix se for estéreo.
    int n = (int)(data_len / (2u * chans));
    int16_t *pcm = heap_caps_malloc((size_t)n * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    if (!pcm) {
        ESP_LOGE(TAG, "wav ERR sem PSRAM para pcm");
        free(buf);
        return;
    }
    for (int i = 0; i < n; i++) {
        const uint8_t *p = data + (size_t)i * 2u * chans;
        int32_t v = (int16_t)rd_le16(p);
        if (chans == 2) v = (v + (int16_t)rd_le16(p + 2)) / 2;
        pcm[i] = (int16_t)v;
    }
    free(buf);
    condition_speaker_pcm16(pcm, n);
    int64_t t1 = esp_timer_get_time();
    int done = play(pcm, n);
    int64_t t2 = esp_timer_get_time();
    free(pcm);
    if (done == n) {
        ESP_LOGI(TAG, "wav OK tocou %d/%d amostras (%d ms de audio) em %d ms, pior_atraso=%d ms, "
                 "leitura_sd %d ms, dsp %d ms, vol=%d",
                 done, n, n * 1000 / SAMPLE_RATE, (int)((t2 - t1) / 1000), s_last_lag_ms,
                 (int)((t_read - t0) / 1000), (int)((t1 - t_read) / 1000), s_vol);
    } else {
        ESP_LOGE(TAG, "wav ERR parou em %d/%d amostras", done, n);
    }
}

static void audio_task(void *arg)
{
    int16_t chunk[CHUNK_SAMPLES];
    for (;;) {
        audio_cmd_msg_t msg;
        if (xQueueReceive(s_cmds, &msg, 0) == pdTRUE) {
            if (msg.cmd == CMD_BEEP) do_beep();
            else if (msg.cmd == CMD_CHIME) do_chime();
            else if (msg.cmd == CMD_PLAY_TONE) do_play_tone(msg.tone_id, msg.gain_percent);
            else if (msg.cmd == CMD_PLAY_EXT) do_play_ext();
            else if (msg.cmd == CMD_PLAY_FILE) do_play_file();
            else if (msg.cmd == CMD_RECORD_CB) do_record_cb();
            else do_record_and_play();
            // O que estava no anel é de antes do comando: não emenda com a próxima gravação.
            s_pre_fill = 0;
            continue;
        }
        // Parado: mede o volume para o medidor da tela e guarda o pré-roll.
        if (esp_codec_dev_read(s_mic, chunk, sizeof(chunk)) == ESP_CODEC_DEV_OK) {
            s_level = level_from_samples(chunk, CHUNK_SAMPLES);
            if (s_pre) {
                memcpy(s_pre + s_pre_pos, chunk, sizeof(chunk));
                s_pre_pos = (s_pre_pos + CHUNK_SAMPLES) % PREROLL_SAMPLES;
                if (s_pre_fill < PREROLL_SAMPLES) s_pre_fill += CHUNK_SAMPLES;
            }
        } else {
            s_pre_fill = 0;
            vTaskDelay(pdMS_TO_TICKS(20));
        }
    }
}

static const char *s_cat_nvs_snd_keys[AUDIO_CAT_COUNT] = {"snd_tarefas", "snd_alarmes", "snd_agenda"};
static const char *s_cat_nvs_vol_keys[AUDIO_CAT_COUNT] = {"vol_tarefas", "vol_alarmes", "vol_agenda"};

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
    // A BSP declara PA de 5 V e DAC de 3,3 V, e o ES8311 compensa com +3,6 dB digitais: na curva
    // padrão, 100 virava +3,6 dB no DAC e cortava os picos. Aqui 0-90 segue a curva padrão
    // (-50 a -5 dB) e 100 para em 0 dB no DAC, sem passar do fundo de escala.
    esp_codec_dev_vol_map_t vmap[] = {{.vol = 0, .db_value = -50.0f},
                                      {.vol = 90, .db_value = -5.0f},
                                      {.vol = 100, .db_value = -3.6f}};
    esp_codec_dev_vol_curve_t curve = {.vol_map = vmap, .count = 3};
    esp_codec_dev_set_vol_curve(s_spk, &curve);
    nvs_handle_t h;
    if (nvs_open("ui", NVS_READONLY, &h) == ESP_OK) {
        int32_t v;
        if (nvs_get_i32(h, "vol", &v) == ESP_OK && v >= 0 && v <= SPK_VOL_MAX) s_vol = (int)v;

        for (int c = 0; c < AUDIO_CAT_COUNT; c++) {
            int32_t sval, vval;
            if (nvs_get_i32(h, s_cat_nvs_snd_keys[c], &sval) == ESP_OK && sval >= 0 && sval < AUDIO_BEEP_COUNT) {
                s_cat_cfg[c].sound_id = (int)sval;
            }
            int max_v = (c == AUDIO_CAT_AGENDA) ? 100 : 200;
            if (nvs_get_i32(h, s_cat_nvs_vol_keys[c], &vval) == ESP_OK && vval >= 0 && vval <= max_v) {
                s_cat_cfg[c].volume = (int)vval;
            }
        }
        nvs_close(h);
    }
    esp_codec_dev_set_out_vol(s_spk, s_vol);
    esp_codec_dev_set_in_gain(s_mic, MIC_GAIN_DB);

    s_rec = heap_caps_malloc(REC_SAMPLES * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    s_pre = heap_caps_malloc(PREROLL_SAMPLES * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    if (!s_pre) ESP_LOGW(TAG, "sem PSRAM para o pré-roll: gravação começa no aperto");
    s_cmds = xQueueCreate(4, sizeof(audio_cmd_msg_t));
    if (!s_rec || !s_cmds) {
        ESP_LOGE(TAG, "sem memória");
        return false;
    }
    // Pilha em RAM interna (não congela quando o cache é desligado para gravar a flash),
    // prioridade acima da LVGL (6) e núcleo 1, longe do Wi-Fi: o DMA I2S só guarda ~65 ms.
    if (xTaskCreatePinnedToCore(audio_task, "audio", 6144, NULL, 7, NULL, 1) != pdPASS) {
        ESP_LOGE(TAG, "sem memoria para tarefa de áudio");
        return false;
    }
    ESP_LOGI(TAG, "áudio pronto: %d Hz, mono, 16 bits", SAMPLE_RATE);
    return true;
}

static void send_msg(const audio_cmd_msg_t *msg)
{
    // Só aceita comando se estiver parado e sem outro na fila (evita gravar duas vezes num duplo toque).
    if (s_cmds && s_state == AUDIO_IDLE && !s_rec_pending && uxQueueMessagesWaiting(s_cmds) == 0) {
        xQueueSend(s_cmds, msg, 0);
    }
}

static void send(cmd_t c)
{
    audio_cmd_msg_t msg = {.cmd = c, .tone_id = 0, .gain_percent = 100};
    send_msg(&msg);
}

void audio_beep(void) { send(CMD_BEEP); }
void audio_chime(void) { send(CMD_CHIME); }

void audio_play_beep_tone(int tone_id, int gain_percent)
{
    if (tone_id < 0) tone_id = 0;
    if (tone_id >= AUDIO_BEEP_COUNT) tone_id = AUDIO_BEEP_COUNT - 1;
    if (gain_percent < 0) gain_percent = 0;
    if (gain_percent > 200) gain_percent = 200;

    audio_cmd_msg_t msg = {
        .cmd = CMD_PLAY_TONE,
        .tone_id = tone_id,
        .gain_percent = gain_percent,
    };
    send_msg(&msg);
}

void audio_play_category(audio_category_t cat)
{
    if (cat < 0 || cat >= AUDIO_CAT_COUNT) return;
    audio_play_beep_tone(s_cat_cfg[cat].sound_id, s_cat_cfg[cat].volume);
}

void audio_set_cat_sound(audio_category_t cat, int sound_id)
{
    if (cat < 0 || cat >= AUDIO_CAT_COUNT) return;
    if (sound_id < 0) sound_id = 0;
    if (sound_id >= AUDIO_BEEP_COUNT) sound_id = AUDIO_BEEP_COUNT - 1;
    s_cat_cfg[cat].sound_id = sound_id;

    nvs_handle_t h;
    if (nvs_open("ui", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, s_cat_nvs_snd_keys[cat], sound_id);
        nvs_commit(h);
        nvs_close(h);
    }
}

int audio_get_cat_sound(audio_category_t cat)
{
    if (cat < 0 || cat >= AUDIO_CAT_COUNT) return 0;
    return s_cat_cfg[cat].sound_id;
}

void audio_set_cat_volume(audio_category_t cat, int vol_percent)
{
    if (cat < 0 || cat >= AUDIO_CAT_COUNT) return;
    int max_v = (cat == AUDIO_CAT_AGENDA) ? 100 : 200;
    if (vol_percent < 0) vol_percent = 0;
    if (vol_percent > max_v) vol_percent = max_v;
    s_cat_cfg[cat].volume = vol_percent;

    nvs_handle_t h;
    if (nvs_open("ui", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, s_cat_nvs_vol_keys[cat], vol_percent);
        nvs_commit(h);
        nvs_close(h);
    }
}

int audio_get_cat_volume(audio_category_t cat)
{
    if (cat < 0 || cat >= AUDIO_CAT_COUNT) return 100;
    return s_cat_cfg[cat].volume;
}

const char *audio_get_beep_name(int beep_id)
{
    if (beep_id < 0 || beep_id >= AUDIO_BEEP_COUNT) return "";
    return s_beep_names[beep_id];
}

bool audio_record_start(audio_recorded_cb cb)
{
    if (!s_cmds || s_state == AUDIO_RECORDING || s_rec_pending || uxQueueMessagesWaiting(s_cmds) > 0) {
        return false;
    }
    s_rec_cb = cb;
    s_stop_req = false;
    s_rec_samples = 0;
    s_preroll = 0;
    s_rec_pending = true;
    audio_cmd_msg_t msg = {.cmd = cb ? CMD_RECORD_CB : CMD_RECORD, .tone_id = 0, .gain_percent = 100};
    if (xQueueSend(s_cmds, &msg, 0) != pdTRUE) {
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
int audio_record_ms(void)
{
    int n = s_rec_samples - s_preroll;
    return n > 0 ? n * 1000 / SAMPLE_RATE : 0;
}
int audio_preroll_samples(void) { return s_preroll; }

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

bool audio_play_wav_file(const char *path)
{
    if (!path || !s_cmds || strlen(path) >= sizeof(s_file_path)) return false;
    if (s_state != AUDIO_IDLE || s_rec_pending || uxQueueMessagesWaiting(s_cmds) > 0) return false;
    strcpy(s_file_path, path);
    cmd_t c = CMD_PLAY_FILE;
    return xQueueSend(s_cmds, &c, 0) == pdTRUE;
}

void audio_set_volume(int vol_0_100)
{
    if (vol_0_100 < 0) vol_0_100 = 0;
    if (vol_0_100 > SPK_VOL_MAX) vol_0_100 = SPK_VOL_MAX;
    if (vol_0_100 == s_vol) return;
    s_vol = vol_0_100;
    if (s_spk) esp_codec_dev_set_out_vol(s_spk, s_vol);
    nvs_handle_t h;
    if (nvs_open("ui", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, "vol", s_vol);
        nvs_commit(h);
        nvs_close(h);
    }
}

int audio_get_volume(void)
{
    return s_vol;
}
