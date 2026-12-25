// main/qr_pet_app.h
// Living QR Passport ESP32-C3 application controller (LVGL UI + hardware worker).
#pragma once

#include "bsp_button.h"
#include "esp_err.h"
#include <stdbool.h>

// Start the Living QR Passport UI, NVS persistence, and hardware worker task.
// Expects bsp_display_init() and bsp_lvgl_init() to have succeeded.
esp_err_t qr_pet_app_start(bool audio_ok, bool battery_ok);

// Enqueue a button event from the non-blocking button callback.
void qr_pet_app_post_key(bsp_btn_t btn, bsp_btn_ev_t ev);

// Stop timers, worker task, and delete the LVGL screen cleanly.
void qr_pet_app_stop(void);
