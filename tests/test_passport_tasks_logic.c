// tests/test_passport_tasks_logic.c —— 任务列表解析 / 界面状态机 / 点按载荷 的主机测试。
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "passport_tasks_logic.h"

// 与 "Passport Task API" 实际返回形状一致(字段顺序也照抄，避免只测"好看"的输入)
static const char *LIST_RESPONSE =
    "{\"ok\":true,\"count\":2,\"tasks\":["
    "{\"id\":\"17297b30-ae3c-889b-3fde-4b296fb20074\",\"title\":\"Outro jingle\","
    "\"status\":\"Backlog\",\"projectName\":\"Unlinked\",\"dueDate\":null,\"remindAt\":null,"
    "\"description\":\"[outro jingle]\"},"
    "{\"id\":\"b13c7191-ea68-4b0d-82e7-5e0d9e8b0097\",\"title\":\"credit card payment details\","
    "\"status\":\"Done\",\"projectName\":\"YLHH\",\"dueDate\":\"2026-09-16T15:00:00+08:00\","
    "\"remindAt\":\"2026-09-16T15:00:00+08:00\",\"description\":\"pay the card\"}"
    "],\"error\":null}";

static void test_parse_list(void)
{
    passport_task_list_t list;
    assert(passport_tasks_parse(LIST_RESPONSE, strlen(LIST_RESPONSE), &list));
    assert(list.ok);
    assert(list.error[0] == '\0');
    assert(list.count == 2);

    assert(strcmp(list.tasks[0].id, "17297b30-ae3c-889b-3fde-4b296fb20074") == 0);
    assert(strcmp(list.tasks[0].title, "Outro jingle") == 0);
    assert(strcmp(list.tasks[0].status, "Backlog") == 0);
    assert(strcmp(list.tasks[0].project, "Unlinked") == 0);
    assert(list.tasks[0].due[0] == '\0');          // null -> 空字符串
    assert(list.tasks[0].remind[0] == '\0');
    assert(strcmp(list.tasks[0].description, "[outro jingle]") == 0);
    assert(!passport_task_is_done(&list.tasks[0]));

    assert(strcmp(list.tasks[1].due, "2026-09-16T15:00:00+08:00") == 0);
    assert(strcmp(list.tasks[1].project, "YLHH") == 0);
    assert(passport_task_is_done(&list.tasks[1]));
}

static void test_parse_edge_cases(void)
{
    passport_task_list_t list;

    // 错误响应：ok=false + error，仍然要能解析出来给界面显示
    const char *failed = "{\"ok\":false,\"count\":0,\"tasks\":[],\"error\":\"backend unreachable\"}";
    assert(passport_tasks_parse(failed, strlen(failed), &list));
    assert(!list.ok);
    assert(list.count == 0);
    assert(strcmp(list.error, "backend unreachable") == 0);

    // 空列表
    const char *empty = "{\"ok\":true,\"count\":0,\"tasks\":[],\"error\":null}";
    assert(passport_tasks_parse(empty, strlen(empty), &list));
    assert(list.ok && list.count == 0);

    // 没有 tasks 字段
    const char *no_tasks = "{\"ok\":true,\"error\":null}";
    assert(passport_tasks_parse(no_tasks, strlen(no_tasks), &list));
    assert(list.count == 0);

    // 根本不是这个形状 / 截断 / 空
    assert(!passport_tasks_parse("{\"count\":3}", 11, &list));
    assert(!passport_tasks_parse("{\"ok\":", 6, &list));
    assert(!passport_tasks_parse("", 0, &list));
    assert(!passport_tasks_parse(NULL, 0, &list));

    // 超过上限时只取前 PASSPORT_TASK_MAX 个，不能越界
    char big[8192];
    size_t used = (size_t)snprintf(big, sizeof(big), "{\"ok\":true,\"tasks\":[");
    for (int i = 0; i < PASSPORT_TASK_MAX + 5; i++) {
        used += (size_t)snprintf(big + used, sizeof(big) - used, "%s{\"id\":\"id-%d\",\"title\":\"t%d\"}",
                                 i ? "," : "", i, i);
    }
    snprintf(big + used, sizeof(big) - used, "]}");
    assert(passport_tasks_parse(big, strlen(big), &list));
    assert(list.count == PASSPORT_TASK_MAX);
    assert(strcmp(list.tasks[PASSPORT_TASK_MAX - 1].id, "id-19") == 0);

    // 缺 id 的条目跳过，避免选中一个无法操作的任务
    const char *no_id = "{\"ok\":true,\"tasks\":[{\"title\":\"ghost\"},{\"id\":\"real\",\"title\":\"ok\"}]}";
    assert(passport_tasks_parse(no_id, strlen(no_id), &list));
    assert(list.count == 1);
    assert(strcmp(list.tasks[0].id, "real") == 0);

    // 超长字段截断而不是溢出
    char long_title[512];
    memset(long_title, 'x', sizeof(long_title) - 1);
    long_title[sizeof(long_title) - 1] = '\0';
    char doc[1024];
    snprintf(doc, sizeof(doc), "{\"ok\":true,\"tasks\":[{\"id\":\"a\",\"title\":\"%s\"}]}", long_title);
    assert(passport_tasks_parse(doc, strlen(doc), &list));
    assert(list.count == 1);
    assert(strlen(list.tasks[0].title) == PASSPORT_TASK_TITLE_LEN - 1);
}

static void test_display_title(void)
{
    passport_task_t task;
    memset(&task, 0, sizeof(task));

    snprintf(task.title, sizeof(task.title), "%s", "Buy milk");
    assert(strcmp(passport_task_display_title(&task), "Buy milk") == 0);

    snprintf(task.title, sizeof(task.title), "%s", "\xE8\xB2\xB7\xE7\x89\x9B\xE5\xA5\xB6");
    assert(strcmp(passport_task_display_title(&task), "(non-ASCII title)") == 0);

    task.title[0] = '\0';
    assert(strcmp(passport_task_display_title(&task), "(untitled)") == 0);
    assert(strcmp(passport_task_display_title(NULL), "(untitled)") == 0);
}

static void test_state_machine(void)
{
    tasks_state_t state;
    tasks_state_init(&state);
    assert(state.screen == TASKS_SCREEN_LIST);
    assert(state.count == 0);

    // 空列表时不能进入详情、也不能移动选择
    assert(tasks_state_next(&state, TASKS_EV_OPEN) == TASKS_SCREEN_LIST);
    tasks_state_next(&state, TASKS_EV_SELECT_DOWN);
    assert(state.selected == 0);

    state.count = 3;
    tasks_state_next(&state, TASKS_EV_SELECT_DOWN);
    assert(state.selected == 1);
    tasks_state_next(&state, TASKS_EV_SELECT_UP);
    assert(state.selected == 0);
    tasks_state_next(&state, TASKS_EV_SELECT_UP);          // 回绕到末尾
    assert(state.selected == 2);

    // 打开详情、返回
    assert(tasks_state_next(&state, TASKS_EV_OPEN) == TASKS_SCREEN_DETAIL);
    assert(tasks_state_next(&state, TASKS_EV_BACK) == TASKS_SCREEN_LIST);

    // 列表里录音 = 新建任务，录完回到列表
    assert(tasks_state_next(&state, TASKS_EV_RECORD_START) == TASKS_SCREEN_BUSY);
    assert(state.record_origin == TASKS_SCREEN_LIST);
    assert(tasks_state_next(&state, TASKS_EV_RECORD_DONE) == TASKS_SCREEN_LIST);

    // 详情里录音 = 回报，录完回到详情(失败也回详情)
    tasks_state_next(&state, TASKS_EV_OPEN);
    assert(tasks_state_next(&state, TASKS_EV_RECORD_START) == TASKS_SCREEN_BUSY);
    assert(state.record_origin == TASKS_SCREEN_DETAIL);
    assert(tasks_state_next(&state, TASKS_EV_RECORD_FAILED) == TASKS_SCREEN_DETAIL);

    // 点按交付：详情 -> 等待 -> 确认完成 -> 列表
    assert(tasks_state_next(&state, TASKS_EV_TAP_START) == TASKS_SCREEN_TAP_WAIT);
    assert(tasks_state_next(&state, TASKS_EV_TAP_CONFIRMED) == TASKS_SCREEN_LIST);

    // 被要求确认：详情 -> 确认界面 -> 完成
    tasks_state_next(&state, TASKS_EV_OPEN);
    assert(tasks_state_next(&state, TASKS_EV_TAP_CONFIRM) == TASKS_SCREEN_TAP_CONFIRM);
    assert(tasks_state_next(&state, TASKS_EV_TAP_CONFIRMED) == TASKS_SCREEN_LIST);

    // 超时/失败回到详情
    tasks_state_next(&state, TASKS_EV_OPEN);
    tasks_state_next(&state, TASKS_EV_TAP_START);
    assert(tasks_state_next(&state, TASKS_EV_TAP_FAILED) == TASKS_SCREEN_DETAIL);

    // 列表页不该被点按事件带跑
    tasks_state_next(&state, TASKS_EV_BACK);
    assert(tasks_state_next(&state, TASKS_EV_TAP_CONFIRM) == TASKS_SCREEN_LIST);

    // 刷新后选中项被夹到有效范围
    state.count = 2;
    state.selected = 5;
    assert(tasks_state_next(&state, TASKS_EV_REFRESH) == TASKS_SCREEN_LIST);
    assert(state.selected == 1);

    // 状态文案必须是 ASCII
    const tasks_screen_t screens[] = { TASKS_SCREEN_LIST, TASKS_SCREEN_DETAIL, TASKS_SCREEN_BUSY,
                                       TASKS_SCREEN_TAP_WAIT, TASKS_SCREEN_TAP_CONFIRM };
    for (size_t i = 0; i < sizeof(screens) / sizeof(screens[0]); i++) {
        const char *text = tasks_screen_text(screens[i]);
        assert(text && text[0] != '\0');
        for (const unsigned char *p = (const unsigned char *)text; *p; p++) assert(*p <= 0x7E);
    }
}

static void test_tap_payload(void)
{
    uint8_t buffer[PASSPORT_TAP_PAYLOAD_LEN];
    passport_tap_payload_t payload = {
        .version = PASSPORT_TAP_VERSION,
        .role = PASSPORT_TAP_ROLE_REQUEST,
        .task_token = passport_tap_token_from_id("17297b30-ae3c-889b-3fde-4b296fb20074"),
        .nonce = 42,
    };

    assert(passport_tap_encode(&payload, buffer, sizeof(buffer)) == PASSPORT_TAP_PAYLOAD_LEN);

    passport_tap_payload_t decoded;
    assert(passport_tap_decode(buffer, sizeof(buffer), &decoded));
    assert(decoded.role == PASSPORT_TAP_ROLE_REQUEST);
    assert(decoded.task_token == payload.task_token);
    assert(decoded.nonce == 42);
    assert(passport_tap_same_task(&payload, &decoded));

    // 同一个任务 id 得到同一个令牌；不同任务不同
    assert(passport_tap_token_from_id("17297b30-ae3c-889b-3fde-4b296fb20074") == payload.task_token);
    assert(passport_tap_token_from_id("b13c7191-ea68-4b0d-82e7-5e0d9e8b0097") != payload.task_token);
    assert(passport_tap_token_from_id(NULL) == 0);

    // ACK 角色也能解码，且令牌相同即视为同一任务
    payload.role = PASSPORT_TAP_ROLE_ACK;
    assert(passport_tap_encode(&payload, buffer, sizeof(buffer)) == PASSPORT_TAP_PAYLOAD_LEN);
    assert(passport_tap_decode(buffer, sizeof(buffer), &decoded));
    assert(decoded.role == PASSPORT_TAP_ROLE_ACK);
    assert(passport_tap_same_task(&payload, &decoded));

    // 别人的广播/损坏数据必须被拒绝
    assert(!passport_tap_decode(buffer, PASSPORT_TAP_PAYLOAD_LEN - 1, &decoded));
    assert(!passport_tap_decode(NULL, 0, &decoded));
    uint8_t wrong_magic[PASSPORT_TAP_PAYLOAD_LEN];
    memcpy(wrong_magic, buffer, sizeof(wrong_magic));
    wrong_magic[0] = 'X';
    assert(!passport_tap_decode(wrong_magic, sizeof(wrong_magic), &decoded));
    uint8_t wrong_version[PASSPORT_TAP_PAYLOAD_LEN];
    memcpy(wrong_version, buffer, sizeof(wrong_version));
    wrong_version[2] = PASSPORT_TAP_VERSION + 1;
    assert(!passport_tap_decode(wrong_version, sizeof(wrong_version), &decoded));
    uint8_t wrong_role[PASSPORT_TAP_PAYLOAD_LEN];
    memcpy(wrong_role, buffer, sizeof(wrong_role));
    wrong_role[3] = 9;
    assert(!passport_tap_decode(wrong_role, sizeof(wrong_role), &decoded));

    // 目标缓冲区太小
    assert(passport_tap_encode(&payload, buffer, PASSPORT_TAP_PAYLOAD_LEN - 1) == 0);
    assert(!passport_tap_same_task(&payload, NULL));
}

int main(void)
{
    test_parse_list();
    test_parse_edge_cases();
    test_display_title();
    test_state_machine();
    test_tap_payload();
    return 0;
}
