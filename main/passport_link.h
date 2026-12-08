// main/passport_link.h —— 两台 Passport 之间的"点按交付"(tap-to-complete)链路。
//
// 硬件上没有可被 MCU 感知的 NFC(板载 NTAG213 是无源标签，只给手机读)，所以用 BLE
// 近距离握手代替"拍一下"：执行方广播 REQUEST，对方在同一任务上看到提示并按 OK，
// 广播 ACK，执行方收到 ACK 即视为双方都在场并同意完成。
#pragma once

#include "esp_err.h"
#include "passport_tasks_logic.h"

#include <stdbool.h>

typedef enum {
    PASSPORT_LINK_OFF = 0,      // 未启动
    PASSPORT_LINK_LISTEN,       // 只扫描(等待对方广播)
    PASSPORT_LINK_ADVERTISE,    // 广播 REQUEST 并扫描对方的 ACK
} passport_link_mode_t;

typedef enum {
    PASSPORT_LINK_EVENT_NONE = 0,
    PASSPORT_LINK_EVENT_PEER_REQUEST,   // 对方请求确认(同一个任务)
    PASSPORT_LINK_EVENT_PEER_ACK,       // 对方已确认完成
} passport_link_event_t;

// 启动点按会话。mode 决定本机是否广播 REQUEST。
esp_err_t passport_link_start(uint32_t task_token, passport_link_mode_t mode);

// 结束会话并释放 BLE 资源。可重复调用。
void passport_link_stop(void);

// 取下一个事件(非阻塞)。收到事件时把对方载荷写进 *payload(可为 NULL)。
passport_link_event_t passport_link_poll(passport_tap_payload_t *payload);

// 以确认方身份广播 ACK(约持续 5 秒)。
esp_err_t passport_link_send_ack(uint32_t task_token);

// 当前 BLE 是否已就绪(用于界面提示)。
bool passport_link_is_ready(void);
