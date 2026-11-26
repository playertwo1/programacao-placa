#include "tasks_ui.h"
#include <stdio.h>
#include <string.h>
#include "esp_attr.h"
#include "fonts.h"
#include "lvgl.h"

#define MAX_TASKS 32

typedef struct {
    char title[96];
    bool done;
} task_item_t;

static EXT_RAM_BSS_ATTR task_item_t s_tasks[MAX_TASKS];
static int s_count = 0;

static lv_obj_t *s_panel = NULL;
static lv_obj_t *s_sub = NULL;
static lv_obj_t *s_list = NULL;

static lv_obj_t *make_label(lv_obj_t *parent, const lv_font_t *font, uint32_t hex, const char *text)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(hex), 0);
    lv_label_set_text(l, text);
    return l;
}

static void update_subtitle(void)
{
    if (!s_sub) return;
    int pending = tasks_pending_count();
    if (pending == 0) {
        lv_label_set_text(s_sub, "Tudo em dia");
    } else if (pending == 1) {
        lv_label_set_text(s_sub, "1 pendente");
    } else {
        char buf[32];
        snprintf(buf, sizeof(buf), "%d pendentes", pending);
        lv_label_set_text(s_sub, buf);
    }
}

static void apply_row_state(lv_obj_t *box, lv_obj_t *check, lv_obj_t *lbl, bool done)
{
    if (done) {
        lv_obj_set_style_bg_color(box, lv_color_hex(0xE99A3D), 0);
        lv_obj_set_style_border_color(box, lv_color_hex(0xE99A3D), 0);
        lv_label_set_text(check, LV_SYMBOL_OK);
        lv_obj_center(check);
        lv_obj_set_style_text_color(lbl, lv_color_hex(0xAAA6A0), 0);
    } else {
        lv_obj_set_style_bg_color(box, lv_color_black(), 0);
        lv_obj_set_style_border_color(box, lv_color_hex(0xAAA6A0), 0);
        lv_label_set_text(check, "");
        lv_obj_set_style_text_color(lbl, lv_color_hex(0xF3EEE6), 0);
    }
}

static void on_back(lv_event_t *e)
{
    (void)e;
    tasks_ui_close();
}

static void on_row_click(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= s_count) return;

    s_tasks[i].done = !s_tasks[i].done;

    lv_obj_t *row = lv_event_get_current_target(e);
    lv_obj_t *box = lv_obj_get_child(row, 0);
    lv_obj_t *check = lv_obj_get_child(box, 0);
    lv_obj_t *lbl = lv_obj_get_child(row, 1);
    apply_row_state(box, check, lbl, s_tasks[i].done);
    update_subtitle();
}

void tasks_init(void)
{
    s_count = 0;
    tasks_add("Comprar café e pão na padaria");
    tasks_add("Revisar anotações da reunião");
    tasks_add("Regar as plantas da varanda");
    tasks_add("Pagar a conta de energia");
    tasks_add("Confirmar consulta médica às 15h");
}

int tasks_pending_count(void)
{
    int pending = 0;
    for (int i = 0; i < s_count; i++) {
        if (!s_tasks[i].done) pending++;
    }
    return pending;
}

int tasks_total_count(void)
{
    return s_count;
}

bool tasks_add(const char *title)
{
    if (s_count >= MAX_TASKS || !title || !title[0]) return false;
    strlcpy(s_tasks[s_count].title, title, sizeof(s_tasks[s_count].title));
    s_tasks[s_count].done = false;
    s_count++;
    return true;
}

void tasks_ui_open(void)
{
    if (s_panel) return;

    s_panel = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_panel);
    lv_obj_set_size(s_panel, 480, 480);
    lv_obj_set_style_bg_color(s_panel, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_panel, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_panel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_panel, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = make_label(s_panel, &font_inter_36, 0xF3EEE6, "Tarefas");
    lv_obj_set_pos(title, 28, 18);

    s_sub = make_label(s_panel, &font_inter_20, 0xAAA6A0, "");
    lv_obj_set_pos(s_sub, 28, 64);
    update_subtitle();

    lv_obj_t *back = lv_button_create(s_panel);
    lv_obj_set_size(back, 116, 52);
    lv_obj_align(back, LV_ALIGN_TOP_RIGHT, -20, 20);
    lv_obj_set_style_bg_color(back, lv_color_hex(0x1C1B19), 0);
    lv_obj_set_style_bg_opa(back, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(back, 1, 0);
    lv_obj_set_style_border_color(back, lv_color_hex(0x33312E), 0);
    lv_obj_set_style_border_opa(back, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(back, 26, 0);
    lv_obj_set_style_shadow_width(back, 0, 0);
    lv_obj_add_event_cb(back, on_back, LV_EVENT_CLICKED, NULL);
    lv_obj_t *back_lbl = make_label(back, &font_inter_20, 0xE99A3D, "Voltar");
    lv_obj_center(back_lbl);

    s_list = lv_obj_create(s_panel);
    lv_obj_remove_style_all(s_list);
    lv_obj_set_size(s_list, 436, 364);
    lv_obj_set_pos(s_list, 22, 102);
    lv_obj_set_scroll_dir(s_list, LV_DIR_VER);
    lv_obj_set_flex_flow(s_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_list, 0, 0);

    if (s_count == 0) {
        lv_obj_set_flex_align(s_list, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_t *e1 = make_label(s_list, &font_inter_24, 0xF3EEE6, "Nenhuma tarefa pendente");
        lv_obj_set_style_pad_bottom(e1, 8, 0);
        make_label(s_list, &font_inter_20, 0xAAA6A0, "Diga: anota comprar leite");
        return;
    }

    for (int i = 0; i < s_count; i++) {
        lv_obj_t *row = lv_obj_create(s_list);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, 432, LV_SIZE_CONTENT);
        lv_obj_set_style_min_height(row, 74, 0);
        lv_obj_set_style_pad_top(row, 14, 0);
        lv_obj_set_style_pad_bottom(row, 14, 0);
        lv_obj_set_style_pad_left(row, 8, 0);
        lv_obj_set_style_pad_right(row, 8, 0);
        lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(row, 1, LV_PART_MAIN);
        lv_obj_set_style_border_color(row, lv_color_hex(0x33312E), LV_PART_MAIN);
        lv_obj_set_style_border_opa(row, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_border_side(row, LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(row, 14, 0);
        lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_event_cb(row, on_row_click, LV_EVENT_CLICKED, (void *)(intptr_t)i);

        lv_obj_t *box = lv_obj_create(row);
        lv_obj_remove_style_all(box);
        lv_obj_set_size(box, 24, 24);
        lv_obj_set_style_radius(box, 6, 0);
        lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(box, 2, 0);
        lv_obj_set_style_border_opa(box, LV_OPA_COVER, 0);
        lv_obj_remove_flag(box, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *check = lv_label_create(box);
        lv_obj_set_style_text_font(check, &font_inter_20, 0);
        lv_obj_set_style_text_color(check, lv_color_black(), 0);

        lv_obj_t *lbl = make_label(row, &font_inter_24, 0xF3EEE6, s_tasks[i].title);
        lv_obj_set_width(lbl, 370);
        lv_label_set_long_mode(lbl, LV_LABEL_LONG_MODE_WRAP);

        apply_row_state(box, check, lbl, s_tasks[i].done);
    }
}

void tasks_ui_close(void)
{
    if (s_panel) lv_obj_delete(s_panel);
    s_panel = NULL;
    s_sub = NULL;
    s_list = NULL;
}

bool tasks_ui_is_open(void)
{
    return s_panel != NULL;
}
