// main/mini_json.c —— 见 mini_json.h 的说明。
#include "mini_json.h"

#include <string.h>

static bool is_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

// 从 p(指向 '"') 跳到字符串结束的引号之后；跳过转义。返回 NULL 表示未闭合。
static const char *skip_string(const char *p, const char *end) {
    for (p = p + 1; p < end; p++) {
        if (*p == '\\') {
            p++;
            continue;
        }
        if (*p == '"') return p + 1;
    }
    return NULL;
}

const char *mini_json_find(const char *json, size_t len, const char *key) {
    if (!json || !key) return NULL;
    const char *end = json + len;
    const size_t key_len = key[0] ? strlen(key) : 0;
    if (key_len == 0) return NULL;

    bool in_string = false;
    bool expect_key = false;

    for (const char *p = json; p < end; p++) {
        const char c = *p;
        if (in_string) {
            if (c == '\\') {
                p++;
                continue;
            }
            if (c == '"') in_string = false;
            continue;
        }
        if (c == '"') {
            if (!expect_key) {
                in_string = true;          // 这是字符串值
                continue;
            }
            const char *name = p + 1;
            const char *name_end = name;
            while (name_end < end) {
                if (*name_end == '\\') {
                    name_end += 2;
                    continue;
                }
                if (*name_end == '"') break;
                name_end++;
            }
            if (name_end >= end) return NULL;
            if ((size_t)(name_end - name) == key_len &&
                memcmp(name, key, key_len) == 0) {
                const char *q = name_end + 1;
                while (q < end && is_space(*q)) q++;
                if (q >= end || *q != ':') return NULL;
                q++;
                while (q < end && is_space(*q)) q++;
                return q < end ? q : NULL;
            }
            p = name_end;                  // 跳过键名，继续找下一个键
            expect_key = false;
            continue;
        }
        if (c == '{' || c == ',') {
            expect_key = true;
        } else if (!is_space(c)) {
            expect_key = false;
        }
    }
    return NULL;
}

bool mini_json_read_string(const char *value, const char *end, char *out, size_t out_len) {
    if (!value || !out || out_len == 0 || value >= end || *value != '"') return false;
    size_t used = 0;
    for (const char *p = value + 1; p < end; p++) {
        char c = *p;
        if (c == '"') {
            out[used] = '\0';
            return true;
        }
        if (c == '\\' && p + 1 < end) {
            const char esc = *++p;
            switch (esc) {
            case 'n':  c = '\n'; break;
            case 't':  c = '\t'; break;
            case 'r':  c = '\r'; break;
            case '"':  c = '"';  break;
            case '\\': c = '\\'; break;
            case '/':  c = '/';  break;
            case 'u':
                // \uXXXX 不解码：写 '?' 让界面走 ASCII 兜底文案(屏幕无中文字形)
                c = '?';
                for (int i = 0; i < 4 && p + 1 < end; i++) p++;
                break;
            default: c = esc; break;
            }
        }
        if (used + 1 < out_len) out[used++] = c;
    }
    return false;
}

bool mini_json_read_bool(const char *value, const char *end, bool *out) {
    if (!value || !out) return false;
    const size_t left = (size_t)(end - value);
    if (left >= 4 && memcmp(value, "true", 4) == 0) {
        *out = true;
        return true;
    }
    if (left >= 5 && memcmp(value, "false", 5) == 0) {
        *out = false;
        return true;
    }
    return false;
}

bool mini_json_is_null(const char *value, const char *end) {
    if (!value) return false;
    return (size_t)(end - value) >= 4 && memcmp(value, "null", 4) == 0;
}

const char *mini_json_object_end(const char *obj, const char *end) {
    if (!obj || obj >= end || *obj != '{') return NULL;
    int depth = 0;
    for (const char *p = obj; p < end; p++) {
        const char c = *p;
        if (c == '"') {
            p = skip_string(p, end);
            if (!p) return NULL;
            p--;
            continue;
        }
        if (c == '{' || c == '[') {
            depth++;
        } else if (c == '}' || c == ']') {
            if (--depth == 0) return p;
        }
    }
    return NULL;
}

const char *mini_json_next_object(const char *cursor, const char *end, const char **obj_end) {
    if (!cursor || cursor >= end) return NULL;
    for (const char *p = cursor; p < end; p++) {
        if (*p == '"') {
            const char *after = skip_string(p, end);
            if (!after) return NULL;
            p = after - 1;
            continue;
        }
        if (*p == '{') {
            const char *close = mini_json_object_end(p, end);
            if (!close) return NULL;
            if (obj_end) *obj_end = close;
            return p;
        }
        if (*p == ']') return NULL;         // 数组结束
    }
    return NULL;
}
