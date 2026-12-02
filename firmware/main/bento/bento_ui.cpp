#include "ui_common.h"
#include "bento_ui.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
extern "C" {
#include "fonts.h"
}

namespace {

constexpr const char *TAG = "bento_ui";

constexpr int kFullW = 480;
constexpr int kFullH = 300;
constexpr int kCompactW = 220;
constexpr int kCompactH = 88;
constexpr int kShowW = 480;
constexpr int kShowH = 264;

struct StateInfo {
    const char *title;
    const char *button;
};

constexpr StateInfo kStates[5] = {
    {"Dormindo", "Dormir"},
    {"Ouvindo", "Ouvir"},
    {"Pensando", "Pensar"},
    {"Falando", "Falar"},
    {"Calmo", "Calmo"},
};

// Repertório rico de poses/animações autônomas no modo descanso (BENTO_FACE_CALM)
enum IdleMood {
    IDLE_CENTER = 0,       // Olhando para frente, sorriso calmo
    IDLE_LOOK_UP,          // Olhando para cima (90°) para o relógio
    IDLE_LOOK_LEFT,        // Olhando para a esquerda (180°)
    IDLE_LOOK_RIGHT,       // Olhando para a direita (0°)
    IDLE_LOOK_DOWN,        // Olhando para baixo (-90°), tímido
    IDLE_DIAG_45_UR,       // Diagonal 45° cima-direita
    IDLE_DIAG_45_UL,       // Diagonal 45° cima-esquerda
    IDLE_DIAG_75_UR,       // Diagonal 75° cima-direita
    IDLE_DIAG_75_UL,       // Diagonal 75° cima-esquerda
    IDLE_DIAG_45_DR,       // Diagonal 45° baixo-direita
    IDLE_WINK_LEFT,        // Piscadinha feliz com o olho esquerdo
    IDLE_HAPPY_ARCS,       // Olhos felizes ^ ^ com bochechas mais coradas
    IDLE_SLEEPY_NAP,       // Cochilo suave com Zzz subindo
    IDLE_YAWN,             // Bocejo fofo com língua rosa
    IDLE_CURIOUS_O,        // Curioso / surpreso com boquinha 'o'
    IDLE_MOOD_COUNT
};

struct DomeAnim {
    float t = 0.0f;
    float blink_timer = 3.2f;
    float blink_phase = 0.0f;  // 0 = aberto, >0 piscando
    float eye_open_l = 1.0f;
    float eye_open_r = 1.0f;
    float gaze_x = 0.0f;
    float gaze_y = 0.0f;
    float mouth_open = 0.0f;
    float speech_lvl = 0.0f;
    float happy_arcs = 0.0f;   // 0 = normal, 1 = olhos felizes ^ ^
    float sleepy_amt = 0.0f;   // 0 = acordado, 1 = dormindo (Zzz)
    float yawn_amt = 0.0f;     // 0 = normal, 1 = bocejando
    float curious_amt = 0.0f;  // 0 = normal, 1 = curioso 'o'
    bento_face_state_t state = BENTO_FACE_CALM;

    // Coreografia autônoma no idle
    IdleMood idle_mood = IDLE_CENTER;
    float idle_timer = 10.0f;
    float idle_elapsed = 0.0f;
    uint32_t rng = 0x5A17C3E1u;
};

uint32_t next_rand(uint32_t &s)
{
    s = s * 1664525u + 1013904223u;
    return s;
}

void pick_next_idle_mood(DomeAnim &a, bool force_advance)
{
    IdleMood next = a.idle_mood;
    if (force_advance) {
        next = static_cast<IdleMood>((static_cast<int>(a.idle_mood) + 1) % IDLE_MOOD_COUNT);
    } else {
        // Alterna naturalmente entre olhar para frente e poses expressivas
        const uint32_t r = next_rand(a.rng);
        if (a.idle_mood != IDLE_CENTER && (r % 5u) == 0u) {
            next = IDLE_CENTER;
        } else {
            // Evita repetir a mesma pose duas vezes seguidas
            int cand = static_cast<int>((r >> 8) % IDLE_MOOD_COUNT);
            if (cand == static_cast<int>(a.idle_mood)) {
                cand = (cand + 1) % IDLE_MOOD_COUNT;
            }
            next = static_cast<IdleMood>(cand);
        }
    }

    a.idle_mood = next;
    a.idle_elapsed = 0.0f;

    const float frac = static_cast<float>(next_rand(a.rng) & 0xFFu) / 255.0f;
    switch (next) {
    case IDLE_SLEEPY_NAP:
        a.idle_timer = 12.0f + frac * 8.0f;  // 12s .. 20s cochilo suave
        break;
    case IDLE_YAWN:
        a.idle_timer = 2.6f;                 // Bocejo curto natural
        break;
    case IDLE_WINK_LEFT:
        a.idle_timer = 3.0f + frac * 1.0f;   // Piscadinha natural
        break;
    default:
        a.idle_timer = 10.0f + frac * 10.0f; // 10s .. 20s entre mudanças
        break;
    }
}

inline uint16_t pack_rgb565(uint8_t r, uint8_t g, uint8_t b)
{
    return static_cast<uint16_t>(((r & 0xF8u) << 8) | ((g & 0xFCu) << 3) | (b >> 3));
}

// Retângulo inclusivo (coordenadas locais da imagem); vazio quando x1 < x0
struct Rect {
    int x0 = 0, y0 = 0, x1 = -1, y1 = -1;
    bool empty() const { return x1 < x0 || y1 < y0; }
};

// Caixa acumulada pelas primitivas durante um draw_bento_features (já limitada ao buffer)
Rect g_bbox;

inline Rect rect_union(const Rect &a, const Rect &b)
{
    if (a.empty()) return b;
    if (b.empty()) return a;
    return Rect{std::min(a.x0, b.x0), std::min(a.y0, b.y0), std::max(a.x1, b.x1), std::max(a.y1, b.y1)};
}

inline Rect rect_clamp(const Rect &r, int w, int h)
{
    if (r.empty()) return Rect{};
    return Rect{std::max(r.x0, 0), std::max(r.y0, 0), std::min(r.x1, w - 1), std::min(r.y1, h - 1)};
}

inline void bbox_add(int x0, int y0, int x1, int y1)
{
    if (x1 < x0 || y1 < y0) return;
    g_bbox = rect_union(g_bbox, Rect{x0, y0, x1, y1});
}

// Restaura do fundo apenas o retângulo (linha a linha). O retângulo deve estar dentro do buffer.
void restore_rect(uint16_t *fb, const uint16_t *bg, int w, int h, const Rect &r)
{
    const Rect c = rect_clamp(r, w, h);
    if (c.empty()) return;
    const size_t bytes = static_cast<size_t>(c.x1 - c.x0 + 1) * sizeof(uint16_t);
    for (int y = c.y0; y <= c.y1; ++y) {
        std::memcpy(&fb[y * w + c.x0], &bg[y * w + c.x0], bytes);
    }
}

inline void blend_pixel(uint16_t *fb, int w, int h, int x, int y,
                        uint8_t sr, uint8_t sg, uint8_t sb, float alpha)
{
    if (x < 0 || x >= w || y < 0 || y >= h || alpha <= 0.004f) return;
    uint16_t *dst = &fb[y * w + x];
    if (alpha >= 0.996f) {
        *dst = pack_rgb565(sr, sg, sb);
        return;
    }
    const uint16_t p = *dst;
    const uint8_t dr = static_cast<uint8_t>(((p >> 11) & 0x1Fu) * 255u / 31u);
    const uint8_t dg = static_cast<uint8_t>(((p >> 5) & 0x3Fu) * 255u / 63u);
    const uint8_t db = static_cast<uint8_t>((p & 0x1Fu) * 255u / 31u);
    const float inv = 1.0f - alpha;
    const uint8_t nr = static_cast<uint8_t>(std::clamp(sr * alpha + dr * inv, 0.0f, 255.0f));
    const uint8_t ng = static_cast<uint8_t>(std::clamp(sg * alpha + dg * inv, 0.0f, 255.0f));
    const uint8_t nb = static_cast<uint8_t>(std::clamp(sb * alpha + db * inv, 0.0f, 255.0f));
    *dst = pack_rgb565(nr, ng, nb);
}

void bake_dome_backdrop(uint16_t *buf, int w, int h,
                        float cx, float cy, float rx, float ry)
{
    const float inv_rx = 1.0f / rx;
    const float inv_ry = 1.0f / ry;

    for (int y = 0; y < h; ++y) {
        const float dy = (static_cast<float>(y) - cy) * inv_ry;
        const float dy2 = dy * dy;
        uint16_t *row = &buf[y * w];
        for (int x = 0; x < w; ++x) {
            const float dx = (static_cast<float>(x) - cx) * inv_rx;
            const float d = std::sqrt(dx * dx + dy2);

            if (d >= 1.055f) {
                row[x] = 0x0000;
                continue;
            }

            float r = 255.0f;
            float g = 246.0f;
            float b = 236.0f;

            if (d > 0.66f) {
                const float t = std::clamp((d - 0.66f) / 0.31f, 0.0f, 1.0f);
                const float s = t * t * (3.0f - 2.0f * t);
                const float top_bias = std::clamp(-dy * 0.55f + 0.55f, 0.45f, 1.0f);
                const float shade = s * (0.62f + 0.38f * top_bias);
                r = 255.0f + (108.0f - 255.0f) * shade;
                g = 246.0f + (89.0f - 246.0f) * shade;
                b = 236.0f + (79.0f - 236.0f) * shade;
            }

            if (dy < 0.0f && d > 0.855f && d < 0.935f) {
                const float ang = std::atan2(dx, -dy);
                const float max_ang = 0.62f;
                const float abs_ang = std::fabs(ang);
                if (abs_ang < max_ang) {
                    const float end_taper = 1.0f - (abs_ang / max_ang) * (abs_ang / max_ang);
                    const float half_w = 0.0115f * (0.25f + 0.75f * end_taper);
                    const float dist = std::fabs(d - 0.896f);
                    if (dist < half_w + 0.008f) {
                        const float band = std::clamp(1.0f - (dist - half_w * 0.4f) / (half_w + 0.007f), 0.0f, 1.0f);
                        const float a = band * end_taper * 0.62f;
                        r = r + (255.0f - r) * a;
                        g = g + (244.0f - g) * a;
                        b = b + (235.0f - b) * a;
                    }
                }
            }

            if (d > 0.965f) {
                const float edge = std::clamp((1.055f - d) / 0.090f, 0.0f, 1.0f);
                const float fade = edge * edge;
                r *= fade;
                g *= fade;
                b *= fade;
            }

            row[x] = pack_rgb565(
                static_cast<uint8_t>(std::clamp(r, 0.0f, 255.0f)),
                static_cast<uint8_t>(std::clamp(g, 0.0f, 255.0f)),
                static_cast<uint8_t>(std::clamp(b, 0.0f, 255.0f)));
        }
    }
}

void fill_ellipse_aa(uint16_t *fb, int w, int h,
                     float cx, float cy, float rx, float ry, float angle_rad,
                     uint8_t r, uint8_t g, uint8_t b, float max_alpha = 1.0f)
{
    if (rx <= 0.4f || ry <= 0.4f || max_alpha <= 0.01f) return;
    const float ca = std::cos(angle_rad);
    const float sa = std::sin(angle_rad);
    const float bound = std::max(rx, ry) + 2.0f;
    const int x0 = std::max(0, static_cast<int>(std::floor(cx - bound)));
    const int x1 = std::min(w - 1, static_cast<int>(std::ceil(cx + bound)));
    const int y0 = std::max(0, static_cast<int>(std::floor(cy - bound)));
    const int y1 = std::min(h - 1, static_cast<int>(std::ceil(cy + bound)));
    bbox_add(x0, y0, x1, y1);
    const float inv_rx = 1.0f / rx;
    const float inv_ry = 1.0f / ry;
    const float aa_scale = std::min(rx, ry);

    for (int y = y0; y <= y1; ++y) {
        const float py = static_cast<float>(y) - cy;
        for (int x = x0; x <= x1; ++x) {
            const float px = static_cast<float>(x) - cx;
            const float lx = (px * ca + py * sa) * inv_rx;
            const float ly = (-px * sa + py * ca) * inv_ry;
            const float d = std::sqrt(lx * lx + ly * ly);
            const float edge_px = (1.0f - d) * aa_scale;
            if (edge_px <= -0.5f) continue;
            const float a = std::clamp(edge_px + 0.5f, 0.0f, 1.0f) * max_alpha;
            blend_pixel(fb, w, h, x, y, r, g, b, a);
        }
    }
}

void fill_tongue_in_mouth(uint16_t *fb, int w, int h,
                          float mcx, float mcy, float mrx, float mry,
                          uint8_t tr, uint8_t tg, uint8_t tb)
{
    if (mrx <= 2.0f || mry <= 2.0f) return;
    const float tcx = mcx;
    const float tcy = mcy + mry * 0.52f;
    const float trx = mrx * 0.64f;
    const float try_ = mry * 0.62f;

    const int x0 = std::max(0, static_cast<int>(std::floor(mcx - mrx - 1.0f)));
    const int x1 = std::min(w - 1, static_cast<int>(std::ceil(mcx + mrx + 1.0f)));
    const int y0 = std::max(0, static_cast<int>(std::floor(mcy - mry - 1.0f)));
    const int y1 = std::min(h - 1, static_cast<int>(std::ceil(mcy + mry + 1.0f)));
    bbox_add(x0, y0, x1, y1);

    for (int y = y0; y <= y1; ++y) {
        const float my = (static_cast<float>(y) - mcy) / (mry * 0.86f);
        const float ty = (static_cast<float>(y) - tcy) / try_;
        for (int x = x0; x <= x1; ++x) {
            const float mx = (static_cast<float>(x) - mcx) / (mrx * 0.86f);
            const float dm = std::sqrt(mx * mx + my * my);
            if (dm >= 1.05f) continue;
            const float tx = (static_cast<float>(x) - tcx) / trx;
            const float dt = std::sqrt(tx * tx + ty * ty);
            const float a_mouth = std::clamp((1.0f - dm) * std::min(mrx, mry) + 0.5f, 0.0f, 1.0f);
            const float a_tongue = std::clamp((1.0f - dt) * std::min(trx, try_) + 0.5f, 0.0f, 1.0f);
            const float a = a_mouth * a_tongue;
            if (a > 0.01f) blend_pixel(fb, w, h, x, y, tr, tg, tb, a);
        }
    }
}

void stroke_segment_aa(uint16_t *fb, int w, int h,
                       float x0, float y0, float x1, float y1,
                       float half_w, uint8_t r, uint8_t g, uint8_t b, float max_alpha = 1.0f)
{
    if (max_alpha <= 0.01f) return;
    const float pad = half_w + 1.5f;
    const int bx0 = std::max(0, static_cast<int>(std::floor(std::min(x0, x1) - pad)));
    const int bx1 = std::min(w - 1, static_cast<int>(std::ceil(std::max(x0, x1) + pad)));
    const int by0 = std::max(0, static_cast<int>(std::floor(std::min(y0, y1) - pad)));
    const int by1 = std::min(h - 1, static_cast<int>(std::ceil(std::max(y0, y1) + pad)));
    bbox_add(bx0, by0, bx1, by1);
    const float vx = x1 - x0;
    const float vy = y1 - y0;
    const float len2 = vx * vx + vy * vy + 1e-6f;

    for (int y = by0; y <= by1; ++y) {
        const float py = static_cast<float>(y);
        for (int x = bx0; x <= bx1; ++x) {
            const float px = static_cast<float>(x);
            const float proj = std::clamp(((px - x0) * vx + (py - y0) * vy) / len2, 0.0f, 1.0f);
            const float dx = px - (x0 + vx * proj);
            const float dy = py - (y0 + vy * proj);
            const float dist = std::sqrt(dx * dx + dy * dy);
            const float a = std::clamp(half_w + 0.6f - dist, 0.0f, 1.0f) * max_alpha;
            if (a > 0.01f) blend_pixel(fb, w, h, x, y, r, g, b, a);
        }
    }
}

void draw_sleep_z(uint16_t *fb, int w, int h, float cx, float cy, float sz, float alpha)
{
    if (alpha <= 0.02f || sz < 4.0f) return;
    const float hw = sz * 0.5f;
    const float hh = sz * 0.55f;
    const float thick = std::max(1.4f, sz * 0.13f);
    stroke_segment_aa(fb, w, h, cx - hw, cy - hh, cx + hw, cy - hh, thick, 233, 154, 61, alpha);
    stroke_segment_aa(fb, w, h, cx + hw, cy - hh, cx - hw, cy + hh, thick, 233, 154, 61, alpha);
    stroke_segment_aa(fb, w, h, cx - hw, cy + hh, cx + hw, cy + hh, thick, 233, 154, 61, alpha);
}

void stroke_quad_bezier_aa(uint16_t *fb, int w, int h,
                           float x0, float y0, float x1, float y1, float x2, float y2,
                           float half_w, uint8_t r, uint8_t g, uint8_t b)
{
    constexpr int kSteps = 22;
    float pts_x[kSteps + 1];
    float pts_y[kSteps + 1];
    float min_x = x0, max_x = x0, min_y = y0, max_y = y0;

    for (int i = 0; i <= kSteps; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(kSteps);
        const float u = 1.0f - t;
        const float px = u * u * x0 + 2.0f * u * t * x1 + t * t * x2;
        const float py = u * u * y0 + 2.0f * u * t * y1 + t * t * y2;
        pts_x[i] = px;
        pts_y[i] = py;
        min_x = std::min(min_x, px);
        max_x = std::max(max_x, px);
        min_y = std::min(min_y, py);
        max_y = std::max(max_y, py);
    }

    const float pad = half_w + 2.0f;
    const int bx0 = std::max(0, static_cast<int>(std::floor(min_x - pad)));
    const int bx1 = std::min(w - 1, static_cast<int>(std::ceil(max_x + pad)));
    const int by0 = std::max(0, static_cast<int>(std::floor(min_y - pad)));
    const int by1 = std::min(h - 1, static_cast<int>(std::ceil(max_y + pad)));
    bbox_add(bx0, by0, bx1, by1);

    for (int y = by0; y <= by1; ++y) {
        const float py = static_cast<float>(y);
        for (int x = bx0; x <= bx1; ++x) {
            const float px = static_cast<float>(x);
            float best_d2 = 1e9f;
            for (int i = 0; i < kSteps; ++i) {
                const float ax = pts_x[i], ay = pts_y[i];
                const float vx = pts_x[i + 1] - ax;
                const float vy = pts_y[i + 1] - ay;
                const float len2 = vx * vx + vy * vy + 1e-6f;
                const float proj = std::clamp(((px - ax) * vx + (py - ay) * vy) / len2, 0.0f, 1.0f);
                const float dx = px - (ax + vx * proj);
                const float dy = py - (ay + vy * proj);
                const float d2 = dx * dx + dy * dy;
                if (d2 < best_d2) best_d2 = d2;
            }
            const float dist = std::sqrt(best_d2);
            const float a = std::clamp(half_w + 0.6f - dist, 0.0f, 1.0f);
            if (a > 0.01f) blend_pixel(fb, w, h, x, y, r, g, b, a);
        }
    }
}

void update_anim(DomeAnim &a, float dt)
{
    dt = std::clamp(dt, 0.001f, 0.08f);
    a.t += dt;

    if (a.state == BENTO_FACE_CALM) {
        a.idle_elapsed += dt;
        a.idle_timer -= dt;
        if (a.idle_timer <= 0.0f) {
            pick_next_idle_mood(a, false);
        }
    }

    const bool is_sleeping = (a.state == BENTO_FACE_SLEEPING) ||
                             (a.state == BENTO_FACE_CALM && a.idle_mood == IDLE_SLEEPY_NAP);

    // Piscada natural (pausada quando dormindo ou com olhos felizes)
    float blink_open = 1.0f;
    if (is_sleeping) {
        a.blink_phase = 0.0f;
        blink_open = 0.0f;
    } else {
        if (a.blink_phase > 0.0f) {
            a.blink_phase += dt / 0.16f;
            if (a.blink_phase >= 1.0f) {
                a.blink_phase = 0.0f;
                const float frac = std::fmod(a.t * 1.73f, 1.0f);
                a.blink_timer = 3.0f + frac * 2.2f;
            } else {
                blink_open = std::fabs(1.0f - 2.0f * a.blink_phase);
            }
        } else {
            a.blink_timer -= dt;
            if (a.blink_timer <= 0.0f) {
                a.blink_phase = 0.001f;
            }
        }
    }

    float target_gx = 0.0f;
    float target_gy = 0.0f;
    float target_mouth = 0.0f;
    float target_open_l = blink_open;
    float target_open_r = blink_open;
    float target_happy = 0.0f;
    float target_sleepy = is_sleeping ? 1.0f : 0.0f;
    float target_yawn = 0.0f;
    float target_curious = 0.0f;

    switch (a.state) {
    case BENTO_FACE_SLEEPING:
        target_gx = 0.0f;
        target_gy = 6.0f;
        target_mouth = 0.0f;
        target_open_l = 0.0f;
        target_open_r = 0.0f;
        break;
    case BENTO_FACE_LISTENING:
        target_gx = std::sin(a.t * 1.1f) * 3.5f;
        target_gy = -6.0f;
        target_mouth = 0.18f + 0.25f * a.speech_lvl;
        break;
    case BENTO_FACE_THINKING:
        target_gx = 14.0f + std::sin(a.t * 1.6f) * 5.0f;
        target_gy = -12.0f;
        target_mouth = 0.15f;
        break;
    case BENTO_FACE_SPEAKING:
        target_gx = std::sin(a.t * 1.4f) * 3.0f;
        target_gy = -5.5f;
        target_mouth = std::clamp(a.speech_lvl, 0.15f, 1.0f);
        break;
    case BENTO_FACE_CALM:
    default:
        switch (a.idle_mood) {
        case IDLE_CENTER:
            target_gx = std::sin(a.t * 0.7f) * 3.0f;
            target_gy = std::sin(a.t * 0.5f) * 1.5f;
            break;
        case IDLE_LOOK_UP:      // 90° (cima)
            target_gx = 0.0f;
            target_gy = -23.0f;
            break;
        case IDLE_LOOK_LEFT:    // 180° (esquerda)
            target_gx = -29.0f;
            target_gy = 0.0f;
            break;
        case IDLE_LOOK_RIGHT:   // 0° (direita)
            target_gx = 29.0f;
            target_gy = 0.0f;
            break;
        case IDLE_LOOK_DOWN:    // -90° (baixo)
            target_gx = 0.0f;
            target_gy = 19.0f;
            break;
        case IDLE_DIAG_45_UR:   // +45° cima-direita
            target_gx = 22.0f;
            target_gy = -21.0f;
            break;
        case IDLE_DIAG_45_UL:   // +135° (45° cima-esquerda)
            target_gx = -22.0f;
            target_gy = -21.0f;
            break;
        case IDLE_DIAG_75_UR:   // +75° cima-direita
            target_gx = 8.0f;
            target_gy = -25.0f;
            break;
        case IDLE_DIAG_75_UL:   // +105° (75° cima-esquerda)
            target_gx = -8.0f;
            target_gy = -25.0f;
            break;
        case IDLE_DIAG_45_DR:   // -45° baixo-direita
            target_gx = 21.0f;
            target_gy = 16.0f;
            break;
        case IDLE_WINK_LEFT:    // Piscadinha!
            target_gx = 4.0f;
            target_gy = -2.0f;
            target_open_l = 0.0f;
            target_open_r = 1.0f;
            target_happy = 0.5f;
            break;
        case IDLE_HAPPY_ARCS:   // Olhos felizes ^ ^
            target_gx = 0.0f;
            target_gy = -3.0f;
            target_open_l = 0.0f;
            target_open_r = 0.0f;
            target_happy = 1.0f;
            break;
        case IDLE_SLEEPY_NAP:   // Cochilo Zzz
            target_gx = 0.0f;
            target_gy = 7.0f;
            target_open_l = 0.0f;
            target_open_r = 0.0f;
            break;
        case IDLE_YAWN: {       // Bocejo suave em sino
            const float p = std::clamp(a.idle_elapsed / 2.0f, 0.0f, 1.0f);
            const float bell = std::sin(p * 3.1415926f);
            target_gx = 0.0f;
            target_gy = -4.0f * bell;
            target_open_l = 1.0f - 0.85f * bell;
            target_open_r = 1.0f - 0.85f * bell;
            target_yawn = bell;
            target_mouth = 0.85f * bell;
            break;
        }
        case IDLE_CURIOUS_O:    // Curioso / surpreso
            target_gx = 14.0f;
            target_gy = -14.0f;
            target_curious = 1.0f;
            target_mouth = 0.35f;
            break;
        default:
            break;
        }
        break;
    }

    const float k_gaze = 1.0f - std::exp(-dt * 8.5f);
    const float k_lid = std::min(1.0f, dt * 22.0f);
    a.eye_open_l += (target_open_l - a.eye_open_l) * k_lid;
    a.eye_open_r += (target_open_r - a.eye_open_r) * k_lid;
    a.gaze_x += (target_gx - a.gaze_x) * k_gaze;
    a.gaze_y += (target_gy - a.gaze_y) * k_gaze;
    a.mouth_open += (target_mouth - a.mouth_open) * std::min(1.0f, dt * 15.0f);
    a.happy_arcs += (target_happy - a.happy_arcs) * k_gaze;
    a.sleepy_amt += (target_sleepy - a.sleepy_amt) * (1.0f - std::exp(-dt * 5.0f));
    a.yawn_amt += (target_yawn - a.yawn_amt) * std::min(1.0f, dt * 14.0f);
    a.curious_amt += (target_curious - a.curious_amt) * k_gaze;
}

float face_bob(const DomeAnim &a, float scale)
{
    const float bob_speed = (a.state == BENTO_FACE_SPEAKING) ? 3.4f
                          : (a.sleepy_amt > 0.5f) ? 1.05f : 1.75f;
    const float bob_amp = (a.state == BENTO_FACE_SPEAKING) ? 3.5f
                        : (a.sleepy_amt > 0.5f) ? 4.2f : 2.6f;
    return std::sin(a.t * bob_speed) * bob_amp * scale;
}

// Chave de render: valores quantizados que realmente mudam pixels em draw_bento_features
struct RenderKey {
    int16_t v[16];
    bool operator==(const RenderKey &o) const { return std::memcmp(v, o.v, sizeof(v)) == 0; }
};

inline int16_t qz(float x, float step)
{
    return static_cast<int16_t>(std::lrintf(x / step));
}

RenderKey make_render_key(const DomeAnim &a, float scale, bool compact)
{
    RenderKey k{};
    k.v[0] = static_cast<int16_t>(static_cast<int>(a.state) | (compact ? 0x100 : 0));
    k.v[1] = qz(face_bob(a, scale), 0.5f);              // balanço vertical (px)
    k.v[2] = qz(a.gaze_x * scale, 0.5f);                // olhar (px)
    k.v[3] = qz(a.gaze_y * scale, 0.5f);
    k.v[4] = qz(a.eye_open_l, 1.0f / 64.0f);            // abertura das pálpebras
    k.v[5] = qz(a.eye_open_r, 1.0f / 64.0f);
    k.v[6] = qz(a.mouth_open, 1.0f / 64.0f);            // boca
    k.v[7] = qz(a.happy_arcs, 1.0f / 64.0f);
    k.v[8] = qz(a.sleepy_amt, 1.0f / 64.0f);
    k.v[9] = qz(a.yawn_amt, 1.0f / 64.0f);
    k.v[10] = qz(a.curious_amt, 1.0f / 64.0f);
    // Zzz só aparece com sleepy > 0.30 no modo cheio; fase quantizada em ~0.5 px
    k.v[11] = (a.sleepy_amt > 0.30f && scale > 0.7f)
                  ? qz(std::fmod(a.t * 0.38f, 1.0f), 1.0f / 128.0f) : 0;
    return k;
}

void draw_bento_features(uint16_t *fb, int w, int h,
                         float cx, float eye_y, float scale,
                         const DomeAnim &a)
{
    const float bob = face_bob(a, scale);

    const float gx = a.gaze_x * scale;
    const float gy = a.gaze_y * scale;
    const float ey = eye_y + bob;

    // Bochechas (#F29F91) com leve paralaxe 3D e rubor extra quando feliz
    const float cheek_dx = 175.0f * scale;
    const float cheek_y = ey + 58.0f * scale + gy * 0.35f - a.happy_arcs * 5.0f * scale;
    const float cheek_rx = (39.0f + 4.0f * a.happy_arcs) * scale;
    const float cheek_ry = (17.5f + 2.0f * a.happy_arcs) * scale;
    const float cheek_alpha = std::min(1.0f, 0.90f + 0.10f * a.happy_arcs);
    fill_ellipse_aa(fb, w, h, cx - cheek_dx + gx * 0.35f, cheek_y, cheek_rx, cheek_ry, 0.0f,
                    242, 159, 145, cheek_alpha);
    fill_ellipse_aa(fb, w, h, cx + cheek_dx + gx * 0.35f, cheek_y, cheek_rx, cheek_ry, 0.0f,
                    242, 159, 145, cheek_alpha);

    // Olhos (#241410)
    const float eye_dx = 109.0f * scale;
    const float size_boost = (a.state == BENTO_FACE_LISTENING) ? 1.06f
                           : (1.0f + 0.09f * a.curious_amt);
    const float eye_r = 40.5f * scale * size_boost;

    for (int side = -1; side <= 1; side += 2) {
        const float open = (side < 0) ? a.eye_open_l : a.eye_open_r;
        const float ex = cx + side * eye_dx + gx;
        const float ecy = ey + gy;

        if (open < 0.24f) {
            const float w_lid = eye_r * 0.88f;
            // Arco feliz para cima (^ ^ ou piscadinha) vs pálpebra dormindo para baixo (◡ ◡)
            const bool happy_up = (a.happy_arcs > 0.35f) && (a.sleepy_amt < 0.3f);
            const float ctrl_y = happy_up ? (ecy - 22.0f * scale)
                               : (a.sleepy_amt > 0.4f ? (ecy + 16.0f * scale) : (ecy + 8.0f * scale));
            const float end_y = happy_up ? (ecy + 6.0f * scale) : (ecy + 2.0f * scale);
            stroke_quad_bezier_aa(fb, w, h,
                                  ex - w_lid, end_y,
                                  ex, ctrl_y,
                                  ex + w_lid, end_y,
                                  4.0f * scale, 36, 20, 16);
        } else {
            const float ry = eye_r * (0.25f + 0.75f * open);
            fill_ellipse_aa(fb, w, h, ex, ecy, eye_r, ry, 0.0f, 36, 20, 16, 1.0f);

            if (open > 0.50f) {
                const float sa = std::clamp((open - 0.50f) / 0.35f, 0.0f, 1.0f);
                // Brilhos acompanham levemente a direção do olhar
                const float sgx = gx * 0.14f;
                const float sgy = gy * 0.14f;
                // Brilho branco superior esquerdo
                fill_ellipse_aa(fb, w, h,
                                ex - 10.5f * scale + sgx, ecy - 17.5f * scale + sgy,
                                13.5f * scale, 9.8f * scale, -0.42f,
                                255, 255, 255, sa);
                // Brilho âmbar inferior direito
                fill_ellipse_aa(fb, w, h,
                                ex + 17.5f * scale + sgx * 0.5f, ecy + 5.5f * scale + sgy * 0.5f,
                                8.8f * scale, 6.2f * scale, -0.58f,
                                245, 186, 107, sa);
                // Pontinho âmbar menor
                fill_ellipse_aa(fb, w, h,
                                ex + 9.2f * scale + sgx * 0.5f, ecy + 17.5f * scale + sgy * 0.5f,
                                3.9f * scale, 3.8f * scale, 0.0f,
                                245, 186, 107, sa);
            }
        }
    }

    // Boca (#241410 + língua #EB8E82)
    const float mx = cx + gx * 0.62f;
    const float my = ey + 52.0f * scale + gy * 0.55f;

    if ((a.state == BENTO_FACE_SPEAKING && a.mouth_open > 0.12f) || a.yawn_amt > 0.20f) {
        const float lvl = std::max(a.mouth_open, a.yawn_amt * 0.95f);
        const float mrx = (16.0f + 7.5f * lvl) * scale;
        const float mry = (8.0f + 11.0f * lvl) * scale;
        fill_ellipse_aa(fb, w, h, mx, my + 2.0f * scale, mrx, mry, 0.0f, 36, 20, 16, 1.0f);
        if (mry > 7.0f * scale) {
            fill_tongue_in_mouth(fb, w, h, mx, my + 2.0f * scale, mrx, mry, 235, 142, 130);
        }
    } else if (a.curious_amt > 0.35f) {
        const float mrx = 10.5f * scale;
        const float mry = 11.5f * scale;
        fill_ellipse_aa(fb, w, h, mx, my + 4.0f * scale, mrx, mry, 0.0f, 36, 20, 16, 1.0f);
    } else if (a.state == BENTO_FACE_THINKING) {
        const float mrx = 11.5f * scale;
        const float mry = 6.5f * scale;
        fill_ellipse_aa(fb, w, h, mx + 4.0f * scale, my + 4.0f * scale, mrx, mry, 0.0f,
                        36, 20, 16, 1.0f);
    } else if (a.state == BENTO_FACE_LISTENING && a.mouth_open > 0.24f) {
        const float mrx = 12.5f * scale;
        const float mry = (6.0f + 5.5f * a.mouth_open) * scale;
        fill_ellipse_aa(fb, w, h, mx, my + 3.0f * scale, mrx, mry, 0.0f, 36, 20, 16, 1.0f);
    } else {
        // Sorriso clássico U (mais largo quando feliz, mais discreto dormindo)
        const float mw = (28.5f + 6.0f * a.happy_arcs - 7.0f * a.sleepy_amt) * scale;
        const float mh = (23.0f + 5.0f * a.happy_arcs - 11.0f * a.sleepy_amt) * scale;
        stroke_quad_bezier_aa(fb, w, h,
                              mx - mw, my - 5.0f * scale,
                              mx, my + mh,
                              mx + mw, my - 5.0f * scale,
                              3.8f * scale, 36, 20, 16);
    }

    // Zzz flutuando suavemente quando dormindo / cochilando (apenas no modo cheio)
    if (a.sleepy_amt > 0.30f && scale > 0.7f) {
        for (int i = 0; i < 3; ++i) {
            const float phase = std::fmod(a.t * 0.38f + i * 0.333f, 1.0f);
            const float zx = cx + (135.0f + phase * 36.0f + std::sin(phase * 6.28f) * 6.0f) * scale;
            const float zy = eye_y - (42.0f + phase * 68.0f) * scale;
            const float zsz = (12.0f + phase * 11.0f) * scale;
            const float fade = std::sin(phase * 3.1415926f) * a.sleepy_amt * 0.90f;
            draw_sleep_z(fb, w, h, zx, zy, zsz, fade);
        }
    }
}

// --- Main face state (used on Idle & Active screens) ---
lv_obj_t *s_face_img = nullptr;
lv_timer_t *s_face_timer = nullptr;
uint16_t *s_face_fb = nullptr;
uint16_t *s_face_bg_full = nullptr;
uint16_t *s_face_bg_compact = nullptr;
lv_image_dsc_t s_face_dsc = {};
bool s_face_compact = false;
DomeAnim s_face_anim;
int s_face_audio_level = 0;
int64_t s_face_last_us = 0;
int64_t s_face_speak_start_us = 0;

// --- Showcase modal state ---
lv_obj_t *s_panel = nullptr;
lv_obj_t *s_img = nullptr;
lv_obj_t *s_lbl_title = nullptr;
lv_obj_t *s_lbl_state = nullptr;
lv_obj_t *s_state_btns[5] = {};
lv_obj_t *s_state_lbls[5] = {};
lv_timer_t *s_timer = nullptr;
uint16_t *s_fb = nullptr;
uint16_t *s_bg_show = nullptr;
lv_image_dsc_t s_dsc = {};
DomeAnim s_show_anim;
int64_t s_last_us = 0;
int64_t s_speak_start_us = 0;

float calc_sine_speech(int64_t now_us, int64_t start_us)
{
    const float t_sec = static_cast<float>(now_us - start_us) * 1e-6f;
    const float env = 0.65f + 0.35f * std::sin(t_sec * 3.7f);
    const float mod = 0.5f + 0.5f * std::sin(t_sec * 10.5f) * env;
    return 0.18f + 0.82f * std::clamp(mod, 0.0f, 1.0f);
}

void update_face_speech(int64_t now_us)
{
    if (s_face_anim.state == BENTO_FACE_SPEAKING) {
        if (s_face_audio_level > 5) {
            s_face_anim.speech_lvl = 0.2f + 0.8f * std::clamp(s_face_audio_level / 100.0f, 0.0f, 1.0f);
        } else {
            s_face_anim.speech_lvl = calc_sine_speech(now_us, s_face_speak_start_us);
        }
    } else if (s_face_anim.state == BENTO_FACE_LISTENING) {
        s_face_anim.speech_lvl = std::clamp(s_face_audio_level / 100.0f, 0.0f, 1.0f);
    } else {
        s_face_anim.speech_lvl = 0.0f;
    }
}

// Estado de render incremental (chave da última imagem + caixa das features desenhadas)
struct RenderState {
    RenderKey key{};
    bool key_valid = false;   // false força novo render
    bool full = true;         // true = restaura/invalida o buffer inteiro
    Rect prev;                // caixa das features do último frame
};
RenderState s_face_rs;
RenderState s_show_rs;

// Renderiza só se a chave mudou. Restaura do fundo apenas a caixa anterior, desenha e
// invalida a união (anterior + atual) em coordenadas de tela.
void render_incremental(RenderState &rs, lv_obj_t *img, uint16_t *fb, const uint16_t *bg,
                        int w, int h, float cx, float eye_y, float scale,
                        bool compact, const DomeAnim &a)
{
    const RenderKey key = make_render_key(a, scale, compact);
    if (rs.key_valid && !rs.full && key == rs.key) return;

    Rect dirty;
    if (rs.full) {
        std::memcpy(fb, bg, static_cast<size_t>(w) * h * sizeof(uint16_t));
        dirty = Rect{0, 0, w - 1, h - 1};
    } else {
        restore_rect(fb, bg, w, h, rs.prev);
        dirty = rect_clamp(rs.prev, w, h);
    }

    g_bbox = Rect{};
    draw_bento_features(fb, w, h, cx, eye_y, scale, a);
    const Rect cur = rect_clamp(g_bbox, w, h);
    rs.prev = cur;
    rs.key = key;
    rs.key_valid = true;

    if (rs.full) {
        rs.full = false;
        lv_obj_invalidate(img);
        return;
    }
    dirty = rect_union(dirty, cur);
    if (dirty.empty()) return;

    lv_area_t coords;
    lv_obj_get_coords(img, &coords);
    lv_area_t area;
    area.x1 = coords.x1 + dirty.x0;
    area.y1 = coords.y1 + dirty.y0;
    area.x2 = coords.x1 + dirty.x1;
    area.y2 = coords.y1 + dirty.y1;
    lv_obj_invalidate_area(img, &area);
}

void render_face_now()
{
    if (!s_face_img || !s_face_fb) return;
    if (s_face_compact) {
        if (!s_face_bg_compact) return;
        render_incremental(s_face_rs, s_face_img, s_face_fb, s_face_bg_compact, kCompactW, kCompactH,
                           kCompactW * 0.5f, 58.0f, 0.42f, true, s_face_anim);
    } else {
        if (!s_face_bg_full) return;
        render_incremental(s_face_rs, s_face_img, s_face_fb, s_face_bg_full, kFullW, kFullH,
                           kFullW * 0.5f, 174.0f, 1.0f, false, s_face_anim);
    }
}

void render_showcase_now()
{
    if (!s_img || !s_fb || !s_bg_show) return;
    render_incremental(s_show_rs, s_img, s_fb, s_bg_show, kShowW, kShowH,
                       kShowW * 0.5f, 152.0f, 0.90f, false, s_show_anim);
}

// Instantâneo dos parâmetros animados para medir movimento entre frames
struct PoseSnap {
    float gx, gy, lid, mouth, misc;
};

PoseSnap snap_pose(const DomeAnim &a)
{
    return PoseSnap{a.gaze_x, a.gaze_y, a.eye_open_l + a.eye_open_r, a.mouth_open,
                    a.happy_arcs + a.sleepy_amt + a.yawn_amt + a.curious_amt};
}

// Em CALM sem piscada nem transição de pose, 15 fps bastam
bool face_is_calm(const DomeAnim &a, const PoseSnap &before, float dt)
{
    if (a.state != BENTO_FACE_CALM || a.blink_phase > 0.0f || a.blink_timer < 0.15f) return false;
    const PoseSnap now = snap_pose(a);
    const float m = (std::fabs(now.gx - before.gx) + std::fabs(now.gy - before.gy)) / 10.0f +
                    (std::fabs(now.lid - before.lid) + std::fabs(now.mouth - before.mouth) +
                     std::fabs(now.misc - before.misc)) / 1.5f;
    return (m / dt) < 1.0f;
}

uint32_t s_face_period_ms = 33;

void on_face_frame(lv_timer_t * /*t*/)
{
    if (s_panel != nullptr || !s_face_img || !s_face_fb || lv_obj_is_hidden(s_face_img)) {
        s_face_last_us = 0;
        return;
    }
    const int64_t now_us = esp_timer_get_time();
    const float dt = s_face_last_us > 0 ? static_cast<float>(now_us - s_face_last_us) * 1e-6f : (1.0f / 30.0f);
    s_face_last_us = now_us;

    update_face_speech(now_us);
    const PoseSnap before = snap_pose(s_face_anim);
    update_anim(s_face_anim, dt);
    render_face_now();

    const uint32_t want_ms = face_is_calm(s_face_anim, before, std::max(dt, 0.001f)) ? 66u : 33u;
    if (want_ms != s_face_period_ms && s_face_timer) {
        s_face_period_ms = want_ms;
        lv_timer_set_period(s_face_timer, want_ms);
    }
}

void on_face_delete(lv_event_t * /*e*/)
{
    if (s_face_timer) {
        lv_timer_delete(s_face_timer);
        s_face_timer = nullptr;
    }
    s_face_img = nullptr;
    s_face_dsc = {};
    if (s_face_fb) { heap_caps_free(s_face_fb); s_face_fb = nullptr; }
    if (s_face_bg_full) { heap_caps_free(s_face_bg_full); s_face_bg_full = nullptr; }
    if (s_face_bg_compact) { heap_caps_free(s_face_bg_compact); s_face_bg_compact = nullptr; }
    s_face_last_us = 0;
    s_face_rs = RenderState{};
    s_face_period_ms = 33;
}

void sync_showcase_ui()
{
    if (!s_panel) return;
    const int st_idx = std::clamp(static_cast<int>(s_show_anim.state), 0, 4);
    lv_label_set_text(s_lbl_state, kStates[st_idx].title);
    for (int i = 0; i < 5; ++i) {
        const bool active = (i == st_idx);
        lv_obj_set_style_bg_color(s_state_btns[i], active ? lv_color_hex(COL_AMBER) : lv_color_hex(COL_SURFACE), 0);
        lv_obj_set_style_border_color(s_state_btns[i], active ? lv_color_hex(COL_AMBER) : lv_color_hex(COL_DIVIDER), 0);
        lv_obj_set_style_text_color(s_state_lbls[i], active ? lv_color_black() : lv_color_hex(COL_MUTED), 0);
    }
}

void on_show_frame(lv_timer_t * /*t*/)
{
    const int64_t now_us = esp_timer_get_time();
    const float dt = s_last_us > 0 ? static_cast<float>(now_us - s_last_us) * 1e-6f : (1.0f / 30.0f);
    s_last_us = now_us;

    if (s_show_anim.state == BENTO_FACE_SPEAKING) {
        s_show_anim.speech_lvl = calc_sine_speech(now_us, s_speak_start_us);
    } else if (s_show_anim.state == BENTO_FACE_LISTENING) {
        s_show_anim.speech_lvl = 0.55f;
    } else {
        s_show_anim.speech_lvl = 0.0f;
    }
    update_anim(s_show_anim, dt);
    render_showcase_now();
}

void on_close(lv_event_t * /*e*/)
{
    bento_showcase_close();
}

void on_state_btn(lv_event_t *e)
{
    const int idx = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    bento_showcase_set(0, static_cast<bento_face_state_t>(idx));
}

}  // namespace

extern "C" {

void bento_init(void)
{
    s_face_anim = DomeAnim{};
    s_show_anim = DomeAnim{};
}

int bento_character_count(void)
{
    return 1;
}

const char *bento_character_name(int idx)
{
    (void)idx;
    return "Bento";
}

int bento_get_character(void)
{
    return 0;
}

void bento_set_character(int idx)
{
    (void)idx;
}

lv_obj_t *bento_face_create(lv_obj_t *parent, int size_px)
{
    (void)size_px;
    if (!parent) return nullptr;
    if (s_face_img) {
        lv_obj_delete(s_face_img);
    }

    s_face_fb = static_cast<uint16_t *>(
        heap_caps_calloc(static_cast<size_t>(kFullW) * kFullH, sizeof(uint16_t), MALLOC_CAP_SPIRAM));
    s_face_bg_full = static_cast<uint16_t *>(
        heap_caps_calloc(static_cast<size_t>(kFullW) * kFullH, sizeof(uint16_t), MALLOC_CAP_SPIRAM));
    s_face_bg_compact = static_cast<uint16_t *>(
        heap_caps_calloc(static_cast<size_t>(kCompactW) * kCompactH, sizeof(uint16_t), MALLOC_CAP_SPIRAM));

    if (!s_face_fb || !s_face_bg_full || !s_face_bg_compact) {
        ESP_LOGE(TAG, "Falha ao alocar framebuffers Bento dome na PSRAM");
        if (s_face_fb) { heap_caps_free(s_face_fb); s_face_fb = nullptr; }
        if (s_face_bg_full) { heap_caps_free(s_face_bg_full); s_face_bg_full = nullptr; }
        if (s_face_bg_compact) { heap_caps_free(s_face_bg_compact); s_face_bg_compact = nullptr; }
        return nullptr;
    }

    bake_dome_backdrop(s_face_bg_full, kFullW, kFullH,
                       kFullW * 0.5f, 304.0f, 316.0f, 290.0f);
    bake_dome_backdrop(s_face_bg_compact, kCompactW, kCompactH,
                       kCompactW * 0.5f, 114.0f, 112.0f, 108.0f);

    s_face_compact = false;
    s_face_dsc = {};
    s_face_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    s_face_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    s_face_dsc.header.flags = 0;
    s_face_dsc.header.w = kFullW;
    s_face_dsc.header.h = kFullH;
    s_face_dsc.header.stride = kFullW * sizeof(uint16_t);
    s_face_dsc.data_size = static_cast<uint32_t>(kFullW) * kFullH * sizeof(uint16_t);
    s_face_dsc.data = reinterpret_cast<const uint8_t *>(s_face_fb);

    s_face_img = lv_image_create(parent);
    lv_obj_set_size(s_face_img, kFullW, kFullH);
    lv_image_set_src(s_face_img, &s_face_dsc);
    lv_obj_set_style_bg_color(s_face_img, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_face_img, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_face_img, 0, 0);
    lv_obj_set_style_pad_all(s_face_img, 0, 0);
    lv_obj_set_scrollable(s_face_img, false);
    lv_obj_add_event_cb(s_face_img, on_face_delete, LV_EVENT_DELETE, nullptr);

    s_face_last_us = esp_timer_get_time();
    s_face_speak_start_us = s_face_last_us;
    s_face_anim.state = BENTO_FACE_CALM;
    s_face_anim.rng ^= static_cast<uint32_t>(s_face_last_us);
    s_face_rs = RenderState{};  // buffer recém-alocado: primeiro render é completo
    s_face_period_ms = 33;
    render_face_now();

    s_face_timer = lv_timer_create(on_face_frame, 33, nullptr);
    return s_face_img;
}

void bento_face_set_compact(bool compact)
{
    if (!s_face_img || !s_face_fb || compact == s_face_compact) return;
    s_face_compact = compact;
    const uint32_t w = compact ? kCompactW : kFullW;
    const uint32_t h = compact ? kCompactH : kFullH;
    s_face_dsc.header.w = w;
    s_face_dsc.header.h = h;
    s_face_dsc.header.stride = w * sizeof(uint16_t);
    s_face_dsc.data_size = w * h * sizeof(uint16_t);
    lv_obj_set_size(s_face_img, static_cast<int32_t>(w), static_cast<int32_t>(h));
    lv_image_set_src(s_face_img, &s_face_dsc);
    s_face_rs.full = true;  // layout do buffer mudou: restaura e invalida tudo
    render_face_now();
}

void bento_face_next_idle_pose(void)
{
    pick_next_idle_mood(s_face_anim, true);
}

void bento_face_set_state(bento_face_state_t st, int audio_level_0_100)
{
    if (st < BENTO_FACE_SLEEPING || st > BENTO_FACE_CALM) return;
    if (st != s_face_anim.state) {
        s_face_anim.state = st;
        s_face_rs.key_valid = false;  // mudança de estado sempre re-renderiza
        if (st == BENTO_FACE_SPEAKING) {
            s_face_speak_start_us = esp_timer_get_time();
        }
    }
    s_face_audio_level = audio_level_0_100;
    update_face_speech(esp_timer_get_time());
}

void bento_showcase_open(const lv_font_t *font_title, const lv_font_t *font_small)
{
    if (s_panel) return;

    const lv_font_t *f_title = font_title ? font_title : &font_inter_24;
    const lv_font_t *f_small = font_small ? font_small : &font_inter_20;

    s_fb = static_cast<uint16_t *>(
        heap_caps_calloc(static_cast<size_t>(kShowW) * kShowH, sizeof(uint16_t), MALLOC_CAP_SPIRAM));
    s_bg_show = static_cast<uint16_t *>(
        heap_caps_calloc(static_cast<size_t>(kShowW) * kShowH, sizeof(uint16_t), MALLOC_CAP_SPIRAM));
    if (!s_fb || !s_bg_show) {
        ESP_LOGE(TAG, "Falha ao alocar framebuffer bento showcase na PSRAM");
        if (s_fb) { heap_caps_free(s_fb); s_fb = nullptr; }
        if (s_bg_show) { heap_caps_free(s_bg_show); s_bg_show = nullptr; }
        return;
    }

    bake_dome_backdrop(s_bg_show, kShowW, kShowH,
                       kShowW * 0.5f, 274.0f, 294.0f, 260.0f);

    s_dsc = {};
    s_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    s_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    s_dsc.header.flags = 0;
    s_dsc.header.w = kShowW;
    s_dsc.header.h = kShowH;
    s_dsc.header.stride = kShowW * sizeof(uint16_t);
    s_dsc.data_size = static_cast<uint32_t>(kShowW) * kShowH * sizeof(uint16_t);
    s_dsc.data = reinterpret_cast<const uint8_t *>(s_fb);

    s_panel = ui_panel_fullscreen(lv_layer_top());
    lv_obj_set_clickable(s_panel, true);
    lv_obj_set_scrollable(s_panel, false);

    s_lbl_title = lv_label_create(s_panel);
    lv_obj_set_style_text_font(s_lbl_title, f_title, 0);
    lv_obj_set_style_text_color(s_lbl_title, lv_color_hex(COL_IVORY), 0);
    lv_label_set_text(s_lbl_title, "Bento");
    lv_obj_set_pos(s_lbl_title, 22, 16);

    s_lbl_state = lv_label_create(s_panel);
    lv_obj_set_style_text_font(s_lbl_state, f_small, 0);
    lv_obj_set_style_text_color(s_lbl_state, lv_color_hex(COL_AMBER), 0);
    lv_obj_set_pos(s_lbl_state, 22, 52);

    lv_obj_t *btn_close = ui_button(s_panel, 96, 46, 23, COL_SURFACE, COL_DIVIDER, 1, f_small, COL_AMBER, "Voltar",
        on_close, nullptr);
    lv_obj_set_style_pad_all(btn_close, 0, 0);
    lv_obj_align(btn_close, LV_ALIGN_TOP_RIGHT, -16, 16);

    lv_obj_t *row1 = lv_obj_create(s_panel);
    lv_obj_remove_style_all(row1);
    lv_obj_set_size(row1, 444, 48);
    lv_obj_set_pos(row1, 18, 92);
    lv_obj_set_flex_flow(row1, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row1, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    for (int i = 0; i < 3; ++i) {
        s_state_btns[i] = ui_button(row1, 140, 46, 14, COL_SURFACE, COL_DIVIDER, 1, f_small, COL_MUTED, kStates[i].button,
            on_state_btn, reinterpret_cast<void *>(static_cast<intptr_t>(i)));
        lv_obj_set_style_pad_all(s_state_btns[i], 0, 0);
        s_state_lbls[i] = lv_obj_get_child(s_state_btns[i], 0);
    }

    lv_obj_t *row2 = lv_obj_create(s_panel);
    lv_obj_remove_style_all(row2);
    lv_obj_set_size(row2, 300, 48);
    lv_obj_set_pos(row2, 90, 148);
    lv_obj_set_flex_flow(row2, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row2, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    for (int i = 3; i < 5; ++i) {
        s_state_btns[i] = ui_button(row2, 140, 46, 14, COL_SURFACE, COL_DIVIDER, 1, f_small, COL_MUTED, kStates[i].button,
            on_state_btn, reinterpret_cast<void *>(static_cast<intptr_t>(i)));
        lv_obj_set_style_pad_all(s_state_btns[i], 0, 0);
        s_state_lbls[i] = lv_obj_get_child(s_state_btns[i], 0);
    }

    s_img = lv_image_create(s_panel);
    lv_image_set_src(s_img, &s_dsc);
    lv_obj_set_size(s_img, kShowW, kShowH);
    lv_obj_set_pos(s_img, 0, 480 - kShowH);

    s_show_anim = DomeAnim{};
    s_show_anim.state = BENTO_FACE_CALM;
    s_show_rs = RenderState{};  // buffer recém-alocado: primeiro render é completo
    s_last_us = esp_timer_get_time();
    s_speak_start_us = s_last_us;
    sync_showcase_ui();
    render_showcase_now();

    s_timer = lv_timer_create(on_show_frame, 33, nullptr);
}

void bento_showcase_close(void)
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
    for (int i = 0; i < 5; ++i) {
        s_state_btns[i] = nullptr;
        s_state_lbls[i] = nullptr;
    }
    s_dsc = {};
    if (s_fb) { heap_caps_free(s_fb); s_fb = nullptr; }
    if (s_bg_show) { heap_caps_free(s_bg_show); s_bg_show = nullptr; }
    s_last_us = 0;
}

bool bento_showcase_is_open(void)
{
    return s_panel != nullptr;
}

void bento_showcase_set(int char_idx, bento_face_state_t st)
{
    (void)char_idx;
    if (st >= BENTO_FACE_SLEEPING && st <= BENTO_FACE_CALM) {
        if (st != s_show_anim.state) {
            s_show_anim.state = st;
            s_show_rs.key_valid = false;
            if (st == BENTO_FACE_SPEAKING) s_speak_start_us = esp_timer_get_time();
        }
    }
    if (s_panel) {
        sync_showcase_ui();
        render_showcase_now();
    }
}



// ============================================================================
// Animacoes de Encerramento dos Agentes (Tela Inteira)
// ============================================================================

namespace {

constexpr int kAnimW = 480;
constexpr int kAnimH = 340;

lv_obj_t *s_res_panel = nullptr;
lv_obj_t *s_res_img = nullptr;
lv_obj_t *s_res_lbl_titulo = nullptr;
lv_obj_t *s_res_lbl_sub = nullptr;
uint16_t *s_res_fb = nullptr;
uint16_t *s_res_bg = nullptr;
lv_image_dsc_t s_res_dsc{};
int64_t s_res_start_us = 0;
uint8_t s_res_prov = 0;
bento_result_type_t s_res_type = BENTO_RESULT_DONE;
char s_res_projeto[48] = {0};

void draw_x_eye(uint16_t *fb, int w, int h, float cx, float cy, float r, float thickness)
{
    const float d = r * 0.7071f;
    const float half_w = thickness * 0.5f;
    stroke_segment_aa(fb, w, h, cx - d, cy - d, cx + d, cy + d, half_w, 36, 20, 16);
    stroke_segment_aa(fb, w, h, cx - d, cy + d, cx + d, cy - d, half_w, 36, 20, 16);
}

void render_resultado_frame(float progresso_s)
{
    if (!s_res_fb || !s_res_bg) return;
    std::memcpy(s_res_fb, s_res_bg, static_cast<size_t>(kAnimW) * kAnimH * sizeof(uint16_t));

    const float cx = kAnimW * 0.5f;
    float dome_offset_y = 0.0f;

    // Na falha, Bento abaixa apos aparecer (entrada 240ms, depois abaixa)
    if (s_res_type == BENTO_RESULT_FAILED) {
        if (progresso_s > 0.24f) {
            float t_abaixa = std::clamp((progresso_s - 0.24f) / 0.6f, 0.0f, 1.0f);
            float smooth = t_abaixa * t_abaixa * (3.0f - 2.0f * t_abaixa);
            dome_offset_y = 28.0f * smooth;
        }
    }

    const float cy = 190.0f + dome_offset_y;
    const float eye_dx = 109.0f;
    const float eye_r = 40.5f;

    if (s_res_type == BENTO_RESULT_DONE) {
        // Concluido: Rosto feliz (^ ^), bochechas coradas, sorriso largo
        fill_ellipse_aa(s_res_fb, kAnimW, kAnimH, cx - 140.0f, cy + 24.0f, 24.0f, 15.0f, 0.0f, 245, 140, 110, 0.55f);
        fill_ellipse_aa(s_res_fb, kAnimW, kAnimH, cx + 140.0f, cy + 24.0f, 24.0f, 15.0f, 0.0f, 245, 140, 110, 0.55f);

        for (int side = -1; side <= 1; side += 2) {
            const float ex = cx + side * eye_dx;
            const float w_lid = eye_r * 0.90f;
            stroke_quad_bezier_aa(s_res_fb, kAnimW, kAnimH,
                                  ex - w_lid, cy + 6.0f,
                                  ex, cy - 22.0f,
                                  ex + w_lid, cy + 6.0f,
                                  4.5f, 36, 20, 16);
        }

        const float mw = 36.0f;
        const float mh = 28.0f;
        stroke_quad_bezier_aa(s_res_fb, kAnimW, kAnimH,
                              cx - mw, cy + 48.0f,
                              cx, cy + 48.0f + mh,
                              cx + mw, cy + 48.0f,
                              4.0f, 36, 20, 16);

    } else if (s_res_type == BENTO_RESULT_FAILED) {
        // Falhou: Bento triste se abaixando, olhos caidos/tristes, boquinha triste para baixo
        for (int side = -1; side <= 1; side += 2) {
            const float ex = cx + side * eye_dx;
            const float w_lid = eye_r * 0.88f;
            stroke_quad_bezier_aa(s_res_fb, kAnimW, kAnimH,
                                  ex - w_lid, cy - 4.0f,
                                  ex, cy + 18.0f,
                                  ex + w_lid, cy - 4.0f,
                                  4.5f, 36, 20, 16);
        }

        const float mw = 26.0f;
        const float mh = 16.0f;
        stroke_quad_bezier_aa(s_res_fb, kAnimW, kAnimH,
                              cx - mw, cy + 66.0f + mh,
                              cx, cy + 66.0f,
                              cx + mw, cy + 66.0f + mh,
                              3.8f, 36, 20, 16);

    } else { // BENTO_RESULT_CANCELED
        // Cancelado: Olhos em X (X X) e boca reta/neutra
        for (int side = -1; side <= 1; side += 2) {
            const float ex = cx + side * eye_dx;
            draw_x_eye(s_res_fb, kAnimW, kAnimH, ex, cy, 26.0f, 4.5f);
        }

        stroke_segment_aa(s_res_fb, kAnimW, kAnimH,
                          cx - 22.0f, cy + 62.0f,
                          cx + 22.0f, cy + 62.0f,
                          1.9f, 36, 20, 16);
    }

    if (s_res_img) lv_obj_invalidate(s_res_img);
}

void ao_toque_resultado(lv_event_t * /*e*/)
{
    bento_resultado_anim_avancar();
}

} // namespace

void bento_resultado_anim_fechar(void)
{
    if (s_res_panel) {
        lv_obj_delete(s_res_panel);
        s_res_panel = nullptr;
    }
    s_res_img = nullptr;
    s_res_lbl_titulo = nullptr;
    s_res_lbl_sub = nullptr;
    if (s_res_fb) { heap_caps_free(s_res_fb); s_res_fb = nullptr; }
    if (s_res_bg) { heap_caps_free(s_res_bg); s_res_bg = nullptr; }
    s_res_dsc = {};
    s_res_start_us = 0;
}

void bento_resultado_anim_tocar(uint8_t provedor, bento_result_type_t resultado, const char *projeto)
{
    bento_resultado_anim_fechar();

    s_res_prov = provedor;
    s_res_type = resultado;
    if (projeto && projeto[0]) strlcpy(s_res_projeto, projeto, sizeof(s_res_projeto));
    else s_res_projeto[0] = '\0';

    s_res_panel = ui_panel_fullscreen(lv_layer_top());
    lv_obj_set_scrollable(s_res_panel, false);
    lv_obj_set_clickable(s_res_panel, true);
    lv_obj_add_event_cb(s_res_panel, ao_toque_resultado, LV_EVENT_CLICKED, nullptr);

    // Claude ambar 0xD97757, Codex violeta 0xA855F7, Antigravity verde 0x3FB950
    uint32_t cor_agente = 0xD97757;
    const char *nome_agente = "Claude";
    if (provedor == 1) {
        cor_agente = 0xA855F7;
        nome_agente = "Codex";
    } else if (provedor == 2) {
        cor_agente = 0x3FB950;
        nome_agente = "Antigravity";
    }

    const char *titulo_resultado = "Concluido";
    if (resultado == BENTO_RESULT_FAILED) titulo_resultado = "Falhou";
    else if (resultado == BENTO_RESULT_CANCELED) titulo_resultado = "Cancelado";

    // Textos no topo centralizados
    s_res_lbl_titulo = ui_label(s_res_panel, &font_inter_36, cor_agente, titulo_resultado);
    lv_obj_set_style_text_align(s_res_lbl_titulo, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_res_lbl_titulo, LV_ALIGN_TOP_MID, 0, 36);

    char sub[96];
    if (s_res_projeto[0]) snprintf(sub, sizeof(sub), "%s · %s", nome_agente, s_res_projeto);
    else snprintf(sub, sizeof(sub), "%s", nome_agente);
    s_res_lbl_sub = ui_label(s_res_panel, &font_inter_24, COL_MUTED, sub);
    lv_obj_set_style_text_align(s_res_lbl_sub, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_res_lbl_sub, LV_ALIGN_TOP_MID, 0, 82);

    // Framebuffer alocado na PSRAM para o domo do Bento
    s_res_fb = static_cast<uint16_t *>(
        heap_caps_calloc(static_cast<size_t>(kAnimW) * kAnimH, sizeof(uint16_t), MALLOC_CAP_SPIRAM));
    s_res_bg = static_cast<uint16_t *>(
        heap_caps_calloc(static_cast<size_t>(kAnimW) * kAnimH, sizeof(uint16_t), MALLOC_CAP_SPIRAM));

    if (!s_res_fb || !s_res_bg) {
        ESP_LOGE("bento_ui", "Falha ao alocar framebuffers de animacao de resultado na PSRAM");
        bento_resultado_anim_fechar();
        return;
    }

    bake_dome_backdrop(s_res_bg, kAnimW, kAnimH, kAnimW * 0.5f, 320.0f, 316.0f, 290.0f);

    s_res_dsc = {};
    s_res_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    s_res_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    s_res_dsc.header.flags = 0;
    s_res_dsc.header.w = kAnimW;
    s_res_dsc.header.h = kAnimH;
    s_res_dsc.header.stride = kAnimW * sizeof(uint16_t);
    s_res_dsc.data_size = static_cast<uint32_t>(kAnimW) * kAnimH * sizeof(uint16_t);
    s_res_dsc.data = reinterpret_cast<const uint8_t *>(s_res_fb);

    s_res_img = lv_image_create(s_res_panel);
    lv_obj_set_size(s_res_img, kAnimW, kAnimH);
    lv_image_set_src(s_res_img, &s_res_dsc);
    lv_obj_set_pos(s_res_img, 0, 480 - kAnimH);
    lv_obj_set_scrollable(s_res_img, false);
    lv_obj_set_clickable(s_res_img, false);

    s_res_start_us = esp_timer_get_time();
    render_resultado_frame(0.0f);
}

void bento_resultado_anim_avancar(void)
{
    if (s_res_panel) {
        bento_resultado_anim_fechar();
    }
}

bool bento_resultado_anim_ativa(void)
{
    return s_res_panel != nullptr;
}

void bento_resultado_anim_tick(void)
{
    if (!s_res_panel) return;
    int64_t agora = esp_timer_get_time();
    float decorrido_s = static_cast<float>(agora - s_res_start_us) * 1e-6f;
    if (decorrido_s >= 3.0f) {
        bento_resultado_anim_avancar();
        return;
    }
    render_resultado_frame(decorrido_s);
}

}  // extern "C"
