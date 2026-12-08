// main/voice_task_logic.c —— 纯逻辑实现，可被主机测试直接编译(不依赖 ESP-IDF/LVGL)。
#include "voice_task_logic.h"

#include "mini_json.h"
#include <string.h>

// ---------------------------------------------------------------- 状态机 ----

voice_task_state_t voice_task_next(voice_task_state_t state, voice_task_event_t event) {
    switch (event) {
    case VOICE_TASK_EV_CONNECT_START:
        return state == VOICE_TASK_IDLE ? VOICE_TASK_CONNECTING : state;
    case VOICE_TASK_EV_CONNECTED:
        return (state == VOICE_TASK_IDLE || state == VOICE_TASK_CONNECTING)
             ? VOICE_TASK_READY
             : state;
    case VOICE_TASK_EV_CONNECT_FAILED:
        // 录音/上传途中掉线不改状态：让上传按自己的超时失败，
        // 免得页面在录音中突然跳到错误态而丢掉正在录的内容。
        return (state == VOICE_TASK_RECORDING || state == VOICE_TASK_UPLOADING)
             ? state
             : VOICE_TASK_ERROR;
    case VOICE_TASK_EV_TALK_START:
        return (state == VOICE_TASK_READY || state == VOICE_TASK_DONE)
             ? VOICE_TASK_RECORDING
             : state;
    case VOICE_TASK_EV_TALK_STOP:
        return state == VOICE_TASK_RECORDING ? VOICE_TASK_UPLOADING : state;
    case VOICE_TASK_EV_UPLOAD_DONE:
        return state == VOICE_TASK_UPLOADING ? VOICE_TASK_DONE : state;
    case VOICE_TASK_EV_UPLOAD_FAILED:
        return state == VOICE_TASK_UPLOADING ? VOICE_TASK_ERROR : state;
    case VOICE_TASK_EV_RESET:
        return (state == VOICE_TASK_DONE || state == VOICE_TASK_ERROR)
             ? VOICE_TASK_READY
             : state;
    }
    return state;
}

const char *voice_task_state_text(voice_task_state_t state) {
    switch (state) {
    case VOICE_TASK_IDLE:       return "Hold UP to talk";
    case VOICE_TASK_CONNECTING: return "Joining Wi-Fi...";
    case VOICE_TASK_READY:      return "Hold UP to talk";
    case VOICE_TASK_RECORDING:  return "Recording... release UP";
    case VOICE_TASK_UPLOADING:  return "Creating task...";
    case VOICE_TASK_DONE:       return "Task created";
    case VOICE_TASK_ERROR:      return "Failed";
    }
    return "";
}

// --------------------------------------------------------------- WAV 头 ----

static void put_u32le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
}

static void put_u16le(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
}

void voice_task_wav_header_placeholder(uint8_t out[VOICE_TASK_WAV_HEADER_SIZE],
                                       uint32_t sample_rate, uint16_t channels,
                                       uint16_t bits) {
    const uint16_t bytes_per_sample = (uint16_t)(bits / 8);
    const uint32_t byte_rate = sample_rate * channels * bytes_per_sample;
    const uint16_t block_align = (uint16_t)(channels * bytes_per_sample);

    memcpy(out, "RIFF", 4);
    put_u32le(out + 4, 0xFFFFFFFFu);        // 服务端按真实长度回填
    memcpy(out + 8, "WAVE", 4);
    memcpy(out + 12, "fmt ", 4);
    put_u32le(out + 16, 16);                // fmt chunk 长度
    put_u16le(out + 20, 1);                 // 1 = PCM
    put_u16le(out + 22, channels);
    put_u32le(out + 24, sample_rate);
    put_u32le(out + 28, byte_rate);
    put_u16le(out + 32, block_align);
    put_u16le(out + 34, bits);
    memcpy(out + 36, "data", 4);
    put_u32le(out + 40, 0xFFFFFFFFu);       // 同上
}

void voice_task_wav_header_finalize(uint8_t out[VOICE_TASK_WAV_HEADER_SIZE],
                                    uint32_t pcm_bytes) {
    put_u32le(out + 4, pcm_bytes + 36);     // RIFF size = 36 + data size
    put_u32le(out + 40, pcm_bytes);
}

// ------------------------------------------------------------ 响应解析 ----
//
// 取值细节交给 mini_json(它有自己的主机测试)，这里只负责把响应映射成结果。

bool voice_task_parse_response(const char *json, size_t len, voice_task_result_t *out) {
    if (!json || !out || len == 0) return false;
    memset(out, 0, sizeof(*out));

    const char *end = json + len;
    const char *ok = mini_json_find(json, len, "ok");
    if (!ok || !mini_json_read_bool(ok, end, &out->ok)) return false;

    const char *title = mini_json_find(json, len, "title");
    if (title) (void)mini_json_read_string(title, end, out->title, sizeof(out->title));

    const char *error = mini_json_find(json, len, "error");
    if (error) (void)mini_json_read_string(error, end, out->error, sizeof(out->error));

    return true;
}

bool voice_task_text_is_ascii(const char *text) {
    if (!text) return false;
    for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
        if (*p > 0x7E) return false;
        if (*p < 0x20 && *p != '\n' && *p != '\t') return false;
    }
    return true;
}
