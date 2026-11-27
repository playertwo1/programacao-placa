#include "mochi_ui.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>

#include "Mochi.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs.h"

namespace {

constexpr const char *TAG = "mochi_ui";
constexpr int kFaceSize = 240;
constexpr float kFaceScale = kFaceSize / 400.0f;
constexpr uint16_t kPureBlackRgb565 = 0x0000;

struct StateInfo {
    mochi::State mochi_state;
    const char *title;
    const char *button;
};

constexpr StateInfo kStates[5] = {
    {mochi::State::Sleeping, "Dormindo", "Dormir"},
    {mochi::State::Listening, "Ouvindo", "Ouvir"},
    {mochi::State::Thinking, "Pensando", "Pensar"},
    {mochi::State::Speaking, "Falando", "Falar"},
    {mochi::State::Idle, "Calmo", "Calmo"},
};

lv_obj_t *s_panel = nullptr;
lv_obj_t *s_img = nullptr;
lv_obj_t *s_lbl_title = nullptr;
lv_obj_t *s_lbl_state = nullptr;
lv_obj_t *s_state_btns[4] = {};
lv_obj_t *s_state_lbls[4] = {};
lv_timer_t *s_timer = nullptr;

uint16_t *s_fb = nullptr;
lv_image_dsc_t s_dsc = {};

mochi::Mascot s_mascot;
int s_saved_char = 0;
int s_char_idx = 0;
mochi_face_state_t s_state = MOCHI_FACE_LISTENING;
int64_t s_last_us = 0;
int64_t s_speak_start_us = 0;
esp_timer_handle_t s_save_timer = nullptr;

lv_obj_t *s_face_img = nullptr;
lv_timer_t *s_face_timer = nullptr;
uint16_t *s_face_fb = nullptr;
lv_image_dsc_t s_face_dsc = {};
int s_face_size = 0;
mochi::Mascot s_face_mascot;
mochi_face_state_t s_face_state = MOCHI_FACE_LISTENING;
int s_face_audio_level = 0;
int64_t s_face_last_us = 0;
int64_t s_face_speak_start_us = 0;

void on_save_timer(void * /*arg*/)
{
    nvs_handle_t h = 0;
    if (nvs_open("mochi", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, "char", static_cast<int32_t>(s_saved_char));
        nvs_commit(h);
        nvs_close(h);
    }
}

void apply_sine_speech(mochi::Mascot &mascot, int64_t now_us, int64_t start_us)
{
    const float t_sec = static_cast<float>(now_us - start_us) * 1e-6f;
    const float env = 0.65f + 0.35f * std::sin(t_sec * 3.7f);
    const float mod = 0.5f + 0.5f * std::sin(t_sec * 9.5f) * env;
    const float mouth = 0.1f + 0.9f * std::clamp(mod, 0.0f, 1.0f);
    mascot.setSpeechLevel(mouth);
}

void update_speech_level(int64_t now_us)
{
    if (s_state != MOCHI_FACE_SPEAKING) {
        s_mascot.clearSpeechLevel();
        return;
    }
    apply_sine_speech(s_mascot, now_us, s_speak_start_us);
}

void update_face_speech_level(int64_t now_us)
{
    if (s_face_state != MOCHI_FACE_SPEAKING) {
        s_face_mascot.clearSpeechLevel();
        return;
    }
    if (s_face_audio_level > 5) {
        const float lvl = 0.15f + 0.85f * std::clamp(s_face_audio_level / 100.0f, 0.0f, 1.0f);
        s_face_mascot.setSpeechLevel(lvl);
    } else {
        apply_sine_speech(s_face_mascot, now_us, s_face_speak_start_us);
    }
}

void render_to(mochi::Mascot &mascot, uint16_t *fb, int size_px, float scale, lv_obj_t *img)
{
    if (!fb || !img || size_px <= 0) return;
    const mochi::Surface surf{fb, static_cast<size_t>(size_px) * size_px, size_px, size_px, 0};
    mochi::Renderer(surf).clear(kPureBlackRgb565);
    mascot.draw(surf, size_px * 0.5f, size_px * 0.52f, scale);
    lv_obj_invalidate(img);
}

void render_frame()
{
    render_to(s_mascot, s_fb, kFaceSize, kFaceScale, s_img);
}

void sync_ui()
{
    if (!s_panel) return;
    char title[48];
    std::snprintf(title, sizeof(title), "%d/%d \xC2\xB7 %s",
                  s_char_idx + 1, mochi::kCharacterCount, mochi_character_name(s_char_idx));
    lv_label_set_text(s_lbl_title, title);

    const int st_idx = static_cast<int>(s_state);
    lv_label_set_text(s_lbl_state, kStates[st_idx].title);

    for (int i = 0; i < 4; ++i) {
        const bool active = (i == st_idx);
        lv_obj_set_style_bg_color(s_state_btns[i], active ? lv_color_hex(0xE99A3D) : lv_color_hex(0x1C1B19), 0);
        lv_obj_set_style_border_color(s_state_btns[i], active ? lv_color_hex(0xE99A3D) : lv_color_hex(0x33312E), 0);
        lv_obj_set_style_text_color(s_state_lbls[i], active ? lv_color_black() : lv_color_hex(0xAAA6A0), 0);
    }
}

void on_frame(lv_timer_t * /*t*/)
{
    const int64_t now_us = esp_timer_get_time();
    const float dt = s_last_us > 0 ? static_cast<float>(now_us - s_last_us) * 1e-6f : (1.0f / 30.0f);
    s_last_us = now_us;

    update_speech_level(now_us);
    s_mascot.update(dt);
    render_frame();
}

void on_face_frame(lv_timer_t * /*t*/)
{
    if (s_panel != nullptr || !s_face_img || !s_face_fb ||
        lv_obj_is_hidden(s_face_img)) {
        s_face_last_us = 0;
        return;
    }

    const int64_t now_us = esp_timer_get_time();
    const float dt = s_face_last_us > 0 ? static_cast<float>(now_us - s_face_last_us) * 1e-6f : (1.0f / 30.0f);
    s_face_last_us = now_us;

    update_face_speech_level(now_us);
    s_face_mascot.update(dt);
    render_to(s_face_mascot, s_face_fb, s_face_size, s_face_size / 400.0f, s_face_img);
}

void on_face_delete(lv_event_t * /*e*/)
{
    if (s_face_timer) {
        lv_timer_delete(s_face_timer);
        s_face_timer = nullptr;
    }
    s_face_img = nullptr;
    s_face_dsc = {};
    if (s_face_fb) {
        heap_caps_free(s_face_fb);
        s_face_fb = nullptr;
    }
    s_face_size = 0;
    s_face_last_us = 0;
}

void on_close(lv_event_t * /*e*/)
{
    mochi_set_character(s_char_idx);
    mochi_showcase_close();
}

void on_state_btn(lv_event_t *e)
{
    const int idx = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    mochi_showcase_set(s_char_idx, static_cast<mochi_face_state_t>(idx));
}

void on_prev_char(lv_event_t * /*e*/)
{
    const int next = (s_char_idx + mochi::kCharacterCount - 1) % mochi::kCharacterCount;
    mochi_showcase_set(next, s_state);
    mochi_set_character(s_char_idx);
}

void on_next_char(lv_event_t * /*e*/)
{
    const int next = (s_char_idx + 1) % mochi::kCharacterCount;
    mochi_showcase_set(next, s_state);
    mochi_set_character(s_char_idx);
}

lv_obj_t *make_button(lv_obj_t *parent, int w, int h, int radius,
                      lv_color_t bg, lv_color_t border, const lv_font_t *font,
                      const char *txt, lv_color_t txt_color,
                      lv_event_cb_t cb, void *user_data, lv_obj_t **out_label = nullptr)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, w, h);
    lv_obj_set_style_radius(b, radius, 0);
    lv_obj_set_style_bg_color(b, bg, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_border_color(b, border, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_pad_all(b, 0, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user_data);

    lv_obj_t *l = lv_label_create(b);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, txt_color, 0);
    lv_label_set_text(l, txt);
    lv_obj_center(l);
    if (out_label) *out_label = l;
    return b;
}

}  // namespace

extern "C" {

void mochi_init(void)
{
    nvs_handle_t h = 0;
    int32_t saved = 0;
    if (nvs_open("mochi", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_i32(h, "char", &saved);
        nvs_close(h);
    }
    s_saved_char = std::clamp(static_cast<int>(saved), 0, mochi::kCharacterCount - 1);
    s_char_idx = s_saved_char;
    s_face_mascot.setCharacter(static_cast<mochi::Character>(s_saved_char));
    s_mascot.setCharacter(static_cast<mochi::Character>(s_saved_char));

    if (!s_save_timer) {
        const esp_timer_create_args_t args = {
            .callback = on_save_timer,
            .arg = nullptr,
            .dispatch_method = ESP_TIMER_TASK,
            .name = "mochi_save",
            .skip_unhandled_events = false,
        };
        esp_timer_create(&args, &s_save_timer);
    }
}

int mochi_character_count(void)
{
    return mochi::kCharacterCount;
}

const char *mochi_character_name(int idx)
{
    if (idx < 0 || idx >= mochi::kCharacterCount) return "Unknown";
    return mochi::character_name(static_cast<mochi::Character>(idx));
}

int mochi_get_character(void)
{
    return s_saved_char;
}

void mochi_set_character(int idx)
{
    const int clamped = std::clamp(idx, 0, mochi::kCharacterCount - 1);
    s_saved_char = clamped;
    s_char_idx = clamped;
    s_face_mascot.setCharacter(static_cast<mochi::Character>(clamped));
    if (s_panel) {
        s_mascot.setCharacter(static_cast<mochi::Character>(clamped));
        sync_ui();
    }
    if (s_save_timer) {
        // Defer NVS flash write to esp_timer task (caller stack may live in PSRAM).
        (void)esp_timer_stop(s_save_timer);
        esp_timer_start_once(s_save_timer, 50000);
    }
}

lv_obj_t *mochi_face_create(lv_obj_t *parent, int size_px)
{
    if (!parent || size_px <= 0) return nullptr;
    if (s_face_img) {
        lv_obj_delete(s_face_img);
    }

    s_face_fb = static_cast<uint16_t *>(
        heap_caps_calloc(static_cast<size_t>(size_px) * size_px, sizeof(uint16_t), MALLOC_CAP_SPIRAM));
    if (!s_face_fb) {
        ESP_LOGE(TAG, "Falha ao alocar framebuffer mochi_face na PSRAM");
        return nullptr;
    }

    s_face_size = size_px;
    s_face_dsc = {};
    s_face_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    s_face_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    s_face_dsc.header.flags = 0;
    s_face_dsc.header.w = static_cast<uint32_t>(size_px);
    s_face_dsc.header.h = static_cast<uint32_t>(size_px);
    s_face_dsc.header.stride = static_cast<uint32_t>(size_px) * sizeof(uint16_t);
    s_face_dsc.data_size = static_cast<uint32_t>(size_px) * size_px * sizeof(uint16_t);
    s_face_dsc.data = reinterpret_cast<const uint8_t *>(s_face_fb);

    s_face_img = lv_image_create(parent);
    lv_obj_set_size(s_face_img, size_px, size_px);
    lv_image_set_src(s_face_img, &s_face_dsc);
    lv_obj_set_style_bg_color(s_face_img, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_face_img, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_face_img, 0, 0);
    lv_obj_set_style_pad_all(s_face_img, 0, 0);
    lv_obj_set_scrollable(s_face_img, false);
    lv_obj_add_event_cb(s_face_img, on_face_delete, LV_EVENT_DELETE, nullptr);

    s_face_last_us = esp_timer_get_time();
    s_face_speak_start_us = s_face_last_us;
    s_face_mascot.setCharacter(static_cast<mochi::Character>(s_saved_char));
    s_face_mascot.setState(kStates[static_cast<int>(s_face_state)].mochi_state);
    update_face_speech_level(s_face_last_us);

    s_face_timer = lv_timer_create(on_face_frame, 33, nullptr);
    return s_face_img;
}

void mochi_face_set_state(mochi_face_state_t st, int audio_level_0_100)
{
    if (st < MOCHI_FACE_SLEEPING || st > MOCHI_FACE_CALM) return;
    if (st != s_face_state) {
        s_face_state = st;
        s_face_mascot.setState(kStates[static_cast<int>(st)].mochi_state);
        if (st == MOCHI_FACE_SPEAKING) {
            s_face_speak_start_us = esp_timer_get_time();
        }
    }
    s_face_audio_level = audio_level_0_100;
    update_face_speech_level(esp_timer_get_time());
}

void mochi_showcase_open(const lv_font_t *font_title, const lv_font_t *font_small)
{
    if (s_panel) return;

    const lv_font_t *f_title = font_title ? font_title : &lv_font_montserrat_28;
    const lv_font_t *f_small = font_small ? font_small : &lv_font_montserrat_20;

    s_fb = static_cast<uint16_t *>(
        heap_caps_calloc(static_cast<size_t>(kFaceSize) * kFaceSize, sizeof(uint16_t), MALLOC_CAP_SPIRAM));
    if (!s_fb) {
        ESP_LOGE(TAG, "Falha ao alocar framebuffer mochi na PSRAM");
        return;
    }

    s_dsc = {};
    s_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    s_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    s_dsc.header.flags = 0;
    s_dsc.header.w = kFaceSize;
    s_dsc.header.h = kFaceSize;
    s_dsc.header.stride = kFaceSize * sizeof(uint16_t);
    s_dsc.data_size = static_cast<uint32_t>(kFaceSize) * kFaceSize * sizeof(uint16_t);
    s_dsc.data = reinterpret_cast<const uint8_t *>(s_fb);

    s_panel = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_panel);
    lv_obj_set_size(s_panel, 480, 480);
    lv_obj_set_style_bg_color(s_panel, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_panel, LV_OPA_COVER, 0);
    lv_obj_set_clickable(s_panel, true);
    lv_obj_set_scrollable(s_panel, false);

    s_lbl_title = lv_label_create(s_panel);
    lv_obj_set_style_text_font(s_lbl_title, f_title, 0);
    lv_obj_set_style_text_color(s_lbl_title, lv_color_hex(0xF3EEE6), 0);
    lv_obj_align(s_lbl_title, LV_ALIGN_TOP_MID, 0, 14);

    s_lbl_state = lv_label_create(s_panel);
    lv_obj_set_style_text_font(s_lbl_state, f_small, 0);
    lv_obj_set_style_text_color(s_lbl_state, lv_color_hex(0xE99A3D), 0);
    lv_obj_align(s_lbl_state, LV_ALIGN_TOP_MID, 0, 56);

    lv_obj_t *btn_close = make_button(
        s_panel, 68, 52, 26,
        lv_color_hex(0xE99A3D), lv_color_hex(0xE99A3D), f_small,
        "OK", lv_color_black(),
        on_close, nullptr);
    lv_obj_align(btn_close, LV_ALIGN_TOP_RIGHT, -14, 14);

    s_img = lv_image_create(s_panel);
    lv_image_set_src(s_img, &s_dsc);
    lv_obj_set_size(s_img, kFaceSize, kFaceSize);
    lv_obj_align(s_img, LV_ALIGN_TOP_MID, 0, 86);

    lv_obj_t *state_row = lv_obj_create(s_panel);
    lv_obj_remove_style_all(state_row);
    lv_obj_set_size(state_row, 448, 52);
    lv_obj_align(state_row, LV_ALIGN_TOP_MID, 0, 344);
    lv_obj_set_flex_flow(state_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(state_row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    for (int i = 0; i < 4; ++i) {
        s_state_btns[i] = make_button(
            state_row, 106, 52, 14,
            lv_color_hex(0x1C1B19), lv_color_hex(0x33312E), f_small,
            kStates[i].button, lv_color_hex(0xAAA6A0),
            on_state_btn, reinterpret_cast<void *>(static_cast<intptr_t>(i)),
            &s_state_lbls[i]);
    }

    lv_obj_t *char_row = lv_obj_create(s_panel);
    lv_obj_remove_style_all(char_row);
    lv_obj_set_size(char_row, 448, 52);
    lv_obj_align(char_row, LV_ALIGN_TOP_MID, 0, 408);
    lv_obj_set_flex_flow(char_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(char_row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    make_button(char_row, 190, 52, 26,
                lv_color_hex(0x1C1B19), lv_color_hex(0x33312E), f_small,
                "< Ant.", lv_color_hex(0xF3EEE6), on_prev_char, nullptr);
    make_button(char_row, 190, 52, 26,
                lv_color_hex(0x1C1B19), lv_color_hex(0x33312E), f_small,
                "Pr\xC3\xB3x. >", lv_color_hex(0xF3EEE6), on_next_char, nullptr);

    s_char_idx = s_saved_char;
    s_last_us = esp_timer_get_time();
    s_speak_start_us = s_last_us;
    s_mascot.setCharacter(static_cast<mochi::Character>(s_char_idx));
    s_mascot.setState(kStates[static_cast<int>(s_state)].mochi_state);
    update_speech_level(s_last_us);
    sync_ui();
    render_frame();

    s_timer = lv_timer_create(on_frame, 33, nullptr);
}

void mochi_showcase_close(void)
{
    if (s_timer) {
        lv_timer_delete(s_timer);
        s_timer = nullptr;
    }
    if (s_panel) {
        lv_obj_delete(s_panel);
        s_panel = nullptr;
    }
    s_img = nullptr;
    s_lbl_title = nullptr;
    s_lbl_state = nullptr;
    for (int i = 0; i < 4; ++i) {
        s_state_btns[i] = nullptr;
        s_state_lbls[i] = nullptr;
    }
    s_dsc = {};
    if (s_fb) {
        heap_caps_free(s_fb);
        s_fb = nullptr;
    }
    s_last_us = 0;
}

bool mochi_showcase_is_open(void)
{
    return s_panel != nullptr;
}

void mochi_showcase_set(int char_idx, mochi_face_state_t st)
{
    if (char_idx >= 0 && char_idx < mochi::kCharacterCount) {
        s_char_idx = char_idx;
        s_mascot.setCharacter(static_cast<mochi::Character>(s_char_idx));
    }
    if (st >= MOCHI_FACE_SLEEPING && st <= MOCHI_FACE_SPEAKING) {
        if (st != s_state) {
            s_state = st;
            if (s_state == MOCHI_FACE_SPEAKING) s_speak_start_us = esp_timer_get_time();
            s_mascot.setState(kStates[static_cast<int>(s_state)].mochi_state);
        }
    }
    if (s_panel) {
        update_speech_level(esp_timer_get_time());
        sync_ui();
        render_frame();
    }
}

}  // extern "C"
