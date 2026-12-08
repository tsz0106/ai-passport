// main/passport_voice_ble.h —— 語音輸入走 BLE:20ms IMA ADPCM 幀串流到桌面 host。
//
// 架構參考 alanshen6666-collab/vokie-ai-passport-firmware(MIT):C3 沒 PSRAM,
// 在設備上做 WiFi+TLS+錄音三件事會互相搶內存(實測錄音變噪、TLS 握手失敗)。
// 改為:錄音幀經 BLE notify 串流,STT 與任務建立在 host 端完成,設備端
// 幾乎不佔內存(320 採樣 → 166 字節 ADPCM,一幀一個通知)。
//
// 協議 v1(服務 UUID 7f0e0001-...):Control(寫+通知)、Audio(通知)、Device info(讀)。
// 本模組在 Vokie 協議上加一條 intent 消息(任務 vs 回報+taskId),由本項目的
// host 代理(tools/host)消費;標準 Vokie host 會忽略未知消息類型。
#pragma once

#include "esp_err.h"
#include <stdbool.h>

// host 狀態(host 經 Control 寫入 host_state 時回調;回調在 NimBLE host 任務上下文
// 執行,實現裡只應輕量存標誌/發通知,勿做重活)
typedef enum {
    PASSPORT_VOICE_HOST_READY = 0,
    PASSPORT_VOICE_HOST_PROCESSING,
    PASSPORT_VOICE_HOST_SUCCESS,
    PASSPORT_VOICE_HOST_ERROR,
    PASSPORT_VOICE_HOST_DISCONNECTED,
} passport_voice_host_state_t;

typedef void (*passport_voice_state_cb_t)(passport_voice_host_state_t state, void *ctx);

// 啟動 BLE 外設(廣播 + GATT 服務 + 採編碼任務)。冪等;整個應用生命週期啟動一次。
esp_err_t passport_voice_ble_start(void);

// host 已連接、訂閱 Control/Audio 並完成 host_ready 握手。
bool passport_voice_ble_ready(void);

// 開始一次錄音會話:先發 intent(host 據此路由到「新建任務」或「回報任務」),
// 再發 ptt_down 並開始採集。report=true 時 task_id 必須非空。
esp_err_t passport_voice_ble_session_start(bool report, const char *task_id, const char *by);

// 結束會話:發 ptt_up(帶最後幀序號)。host 端收齊幀後做 STT 並建任務/回報,
// 完成後經 set_state_cb 回報 SUCCESS/ERROR。
esp_err_t passport_voice_ble_session_stop(void);

bool passport_voice_ble_session_active(void);

void passport_voice_ble_set_state_cb(passport_voice_state_cb_t cb, void *ctx);
