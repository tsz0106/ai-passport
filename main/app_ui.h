// main/app_ui.h —— 终端风(黑底绿字)界面基元。
//
// 风格参照用户的 AI_USAGE 控制台设计：近黑背景、亮绿点缀、全大写小标签、
// 顶部状态条(左侧标题 + 右侧 LIVE/电量)、底部 "$" 日志行。
// 与 ui_pixel(演示页的像素风)无关：产品应用按仓库规则重画自己的界面。
#pragma once

#include "lvgl.h"
#include <stdarg.h>
#include <stdbool.h>

#define APP_UI_BG      0x050807   // 近黑
#define APP_UI_GREEN   0x2FFF85   // 主点缀绿
#define APP_UI_MUTED   0x3E6B52   // 次要文字(绿灰)
#define APP_UI_DIM     0x1E4D33   // 更暗的标签
#define APP_UI_BORDER  0x173B26   // 细分隔线
#define APP_UI_RED     0xFF4D4D   // 错误
#define APP_UI_BLACK   0x000000

// 状态条/日志行高度
#define APP_UI_BAR_H    24
#define APP_UI_LOG_H    22

typedef struct {
    lv_obj_t *screen;
    lv_obj_t *title;    // 顶部左侧标题(绿)
    lv_obj_t *dot;      // 顶部右侧状态圆点
    lv_obj_t *right;    // 顶部右侧文字(LIVE / 电量)
    lv_obj_t *log;      // 底部 "$ ..." 日志行(暗绿)
} app_ui_screen_t;

// 新建一张终端风界面。title 与 right 直接抄进标签；font 不传则用 montserrat_14。
void app_ui_screen_init(app_ui_screen_t *ui, const char *title, const char *right);

void app_ui_set_title(app_ui_screen_t *ui, const char *text);
void app_ui_set_right(app_ui_screen_t *ui, const char *text);

// 右侧状态圆点：live=true 亮绿，false 暗绿(离线)。
void app_ui_set_live(app_ui_screen_t *ui, bool live);

// 底部日志行(自带 "$ " 前缀)。fmt 可为 NULL 清空。
void app_ui_log(app_ui_screen_t *ui, const char *fmt, ...);
void app_ui_logv(app_ui_screen_t *ui, const char *fmt, va_list args);

// 便捷标签：创建一行终端风文字。返回标签便于后续改字。
lv_obj_t *app_ui_label(lv_obj_t *parent, const char *text, const lv_font_t *font,
                       uint32_t color, int x, int y);

// 列表行：index+标题+右侧标签(tag)。selected=true 时反白(绿底黑字)。
lv_obj_t *app_ui_list_row(lv_obj_t *parent, int y, const char *index, const char *text,
                          const char *tag, bool selected);

// 把 app_ui_list_row 复用成可更新的行(更新文字与选中态)。
void app_ui_list_row_update(lv_obj_t *row, const char *index, const char *text,
                            const char *tag, bool selected);
