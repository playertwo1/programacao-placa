// Navegacao v2: faixa Uso · Agentes · Descanso · Tarefas · Alarmes · Agenda,
// pilha de "voltar" para detalhes e gesto detectado no nivel do indev.
//
// O LVGL so envia PRESSED/RELEASED ao indev (PRESSING vai so ao objeto), entao o
// deslocamento durante o toque e acompanhado por um lv_timer curto.
//
// Quem fecha detalhes: as funcoes close() das paginas apagam os proprios detalhes;
// nav_goto() apenas esvazia a pilha de "voltar" sem chamar nada.
#include "nav.h"
#include "descanso_eco.h"
#include "ui_common.h"

#include <stdlib.h>
#include <string.h>

#define SWIPE_MIN   90
#define SWIPE_CROSS 80
#define STACK_MAX   8
#define SLIDE_MS    240
#define EDGE_MS     150

static nav_page_ops_t s_ops[NAV_PAGINAS];
static bool s_has_ops[NAV_PAGINAS];
static nav_page_t s_cur = NAV_DESCANSO;
static nav_back_fn s_stack[STACK_MAX];
static int s_stack_n = 0;
static int s_block = 0;
static bool s_lateral_livre = false;
static void (*s_lateral_fn)(int) = NULL;
static bool (*s_idle_fn)(void) = NULL;
static void (*s_down_fn)(void) = NULL;

static lv_indev_t *s_indev = NULL;
static bool s_active = false;
static bool s_consumed = false;
static lv_point_t s_start;
static lv_obj_t *s_edge = NULL;

// Chamada por ui_common.c (declarada la como extern: nav.h esta congelado).

void nav_register_page(nav_page_t p, const nav_page_ops_t *ops)
{
    if (p >= NAV_PAGINAS || !ops) return;
    s_ops[p] = *ops;
    s_has_ops[p] = true;
}

nav_page_t nav_current(void) { return s_cur; }
bool nav_in_detail(void) { return s_stack_n > 0; }
bool nav_gesture_consumed(void) { return s_consumed; }
void nav_mark_consumed(void) { s_consumed = true; }

void nav_lateral_livre(bool on, void (*lateral)(int dir))
{
    s_lateral_livre = on;
    s_lateral_fn = on ? lateral : NULL;
}

void nav_block(bool on)
{
    if (on) s_block++;
    else if (s_block > 0) s_block--;
}

void nav_set_idle_provider(bool (*is_idle)(void)) { s_idle_fn = is_idle; }
void nav_set_swipe_down(void (*fn)(void)) { s_down_fn = fn; }

void nav_push_back(nav_back_fn fn)
{
    if (!fn) return;
    if (s_stack_n >= STACK_MAX) {
        memmove(&s_stack[0], &s_stack[1], (STACK_MAX - 1) * sizeof(s_stack[0]));
        s_stack_n = STACK_MAX - 1;
    }
    s_stack[s_stack_n++] = fn;
}

void nav_pop_back(nav_back_fn fn)
{
    for (int i = s_stack_n - 1; i >= 0; i--) {
        if (s_stack[i] == fn) {
            memmove(&s_stack[i], &s_stack[i + 1], (s_stack_n - i - 1) * sizeof(s_stack[0]));
            s_stack_n--;
            return;
        }
    }
}

bool nav_back(void)
{
    if (s_stack_n <= 0) return false;
    nav_back_fn fn = s_stack[--s_stack_n];
    if (fn) fn();
    return true;
}

void nav_reset(void)
{
    s_cur = NAV_DESCANSO;
    s_stack_n = 0;
    // s_block fica: cada dono (P2, SD, tarefas, alarmes) libera no proprio close.
}

// --- Movimento ---------------------------------------------------------------
static void anim_x_cb(void *obj, int32_t v) { lv_obj_set_x((lv_obj_t *)obj, v); }

static void slide_in(lv_obj_t *panel, int from_x)
{
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, panel);
    lv_anim_set_exec_cb(&a, anim_x_cb);
    lv_anim_set_values(&a, from_x, 0);
    lv_anim_set_duration(&a, SLIDE_MS);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);
}

static void edge_timer_cb(lv_timer_t *t)
{
    if (s_edge) lv_obj_delete(s_edge);
    s_edge = NULL;
    lv_timer_delete(t);
}

// Barra marfim de 4x64 px na borda, por 150 ms: "nao ha mais paginas deste lado".
static void edge_feedback(bool right_edge)
{
    if (s_edge) return;
    s_edge = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_edge);
    lv_obj_set_size(s_edge, 4, 64);
    lv_obj_set_pos(s_edge, right_edge ? 476 : 0, 208);
    lv_obj_set_style_radius(s_edge, 2, 0);
    lv_obj_set_style_bg_color(s_edge, lv_color_hex(COL_IVORY), 0);
    lv_obj_set_style_bg_opa(s_edge, LV_OPA_COVER, 0);
    lv_obj_remove_flag(s_edge, LV_OBJ_FLAG_CLICKABLE);
    lv_timer_t *t = lv_timer_create(edge_timer_cb, EDGE_MS, NULL);
    lv_timer_set_repeat_count(t, 1);
}

static void switch_to(nav_page_t t, int dir)
{
    if (t >= NAV_PAGINAS) return;
    if (s_cur != NAV_DESCANSO && s_has_ops[s_cur] && s_ops[s_cur].close) s_ops[s_cur].close();
    s_cur = t;
    s_stack_n = 0;
    if (t == NAV_DESCANSO || !s_has_ops[t] || !s_ops[t].open) return;
    lv_obj_t *top = lv_layer_top();
    uint32_t antes = lv_obj_get_child_count(top);
    s_ops[t].open();
    uint32_t depois = lv_obj_get_child_count(top);
    if (depois > antes) {
        lv_obj_t *painel = lv_obj_get_child(top, (int32_t)depois - 1);
        if (painel) {
            lv_obj_set_x(painel, dir >= 0 ? 480 : -480);
            slide_in(painel, dir >= 0 ? 480 : -480);
        }
    }
}

void nav_goto(nav_page_t p)
{
    if (p >= NAV_PAGINAS) return;
    if (p == s_cur) { s_stack_n = 0; return; }
    switch_to(p, p > s_cur ? 1 : -1);
}

// --- Gesto -------------------------------------------------------------------
typedef enum { G_LEFT, G_RIGHT, G_DOWN } gesto_t;

// Retorna true se o gesto foi tratado (e o toque deve ser consumido).
static bool dispatch(gesto_t g)
{
    if (s_block > 0 || descanso_eco_ativo()) return false;
    bool idle = s_idle_fn ? s_idle_fn() : true;
    if (s_cur == NAV_DESCANSO && s_stack_n == 0 && !idle) return false;

    if (s_lateral_livre && s_stack_n == 0 && g != G_DOWN) {
        if (s_lateral_fn) s_lateral_fn(g == G_LEFT ? 1 : -1);
        return true;
    }

    if (s_stack_n > 0) {
        // Vertical fica com a rolagem das listas do detalhe.
        if (g == G_DOWN) return false;
        if (g == G_RIGHT) {
            nav_back();
        }
        return true;
    }
    if (g == G_DOWN) {
        if (s_cur != NAV_DESCANSO || !s_down_fn) return false;
        s_down_fn();
        return true;
    }
    int alvo = (int)s_cur + (g == G_LEFT ? 1 : -1);
    if (alvo < 0 || alvo >= NAV_PAGINAS) {
        edge_feedback(g == G_LEFT);
        return true;
    }
    switch_to((nav_page_t)alvo, g == G_LEFT ? 1 : -1);
    return true;
}

static void on_touch_event(lv_event_t *e)
{
    lv_indev_t *indev = lv_event_get_target(e);
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED) {
        s_indev = indev;  // pode haver mais de um (touch real e o virtual do harness)
        lv_indev_get_point(indev, &s_start);
        s_active = true;
        s_consumed = false;
    } else if (code == LV_EVENT_RELEASED) {
        s_active = false;
    }
}

static void poll_cb(lv_timer_t *t)
{
    (void)t;
    if (!s_indev || !s_active || s_consumed) return;
    if (lv_indev_get_state(s_indev) != LV_INDEV_STATE_PRESSED) {
        s_active = false;
        return;
    }
    lv_point_t p;
    lv_indev_get_point(s_indev, &p);
    int dx = p.x - s_start.x;
    int dy = p.y - s_start.y;
    gesto_t g;
    if (abs(dx) >= SWIPE_MIN && abs(dy) <= SWIPE_CROSS) g = dx < 0 ? G_LEFT : G_RIGHT;
    else if (dy >= SWIPE_MIN && abs(dx) <= SWIPE_CROSS) g = G_DOWN;
    else return;

    if (dispatch(g)) {
        s_consumed = true;
        s_active = false;
        lv_indev_wait_release(s_indev);
    }
}

void nav_init(lv_indev_t *touch)
{
    static bool timer_criado = false;
    if (!s_indev) s_indev = touch;
    if (touch) lv_indev_add_event_cb(touch, on_touch_event, LV_EVENT_PRESSED, NULL);
    if (touch) lv_indev_add_event_cb(touch, on_touch_event, LV_EVENT_RELEASED, NULL);
    if (!timer_criado) {
        timer_criado = true;
        lv_timer_create(poll_cb, 16, NULL);
    }
}

// --- Pontos da faixa ---------------------------------------------------------
lv_obj_t *nav_dots_create(lv_obj_t *parent, nav_page_t p, bool on_light)
{
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_remove_style_all(box);
    int w = (NAV_PAGINAS > 0) ? ((NAV_PAGINAS - 1) * 14 + 8) : 8;
    lv_obj_set_size(box, w, 8);
    lv_obj_set_pos(box, (480 - w) / 2, 445);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    for (int i = 0; i < NAV_PAGINAS; i++) {
        lv_obj_t *d = lv_obj_create(box);
        lv_obj_remove_style_all(d);
        lv_obj_set_size(d, 8, 8);
        lv_obj_set_pos(d, i * 14, 0);
        lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
        lv_obj_remove_flag(d, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        bool atual = (i == (int)p);
        if (on_light) {
            lv_obj_set_style_border_width(d, 1, 0);
            lv_obj_set_style_border_color(d, lv_color_hex(0x34252B), 0);
            lv_obj_set_style_bg_color(d, lv_color_hex(0x34252B), 0);
            lv_obj_set_style_bg_opa(d, atual ? LV_OPA_COVER : LV_OPA_20, 0);
        } else {
            lv_obj_set_style_bg_color(d, lv_color_hex(atual ? COL_IVORY : COL_MUTED), 0);
            lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
        }
    }
    lv_obj_move_foreground(box);
    return box;
}
