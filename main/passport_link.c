// main/passport_link.c —— 见 passport_link.h。
#include "passport_link.h"

#include "demo_radio.h"     // demo_radio_nvs_prepare

#include "esp_log.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "host/ble_gap.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include <string.h>

static const char *TAG = "passport_link";
static const char *DEVICE_NAME = "FoloPassport";

#define LINK_STOP_TIMEOUT_MS 2000
#define LINK_EVENT_DEPTH     4
#define ACK_ADV_MS           5000
#define AD_TYPE_MANUFACTURER 0xFF

static QueueHandle_t s_events;
static SemaphoreHandle_t s_host_stopped;
static uint8_t s_addr_type;
static bool s_initialized;
static bool s_host_done;
static bool s_stop_in_progress;
static bool s_ready;
static uint32_t s_task_token;
static uint8_t s_nonce;
static passport_link_mode_t s_mode = PASSPORT_LINK_OFF;
static bool s_ack_adv_active;

static int gap_event(struct ble_gap_event *event, void *arg);

typedef struct {
    passport_link_event_t event;
    passport_tap_payload_t payload;
} link_event_item_t;

// ------------------------------------------------------------- 广播载荷 ----

static int advertise_payload(const uint8_t *payload, size_t len, int32_t duration_ms) {
    struct ble_hs_adv_fields fields = { 0 };
    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.name = (const uint8_t *)DEVICE_NAME;
    fields.name_len = strlen(DEVICE_NAME);
    fields.name_is_complete = 1;
    fields.mfg_data = payload;
    fields.mfg_data_len = (uint8_t)len;

    int rc = ble_gap_adv_set_fields(&fields);
    if (rc != 0) return rc;

    struct ble_gap_adv_params params = { 0 };
    params.conn_mode = BLE_GAP_CONN_MODE_NON;
    params.disc_mode = BLE_GAP_DISC_MODE_GEN;
    return ble_gap_adv_start(s_addr_type, NULL, duration_ms, &params, gap_event, NULL);
}

static int advertise_request(void) {
    const passport_tap_payload_t payload = {
        .version = PASSPORT_TAP_VERSION,
        .role = PASSPORT_TAP_ROLE_REQUEST,
        .task_token = s_task_token,
        .nonce = s_nonce,
    };
    uint8_t encoded[PASSPORT_TAP_PAYLOAD_LEN];
    if (passport_tap_encode(&payload, encoded, sizeof(encoded)) != PASSPORT_TAP_PAYLOAD_LEN) {
        return BLE_HS_EINVAL;
    }
    return advertise_payload(encoded, sizeof(encoded), BLE_HS_FOREVER);
}

static int advertise_ack(void) {
    const passport_tap_payload_t payload = {
        .version = PASSPORT_TAP_VERSION,
        .role = PASSPORT_TAP_ROLE_ACK,
        .task_token = s_task_token,
        .nonce = s_nonce,
    };
    uint8_t encoded[PASSPORT_TAP_PAYLOAD_LEN];
    if (passport_tap_encode(&payload, encoded, sizeof(encoded)) != PASSPORT_TAP_PAYLOAD_LEN) {
        return BLE_HS_EINVAL;
    }
    return advertise_payload(encoded, sizeof(encoded), ACK_ADV_MS);
}

// --------------------------------------------------------------- 扫描 ----

static void push_event(passport_link_event_t event, const passport_tap_payload_t *payload) {
    if (!s_events) return;
    const link_event_item_t item = {
        .event = event,
        .payload = payload ? *payload : (passport_tap_payload_t){ 0 },
    };
    (void)xQueueSend(s_events, &item, 0);
}

// 从广播数据里找厂家自定义字段，解析成点按载荷。
static bool parse_adv_payload(const uint8_t *data, uint8_t len, passport_tap_payload_t *out) {
    uint8_t offset = 0;
    while (offset + 1 < len) {
        const uint8_t field_len = data[offset];
        if (field_len == 0) break;
        if (offset + 1 + field_len > len) break;
        const uint8_t type = data[offset + 1];
        const uint8_t *value = data + offset + 2;
        const uint8_t value_len = (uint8_t)(field_len - 1);
        if (type == AD_TYPE_MANUFACTURER && value_len >= PASSPORT_TAP_PAYLOAD_LEN) {
            return passport_tap_decode(value, value_len, out);
        }
        offset = (uint8_t)(offset + 1 + field_len);
    }
    return false;
}

static int gap_event(struct ble_gap_event *event, void *arg) {
    (void)arg;
    switch (event->type) {
    case BLE_GAP_EVENT_DISC: {
        passport_tap_payload_t payload;
        if (parse_adv_payload(event->disc.data, event->disc.length_data, &payload) &&
            payload.task_token == s_task_token) {
            if (payload.role == PASSPORT_TAP_ROLE_REQUEST && payload.nonce != s_nonce) {
                push_event(PASSPORT_LINK_EVENT_PEER_REQUEST, &payload);
            } else if (payload.role == PASSPORT_TAP_ROLE_ACK && payload.nonce != s_nonce) {
                push_event(PASSPORT_LINK_EVENT_PEER_ACK, &payload);
            }
        }
        break;
    }
    case BLE_GAP_EVENT_DISC_COMPLETE:
        // 扫描是长期的：结束就重新开
        if (s_mode != PASSPORT_LINK_OFF && s_ready) {
            struct ble_gap_disc_params params = { 0 };
            params.passive = 1;
            params.filter_duplicates = 1;
            (void)ble_gap_disc(s_addr_type, BLE_HS_FOREVER, &params, gap_event, NULL);
        }
        break;
    case BLE_GAP_EVENT_ADV_COMPLETE:
        if (s_ack_adv_active && s_mode != PASSPORT_LINK_OFF) {
            // ACK 广播到时结束，回到 REQUEST 广播(如果本机是执行方)
            s_ack_adv_active = false;
            if (s_mode == PASSPORT_LINK_ADVERTISE) (void)advertise_request();
        }
        break;
    default:
        break;
    }
    return 0;
}

static void on_reset(int reason) {
    ESP_LOGE(TAG, "NimBLE reset: %d", reason);
    s_ready = false;
}

static void on_sync(void) {
    int rc = ble_hs_util_ensure_addr(0);
    if (rc == 0) rc = ble_hs_id_infer_auto(0, &s_addr_type);
    if (rc != 0) {
        ESP_LOGE(TAG, "BLE 地址准备失败: %d", rc);
        return;
    }
    s_ready = true;

    if (s_mode == PASSPORT_LINK_ADVERTISE) {
        rc = advertise_request();
        if (rc != 0) {
            ESP_LOGE(TAG, "广播失败: %d", rc);
            return;
        }
    }
    if (s_mode != PASSPORT_LINK_OFF) {
        struct ble_gap_disc_params params = { 0 };
        params.passive = 1;
        params.filter_duplicates = 1;
        rc = ble_gap_disc(s_addr_type, BLE_HS_FOREVER, &params, gap_event, NULL);
        if (rc != 0) ESP_LOGE(TAG, "扫描启动失败: %d", rc);
    }
}

static void host_task(void *arg) {
    (void)arg;
    nimble_port_run();
    if (s_host_stopped) xSemaphoreGive(s_host_stopped);
    nimble_port_freertos_deinit();
}

esp_err_t passport_link_start(uint32_t task_token, passport_link_mode_t mode) {
    if (s_initialized) return ESP_ERR_INVALID_STATE;

    s_task_token = task_token;
    s_nonce = (uint8_t)(esp_random() & 0xFF);
    s_mode = mode;
    s_ack_adv_active = false;
    s_host_done = false;
    s_stop_in_progress = false;
    s_ready = false;

    s_events = xQueueCreate(LINK_EVENT_DEPTH, sizeof(link_event_item_t));
    if (!s_events) return ESP_ERR_NO_MEM;

    esp_err_t err = demo_radio_nvs_prepare();
    if (err != ESP_OK) goto fail;

    err = nimble_port_init();
    if (err != ESP_OK) goto fail;
    s_initialized = true;

    s_host_stopped = xSemaphoreCreateBinary();
    if (!s_host_stopped) {
        err = ESP_ERR_NO_MEM;
        goto fail;
    }

    ble_svc_gap_init();
    ble_svc_gatt_init();
    if (ble_svc_gap_device_name_set(DEVICE_NAME) != 0) {
        err = ESP_FAIL;
        goto fail;
    }

    ble_hs_cfg.reset_cb = on_reset;
    ble_hs_cfg.sync_cb = on_sync;
    nimble_port_freertos_init(host_task);
    ESP_LOGI(TAG, "点按会话启动: token=%08x mode=%d", (unsigned)task_token, (int)mode);
    return ESP_OK;

fail:
    passport_link_stop();
    return err;
}

void passport_link_stop(void) {
    s_mode = PASSPORT_LINK_OFF;
    if (!s_initialized) {
        if (s_events) {
            vQueueDelete(s_events);
            s_events = NULL;
        }
        return;
    }

    if (!s_stop_in_progress) {
        (void)ble_gap_adv_stop();
        (void)ble_gap_disc_cancel();
        if (nimble_port_stop() != 0) {
            ESP_LOGE(TAG, "nimble_port_stop 失败");
        }
        s_stop_in_progress = true;
    }
    if (!s_host_done) {
        if (!s_host_stopped ||
            xSemaphoreTake(s_host_stopped, pdMS_TO_TICKS(LINK_STOP_TIMEOUT_MS)) != pdTRUE) {
            ESP_LOGE(TAG, "等待 NimBLE host 停止超时");
            return;                       // 保留资源，下次再试，避免释放后仍被 host 访问
        }
        s_host_done = true;
    }
    (void)nimble_port_deinit();
    s_initialized = false;
    s_stop_in_progress = false;
    s_host_done = false;
    s_ready = false;
    if (s_host_stopped) {
        vSemaphoreDelete(s_host_stopped);
        s_host_stopped = NULL;
    }
    if (s_events) {
        vQueueDelete(s_events);
        s_events = NULL;
    }
}

passport_link_event_t passport_link_poll(passport_tap_payload_t *payload) {
    if (!s_events) return PASSPORT_LINK_EVENT_NONE;
    link_event_item_t item;
    if (xQueueReceive(s_events, &item, 0) != pdTRUE) return PASSPORT_LINK_EVENT_NONE;
    if (payload) *payload = item.payload;
    return item.event;
}

esp_err_t passport_link_send_ack(uint32_t task_token) {
    if (!s_initialized || !s_ready) return ESP_ERR_INVALID_STATE;
    s_task_token = task_token;
    (void)ble_gap_adv_stop();
    s_ack_adv_active = true;
    const int rc = advertise_ack();
    if (rc != 0) {
        s_ack_adv_active = false;
        return ESP_FAIL;
    }
    return ESP_OK;
}

bool passport_link_is_ready(void) {
    return s_ready;
}
