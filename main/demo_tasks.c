// main/demo_tasks.c —— Tasks 页面：列表 / 详情 / 语音新建 / 语音回报 / 点按交付。
//
// 交互(与 main.c 的全局约定一致：OK 长按 = 返回菜单)：
//   LIST    UP 按住  = 新建任务(按住说话，短按则当作"上移")
//           DOWN 单击 = 下移        OK 单击 = 打开详情
//   DETAIL  UP 按住  = 语音回报    DOWN 单击 = 回列表   OK 单击 = 点按交付
//   交付中  OK 单击  = 确认完成    DOWN 单击 = 取消
//
// 硬件上没有可被 MCU 感知的 NFC，所以"拍一下"由 BLE 近距离握手实现
// (见 passport_link.c)。Wi-Fi 与 BLE 同时开启，共存表现需要在真机上量。
#include "demo.h"
#include "bsp_audio.h"
#include "bsp_battery.h"
#include "bsp_button.h"
#include "bsp_display.h"
#include "passport_api.h"
#include "passport_link.h"
#include "passport_tasks_logic.h"
#include "passport_wifi.h"
#include "app_ui.h"
#include "passport_voice_ble.h"
#include "voice_playback.h"
#include "voice_task_logic.h"

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "sdkconfig.h"
#include <stdio.h>
#include <string.h>

static const char *TAG = "demo_tasks";

#define SAMPLE_RATE_HZ   16000
#define POLL_MS          20
#define HOLD_MS          350         // 短于这个时长算"按一下"，长于则开始录音
#define TAP_TIMEOUT_MS   30000
#define STOP_TIMEOUT_MS  8000
#define LIST_VISIBLE     5

typedef enum {
    TASKS_CMD_CONNECT = 1,
    TASKS_CMD_UP_PRESS,      // UP 按下：由 worker 判定"短按导航"还是"按住说话"
    TASKS_CMD_DOWN_CLICK,
    TASKS_CMD_OK_CLICK,
    TASKS_CMD_OK_DOUBLE,
    TASKS_CMD_EXIT,
} tasks_cmd_t;

static app_ui_screen_t s_ui;
static lv_obj_t *s_header;
static lv_obj_t *s_rows[LIST_VISIBLE];
static lv_obj_t *s_detail_title;
static lv_obj_t *s_detail_meta;
static lv_obj_t *s_detail_desc;
static lv_obj_t *s_msg;

static TaskHandle_t s_task;
static SemaphoreHandle_t s_stopped;
static volatile bool s_cancel;
static tasks_state_t s_state;
static passport_task_list_t s_tasks;
static char s_hint[64];
static volatile passport_voice_host_state_t s_host_state;
static volatile bool s_host_state_fresh;

// ------------------------------------------------------------ UI helpers ----

static void set_status(const char *text) {
    if (!bsp_lvgl_lock(500)) return;
    app_ui_log(&s_ui, "%s", text ? text : "");
    bsp_lvgl_unlock();
}

static void set_body(const char *text) {
    if (!bsp_lvgl_lock(500)) return;
    if (s_msg) {
        lv_obj_remove_flag(s_msg, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(s_msg, text ? text : "");
    }
    bsp_lvgl_unlock();
}

// 右上状态条：LIVE 点(连网) + 电量
static void refresh_status_bar(void) {
    const int soc = bsp_battery_soc();
    char right[24];
    snprintf(right, sizeof(right), soc >= 0 ? "BAT %d%%" : "NO BATT", soc >= 0 ? soc : 0);
    app_ui_set_right(&s_ui, right);
    app_ui_set_live(&s_ui, passport_wifi_is_connected());
}

static const passport_task_t *selected_task(void) {
    if (s_tasks.count == 0 || s_state.selected >= s_tasks.count) return NULL;
    return &s_tasks.tasks[s_state.selected];
}

// 终端风统一把标题转大写
static void upper_copy(char *out, size_t out_len, const char *in) {
    size_t i = 0;
    for (; in && in[i] && i + 1 < out_len; i++) {
        char c = in[i];
        out[i] = (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c;
    }
    out[i] = '\0';
}

static void show_detail(bool show) {
    if (s_detail_title) {
        if (show) {
            lv_obj_remove_flag(s_detail_title, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(s_detail_meta, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(s_detail_desc, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_detail_title, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_detail_meta, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_detail_desc, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

static void render_list(void) {
    if (bsp_lvgl_lock(500)) {
        app_ui_set_title(&s_ui, "TASKS");
        char header[40];
        snprintf(header, sizeof(header), "$ tasks --list   %02u TRACKED",
                 (unsigned)s_tasks.count);
        if (s_header) lv_label_set_text(s_header, header);
        if (s_msg) lv_label_set_text(s_msg, "");
        show_detail(false);

        if (s_tasks.count == 0) {
            if (s_msg) {
                lv_label_set_text(s_msg, s_tasks.ok
                                         ? "no tasks yet. hold UP to add one."
                                         : s_tasks.error);
            }
        }

        const size_t first = (s_state.selected / LIST_VISIBLE) * LIST_VISIBLE;
        for (size_t v = 0; v < LIST_VISIBLE; v++) {
            lv_obj_t *row = s_rows[v];
            if (!row) continue;
            const size_t i = first + v;
            if (s_tasks.count == 0 || i >= s_tasks.count) {
                lv_obj_add_flag(row, LV_OBJ_FLAG_HIDDEN);
                continue;
            }
            lv_obj_remove_flag(row, LV_OBJ_FLAG_HIDDEN);
            char index[16];
            char title[32];
            snprintf(index, sizeof(index), "%02u", (unsigned)(i + 1));
            upper_copy(title, sizeof(title), passport_task_display_title(&s_tasks.tasks[i]));
            app_ui_list_row_update(row, index, title,
                                   passport_task_is_done(&s_tasks.tasks[i]) ? "DONE" : "",
                                   i == s_state.selected);
        }
        refresh_status_bar();
        bsp_lvgl_unlock();
    }
}

static void render_detail(void) {
    if (bsp_lvgl_lock(500)) {
        app_ui_set_title(&s_ui, "TASK INFO");
        char header[40];
        snprintf(header, sizeof(header), "$ task --info %02u",
                 (unsigned)(s_state.selected + 1));
        if (s_header) lv_label_set_text(s_header, header);
        if (s_msg) lv_label_set_text(s_msg, "");
        for (size_t v = 0; v < LIST_VISIBLE; v++) {
            if (s_rows[v]) lv_obj_add_flag(s_rows[v], LV_OBJ_FLAG_HIDDEN);
        }

        const passport_task_t *task = selected_task();
        if (!task) {
            if (s_msg) lv_label_set_text(s_msg, "no task selected");
        } else {
            show_detail(true);
            char title[40];
            upper_copy(title, sizeof(title), passport_task_display_title(task));
            if (s_detail_title) lv_label_set_text(s_detail_title, title);

            if (s_detail_meta) {
                char meta[128];
                int n = snprintf(meta, sizeof(meta), "STATUS  %s\nPROJECT %s",
                                 task->status[0] ? task->status : "-",
                                 task->project[0] ? task->project : "-");
                if (n > 0 && (size_t)n < sizeof(meta)) {
                    if (task->due[0] != '\0') {
                        n += snprintf(meta + n, sizeof(meta) - (size_t)n, "\nDUE     %.16s",
                                      task->due);
                    }
                    if (task->remind[0] != '\0') {
                        snprintf(meta + n, sizeof(meta) - (size_t)n, "\nREMIND  %.16s",
                                 task->remind);
                    }
                }
                lv_label_set_text(s_detail_meta, meta);
            }
            if (s_detail_desc) {
                lv_label_set_text(s_detail_desc,
                                  task->description[0] ? task->description : "(no description)");
            }
        }
        refresh_status_bar();
        bsp_lvgl_unlock();
    }
}

// 把当前界面状态刷到屏幕
static void render_screen(void) {
    // 状态行统一走日志条
    if (s_hint[0] != '\0') {
        set_status(s_hint);
    } else if (s_state.screen == TASKS_SCREEN_LIST && s_tasks.count > 0) {
        char hint[64];
        snprintf(hint, sizeof(hint), "%u/%u · %s", (unsigned)(s_state.selected + 1),
                 (unsigned)s_tasks.count, tasks_screen_text(s_state.screen));
        set_status(hint);
    } else {
        set_status(tasks_screen_text(s_state.screen));
    }

    switch (s_state.screen) {
    case TASKS_SCREEN_LIST:       render_list(); break;
    case TASKS_SCREEN_DETAIL:     render_detail(); break;
    case TASKS_SCREEN_TAP_WAIT:
        set_body("waiting for the other passport...\n\nDOWN: cancel");
        break;
    case TASKS_SCREEN_TAP_CONFIRM:
        set_body("other passport asks to complete\nthis task.\n\nOK: confirm\nDOWN: cancel");
        break;
    default: break;
    }
}

// --------------------------------------------------- 錄音(BLE)與播放 ----

// host 狀態回調在 NimBLE 任務上下文執行:只記旗標,UI 由 worker 刷新。
static void on_voice_host_state(passport_voice_host_state_t state, void *ctx) {
    (void)ctx;
    s_host_state = state;
    s_host_state_fresh = true;
}

static void app_tone(uint32_t freq_hz, uint32_t ms) {
    if (bsp_audio_set_format(SAMPLE_RATE_HZ, 16, 1) != ESP_OK) return;
    bsp_audio_set_volume(80);
    const int total = (int)(SAMPLE_RATE_HZ * ms / 1000);
    const int period = (int)(SAMPLE_RATE_HZ / freq_hz);
    if (period < 2) return;
    int16_t buf[256];
    int phase = 0, left = total;
    while (left > 0) {
        const int n = left < (int)(sizeof(buf) / sizeof(buf[0]))
                          ? left : (int)(sizeof(buf) / sizeof(buf[0]));
        for (int i = 0; i < n; i++) {
            buf[i] = (phase < period / 2) ? 5000 : -5000;
            if (++phase >= period) phase = 0;
        }
        if (bsp_audio_write(buf, (size_t)n * sizeof(int16_t)) != ESP_OK) return;
        left -= n;
    }
}

static TaskHandle_t s_play_task;
static char s_play_task_id[PASSPORT_TASK_ID_LEN];

static void playback_task(void *arg) {
    (void)arg;
    const esp_err_t err = passport_api_play_task_audio(s_play_task_id);
    if (err == ESP_ERR_NOT_FOUND) {
        set_body("no recording for this task");
    } else if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        set_body("playback failed");
    }
    s_play_task = NULL;
    vTaskDelete(NULL);
}

static void start_playback(const passport_task_t *task) {
    if (!task || s_play_task) return;
    snprintf(s_play_task_id, sizeof(s_play_task_id), "%s", task->id);
    if (xTaskCreate(playback_task, "voice_play", 4096, NULL, 4, &s_play_task) != pdPASS) {
        s_play_task = NULL;
        set_body("cannot start playback");
    }
}

static void do_load_list(void);
static bool wait_for_hold(void);

// 從 n8n 拉任務列表並刷新畫面(WiFi 路徑;錄音已改走 BLE,兩者互不阻塞)
static void do_load_list(void) {
    snprintf(s_hint, sizeof(s_hint), "loading tasks...");
    set_status(s_hint);
    set_body("");
    const esp_err_t err = passport_api_list_tasks(&s_tasks);
    s_state.count = s_tasks.count;
    if (s_state.selected >= s_state.count) {
        s_state.selected = s_state.count ? s_state.count - 1 : 0;
    }
    s_hint[0] = '\0';
    if (err != ESP_OK) ESP_LOGE(TAG, "任务列表加载失败: %s", esp_err_to_name(err));
    render_screen();
}


// 按住 UP 說話,鬆手即透過 host 建任務/回報(BLE 串流,設備不做 STT)。
static void do_record(bool as_report) {
    const passport_task_t *task = as_report ? selected_task() : NULL;
    if (as_report && !task) return;

    if (!passport_voice_ble_ready()) {
        set_status("no host");
        set_body("start the passport host agent on your computer");
        app_tone(300, 250);
        return;
    }

    s_host_state_fresh = false;
    s_host_state = PASSPORT_VOICE_HOST_PROCESSING;
    const esp_err_t err = passport_voice_ble_session_start(as_report,
                                                           as_report ? task->id : NULL,
                                                           CONFIG_PASSPORT_NAME);
    if (err != ESP_OK) {
        set_status("failed");
        set_body("could not start capture");
        app_tone(300, 250);
        return;
    }

    set_status("recording... release UP");
    set_body("speak now");

    while (!s_cancel && bsp_button_is_pressed(BSP_BTN_UP)) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    (void)passport_voice_ble_session_stop();
    set_status("sending...");
    set_body(as_report ? "uploading report" : "transcribing");

    const TickType_t start = xTaskGetTickCount();
    passport_voice_host_state_t final_state = PASSPORT_VOICE_HOST_PROCESSING;
    while (!s_cancel) {
        if (s_host_state_fresh) {
            s_host_state_fresh = false;
            final_state = s_host_state;
            if (final_state == PASSPORT_VOICE_HOST_PROCESSING) {
                set_status("host processing...");
            } else if (final_state == PASSPORT_VOICE_HOST_SUCCESS ||
                       final_state == PASSPORT_VOICE_HOST_ERROR ||
                       final_state == PASSPORT_VOICE_HOST_DISCONNECTED) {
                break;
            }
        }
        if ((uint32_t)((xTaskGetTickCount() - start) * 1000 / configTICK_RATE_HZ) > 40000) {
            final_state = PASSPORT_VOICE_HOST_ERROR;
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    if (s_cancel) return;

    if (final_state == PASSPORT_VOICE_HOST_SUCCESS) {
        set_status("task created");
        set_body("sent via host");
        app_tone(1200, 90);
        app_tone(1600, 120);
        do_load_list();
        if (as_report) {
            tasks_state_next(&s_state, TASKS_EV_OPEN);
            render_screen();
        }
        return;
    }

    set_status("failed");
    set_body(final_state == PASSPORT_VOICE_HOST_DISCONNECTED
                 ? "host disconnected"
                 : "host could not create the task");
    app_tone(300, 250);
}

static void do_tap_start(void) {
    // 點按交付同樣要用 BLE;等語音串流穩定後,把兩者合併到同一個 NimBLE 實例再恢復
    set_body("tap-to-complete paused\n(voice BLE owns the radio)");
}

// 等按住超過 HOLD_MS 才算"要說話",短按保持導航語義
static bool wait_for_hold(void) {
    const TickType_t start = xTaskGetTickCount();
    while (!s_cancel) {
        if (!bsp_button_is_pressed(BSP_BTN_UP)) return false;
        if ((uint32_t)((xTaskGetTickCount() - start) * 1000 / configTICK_RATE_HZ) >= HOLD_MS) {
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    return false;
}

static void handle_up_press(void) {
    if (s_state.screen != TASKS_SCREEN_LIST && s_state.screen != TASKS_SCREEN_DETAIL) return;
    if (!passport_voice_ble_ready()) {
        set_status("no host");
        set_body("start the passport host agent");
        return;
    }

    if (!wait_for_hold()) {
        // 短按：列表里当作上移；详情里不做事
        if (s_state.screen == TASKS_SCREEN_LIST) {
            tasks_state_next(&s_state, TASKS_EV_SELECT_UP);
            render_screen();
        }
        return;
    }

    const bool as_report = (s_state.screen == TASKS_SCREEN_DETAIL);
    tasks_state_next(&s_state, TASKS_EV_RECORD_START);
    do_record(as_report);
    tasks_state_next(&s_state, TASKS_EV_RECORD_DONE);
    render_screen();
}

// ---------------------------------------------------------------- worker ----

static void tasks_worker(void *arg) {
    (void)arg;

    for (;;) {
        uint32_t cmd = 0;
        if (xTaskNotifyWait(0, UINT32_MAX, &cmd, portMAX_DELAY) != pdTRUE) continue;
        if (cmd == TASKS_CMD_EXIT) break;

        switch (cmd) {
        case TASKS_CMD_CONNECT:
            snprintf(s_hint, sizeof(s_hint), "Joining Wi-Fi...");
            set_status(s_hint);
            s_hint[0] = '\0';
            if (passport_wifi_join() == ESP_OK) {
                do_load_list();
            } else {
                snprintf(s_hint, sizeof(s_hint), "Wi-Fi failed");
                set_body("Set Wi-Fi in menuconfig,\nthen press OK to retry");
                s_hint[0] = '\0';
            }
            break;
        case TASKS_CMD_UP_PRESS:
            handle_up_press();
            break;
        case TASKS_CMD_DOWN_CLICK:
            if (s_state.screen == TASKS_SCREEN_DETAIL) {
                tasks_state_next(&s_state, TASKS_EV_BACK);
                render_screen();
            } else if (s_state.screen == TASKS_SCREEN_LIST) {
                tasks_state_next(&s_state, TASKS_EV_SELECT_DOWN);
                render_screen();
            }
            break;
        case TASKS_CMD_OK_CLICK:
            if (s_state.screen == TASKS_SCREEN_LIST) {
                tasks_state_next(&s_state, TASKS_EV_OPEN);
                render_screen();
            } else if (s_state.screen == TASKS_SCREEN_DETAIL) {
                // OK 短按：正在播就停，否则播放该任务的录音
                if (voice_playback_active()) {
                    passport_api_stop_playback();
                } else {
                    start_playback(selected_task());
                }
            } else if (!passport_wifi_is_connected()) {
                // Wi-Fi 没连上时的重试入口
                xTaskNotify(s_task, TASKS_CMD_CONNECT, eSetValueWithOverwrite);
            }
            break;
        case TASKS_CMD_OK_DOUBLE:
            if (s_state.screen == TASKS_SCREEN_DETAIL) {
                passport_api_stop_playback();
                do_tap_start();
            }
            break;
        default:
            break;
        }
    }

    passport_link_stop();
    if (s_stopped) xSemaphoreGive(s_stopped);
    s_task = NULL;
    vTaskDelete(NULL);
}

// -------------------------------------------------------------- 页面接口 ----

void demo_tasks_enter(void) {
    app_ui_screen_init(&s_ui, "TASKS", "BAT --%");

    s_header = app_ui_label(s_ui.screen, "$ tasks --list", &lv_font_montserrat_14,
                            APP_UI_DIM, 12, 32);

    for (size_t v = 0; v < LIST_VISIBLE; v++) {
        s_rows[v] = app_ui_list_row(s_ui.screen, 56 + (int)v * 24, "", "", "", false);
    }

    s_detail_title = app_ui_label(s_ui.screen, "", &lv_font_montserrat_14,
                                  APP_UI_GREEN, 12, 56);
    s_detail_meta = app_ui_label(s_ui.screen, "", &lv_font_montserrat_14,
                                 APP_UI_MUTED, 12, 82);
    s_detail_desc = app_ui_label(s_ui.screen, "", &lv_font_montserrat_14,
                                 APP_UI_DIM, 12, 150);
    lv_obj_set_width(s_detail_desc, 216);
    lv_label_set_long_mode(s_detail_desc, LV_LABEL_LONG_WRAP);

    s_msg = app_ui_label(s_ui.screen, "", &lv_font_montserrat_14, APP_UI_MUTED, 12, 190);
    lv_obj_set_width(s_msg, 216);
    lv_label_set_long_mode(s_msg, LV_LABEL_LONG_WRAP);

    app_ui_log(&s_ui, "joining wi-fi...");
    lv_screen_load(s_ui.screen);
}

esp_err_t demo_tasks_start(void) {
    if (s_task) return ESP_OK;
    if (s_stopped) {
        vSemaphoreDelete(s_stopped);
        s_stopped = NULL;
    }
    s_stopped = xSemaphoreCreateBinary();
    if (!s_stopped) {
        set_body("Cannot create worker");
        return ESP_ERR_NO_MEM;
    }

    tasks_state_init(&s_state);
    memset(&s_tasks, 0, sizeof(s_tasks));
    s_hint[0] = '\0';
    s_cancel = false;

    if (passport_voice_ble_start() != ESP_OK) {
        set_body("voice BLE failed");
    }
    passport_voice_ble_set_state_cb(on_voice_host_state, NULL);

    // 12 KB：TLS 握手要栈，8KB 实测溢出(Stack protection fault)。
    // 省内存的正确位置是环形缓冲大小，不是这条任务的栈。
    if (xTaskCreate(tasks_worker, "demo_tasks", 12288, NULL, 4, &s_task) != pdPASS) {
        vSemaphoreDelete(s_stopped);
        s_stopped = NULL;
        set_body("Cannot create worker");
        return ESP_ERR_NO_MEM;
    }
    xTaskNotify(s_task, TASKS_CMD_CONNECT, eSetValueWithOverwrite);
    return ESP_OK;
}

esp_err_t demo_tasks_stop(void) {
    TaskHandle_t task = s_task;
    if (task) {
        s_cancel = true;
        xTaskNotify(task, TASKS_CMD_EXIT, eSetValueWithOverwrite);
        if (!s_stopped ||
            xSemaphoreTake(s_stopped, pdMS_TO_TICKS(STOP_TIMEOUT_MS)) != pdTRUE) {
            set_body("Still busy, retry exit");
            return ESP_ERR_TIMEOUT;
        }
        s_task = NULL;
        vSemaphoreDelete(s_stopped);
        s_stopped = NULL;
    } else if (s_stopped) {
        vSemaphoreDelete(s_stopped);
        s_stopped = NULL;
    }
    passport_api_stop_playback();
    passport_link_stop();
    passport_wifi_leave();
    return ESP_OK;
}

void demo_tasks_exit(void) {
    if (s_ui.screen) {
        lv_obj_delete(s_ui.screen);
        s_ui.screen = NULL;
        s_ui.title = s_ui.dot = s_ui.right = s_ui.log = NULL;
        s_header = s_detail_title = s_detail_meta = s_detail_desc = s_msg = NULL;
        for (size_t v = 0; v < LIST_VISIBLE; v++) s_rows[v] = NULL;
    }
}

void demo_tasks_key(bsp_btn_t btn, bsp_btn_ev_t ev) {
    if (!s_task || s_cancel) return;

    if (btn == BSP_BTN_UP && ev == BSP_BTN_PRESS) {
        xTaskNotify(s_task, TASKS_CMD_UP_PRESS, eSetValueWithOverwrite);
        return;
    }
    if (btn == BSP_BTN_OK && ev == BSP_BTN_DOUBLE) {
        xTaskNotify(s_task, TASKS_CMD_OK_DOUBLE, eSetValueWithOverwrite);
        return;
    }
    if (ev != BSP_BTN_CLICK) return;
    if (btn == BSP_BTN_DOWN) {
        xTaskNotify(s_task, TASKS_CMD_DOWN_CLICK, eSetValueWithOverwrite);
    } else if (btn == BSP_BTN_OK) {
        xTaskNotify(s_task, TASKS_CMD_OK_CLICK, eSetValueWithOverwrite);
    }
}
