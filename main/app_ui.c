// main/app_ui.c —— 见 app_ui.h。
#include "app_ui.h"

#include <stdio.h>

#define SCREEN_W 240
#define SCREEN_H 320

static lv_obj_t *block(lv_obj_t *parent, int x, int y, int w, int h, uint32_t color) {
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    lv_obj_set_style_radius(obj, 0, 0);
    lv_obj_set_style_border_width(obj, 0, 0);
    lv_obj_set_style_pad_all(obj, 0, 0);
    lv_obj_set_style_bg_color(obj, lv_color_hex(color), 0);
    return obj;
}

lv_obj_t *app_ui_label(lv_obj_t *parent, const char *text, const lv_font_t *font,
                       uint32_t color, int x, int y) {
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_style_text_font(label, font ? font : &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_obj_set_pos(label, x, y);
    lv_label_set_text(label, text);
    return label;
}

void app_ui_screen_init(app_ui_screen_t *ui, const char *title, const char *right) {
    ui->screen = lv_obj_create(NULL);
    lv_obj_remove_flag(ui->screen, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(ui->screen, lv_color_hex(APP_UI_BG), 0);
    lv_obj_set_style_border_width(ui->screen, 0, 0);
    lv_obj_set_style_pad_all(ui->screen, 0, 0);

    // 顶部状态条
    ui->title = app_ui_label(ui->screen, title ? title : "", &lv_font_montserrat_14,
                             APP_UI_GREEN, 12, 6);

    ui->dot = lv_obj_create(ui->screen);
    lv_obj_set_size(ui->dot, 8, 8);
    lv_obj_set_pos(ui->dot, 168, 10);
    lv_obj_set_style_radius(ui->dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(ui->dot, 0, 0);
    lv_obj_set_style_bg_color(ui->dot, lv_color_hex(APP_UI_GREEN), 0);

    ui->right = app_ui_label(ui->screen, right ? right : "", &lv_font_montserrat_14,
                             APP_UI_MUTED, 0, 0);
    lv_obj_set_style_text_align(ui->right, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_align(ui->right, LV_ALIGN_TOP_RIGHT, -12, 6);

    block(ui->screen, 0, APP_UI_BAR_H, SCREEN_W, 1, APP_UI_BORDER);

    // 底部日志行
    block(ui->screen, 0, SCREEN_H - APP_UI_LOG_H - 1, SCREEN_W, 1, APP_UI_BORDER);
    ui->log = app_ui_label(ui->screen, "$", &lv_font_montserrat_14, APP_UI_DIM,
                           8, SCREEN_H - APP_UI_LOG_H + 3);
}

void app_ui_set_title(app_ui_screen_t *ui, const char *text) {
    if (ui && ui->title) lv_label_set_text(ui->title, text ? text : "");
}

void app_ui_set_right(app_ui_screen_t *ui, const char *text) {
    if (ui && ui->right) lv_label_set_text(ui->right, text ? text : "");
}

void app_ui_set_live(app_ui_screen_t *ui, bool live) {
    if (!ui || !ui->dot) return;
    lv_obj_set_style_bg_color(ui->dot, lv_color_hex(live ? APP_UI_GREEN : APP_UI_DIM), 0);
}

void app_ui_logv(app_ui_screen_t *ui, const char *fmt, va_list args) {
    if (!ui || !ui->log) return;
    if (!fmt) {
        lv_label_set_text(ui->log, "$");
        return;
    }
    char body[96];
    vsnprintf(body, sizeof(body), fmt, args);
    char line[100];
    snprintf(line, sizeof(line), "$ %s", body);
    lv_label_set_text(ui->log, line);
}

void app_ui_log(app_ui_screen_t *ui, const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    app_ui_logv(ui, fmt, args);
    va_end(args);
}

// 行内部布局(与 app_ui_list_row_update 共用)：
//   row 整体 216x20；index 标签在左，正文在中，tag 在右。
#define ROW_H 20
#define ROW_INDEX_X 6
#define ROW_TEXT_X  34
#define ROW_TAG_X   -6

lv_obj_t *app_ui_list_row(lv_obj_t *parent, int y, const char *index, const char *text,
                          const char *tag, bool selected) {
    lv_obj_t *row = block(parent, 12, y, 216, ROW_H, selected ? APP_UI_GREEN : APP_UI_BG);

    // 子对象顺序固定:index(0)、text(1)、tag(2)，update 时按索引取
    app_ui_label(row, index ? index : "", &lv_font_montserrat_14,
                 selected ? APP_UI_BLACK : APP_UI_DIM, ROW_INDEX_X, 3);
    app_ui_label(row, text ? text : "", &lv_font_montserrat_14,
                 selected ? APP_UI_BLACK : APP_UI_GREEN, ROW_TEXT_X, 3);
    lv_obj_t *tag_l = app_ui_label(row, tag ? tag : "", &lv_font_montserrat_14,
                                   selected ? APP_UI_BLACK : APP_UI_MUTED, 0, 3);
    lv_obj_set_style_text_align(tag_l, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_align(tag_l, LV_ALIGN_TOP_RIGHT, ROW_TAG_X, 3);
    return row;
}

void app_ui_list_row_update(lv_obj_t *row, const char *index, const char *text,
                            const char *tag, bool selected) {
    if (!row) return;
    lv_obj_set_style_bg_color(row, lv_color_hex(selected ? APP_UI_GREEN : APP_UI_BG), 0);

    lv_obj_t *idx = lv_obj_get_child(row, 0);
    lv_obj_t *body = lv_obj_get_child(row, 1);
    lv_obj_t *tag_l = lv_obj_get_child(row, 2);

    if (idx) {
        lv_label_set_text(idx, index ? index : "");
        lv_obj_set_style_text_color(idx, lv_color_hex(selected ? APP_UI_BLACK : APP_UI_DIM), 0);
    }
    if (body) {
        lv_label_set_text(body, text ? text : "");
        lv_obj_set_style_text_color(body, lv_color_hex(selected ? APP_UI_BLACK : APP_UI_GREEN), 0);
    }
    if (tag_l) {
        lv_label_set_text(tag_l, tag ? tag : "");
        lv_obj_set_style_text_color(tag_l, lv_color_hex(selected ? APP_UI_BLACK : APP_UI_MUTED), 0);
    }
}
