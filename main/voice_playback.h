// main/voice_playback.h —— 播放任务自带的录音(存在 Google Drive，由 n8n 代理取回)。
//
// 边下边放：下载和 I2S 写入都在同一条任务里，但播放不需要实时性，卡一下只是声音
// 断续，不会像录音那样把 DMA 缓冲搞溢出，所以这里不做环形缓冲。
#pragma once

#include "esp_err.h"
#include <stdbool.h>

// 下载 task_id 的录音并播放。ESP_ERR_NOT_FOUND 表示该任务没有录音。
esp_err_t voice_playback_task_audio(const char *task_id, uint32_t sample_rate);

// 请求停止播放(播放循环里轮询；可重复调用)。
void voice_playback_stop(void);

bool voice_playback_active(void);
