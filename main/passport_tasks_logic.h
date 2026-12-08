// main/passport_tasks_logic.h —— Tasks 页面里与 ESP-IDF / LVGL / BLE 无关的纯逻辑。
//
// 三块内容：
//   1. 解析 "Passport Task API" 的紧凑任务列表响应
//   2. 列表/详情/录音/点按确认 的界面状态机
//   3. 点按交付(tap-to-complete)用的 BLE 广播载荷编解码
// 全部可在主机上测试，见 tests/test_passport_tasks_logic.c。
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// ------------------------------------------------------------- 任务列表 ----

#define PASSPORT_TASK_MAX        20
#define PASSPORT_TASK_ID_LEN     40
#define PASSPORT_TASK_TITLE_LEN  64
#define PASSPORT_TASK_STATUS_LEN 16
#define PASSPORT_TASK_PROJECT_LEN 24
#define PASSPORT_TASK_DATE_LEN   32
#define PASSPORT_TASK_DESC_LEN   200
#define PASSPORT_TASK_ERROR_LEN  96

typedef struct {
    char id[PASSPORT_TASK_ID_LEN];
    char title[PASSPORT_TASK_TITLE_LEN];
    char status[PASSPORT_TASK_STATUS_LEN];
    char project[PASSPORT_TASK_PROJECT_LEN];
    char due[PASSPORT_TASK_DATE_LEN];
    char remind[PASSPORT_TASK_DATE_LEN];
    char description[PASSPORT_TASK_DESC_LEN];
} passport_task_t;

typedef struct {
    bool ok;
    char error[PASSPORT_TASK_ERROR_LEN];
    size_t count;
    passport_task_t tasks[PASSPORT_TASK_MAX];
} passport_task_list_t;

// 解析 {"ok":true,"tasks":[{...}],"error":null}。返回 false 表示连 ok 字段都读不到
// (即响应根本不是这个形状)；ok=false 的正常错误响应仍返回 true，让界面显示 error。
bool passport_tasks_parse(const char *json, size_t len, passport_task_list_t *out);

// 任务是否已完成(status == "Done")。
bool passport_task_is_done(const passport_task_t *task);

// 给列表行用的短标题：非 ASCII 时替换成占位文字(屏幕没有中文字形)。
const char *passport_task_display_title(const passport_task_t *task);

// --------------------------------------------------------------- 状态机 ----

typedef enum {
    TASKS_SCREEN_LIST = 0,
    TASKS_SCREEN_DETAIL,
    TASKS_SCREEN_BUSY,        // 录音 / 上传 / 请求中
    TASKS_SCREEN_TAP_WAIT,    // 自己是执行方：已广播，等对方确认
    TASKS_SCREEN_TAP_CONFIRM, // 自己是确认方：收到对方请求，等本机按 OK
} tasks_screen_t;

typedef enum {
    TASKS_EV_OPEN = 0,          // LIST: 打开选中任务
    TASKS_EV_BACK,              // DETAIL -> LIST
    TASKS_EV_SELECT_UP,
    TASKS_EV_SELECT_DOWN,
    TASKS_EV_RECORD_START,      // LIST: 新建任务；DETAIL: 回报
    TASKS_EV_RECORD_DONE,
    TASKS_EV_RECORD_FAILED,
    TASKS_EV_TAP_START,         // DETAIL: 开始点按交付(广播)
    TASKS_EV_TAP_CONFIRM,       // 收到对方请求，转为确认界面
    TASKS_EV_TAP_CONFIRMED,     // 双方确认完成
    TASKS_EV_TAP_FAILED,
    TASKS_EV_REFRESH,           // 回到列表并刷新
} tasks_event_t;

typedef struct {
    tasks_screen_t screen;
    tasks_screen_t record_origin;   // 录音结束后回到哪个界面
    size_t selected;
    size_t count;
} tasks_state_t;

void tasks_state_init(tasks_state_t *state);
tasks_screen_t tasks_state_next(tasks_state_t *state, tasks_event_t event);

// 状态行文案(ASCII；屏幕字体没有中文字形)。
const char *tasks_screen_text(tasks_screen_t screen);

// ------------------------------------------------------- 点按交付载荷 ----

// BLE 广播里的自定义载荷：magic + 版本 + 角色 + 任务令牌 + 随机数。
#define PASSPORT_TAP_MAGIC0   0x46   // 'F'
#define PASSPORT_TAP_MAGIC1   0x50   // 'P'
#define PASSPORT_TAP_VERSION  1
#define PASSPORT_TAP_PAYLOAD_LEN 9

typedef enum {
    PASSPORT_TAP_ROLE_REQUEST = 0,   // 执行方广播，请求确认
    PASSPORT_TAP_ROLE_ACK = 1,       // 确认方广播，表示已确认
} passport_tap_role_t;

typedef struct {
    uint8_t version;
    passport_tap_role_t role;
    uint32_t task_token;
    uint8_t nonce;
} passport_tap_payload_t;

// 任务 id -> 4 字节令牌(FNV-1a)，用于在广播里标识"同一个任务"而不泄露完整 id。
uint32_t passport_tap_token_from_id(const char *task_id);

size_t passport_tap_encode(const passport_tap_payload_t *payload, uint8_t *out, size_t out_len);
bool passport_tap_decode(const uint8_t *in, size_t len, passport_tap_payload_t *out);

// 两个载荷是否指向同一个任务(令牌相同且版本一致)。
bool passport_tap_same_task(const passport_tap_payload_t *a, const passport_tap_payload_t *b);
