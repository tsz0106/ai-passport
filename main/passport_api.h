// main/passport_api.h —— 设备与 n8n webhook 之间的调用。
//
// 设备只认这几个端点，任务存储(现在是 n8n Data Table)与录音存储(Google Drive)都在
// 服务端，改动不需要重刷固件。端点路径相对 CONFIG_PASSPORT_API_BASE_URL：
//   POST /passport/tasks          列出任务
//   POST /passport/task-complete  标记完成
//   POST /passport/voice-task     语音新建任务
//   POST /passport/task-report    语音回报(附 taskId 与 by)
//   POST /passport/task-audio     取回任务录音(WAV)
#pragma once

#include "esp_err.h"
#include "passport_tasks_logic.h"
#include "voice_task_logic.h"

#include <stddef.h>

// 拉取任务列表。out->ok=false 时 out->error 里有服务端给的原因。
esp_err_t passport_api_list_tasks(passport_task_list_t *out);

// 标记任务完成。失败时把原因写进 error(可为 NULL)。
esp_err_t passport_api_complete_task(const char *task_id, const char *by,
                                     char *error, size_t error_len);

// (语音新建/语音回报已改走 BLE 串流,由 passport_voice_ble + tools/host 承担)

// 取回并播放任务的录音。ESP_ERR_NOT_FOUND 表示该任务没有录音。
esp_err_t passport_api_play_task_audio(const char *task_id);

// 停止正在进行的播放。
void passport_api_stop_playback(void);
