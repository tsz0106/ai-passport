// main/passport_wifi.h —— 页面共用的 Wi-Fi STA 连接(凭证来自 Kconfig)。
//
// 从原来的 Voice Task 页面抽出来：Tasks 页面同样需要联网，连接逻辑只留一份。
#pragma once

#include "esp_err.h"
#include <stdbool.h>

// 用 CONFIG_PASSPORT_WIFI_SSID/PASSWORD 连接。成功返回 ESP_OK；
// 未配置凭证返回 ESP_ERR_INVALID_STATE(页面据此提示去 menuconfig 设置)。
esp_err_t passport_wifi_join(void);

// 断开并释放 Wi-Fi/NVS 相关资源。可重复调用。
void passport_wifi_leave(void);

// 当前是否已连上并拿到 IP。
bool passport_wifi_is_connected(void);
