// tests/test_mini_json.c —— mini_json 的主机测试(无硬件、无 ESP-IDF)。
#include <assert.h>
#include <string.h>

#include "mini_json.h"

static void test_find(void)
{
    const char *doc = "{\"ok\":true,\"tasks\":[{\"id\":\"a\"}],\"error\":null}";
    const size_t len = strlen(doc);

    const char *ok = mini_json_find(doc, len, "ok");
    assert(ok && strncmp(ok, "true", 4) == 0);

    const char *tasks = mini_json_find(doc, len, "tasks");
    assert(tasks && *tasks == '[');

    const char *error = mini_json_find(doc, len, "error");
    assert(error && mini_json_is_null(error, doc + len));

    assert(mini_json_find(doc, len, "missing") == NULL);

    // 键名出现在字符串值里时不能误命中
    const char *tricky = "{\"title\":\"the ok field\",\"ok\":false}";
    const char *tricky_ok = mini_json_find(tricky, strlen(tricky), "ok");
    assert(tricky_ok && strncmp(tricky_ok, "false", 5) == 0);

    // 值里的转义引号不能让解析器跑偏
    const char *escaped = "{\"a\":\"he said \\\"ok\\\"\",\"ok\":true}";
    const char *escaped_ok = mini_json_find(escaped, strlen(escaped), "ok");
    assert(escaped_ok && strncmp(escaped_ok, "true", 4) == 0);

    // 冒号前后的空白
    const char *spaced = "{ \"ok\" :  true }";
    const char *spaced_ok = mini_json_find(spaced, strlen(spaced), "ok");
    assert(spaced_ok && strncmp(spaced_ok, "true", 4) == 0);

    assert(mini_json_find(NULL, 0, "ok") == NULL);
    assert(mini_json_find(doc, len, "") == NULL);
}

static void test_read_string(void)
{
    const char *doc = "{\"title\":\"Buy milk\",\"esc\":\"a\\\"b\\\\c\\nd\",\"cjk\":\"\\u8cb7\"}";
    const char *end = doc + strlen(doc);
    char buf[64];

    const char *title = mini_json_find(doc, strlen(doc), "title");
    assert(mini_json_read_string(title, end, buf, sizeof(buf)));
    assert(strcmp(buf, "Buy milk") == 0);

    const char *esc = mini_json_find(doc, strlen(doc), "esc");
    assert(mini_json_read_string(esc, end, buf, sizeof(buf)));
    assert(strcmp(buf, "a\"b\\c\nd") == 0);

    // \uXXXX 不解码，变成 '?'(屏幕没有中文字形)
    const char *cjk = mini_json_find(doc, strlen(doc), "cjk");
    assert(mini_json_read_string(cjk, end, buf, sizeof(buf)));
    assert(strcmp(buf, "?") == 0);

    // 截断而不是溢出
    char small[5];
    assert(mini_json_read_string(title, end, small, sizeof(small)));
    assert(strcmp(small, "Buy ") == 0);

    // 非字符串值
    const char *ok = mini_json_find(doc, strlen(doc), "title");
    assert(ok != NULL);
    assert(!mini_json_read_string(NULL, end, buf, sizeof(buf)));
    char empty[4];
    assert(!mini_json_read_string(end, end, empty, sizeof(empty)));
}

static void test_bool_and_null(void)
{
    const char *doc = "{\"t\":true,\"f\":false,\"n\":null,\"num\":12}";
    const size_t len = strlen(doc);
    const char *end = doc + len;
    bool value = false;

    assert(mini_json_read_bool(mini_json_find(doc, len, "t"), end, &value) && value);
    assert(mini_json_read_bool(mini_json_find(doc, len, "f"), end, &value) && !value);
    assert(!mini_json_read_bool(mini_json_find(doc, len, "n"), end, &value));
    assert(!mini_json_read_bool(mini_json_find(doc, len, "num"), end, &value));

    assert(mini_json_is_null(mini_json_find(doc, len, "n"), end));
    assert(!mini_json_is_null(mini_json_find(doc, len, "t"), end));
    assert(!mini_json_is_null(NULL, end));
}

static void test_object_iteration(void)
{
    const char *doc =
        "{\"tasks\":[{\"id\":\"one\",\"title\":\"first\"},{\"id\":\"two\"},{\"id\":\"three\"}],\"ok\":true}";
    const char *end = doc + strlen(doc);
    const char *tasks = mini_json_find(doc, strlen(doc), "tasks");
    assert(tasks && *tasks == '[');

    const char *cursor = tasks;
    const char *expected_ids[] = { "one", "two", "three" };
    size_t index = 0;

    while (index < 3) {
        const char *obj_end = NULL;
        const char *obj = mini_json_next_object(cursor, end, &obj_end);
        assert(obj != NULL);
        assert(*obj == '{' && *obj_end == '}');

        char id[16];
        const char *value = mini_json_find(obj, (size_t)(obj_end - obj), "id");
        assert(mini_json_read_string(value, obj_end, id, sizeof(id)));
        assert(strcmp(id, expected_ids[index]) == 0);

        index++;
        cursor = obj_end + 1;
    }

    const char *obj_end = NULL;
    assert(mini_json_next_object(cursor, end, &obj_end) == NULL);

    // 空数组
    const char *empty = "{\"tasks\":[]}";
    const char *empty_tasks = mini_json_find(empty, strlen(empty), "tasks");
    assert(mini_json_next_object(empty_tasks, empty + strlen(empty), &obj_end) == NULL);

    // 嵌套对象 + 字符串里的括号不能让配对出错
    const char *nested = "{\"tasks\":[{\"a\":{\"b\":1},\"c\":\"}{[\"},{\"a\":{}}]}";
    const char *nested_end = nested + strlen(nested);
    const char *nested_tasks = mini_json_find(nested, strlen(nested), "tasks");
    const char *first_end = NULL;
    const char *first = mini_json_next_object(nested_tasks, nested_end, &first_end);
    assert(first != NULL && first_end != NULL && *first_end == '}');
    const char *second_end = NULL;
    const char *second = mini_json_next_object(first_end + 1, nested_end, &second_end);
    assert(second != NULL && second_end != NULL);
    const char *third_end = NULL;
    assert(mini_json_next_object(second_end + 1, nested_end, &third_end) == NULL);
}

static void test_object_end_direct(void)
{
    const char *doc = "{\"a\":1}trailing";
    const char *close = mini_json_object_end(doc, doc + strlen(doc));
    assert(close != NULL && *close == '}' && close == doc + 6);

    const char *not_object = "not-an-object";
    assert(mini_json_object_end(not_object, not_object + strlen(not_object)) == NULL);
    const char *unclosed = "{\"unclosed\":1";
    assert(mini_json_object_end(unclosed, unclosed + strlen(unclosed)) == NULL);
}

int main(void)
{
    test_find();
    test_read_string();
    test_bool_and_null();
    test_object_iteration();
    test_object_end_direct();
    return 0;
}
