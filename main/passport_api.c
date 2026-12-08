// main/passport_api.c —— 见 passport_api.h。
#include "passport_api.h"

#include "voice_playback.h"

#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "sdkconfig.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "passport_api";

#define HTTP_TIMEOUT_MS 30000
#define LIST_MAX_BYTES  (16 * 1024)     // 20 条任务 × (标题+截断后的描述) 的余量

#define SAMPLE_RATE_HZ   16000
#define SAMPLE_BITS      16
#define SAMPLE_CHANNELS  1

static void build_url(char *out, size_t out_len, const char *path) {
    snprintf(out, out_len, "%s%s", CONFIG_PASSPORT_API_BASE_URL, path);
}

// 简单 JSON POST：用 perform() 收响应，响应体经事件回调拼进调用方的缓冲。
typedef struct {
    char *buf;
    size_t len;
    size_t used;
} http_body_t;

static esp_err_t on_http_event(esp_http_client_event_t *evt) {
    if (evt->event_id != HTTP_EVENT_ON_DATA) return ESP_OK;
    http_body_t *body = (http_body_t *)evt->user_data;
    if (!body || !body->buf || evt->data_len <= 0) return ESP_OK;

    const size_t room = body->len - body->used - 1;
    const size_t take = (size_t)evt->data_len < room ? (size_t)evt->data_len : room;
    if (take > 0) {
        memcpy(body->buf + body->used, evt->data, take);
        body->used += take;
        body->buf[body->used] = '\0';
    }
    return ESP_OK;
}

static esp_err_t post_json(const char *url, const char *json, char *response, size_t response_len,
                           int *status_out) {
    if (response && response_len > 0) response[0] = '\0';

    http_body_t body = { .buf = response, .len = response_len, .used = 0 };
    esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = HTTP_TIMEOUT_MS,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .event_handler = on_http_event,
        .user_data = &body,
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) return ESP_ERR_NO_MEM;

    esp_http_client_set_header(client, "Content-Type", "application/json");
    esp_http_client_set_post_field(client, json, (int)strlen(json));

    const esp_err_t err = esp_http_client_perform(client);
    const int status = esp_http_client_get_status_code(client);
    if (status_out) *status_out = status;
    esp_http_client_cleanup(client);

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "POST %s 失败: %s", url, esp_err_to_name(err));
        return err;
    }
    if (status < 200 || status >= 300) {
        ESP_LOGE(TAG, "POST %s -> HTTP %d: %.200s", url, status, response ? response : "");
        return ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t passport_api_list_tasks(passport_task_list_t *out) {
    if (!out) return ESP_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));

    char url[160];
    build_url(url, sizeof(url), "/passport/tasks");

    char *response = malloc(LIST_MAX_BYTES);
    if (!response) return ESP_ERR_NO_MEM;

    const esp_err_t err = post_json(url, "{\"limit\":20}", response, LIST_MAX_BYTES, NULL);
    if (err == ESP_OK) {
        if (!passport_tasks_parse(response, strlen(response), out)) {
            ESP_LOGE(TAG, "任务列表响应无法解析: %.120s", response);
            snprintf(out->error, sizeof(out->error), "Bad response");
            out->ok = false;
        }
    } else {
        snprintf(out->error, sizeof(out->error), "Server unreachable");
        out->ok = false;
    }
    free(response);
    return err;
}

esp_err_t passport_api_complete_task(const char *task_id, const char *by,
                                     char *error, size_t error_len) {
    if (!task_id || task_id[0] == '\0') return ESP_ERR_INVALID_ARG;
    if (error && error_len > 0) error[0] = '\0';

    char url[160];
    build_url(url, sizeof(url), "/passport/task-complete");

    char request[256];
    snprintf(request, sizeof(request), "{\"taskId\":\"%s\",\"by\":\"%s\"}",
             task_id, by ? by : "");

    char response[512];
    const esp_err_t err = post_json(url, request, response, sizeof(response), NULL);

    voice_task_result_t result;
    memset(&result, 0, sizeof(result));
    if (voice_task_parse_response(response, strlen(response), &result) && !result.ok) {
        if (error && error_len > 0) {
            snprintf(error, error_len, "%s",
                     result.error[0] ? result.error : "Completion rejected");
        }
        return ESP_FAIL;
    }
    if (err != ESP_OK && error && error_len > 0) {
        snprintf(error, error_len, "Server unreachable");
    }
    return err;
}

esp_err_t passport_api_play_task_audio(const char *task_id) {
    return voice_playback_task_audio(task_id, SAMPLE_RATE_HZ);
}

void passport_api_stop_playback(void) {
    voice_playback_stop();
}
