// main/voice_playback.c —— 见 voice_playback.h。
#include "voice_playback.h"

#include "bsp_audio.h"
#include "mini_json.h"
#include "voice_task_logic.h"      // VOICE_TASK_WAV_HEADER_SIZE

#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "sdkconfig.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "voice_playback";

#define HTTP_TIMEOUT_MS 30000
#define READ_BYTES      2048

static volatile bool s_stop;
static volatile bool s_active;

void voice_playback_stop(void) {
    s_stop = true;
}

bool voice_playback_active(void) {
    return s_active;
}

esp_err_t voice_playback_task_audio(const char *task_id, uint32_t sample_rate) {
    if (!task_id || task_id[0] == '\0') return ESP_ERR_INVALID_ARG;
    if (s_active) return ESP_ERR_INVALID_STATE;

    char url[160];
    snprintf(url, sizeof(url), "%s/passport/task-audio", CONFIG_PASSPORT_API_BASE_URL);

    char request[160];
    const int request_len = snprintf(request, sizeof(request), "{\"taskId\":\"%s\"}", task_id);

    esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = HTTP_TIMEOUT_MS,
        .crt_bundle_attach = esp_crt_bundle_attach,
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) return ESP_ERR_NO_MEM;

    esp_http_client_set_header(client, "Content-Type", "application/json");

    char *buf = malloc(READ_BYTES);
    if (!buf) {
        esp_http_client_cleanup(client);
        return ESP_ERR_NO_MEM;
    }

    esp_err_t err = ESP_OK;
    s_stop = false;
    s_active = true;

    if (esp_http_client_open(client, request_len) != ESP_OK ||
        esp_http_client_write(client, request, request_len) < 0) {
        err = ESP_FAIL;
        goto cleanup;
    }
    (void)esp_http_client_fetch_headers(client);

    const int status = esp_http_client_get_status_code(client);
    if (status < 200 || status >= 300) {
        ESP_LOGE(TAG, "task-audio 返回 HTTP %d", status);
        err = ESP_FAIL;
        goto cleanup;
    }

    if (bsp_audio_set_format(sample_rate, 16, 1) != ESP_OK) {
        err = ESP_FAIL;
        goto cleanup;
    }
    bsp_audio_set_volume(80);

    // 服务端没有录音时返回 JSON：首字节是 '{' 就当作"没有录音"
    size_t header_left = VOICE_TASK_WAV_HEADER_SIZE;
    bool first_chunk = true;

    for (;;) {
        if (s_stop) {
            err = ESP_ERR_INVALID_STATE;
            break;
        }
        const int got = esp_http_client_read(client, buf, READ_BYTES);
        if (got < 0) {
            err = ESP_FAIL;
            break;
        }
        if (got == 0) break;                     // 播放完毕

        const char *pcm = buf;
        size_t pcm_len = (size_t)got;

        if (first_chunk) {
            first_chunk = false;
            if (buf[0] == '{') {
                char error[96] = { 0 };
                const char *value = mini_json_find(buf, (size_t)got, "error");
                if (value) (void)mini_json_read_string(value, buf + got, error, sizeof(error));
                ESP_LOGW(TAG, "该任务没有录音: %s", error);
                err = ESP_ERR_NOT_FOUND;
                break;
            }
            if (memcmp(buf, "RIFF", 4) != 0) {
                ESP_LOGE(TAG, "返回的不是 WAV");
                err = ESP_FAIL;
                break;
            }
        }

        // 跳过 44 字节 WAV 头(可能跨多次读取)
        if (header_left > 0) {
            const size_t skip = pcm_len < header_left ? pcm_len : header_left;
            pcm += skip;
            pcm_len -= skip;
            header_left -= skip;
        }
        if (pcm_len == 0) continue;

        // 保证写入的是完整的 16bit 采样
        const size_t aligned = pcm_len - (pcm_len % sizeof(int16_t));
        if (aligned > 0 && bsp_audio_write(pcm, aligned) != ESP_OK) {
            err = ESP_FAIL;
            break;
        }
    }

cleanup:
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    free(buf);
    s_active = false;
    return err;
}
