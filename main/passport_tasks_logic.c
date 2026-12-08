// main/passport_tasks_logic.c —— 见 passport_tasks_logic.h。
#include "passport_tasks_logic.h"

#include "mini_json.h"
#include <string.h>

// ------------------------------------------------------------- 任务列表 ----

// 从对象切片里取一个字符串字段；缺失或 null 时留空。
static void copy_field(const char *obj, const char *obj_end, const char *key,
                       char *out, size_t out_len) {
    out[0] = '\0';
    const size_t len = (size_t)(obj_end - obj);
    const char *value = mini_json_find(obj, len, key);
    if (!value || mini_json_is_null(value, obj_end)) return;
    (void)mini_json_read_string(value, obj_end, out, out_len);
}

bool passport_tasks_parse(const char *json, size_t len, passport_task_list_t *out) {
    if (!json || !out || len == 0) return false;
    memset(out, 0, sizeof(*out));

    const char *end = json + len;
    const char *ok = mini_json_find(json, len, "ok");
    if (!ok || !mini_json_read_bool(ok, end, &out->ok)) return false;

    const char *error = mini_json_find(json, len, "error");
    if (error && !mini_json_is_null(error, end)) {
        (void)mini_json_read_string(error, end, out->error, sizeof(out->error));
    }

    const char *tasks = mini_json_find(json, len, "tasks");
    if (!tasks || *tasks != '[') return true;      // 没有列表(例如错误响应)

    const char *cursor = tasks;
    while (out->count < PASSPORT_TASK_MAX) {
        const char *obj_end = NULL;
        const char *obj = mini_json_next_object(cursor, end, &obj_end);
        if (!obj) break;

        passport_task_t *task = &out->tasks[out->count];
        copy_field(obj, obj_end, "id", task->id, sizeof(task->id));
        copy_field(obj, obj_end, "title", task->title, sizeof(task->title));
        copy_field(obj, obj_end, "status", task->status, sizeof(task->status));
        copy_field(obj, obj_end, "projectName", task->project, sizeof(task->project));
        copy_field(obj, obj_end, "dueDate", task->due, sizeof(task->due));
        copy_field(obj, obj_end, "remindAt", task->remind, sizeof(task->remind));
        copy_field(obj, obj_end, "description", task->description, sizeof(task->description));

        if (task->id[0] != '\0') out->count++;
        cursor = obj_end + 1;
    }
    return true;
}

bool passport_task_is_done(const passport_task_t *task) {
    return task && strcmp(task->status, "Done") == 0;
}

const char *passport_task_display_title(const passport_task_t *task) {
    if (!task || task->title[0] == '\0') return "(untitled)";
    for (const unsigned char *p = (const unsigned char *)task->title; *p; p++) {
        if (*p > 0x7E || (*p < 0x20 && *p != '\t')) return "(non-ASCII title)";
    }
    return task->title;
}

// --------------------------------------------------------------- 状态机 ----

void tasks_state_init(tasks_state_t *state) {
    if (!state) return;
    state->screen = TASKS_SCREEN_LIST;
    state->record_origin = TASKS_SCREEN_LIST;
    state->selected = 0;
    state->count = 0;
}

static void clamp_selection(tasks_state_t *state) {
    if (state->count == 0) {
        state->selected = 0;
    } else if (state->selected >= state->count) {
        state->selected = state->count - 1;
    }
}

tasks_screen_t tasks_state_next(tasks_state_t *state, tasks_event_t event) {
    if (!state) return TASKS_SCREEN_LIST;
    clamp_selection(state);

    switch (event) {
    case TASKS_EV_SELECT_UP:
        if (state->screen == TASKS_SCREEN_LIST && state->count > 0) {
            state->selected = (state->selected + state->count - 1) % state->count;
        }
        break;
    case TASKS_EV_SELECT_DOWN:
        if (state->screen == TASKS_SCREEN_LIST && state->count > 0) {
            state->selected = (state->selected + 1) % state->count;
        }
        break;
    case TASKS_EV_OPEN:
        if (state->screen == TASKS_SCREEN_LIST && state->count > 0) {
            state->screen = TASKS_SCREEN_DETAIL;
        }
        break;
    case TASKS_EV_BACK:
        if (state->screen == TASKS_SCREEN_DETAIL) state->screen = TASKS_SCREEN_LIST;
        break;
    case TASKS_EV_RECORD_START:
        // 列表里按住 UP = 新建任务；详情里按住 UP = 回报
        if (state->screen == TASKS_SCREEN_LIST || state->screen == TASKS_SCREEN_DETAIL) {
            state->record_origin = state->screen;
            state->screen = TASKS_SCREEN_BUSY;
        }
        break;
    case TASKS_EV_RECORD_DONE:
    case TASKS_EV_RECORD_FAILED:
        if (state->screen == TASKS_SCREEN_BUSY) state->screen = state->record_origin;
        break;
    case TASKS_EV_TAP_START:
        if (state->screen == TASKS_SCREEN_DETAIL) state->screen = TASKS_SCREEN_TAP_WAIT;
        break;
    case TASKS_EV_TAP_CONFIRM:
        // 收到对方的确认请求：详情页里或已在等待中都可以转入确认界面
        if (state->screen == TASKS_SCREEN_DETAIL || state->screen == TASKS_SCREEN_TAP_WAIT) {
            state->screen = TASKS_SCREEN_TAP_CONFIRM;
        }
        break;
    case TASKS_EV_TAP_CONFIRMED:
        if (state->screen == TASKS_SCREEN_TAP_WAIT ||
            state->screen == TASKS_SCREEN_TAP_CONFIRM) {
            state->screen = TASKS_SCREEN_LIST;
        }
        break;
    case TASKS_EV_TAP_FAILED:
        if (state->screen == TASKS_SCREEN_TAP_WAIT ||
            state->screen == TASKS_SCREEN_TAP_CONFIRM) {
            state->screen = TASKS_SCREEN_DETAIL;
        }
        break;
    case TASKS_EV_REFRESH:
        state->screen = TASKS_SCREEN_LIST;
        clamp_selection(state);
        break;
    }
    return state->screen;
}

const char *tasks_screen_text(tasks_screen_t screen) {
    switch (screen) {
    case TASKS_SCREEN_LIST:       return "UP/DN pick  OK open";
    case TASKS_SCREEN_DETAIL:     return "UP hold: report  OK: play";
    case TASKS_SCREEN_BUSY:       return "Working...";
    case TASKS_SCREEN_TAP_WAIT:   return "Tap the other passport";
    case TASKS_SCREEN_TAP_CONFIRM: return "Confirm? OK = yes";
    }
    return "";
}

// ------------------------------------------------------- 点按交付载荷 ----

uint32_t passport_tap_token_from_id(const char *task_id) {
    if (!task_id) return 0;
    uint32_t hash = 2166136261u;                 // FNV-1a
    for (const unsigned char *p = (const unsigned char *)task_id; *p; p++) {
        hash ^= (uint32_t)*p;
        hash *= 16777619u;
    }
    return hash;
}

size_t passport_tap_encode(const passport_tap_payload_t *payload, uint8_t *out, size_t out_len) {
    if (!payload || !out || out_len < PASSPORT_TAP_PAYLOAD_LEN) return 0;
    out[0] = PASSPORT_TAP_MAGIC0;
    out[1] = PASSPORT_TAP_MAGIC1;
    out[2] = payload->version;
    out[3] = (uint8_t)payload->role;
    out[4] = (uint8_t)(payload->task_token & 0xFF);
    out[5] = (uint8_t)((payload->task_token >> 8) & 0xFF);
    out[6] = (uint8_t)((payload->task_token >> 16) & 0xFF);
    out[7] = (uint8_t)((payload->task_token >> 24) & 0xFF);
    out[8] = payload->nonce;
    return PASSPORT_TAP_PAYLOAD_LEN;
}

bool passport_tap_decode(const uint8_t *in, size_t len, passport_tap_payload_t *out) {
    if (!in || !out || len < PASSPORT_TAP_PAYLOAD_LEN) return false;
    if (in[0] != PASSPORT_TAP_MAGIC0 || in[1] != PASSPORT_TAP_MAGIC1) return false;
    if (in[2] != PASSPORT_TAP_VERSION) return false;
    if (in[3] > PASSPORT_TAP_ROLE_ACK) return false;

    out->version = in[2];
    out->role = (passport_tap_role_t)in[3];
    out->task_token = (uint32_t)in[4] | ((uint32_t)in[5] << 8) |
                      ((uint32_t)in[6] << 16) | ((uint32_t)in[7] << 24);
    out->nonce = in[8];
    return true;
}

bool passport_tap_same_task(const passport_tap_payload_t *a, const passport_tap_payload_t *b) {
    if (!a || !b) return false;
    return a->version == b->version && a->task_token == b->task_token;
}
