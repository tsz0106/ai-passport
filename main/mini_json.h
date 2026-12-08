// main/mini_json.h —— 极简 JSON 取值工具。
//
// 设备端只需要从固定形状的响应里抠几个字段，为此引入 cJSON 不值得：
// 这里手写一个够用的小解析器，好处是纯 C、无依赖，可以直接在主机上测试
// (tests/test_mini_json.c)。它不构造对象树，只做"定位 + 读值"。
#pragma once

#include <stdbool.h>
#include <stddef.h>

// 取某个键的值起点(跳过键名和冒号后的空白)。只在 '{' 或 ',' 之后出现的引号
// 才算键名，且会跳过字符串内的转义，避免把值里的同名子串当成键。
// 找不到返回 NULL。
const char *mini_json_find(const char *json, size_t len, const char *key);

// 把值读成字符串。value 必须指向 '"'。转义序列会解开(\uXXXX 记为 '?')，
// 超长会被截断。成功返回 true；引号未闭合返回 false。
bool mini_json_read_string(const char *value, const char *end, char *out, size_t out_len);

// 读布尔值(仅接受 true / false)。
bool mini_json_read_bool(const char *value, const char *end, bool *out);

// 值是否为 null(设备端把 null 当作"没有这个字段")。
bool mini_json_is_null(const char *value, const char *end);

// 在数组里迭代对象：cursor 从数组起点(或上一个对象结尾)开始，
// 返回下一个对象的 '{'，并把 *obj_end 指向配对的 '}'；没有更多对象返回 NULL。
const char *mini_json_next_object(const char *cursor, const char *end, const char **obj_end);

// 把对象切片当独立文档用时，用这个算出切片终点。
const char *mini_json_object_end(const char *obj, const char *end);
