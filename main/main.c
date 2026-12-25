// main/main.c —— Living QR Passport firmware entry point for ESP32-C3 AI Passport.
// Boots directly into the redesigned Living QR terminal UI (no baseline demo menu).
#include "bsp_audio.h"
#include "bsp_battery.h"
#include "bsp_button.h"
#include "bsp_display.h"
#include "bsp_i2c.h"
#include "bsp_pins.h"
#include "key_guard.h"
#include "qr_pet_app.h"

#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_timer.h"

static const char *TAG = "main";

#define KEY_GUARD_MAX_US (10LL * 1000 * 1000)

static key_guard_t s_key_guard;
static volatile bool s_input_ready;

// Button callbacks run on the shared esp_timer task: consume the wake-key guard
// first, then forward non-blocking events to the application worker queue.
static void on_key(bsp_btn_t btn, bsp_btn_ev_t ev, void *user)
{
    (void)user;
    const bool was_armed = s_key_guard.armed;
    if (key_guard_consume(&s_key_guard, ev == BSP_BTN_RELEASE, esp_timer_get_time())) {
        if (was_armed && !s_key_guard.armed) {
            ESP_LOGI(TAG, "Wake key released; input re-enabled");
        }
        return;
    }
    if (!s_input_ready) return;
    qr_pet_app_post_key(btn, ev);
}

void app_main(void)
{
    ESP_LOGI(TAG, "Living QR Passport firmware starting");
    const uint32_t wake_causes = esp_sleep_get_wakeup_causes();
    if (wake_causes & (1u << ESP_SLEEP_WAKEUP_GPIO)) {
        key_guard_arm(&s_key_guard, esp_timer_get_time(), KEY_GUARD_MAX_US);
        ESP_LOGI(TAG, "GPIO wake detected; guarding held key until release");
    }

    bsp_i2c_init();

    if (bsp_display_init() != ESP_OK || !bsp_lvgl_init()) {
        ESP_LOGE(TAG, "Display/LVGL init failed (MOSI=%d SCLK=%d CS=%d DC=%d BL=%d)",
                 BSP_LCD_MOSI, BSP_LCD_SCLK, BSP_LCD_CS, BSP_LCD_DC, BSP_LCD_BL);
        return;
    }
    bsp_display_backlight(100);

    const bool audio_ok = (bsp_audio_init() == ESP_OK);
    const bool battery_ok = (bsp_battery_init() == ESP_OK);

    esp_err_t app_err = qr_pet_app_start(audio_ok, battery_ok);
    if (app_err != ESP_OK) {
        ESP_LOGE(TAG, "Living QR app start failed: %s", esp_err_to_name(app_err));
        return;
    }

    esp_err_t btn_err = bsp_button_init(on_key, NULL);
    if (btn_err != ESP_OK) {
        ESP_LOGE(TAG, "Button init failed: %s", esp_err_to_name(btn_err));
    } else {
        if (s_key_guard.armed) {
            const bool released = bsp_button_read_mv() >= BSP_BTN_MV_RELEASED_MIN;
            key_guard_sync_released(&s_key_guard, released);
        }
        s_input_ready = true;
    }

    ESP_LOGI(TAG, "Ready: Display=1 Button=%d Audio=%d Battery=%d",
             btn_err == ESP_OK ? 1 : 0, audio_ok ? 1 : 0, battery_ok ? 1 : 0);
}
