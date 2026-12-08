// main/voice_task_logic.h —— VOICE TASK 页面里与 ESP-IDF / LVGL 无关的纯逻辑。
//
// 状态机、WAV 头构造、Webhook 响应解析都放在这里，好处是能在主机上直接跑测试
// (tests/test_voice_task_logic.c)，不需要板子、不需要 Wi-Fi。
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// 标准 44 字节 PCM WAV 头(RIFF + fmt + data)。
#define VOICE_TASK_WAV_HEADER_SIZE 44

typedef enum {
    VOICE_TASK_IDLE = 0,
    VOICE_TASK_CONNECTING,
    VOICE_TASK_READY,
    VOICE_TASK_RECORDING,
    VOICE_TASK_UPLOADING,
    VOICE_TASK_DONE,
    VOICE_TASK_ERROR,
} voice_task_state_t;

typedef enum {
    VOICE_TASK_EV_CONNECT_START = 0,
    VOICE_TASK_EV_CONNECTED,
    VOICE_TASK_EV_CONNECT_FAILED,
    VOICE_TASK_EV_TALK_START,
    VOICE_TASK_EV_TALK_STOP,
    VOICE_TASK_EV_UPLOAD_DONE,
    VOICE_TASK_EV_UPLOAD_FAILED,
    VOICE_TASK_EV_RESET,
} voice_task_event_t;

// 状态迁移表是页面行为的唯一事实来源。非法事件保持原状态不变(幂等)，
// 这样按键抖动、Wi-Fi 事件乱序都不会把页面推进到错误状态。
voice_task_state_t voice_task_next(voice_task_state_t state, voice_task_event_t event);

// 状态行文案。默认 Montserrat 字体没有中文字形，故这里只返回 ASCII。
const char *voice_task_state_text(voice_task_state_t state);

// 流式上传时用占位头：录音结束前不知道总长度，RIFF/data 两处长度先写 0xFFFFFFFF，
// 由服务端(n8n 的 Fix WAV Header 节点)按真实字节数回填。
void voice_task_wav_header_placeholder(uint8_t out[VOICE_TASK_WAV_HEADER_SIZE],
                                       uint32_t sample_rate, uint16_t channels,
                                       uint16_t bits);

// 已知 PCM 字节数时回填真实长度(本地回放/自测用；流式路径由服务端回填)。
void voice_task_wav_header_finalize(uint8_t out[VOICE_TASK_WAV_HEADER_SIZE],
                                    uint32_t pcm_bytes);

typedef struct {
    bool ok;
    char title[128];
    char error[96];
} voice_task_result_t;

// 解析 webhook 返回的 {"ok":true,"title":"...","transcript":"...","error":null}。
// 不依赖 cJSON，才能在主机上测试；解析失败返回 false 并保持 out 清零状态。
bool voice_task_parse_response(const char *json, size_t len, voice_task_result_t *out);

// 屏幕只能渲染 ASCII；中文任务标题必须走"已创建"这类兜底文案。
bool voice_task_text_is_ascii(const char *text);
