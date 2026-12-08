// tests/test_voice_task_logic.c —— VOICE TASK 纯逻辑的主机测试(无硬件、无 ESP-IDF)。
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "voice_task_logic.h"

static void test_state_machine(void)
{
    assert(voice_task_next(VOICE_TASK_IDLE, VOICE_TASK_EV_CONNECT_START)
           == VOICE_TASK_CONNECTING);
    assert(voice_task_next(VOICE_TASK_CONNECTING, VOICE_TASK_EV_CONNECTED)
           == VOICE_TASK_READY);
    assert(voice_task_next(VOICE_TASK_CONNECTING, VOICE_TASK_EV_CONNECT_FAILED)
           == VOICE_TASK_ERROR);
    assert(voice_task_next(VOICE_TASK_READY, VOICE_TASK_EV_TALK_START)
           == VOICE_TASK_RECORDING);
    assert(voice_task_next(VOICE_TASK_RECORDING, VOICE_TASK_EV_TALK_STOP)
           == VOICE_TASK_UPLOADING);
    assert(voice_task_next(VOICE_TASK_UPLOADING, VOICE_TASK_EV_UPLOAD_DONE)
           == VOICE_TASK_DONE);
    assert(voice_task_next(VOICE_TASK_UPLOADING, VOICE_TASK_EV_UPLOAD_FAILED)
           == VOICE_TASK_ERROR);
    assert(voice_task_next(VOICE_TASK_ERROR, VOICE_TASK_EV_RESET) == VOICE_TASK_READY);
    assert(voice_task_next(VOICE_TASK_DONE, VOICE_TASK_EV_RESET) == VOICE_TASK_READY);

    // 录完可以直接接着录下一条
    assert(voice_task_next(VOICE_TASK_DONE, VOICE_TASK_EV_TALK_START)
           == VOICE_TASK_RECORDING);

    // 非法事件保持原状态(幂等)，避免乱序事件把页面推进错误状态
    assert(voice_task_next(VOICE_TASK_IDLE, VOICE_TASK_EV_TALK_START) == VOICE_TASK_IDLE);
    assert(voice_task_next(VOICE_TASK_IDLE, VOICE_TASK_EV_UPLOAD_DONE) == VOICE_TASK_IDLE);
    assert(voice_task_next(VOICE_TASK_READY, VOICE_TASK_EV_TALK_STOP) == VOICE_TASK_READY);
    assert(voice_task_next(VOICE_TASK_RECORDING, VOICE_TASK_EV_RESET)
           == VOICE_TASK_RECORDING);
    assert(voice_task_next(VOICE_TASK_UPLOADING, VOICE_TASK_EV_UPLOAD_DONE)
           == VOICE_TASK_DONE);
    // 录音/上传中掉线不打断当前动作
    assert(voice_task_next(VOICE_TASK_RECORDING, VOICE_TASK_EV_CONNECT_FAILED)
           == VOICE_TASK_RECORDING);
    assert(voice_task_next(VOICE_TASK_UPLOADING, VOICE_TASK_EV_CONNECT_FAILED)
           == VOICE_TASK_UPLOADING);
}

static void test_state_texts_are_ascii(void)
{
    const voice_task_state_t states[] = {
        VOICE_TASK_IDLE, VOICE_TASK_CONNECTING, VOICE_TASK_READY, VOICE_TASK_RECORDING,
        VOICE_TASK_UPLOADING, VOICE_TASK_DONE, VOICE_TASK_ERROR,
    };
    for (size_t i = 0; i < sizeof(states) / sizeof(states[0]); i++) {
        const char *text = voice_task_state_text(states[i]);
        assert(text != NULL);
        assert(text[0] != '\0');
        // 默认 Montserrat 字体没有中文字形：状态行必须保持 ASCII
        assert(voice_task_text_is_ascii(text));
    }
}

static void test_wav_header(void)
{
    uint8_t header[VOICE_TASK_WAV_HEADER_SIZE];

    voice_task_wav_header_placeholder(header, 16000, 1, 16);
    assert(memcmp(header, "RIFF", 4) == 0);
    assert(memcmp(header + 8, "WAVE", 4) == 0);
    assert(memcmp(header + 12, "fmt ", 4) == 0);
    assert(memcmp(header + 36, "data", 4) == 0);
    // 占位长度由服务端回填
    assert(header[4] == 0xFF && header[5] == 0xFF && header[6] == 0xFF && header[7] == 0xFF);
    assert(header[40] == 0xFF && header[43] == 0xFF);
    // fmt: PCM, 单声道, 16 kHz, 16 bit
    assert(header[20] == 1 && header[21] == 0);
    assert(header[22] == 1 && header[23] == 0);
    assert(header[24] == 0x80 && header[25] == 0x3E);        // 16000 = 0x3E80
    assert(header[28] == 0x00 && header[29] == 0x7D);        // byte rate 32000
    assert(header[32] == 2 && header[33] == 0);              // block align
    assert(header[34] == 16 && header[35] == 0);

    // 3 秒 16 kHz 16 bit 单声道 = 96000 字节
    voice_task_wav_header_finalize(header, 96000);
    assert(header[4] == 0x24 && header[5] == 0x77 && header[6] == 0x01 && header[7] == 0x00);
    assert(header[40] == 0x00 && header[41] == 0x77 && header[42] == 0x01 && header[43] == 0x00);
}

static void test_parse_response(void)
{
    voice_task_result_t result;

    const char *good = "{\"ok\":true,\"title\":\"Buy milk\",\"transcript\":\"Buy milk\",\"error\":null}";
    assert(voice_task_parse_response(good, strlen(good), &result));
    assert(result.ok);
    assert(strcmp(result.title, "Buy milk") == 0);
    assert(result.error[0] == '\0');

    const char *failed = "{\"ok\":false,\"title\":\"\",\"transcript\":\"\",\"error\":\"No speech detected\"}";
    assert(voice_task_parse_response(failed, strlen(failed), &result));
    assert(!result.ok);
    assert(strcmp(result.error, "No speech detected") == 0);

    // 值里出现同名键名子串、逗号和转义引号时不能误判
    const char *tricky =
        "{\"ok\":true,\"title\":\"Call \\\"title\\\", then buy milk\",\"transcript\":\"x\"}";
    assert(voice_task_parse_response(tricky, strlen(tricky), &result));
    assert(result.ok);
    assert(strcmp(result.title, "Call \"title\", then buy milk") == 0);

    // \uXXXX 不解码，直接变成 '?'，于是中文标题走 ASCII 兜底文案
    const char *cjk = "{\"ok\":true,\"title\":\"\\u8cb7\\u725b\\u5976\",\"transcript\":\"\"}";
    assert(voice_task_parse_response(cjk, strlen(cjk), &result));
    assert(result.ok);
    assert(strcmp(result.title, "???") == 0);
    assert(voice_task_text_is_ascii(result.title));

    // 服务端原样返回 UTF-8 时同样要判定为非 ASCII
    const char *utf8 = "{\"ok\":true,\"title\":\"\xE8\xB2\xB7\xE7\x89\x9B\xE5\xA5\xB6\"}";
    assert(voice_task_parse_response(utf8, strlen(utf8), &result));
    assert(!voice_task_text_is_ascii(result.title));

    // 没有 ok 字段 / 截断 / 空输入都算解析失败
    const char *no_ok = "{\"title\":\"x\"}";
    assert(!voice_task_parse_response(no_ok, strlen(no_ok), &result));
    assert(!voice_task_parse_response("{\"ok\":", 6, &result));
    assert(!voice_task_parse_response("", 0, &result));
    assert(!voice_task_parse_response(NULL, 0, &result));

    // 长标题必须被截断而不是溢出
    char long_json[512];
    int written = snprintf(long_json, sizeof(long_json), "{\"ok\":true,\"title\":\"%s\"}",
                           "abcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyz"
                           "abcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyz");
    assert(written > 0 && (size_t)written < sizeof(long_json));
    assert(voice_task_parse_response(long_json, (size_t)written, &result));
    assert(strlen(result.title) == sizeof(result.title) - 1);
}

static void test_text_is_ascii(void)
{
    assert(voice_task_text_is_ascii("Hold UP to talk"));
    assert(voice_task_text_is_ascii(""));
    assert(voice_task_text_is_ascii("line1\nline2\tok"));
    assert(!voice_task_text_is_ascii(NULL));
    assert(!voice_task_text_is_ascii("caf\xC3\xA9"));
    assert(!voice_task_text_is_ascii("bell\x07"));
}

int main(void)
{
    test_state_machine();
    test_state_texts_are_ascii();
    test_wav_header();
    test_parse_response();
    test_text_is_ascii();
    return 0;
}
