// main/qr_pet_app.c
// Redesigned Living QR Passport UI & hardware runtime for FoloToy AI Passport
// (ESP32-C3, 240x320 ST7789 with 30 px rounded corners, ES8311, CW2017, Wi-Fi).
//
// Threading contract:
//   - Button callbacks call qr_pet_app_post_key() only (non-blocking queue send).
//   - Audio capture/playback, Wi-Fi 2.4 GHz scan, and NVS writes run strictly
//     on the dedicated worker task, never on the LVGL or esp_timer task.
//   - Every LVGL read/write outside LVGL callbacks holds bsp_lvgl_lock().
#include "qr_pet_app.h"
#include "qr_pet_core.h"
#include "qr_pet_fountain.h"
#include "qr_pet_synth.h"

#include "bsp_audio.h"
#include "bsp_battery.h"
#include "bsp_display.h"
#include "bsp_pins.h"

#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_wifi_default.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "nvs.h"
#include "nvs_flash.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "qr_pet_app";

#define WORKER_QUEUE_DEPTH   12
#define WORKER_STACK_BYTES   4608
#define MIC_CHUNK_SAMPLES    256
#define MIC_CHUNKS_TO_READ   36    /* ~576 ms @ 16 kHz */
#define SYNTH_BUF_SAMPLES    4096  /* 8 KB static BSS, zero heap fragmentation */

#define COL_BG_DEEP          0x07090Du
#define COL_CARD_DARK        0x11151Eu
#define COL_BORDER_DARK      0x242B38u
#define COL_TEXT_MAIN        0xF3F4F6u
#define COL_TEXT_MUTED       0x8B95A5u
#define COL_MONO_BG          0xF6F7F9u
#define COL_MONO_INK         0x0C0E14u

static const uint32_t PALETTE_RGB[QR_PET_PALETTES][3] = {
    { 0xA3FD38u, 0xD933FAu, 0x26EBFAu },
    { 0x1AFAAEu, 0x8C40FFu, 0xFFD640u },
    { 0xFA38A6u, 0x66FA40u, 0x38B8FFu },
    { 0xE0FA2Eu, 0x2ED9FAu, 0xFA5938u },
    { 0xAD59FFu, 0x40FF73u, 0xFFBF47u },
};

typedef enum {
    WORK_KEY = 1,
    WORK_STOP,
} work_kind_t;

typedef struct {
    work_kind_t kind;
    bsp_btn_t btn;
    bsp_btn_ev_t ev;
} work_msg_t;

// Hardware & runtime flags
static bool s_audio_ok;
static bool s_battery_ok;
static bool s_nvs_ready;
static bool s_netif_ready;
static bool s_event_loop_ready;
static volatile bool s_running;

static QueueHandle_t s_queue;
static TaskHandle_t s_worker_task;
static SemaphoreHandle_t s_worker_done;

// Static PCM scratch buffer (owned exclusively by worker task)
static int16_t s_pcm_buf[SYNTH_BUF_SAMPLES];

// Specimen & UI state (written under bsp_lvgl_lock when synced to UI)
static qr_pet_state_t s_pet;
static qr_pet_view_t s_view = QR_PET_VIEW_MATRIX;
static bool s_fountain_bw = false;
static uint8_t s_fountain_fps = 6;
static uint32_t s_droplet_seq = 0;
static uint32_t s_anim_tick = 0;
static uint8_t s_last_mic_pct = 0;
static char s_feed_banner[40] = "READY | PRESS OK";
static char s_wave_banner[40] = "OK: SCAN 2.4G RF";
static bool s_busy = false;

static qr_fountain_encoder_t s_encoder;
static qr_fountain_droplet_t s_droplet;
static qr_fountain_matrix_t s_matrix;

// LVGL widgets
static lv_obj_t *s_scr;
static lv_timer_t *s_anim_timer;
static lv_obj_t *s_hdr_title;
static lv_obj_t *s_hdr_batt;
static lv_obj_t *s_hint_lbl;
static lv_obj_t *s_nav_dots[QR_PET_VIEW_COUNT];

// Shared 21x21 matrix object (shown on MATRIX and FOUNTAIN views)
static lv_obj_t *s_matrix_box;

// Per-view info panels
static lv_obj_t *s_matrix_info;
static lv_obj_t *s_matrix_status;
static lv_obj_t *s_matrix_meta;
static lv_obj_t *s_matrix_seed;

static lv_obj_t *s_feed_panel;
static lv_obj_t *s_feed_status;
static lv_obj_t *s_feed_bar;
static lv_obj_t *s_feed_kind;
static lv_obj_t *s_feed_stats;

static lv_obj_t *s_wave_panel;
static lv_obj_t *s_wave_arch;
static lv_obj_t *s_wave_bars[3];
static lv_obj_t *s_wave_vals[3];
static lv_obj_t *s_spec_bar;
static lv_obj_t *s_spec_lbl;
static lv_obj_t *s_wave_rf;

static lv_obj_t *s_fountain_info;
static lv_obj_t *s_fountain_drop;
static lv_obj_t *s_fountain_mode;

// ---------------------------------------------------------------------------
// NVS & DNA sync helpers
// ---------------------------------------------------------------------------

static uint64_t read_device_uid(void)
{
    uint8_t mac[6] = { 0 };
    if (esp_efuse_mac_get_default(mac) != ESP_OK) {
        return 0x4A9C01E72026ULL;
    }
    uint64_t uid = 0;
    for (int i = 0; i < 6; i++) {
        uid = (uid << 8) | (uint64_t)mac[i];
    }
    return uid;
}

static void nvs_prepare_and_load(void)
{
    esp_err_t err = nvs_flash_init();
    if (err != ESP_OK) {
        // Never erase existing user NVS automatically; fall back to RAM state.
        ESP_LOGW(TAG, "NVS init failed (%s); running with RAM specimen", esp_err_to_name(err));
        s_nvs_ready = false;
        qr_pet_init(&s_pet, read_device_uid());
        return;
    }
    s_nvs_ready = true;

    nvs_handle_t h;
    if (nvs_open("qr_pet", NVS_READONLY, &h) == ESP_OK) {
        qr_pet_state_t loaded;
        size_t len = sizeof(loaded);
        if (nvs_get_blob(h, "state", &loaded, &len) == ESP_OK &&
            len == sizeof(loaded) &&
            qr_pet_validate(&loaded)) {
            s_pet = loaded;
            nvs_close(h);
            ESP_LOGI(TAG, "Loaded specimen %s rev=%lu stage=%u",
                     s_pet.specimen_id, (unsigned long)s_pet.rev, (unsigned)s_pet.stage);
            return;
        }
        nvs_close(h);
    }

    qr_pet_init(&s_pet, read_device_uid());
    ESP_LOGI(TAG, "Initialized new specimen %s (%s)", s_pet.specimen_id, s_pet.genesis_seed);
}

static void nvs_save_specimen(void)
{
    if (!s_nvs_ready) return;
    nvs_handle_t h;
    if (nvs_open("qr_pet", NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_blob(h, "state", &s_pet, sizeof(s_pet)) == ESP_OK) {
        (void)nvs_commit(h);
    }
    nvs_close(h);
}

static void rebuild_fountain_payload(void)
{
    char dna[QR_FOUNTAIN_MAX_PAYLOAD];
    size_t len = qr_pet_format_dna(&s_pet, dna, sizeof(dna));
    if (len == 0) return;
    uint32_t seed_int = qr_pet_fnv1a32((const uint8_t *)s_pet.genesis_seed,
                                       strlen(s_pet.genesis_seed));
    qr_fountain_encoder_init(&s_encoder, (const uint8_t *)dna, len, seed_int);
    if (s_view == QR_PET_VIEW_FOUNTAIN || s_pet.stage >= QR_PET_STAGE_AWAKE) {
        qr_fountain_emit(&s_encoder, s_droplet_seq, &s_droplet);
    } else {
        qr_fountain_emit_static(&s_encoder, (uint8_t)(s_pet.rev & 0xFFu), &s_droplet);
    }
    qr_fountain_render_matrix(&s_droplet, s_anim_tick, &s_matrix);
}

// ---------------------------------------------------------------------------
// LVGL 9 zero-RAM 21x21 optical matrix renderer
// ---------------------------------------------------------------------------

static void matrix_draw_cb(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_obj_t *obj = lv_event_get_target(e);
    lv_area_t box;
    lv_obj_get_coords(obj, &box);

    bool use_bw = (s_view == QR_PET_VIEW_FOUNTAIN && s_fountain_bw) ||
                  (s_view == QR_PET_VIEW_MATRIX && s_pet.stage == QR_PET_STAGE_DORMANT);
    uint8_t pal_idx = s_pet.palette % QR_PET_PALETTES;

    // Quiet-zone card background
    lv_draw_rect_dsc_t bg_dsc;
    lv_draw_rect_dsc_init(&bg_dsc);
    bg_dsc.bg_color = lv_color_hex(use_bw ? COL_MONO_BG : 0x040508u);
    bg_dsc.bg_opa = LV_OPA_COVER;
    bg_dsc.radius = 10;
    bg_dsc.border_width = 1;
    bg_dsc.border_color = lv_color_hex(use_bw ? 0xD1D5DBu : PALETTE_RGB[pal_idx][0]);
    bg_dsc.border_opa = use_bw ? LV_OPA_COVER : LV_OPA_60;
    lv_draw_rect(layer, &bg_dsc, &box);

    // 21 x 21 modules at 7x7 px centered inside the 171x171 box (12 px quiet zone)
    const int32_t cell = 7;
    const int32_t ox = box.x1 + ((lv_area_get_width(&box) - cell * (int32_t)QR_FOUNTAIN_MATRIX_N) / 2);
    const int32_t oy = box.y1 + ((lv_area_get_height(&box) - cell * (int32_t)QR_FOUNTAIN_MATRIX_N) / 2);

    lv_draw_rect_dsc_t mod_dsc;
    lv_draw_rect_dsc_init(&mod_dsc);
    mod_dsc.bg_opa = LV_OPA_COVER;
    mod_dsc.radius = 0;

    for (unsigned y = 0; y < QR_FOUNTAIN_MATRIX_N; y++) {
        for (unsigned x = 0; x < QR_FOUNTAIN_MATRIX_N; x++) {
            uint8_t v = s_matrix.cells[y][x];
            if (v == 0u) continue;

            uint32_t rgb = COL_MONO_INK;
            lv_opa_t opa = LV_OPA_COVER;

            if (!use_bw) {
                if (v == 4u) {
                    rgb = PALETTE_RGB[pal_idx][0];
                } else if (s_view == QR_PET_VIEW_MATRIX && s_pet.stage == QR_PET_STAGE_STIRRING) {
                    rgb = ((x + y) % 5u == 0u) ? PALETTE_RGB[pal_idx][0] : 0xE5E7EBu;
                    if (((x * 7u + y * 13u + s_anim_tick) % 9u) == 0u) opa = LV_OPA_40;
                } else {
                    rgb = PALETTE_RGB[pal_idx][(v - 1u) % 3u];
                    if (s_view == QR_PET_VIEW_MATRIX && s_pet.stage == QR_PET_STAGE_MUTATING &&
                        ((x * 5u + y * 11u + s_anim_tick) % 7u) == 0u) {
                        opa = LV_OPA_50;
                    }
                }
            }

            mod_dsc.bg_color = lv_color_hex(rgb);
            mod_dsc.bg_opa = opa;
            lv_area_t ca = {
                .x1 = ox + (int32_t)x * cell,
                .y1 = oy + (int32_t)y * cell,
                .x2 = ox + (int32_t)x * cell + cell - 2,
                .y2 = oy + (int32_t)y * cell + cell - 2,
            };
            lv_draw_rect(layer, &mod_dsc, &ca);
        }
    }
}

// ---------------------------------------------------------------------------
// LVGL UI layout & refresh (caller MUST hold bsp_lvgl_lock)
// ---------------------------------------------------------------------------

static void refresh_battery_ui(void)
{
    if (!s_hdr_batt) return;
    if (!s_battery_ok) {
        lv_label_set_text(s_hdr_batt, "");
        return;
    }
    int soc = bsp_battery_soc();
    if (soc < 0) {
        lv_label_set_text(s_hdr_batt, "");
    } else {
        lv_label_set_text_fmt(s_hdr_batt, "%d%%", soc);
        lv_obj_set_style_text_color(
            s_hdr_batt,
            lv_color_hex(soc <= 15 ? 0xFB7185u : 0x9CA3AFu),
            0);
    }
}

static void refresh_all_ui(void)
{
    if (!s_scr) return;
    uint8_t pal_idx = s_pet.palette % QR_PET_PALETTES;
    uint32_t accent = (s_pet.stage == QR_PET_STAGE_DORMANT) ? 0x9CA3AFu : PALETTE_RGB[pal_idx][0];

    // Header title
    switch (s_view) {
    case QR_PET_VIEW_MATRIX:
        lv_label_set_text(s_hdr_title, s_pet.specimen_id);
        break;
    case QR_PET_VIEW_FEED:
        lv_label_set_text(s_hdr_title, "ACOUSTIC FEED");
        break;
    case QR_PET_VIEW_WAVE:
        lv_label_set_text(s_hdr_title, "WAVE TELEMETRY");
        break;
    case QR_PET_VIEW_FOUNTAIN:
        lv_label_set_text(s_hdr_title, "FOUNTAIN K=8");
        break;
    default:
        break;
    }
    lv_obj_set_style_text_color(s_hdr_title, lv_color_hex(accent), 0);

    // Toggle panel visibility cleanly
    bool show_matrix = (s_view == QR_PET_VIEW_MATRIX || s_view == QR_PET_VIEW_FOUNTAIN);
    if (show_matrix) lv_obj_remove_flag(s_matrix_box, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(s_matrix_box, LV_OBJ_FLAG_HIDDEN);

    if (s_view == QR_PET_VIEW_MATRIX) lv_obj_remove_flag(s_matrix_info, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(s_matrix_info, LV_OBJ_FLAG_HIDDEN);

    if (s_view == QR_PET_VIEW_FEED) lv_obj_remove_flag(s_feed_panel, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(s_feed_panel, LV_OBJ_FLAG_HIDDEN);

    if (s_view == QR_PET_VIEW_WAVE) lv_obj_remove_flag(s_wave_panel, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(s_wave_panel, LV_OBJ_FLAG_HIDDEN);

    if (s_view == QR_PET_VIEW_FOUNTAIN) lv_obj_remove_flag(s_fountain_info, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(s_fountain_info, LV_OBJ_FLAG_HIDDEN);

    // Matrix view details
    lv_label_set_text_fmt(s_matrix_status, "[%s]", qr_pet_status_label(s_pet.stage));
    lv_obj_set_style_text_color(s_matrix_status, lv_color_hex(accent), 0);
    lv_label_set_text_fmt(s_matrix_meta, "REV #%02lu  F:%u/10  %s",
                          (unsigned long)s_pet.rev,
                          (unsigned)s_pet.total_feeds,
                          qr_pet_ecc_label(s_pet.stage));
    lv_label_set_text(s_matrix_seed, s_pet.genesis_seed);

    // Feed view details
    lv_label_set_text(s_feed_status, s_audio_ok ? s_feed_banner : "AUDIO N/A (HOLD:SIM)");
    lv_bar_set_value(s_feed_bar, (int32_t)s_last_mic_pct, LV_ANIM_OFF);
    lv_label_set_text_fmt(s_feed_kind, "LAST: %s",
                          qr_pet_feed_label((qr_pet_feed_t)s_pet.last_sound_kind));
    lv_label_set_text_fmt(s_feed_stats, "AUDIO:%u  BPM:%u  STG:%u",
                          (unsigned)s_pet.audio_feeds,
                          (unsigned)s_pet.bpm,
                          (unsigned)s_pet.stage);

    // Wave view details
    lv_label_set_text_fmt(s_wave_arch, "%s  5L[%u%u%u%u%u]",
                          qr_pet_archetype_label(&s_pet),
                          (unsigned)s_pet.layers[0], (unsigned)s_pet.layers[1],
                          (unsigned)s_pet.layers[2], (unsigned)s_pet.layers[3],
                          (unsigned)s_pet.layers[4]);
    lv_bar_set_value(s_wave_bars[0], s_pet.mech, LV_ANIM_OFF);
    lv_bar_set_value(s_wave_bars[1], s_pet.non_mech, LV_ANIM_OFF);
    lv_bar_set_value(s_wave_bars[2], s_pet.matter, LV_ANIM_OFF);
    lv_label_set_text_fmt(s_wave_vals[0], "M:%u%%", (unsigned)s_pet.mech);
    lv_label_set_text_fmt(s_wave_vals[1], "N:%u%%", (unsigned)s_pet.non_mech);
    lv_label_set_text_fmt(s_wave_vals[2], "T:%u%%", (unsigned)s_pet.matter);

    lv_bar_set_value(s_spec_bar, (int32_t)s_pet.spectrum + 100, LV_ANIM_OFF);
    lv_label_set_text_fmt(s_spec_lbl, "DRIFT %s%d%%",
                          s_pet.spectrum >= 0 ? "+" : "", (int)s_pet.spectrum);
    if (s_busy && s_view == QR_PET_VIEW_WAVE) {
        lv_label_set_text(s_wave_rf, s_wave_banner);
    } else {
        lv_label_set_text_fmt(s_wave_rf, "2.4G APs:%u  SCANS:%u",
                              (unsigned)s_pet.last_ap_count, (unsigned)s_pet.radio_scans);
    }

    // Fountain view details
    char mask_bits[9];
    for (int b = 7; b >= 0; b--) {
        mask_bits[7 - b] = (s_droplet.mask & (1u << b)) ? '1' : '0';
    }
    mask_bits[8] = '\0';
    lv_label_set_text_fmt(s_fountain_drop, "DROP #%03lu  %s",
                          (unsigned long)(s_droplet_seq % 1000u), mask_bits);
    lv_label_set_text_fmt(s_fountain_mode, "%s | %u FPS | REV #%02lu",
                          s_fountain_bw ? "B&W" : "ACID",
                          (unsigned)s_fountain_fps, (unsigned long)s_pet.rev);

    // Bottom navigation dots + hint
    for (int i = 0; i < QR_PET_VIEW_COUNT; i++) {
        bool active = (i == (int)s_view);
        lv_obj_set_style_bg_color(s_nav_dots[i],
                                  lv_color_hex(active ? accent : 0x374151u), 0);
    }
    switch (s_view) {
    case QR_PET_VIEW_MATRIX:
        lv_label_set_text(s_hint_lbl, "OK:PING  HOLD:TX");
        break;
    case QR_PET_VIEW_FEED:
        lv_label_set_text(s_hint_lbl, "OK:MIC  HOLD:SIM");
        break;
    case QR_PET_VIEW_WAVE:
        lv_label_set_text(s_hint_lbl, "OK:SCAN 2.4G RF");
        break;
    case QR_PET_VIEW_FOUNTAIN:
        lv_label_set_text(s_hint_lbl, "OK:MODE HOLD:FPS");
        break;
    default:
        break;
    }

    if (show_matrix) lv_obj_invalidate(s_matrix_box);
}

static void anim_timer_cb(lv_timer_t *t)
{
    (void)t;
    s_anim_tick++;

    // Refresh battery roughly every 5 seconds
    if ((s_anim_tick % 30u) == 1u) {
        refresh_battery_ui();
    }

    bool streaming = (s_view == QR_PET_VIEW_FOUNTAIN) ||
                     (s_view == QR_PET_VIEW_MATRIX && s_pet.stage >= QR_PET_STAGE_AWAKE);
    if (streaming) {
        s_droplet_seq++;
        qr_fountain_emit(&s_encoder, s_droplet_seq, &s_droplet);
        qr_fountain_render_matrix(&s_droplet, s_anim_tick, &s_matrix);
        if (s_view == QR_PET_VIEW_FOUNTAIN) {
            refresh_all_ui();
        } else {
            lv_obj_invalidate(s_matrix_box);
        }
    } else if (s_view == QR_PET_VIEW_MATRIX && s_pet.stage >= QR_PET_STAGE_STIRRING) {
        if ((s_anim_tick % 2u) == 0u) {
            lv_obj_invalidate(s_matrix_box);
        }
    }
}

static lv_obj_t *make_label(lv_obj_t *parent, const char *txt,
                            const lv_font_t *font, uint32_t color)
{
    lv_obj_t *lbl = lv_label_create(parent);
    lv_label_set_text(lbl, txt);
    lv_obj_set_style_text_font(lbl, font, 0);
    lv_obj_set_style_text_color(lbl, lv_color_hex(color), 0);
    return lbl;
}

static lv_obj_t *make_card(lv_obj_t *parent, int x, int y, int w, int h)
{
    lv_obj_t *card = lv_obj_create(parent);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(card, x, y);
    lv_obj_set_size(card, w, h);
    lv_obj_set_style_bg_color(card, lv_color_hex(COL_CARD_DARK), 0);
    lv_obj_set_style_border_color(card, lv_color_hex(COL_BORDER_DARK), 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_radius(card, 12, 0);
    lv_obj_set_style_pad_all(card, 10, 0);
    return card;
}

static lv_obj_t *make_bar(lv_obj_t *parent, int x, int y, int w, int h,
                          int32_t max_val, uint32_t color)
{
    lv_obj_t *bar = lv_bar_create(parent);
    lv_obj_set_pos(bar, x, y);
    lv_obj_set_size(bar, w, h);
    lv_bar_set_range(bar, 0, max_val);
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x1F2430u), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(bar, 4, LV_PART_MAIN);
    lv_obj_set_style_bg_color(bar, lv_color_hex(color), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(bar, 4, LV_PART_INDICATOR);
    return bar;
}

static void ui_build(void)
{
    s_scr = lv_obj_create(NULL);
    lv_obj_remove_flag(s_scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(s_scr, lv_color_hex(COL_BG_DEEP), 0);
    lv_obj_set_style_border_width(s_scr, 0, 0);
    lv_obj_set_style_pad_all(s_scr, 0, 0);

    // Top bar (inset inside 30 px rounded screen corners)
    s_hdr_title = make_label(s_scr, "QR-0000", &lv_font_montserrat_14, COL_TEXT_MAIN);
    lv_obj_set_pos(s_hdr_title, 26, 16);

    s_hdr_batt = make_label(s_scr, "", &lv_font_montserrat_14, COL_TEXT_MUTED);
    lv_obj_align(s_hdr_batt, LV_ALIGN_TOP_RIGHT, -26, 16);

    // Shared 21x21 living matrix box (171x171 centered at x=34, y=46)
    s_matrix_box = lv_obj_create(s_scr);
    lv_obj_remove_flag(s_matrix_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(s_matrix_box, 34, 46);
    lv_obj_set_size(s_matrix_box, 171, 171);
    lv_obj_set_style_bg_opa(s_matrix_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_matrix_box, 0, 0);
    lv_obj_set_style_pad_all(s_matrix_box, 0, 0);
    lv_obj_add_event_cb(s_matrix_box, matrix_draw_cb, LV_EVENT_DRAW_MAIN, NULL);

    // View 0: MATRIX telemetry footer
    s_matrix_info = lv_obj_create(s_scr);
    lv_obj_remove_flag(s_matrix_info, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(s_matrix_info, 14, 222);
    lv_obj_set_size(s_matrix_info, 212, 54);
    lv_obj_set_style_bg_opa(s_matrix_info, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_matrix_info, 0, 0);
    lv_obj_set_style_pad_all(s_matrix_info, 0, 0);

    s_matrix_status = make_label(s_matrix_info, "[STATIC/DORMANT]", &lv_font_montserrat_14, COL_TEXT_MAIN);
    lv_obj_align(s_matrix_status, LV_ALIGN_TOP_MID, 0, 0);
    s_matrix_meta = make_label(s_matrix_info, "REV #01", &lv_font_montserrat_14, COL_TEXT_MUTED);
    lv_obj_align(s_matrix_meta, LV_ALIGN_TOP_MID, 0, 18);
    s_matrix_seed = make_label(s_matrix_info, "GEN-0000-0000", &lv_font_montserrat_14, 0x6B7280u);
    lv_obj_align(s_matrix_seed, LV_ALIGN_TOP_MID, 0, 36);

    // View 1: FEED (Acoustic microphone sampling)
    s_feed_panel = make_card(s_scr, 16, 52, 208, 216);
    make_label(s_feed_panel, "MIC WAVE CAPTURE", &lv_font_montserrat_14, COL_TEXT_MAIN);
    s_feed_status = make_label(s_feed_panel, s_feed_banner, &lv_font_montserrat_14, 0xA3FD38u);
    lv_obj_set_pos(s_feed_status, 0, 30);

    make_label(s_feed_panel, "SIGNAL LEVEL", &lv_font_montserrat_14, COL_TEXT_MUTED);
    lv_obj_set_pos(lv_obj_get_child(s_feed_panel, 2), 0, 66);
    s_feed_bar = make_bar(s_feed_panel, 0, 88, 186, 14, 100, 0x10B981u);

    s_feed_kind = make_label(s_feed_panel, "LAST: QUIET ROOM", &lv_font_montserrat_14, COL_TEXT_MAIN);
    lv_obj_set_pos(s_feed_kind, 0, 120);
    s_feed_stats = make_label(s_feed_panel, "AUDIO:0  BPM:72", &lv_font_montserrat_14, COL_TEXT_MUTED);
    lv_obj_set_pos(s_feed_stats, 0, 148);

    lv_obj_t *feed_note = make_label(s_feed_panel, "LOW=MECH  TAP=NON-M", &lv_font_montserrat_14, 0x6B7280u);
    lv_obj_set_pos(feed_note, 0, 176);

    // View 2: WAVE (3x2 wave balance + 2.4 GHz scan)
    s_wave_panel = make_card(s_scr, 16, 52, 208, 216);
    s_wave_arch = make_label(s_wave_panel, "FULL-BAND", &lv_font_montserrat_14, 0xA3FD38u);
    lv_obj_set_pos(s_wave_arch, 0, 0);

    static const uint32_t BAR_COLS[3] = { 0xFBBF24u, 0xE879F9u, 0xA3E635u };
    for (int i = 0; i < 3; i++) {
        int y = 28 + i * 32;
        s_wave_vals[i] = make_label(s_wave_panel, "M:33%", &lv_font_montserrat_14, COL_TEXT_MAIN);
        lv_obj_set_pos(s_wave_vals[i], 0, y);
        s_wave_bars[i] = make_bar(s_wave_panel, 64, y + 3, 122, 10, 100, BAR_COLS[i]);
    }

    s_spec_lbl = make_label(s_wave_panel, "DRIFT +0%", &lv_font_montserrat_14, COL_TEXT_MUTED);
    lv_obj_set_pos(s_spec_lbl, 0, 126);
    s_spec_bar = make_bar(s_wave_panel, 0, 148, 186, 10, 200, 0x26EBFAu);

    s_wave_rf = make_label(s_wave_panel, "2.4G APs:0  SCANS:0", &lv_font_montserrat_14, COL_TEXT_MAIN);
    lv_obj_set_pos(s_wave_rf, 0, 174);

    // View 3: FOUNTAIN footer
    s_fountain_info = lv_obj_create(s_scr);
    lv_obj_remove_flag(s_fountain_info, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(s_fountain_info, 14, 224);
    lv_obj_set_size(s_fountain_info, 212, 48);
    lv_obj_set_style_bg_opa(s_fountain_info, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_fountain_info, 0, 0);
    lv_obj_set_style_pad_all(s_fountain_info, 0, 0);

    s_fountain_drop = make_label(s_fountain_info, "DROP #000", &lv_font_montserrat_14, 0xA3FD38u);
    lv_obj_align(s_fountain_drop, LV_ALIGN_TOP_MID, 0, 0);
    s_fountain_mode = make_label(s_fountain_info, "ACID STREAM", &lv_font_montserrat_14, COL_TEXT_MUTED);
    lv_obj_align(s_fountain_mode, LV_ALIGN_TOP_MID, 0, 22);

    // Bottom navigation dots + hint (safely above 30 px bottom rounded corners)
    for (int i = 0; i < QR_PET_VIEW_COUNT; i++) {
        lv_obj_t *dot = lv_obj_create(s_scr);
        lv_obj_remove_flag(dot, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_pos(dot, 28 + i * 12, 290);
        lv_obj_set_size(dot, 7, 7);
        lv_obj_set_style_radius(dot, 4, 0);
        lv_obj_set_style_border_width(dot, 0, 0);
        lv_obj_set_style_bg_color(dot, lv_color_hex(0x374151u), 0);
        s_nav_dots[i] = dot;
    }

    s_hint_lbl = make_label(s_scr, "OK:PING  HOLD:TX", &lv_font_montserrat_14, COL_TEXT_MUTED);
    lv_obj_align(s_hint_lbl, LV_ALIGN_BOTTOM_RIGHT, -26, -18);

    rebuild_fountain_payload();
    refresh_battery_ui();
    refresh_all_ui();
    lv_screen_load(s_scr);

    s_anim_timer = lv_timer_create(anim_timer_cb, 1000u / s_fountain_fps, NULL);
}

// ---------------------------------------------------------------------------
// Hardware worker operations (audio, Wi-Fi scan, state persistence)
// ---------------------------------------------------------------------------

static void worker_play_bibibi(uint32_t salt)
{
    if (!s_audio_ok) return;
    if (bsp_audio_set_format(QR_SYNTH_SAMPLE_RATE, 16, 1) != ESP_OK) return;
    bsp_audio_set_volume(75);

    qr_synth_note_t notes[4];
    size_t count = qr_synth_plan_bibibi(&s_pet, salt, notes, 4);
    for (size_t i = 0; i < count && s_running; i++) {
        size_t samples = qr_synth_render_note(&notes[i], s_pcm_buf, SYNTH_BUF_SAMPLES);
        if (samples > 0) {
            (void)bsp_audio_write(s_pcm_buf, samples * sizeof(int16_t));
        }
    }
}

static void worker_play_sweep(bool to_fountain)
{
    if (!s_audio_ok) return;
    if (bsp_audio_set_format(QR_SYNTH_SAMPLE_RATE, 16, 1) != ESP_OK) return;
    bsp_audio_set_volume(70);
    size_t samples = qr_synth_render_sweep(to_fountain, s_pcm_buf, SYNTH_BUF_SAMPLES);
    if (samples > 0) {
        (void)bsp_audio_write(s_pcm_buf, samples * sizeof(int16_t));
    }
}

static void worker_feed_from_mic(void)
{
    if (!s_audio_ok) {
        if (bsp_lvgl_lock(300)) {
            snprintf(s_feed_banner, sizeof(s_feed_banner), "MIC N/A | HOLD:SIM");
            refresh_all_ui();
            bsp_lvgl_unlock();
        }
        return;
    }

    if (bsp_lvgl_lock(300)) {
        s_busy = true;
        snprintf(s_feed_banner, sizeof(s_feed_banner), "LISTENING...");
        refresh_all_ui();
        bsp_lvgl_unlock();
    }

    if (bsp_audio_set_format(QR_SYNTH_SAMPLE_RATE, 16, 1) != ESP_OK) {
        if (bsp_lvgl_lock(300)) {
            s_busy = false;
            snprintf(s_feed_banner, sizeof(s_feed_banner), "AUDIO FORMAT ERR");
            refresh_all_ui();
            bsp_lvgl_unlock();
        }
        return;
    }

    uint64_t sum_abs = 0;
    uint32_t total_samples = 0;
    uint32_t zero_crossings = 0;
    uint32_t prev_chunk_amp = 0;
    uint32_t sum_chunk_diff = 0;
    int16_t prev_s = 0;
    bool ok = true;

    for (unsigned c = 0; c < MIC_CHUNKS_TO_READ && s_running; c++) {
        if (bsp_audio_read(s_pcm_buf, MIC_CHUNK_SAMPLES * sizeof(int16_t)) != ESP_OK) {
            ok = false;
            break;
        }
        uint32_t chunk_abs = 0;
        for (unsigned i = 0; i < MIC_CHUNK_SAMPLES; i++) {
            int16_t cur = s_pcm_buf[i];
            int32_t a = cur < 0 ? -(int32_t)cur : (int32_t)cur;
            chunk_abs += (uint32_t)a;
            if ((prev_s < 0 && cur >= 0) || (prev_s >= 0 && cur < 0)) {
                zero_crossings++;
            }
            prev_s = cur;
        }
        uint32_t chunk_avg = chunk_abs / MIC_CHUNK_SAMPLES;
        if (c > 0) {
            uint32_t diff = chunk_avg > prev_chunk_amp
                                ? (chunk_avg - prev_chunk_amp)
                                : (prev_chunk_amp - chunk_avg);
            sum_chunk_diff += diff;
        }
        prev_chunk_amp = chunk_avg;
        sum_abs += chunk_abs;
        total_samples += MIC_CHUNK_SAMPLES;
    }

    if (!ok || total_samples == 0) {
        if (bsp_lvgl_lock(300)) {
            s_busy = false;
            snprintf(s_feed_banner, sizeof(s_feed_banner), "MIC READ FAILED");
            refresh_all_ui();
            bsp_lvgl_unlock();
        }
        return;
    }

    uint16_t avg_amp = (uint16_t)(sum_abs / total_samples);
    uint16_t zcr_hz = (uint16_t)(((uint64_t)zero_crossings * QR_SYNTH_SAMPLE_RATE) /
                                 (2u * total_samples));
    uint16_t env_var = (uint16_t)(sum_chunk_diff / (MIC_CHUNKS_TO_READ - 1u));
    qr_pet_feed_t kind = qr_pet_classify_audio(avg_amp, zcr_hz, env_var);
    uint8_t level_pct = (uint8_t)(avg_amp >= 4000u ? 100u : (avg_amp * 100u) / 4000u);

    bool mutated = false;
    if (bsp_lvgl_lock(500)) {
        s_busy = false;
        s_last_mic_pct = level_pct;
        if (kind != QR_PET_FEED_SILENCE) {
            uint8_t intensity = avg_amp >= 1800u ? 2u : 1u;
            mutated = qr_pet_feed(&s_pet, kind, intensity);
            snprintf(s_feed_banner, sizeof(s_feed_banner), "FED: %s", qr_pet_feed_label(kind));
            rebuild_fountain_payload();
        } else {
            s_pet.last_sound_kind = QR_PET_FEED_SILENCE;
            snprintf(s_feed_banner, sizeof(s_feed_banner), "TOO QUIET (%u)", (unsigned)avg_amp);
        }
        refresh_all_ui();
        bsp_lvgl_unlock();
    }

    if (mutated) {
        nvs_save_specimen();
        worker_play_bibibi((uint32_t)esp_timer_get_time());
    }
}

static esp_err_t one_shot_wifi_scan(uint16_t *out_ap_num)
{
    if (!s_netif_ready) {
        esp_err_t e = esp_netif_init();
        if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) return e;
        s_netif_ready = true;
    }
    if (!s_event_loop_ready) {
        esp_err_t e = esp_event_loop_create_default();
        if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) return e;
        s_event_loop_ready = true;
    }

    esp_netif_config_t netif_cfg = ESP_NETIF_DEFAULT_WIFI_STA();
    esp_netif_t *sta = esp_netif_new(&netif_cfg);
    if (!sta) return ESP_ERR_NO_MEM;

    esp_err_t err = esp_netif_attach_wifi_station(sta);
    bool wifi_inited = false;
    bool wifi_started = false;
    if (err == ESP_OK) err = esp_wifi_set_default_wifi_sta_handlers();
    if (err == ESP_OK) {
        wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
        err = esp_wifi_init(&cfg);
        if (err == ESP_OK) wifi_inited = true;
    }
    if (err == ESP_OK) err = esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if (err == ESP_OK) err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err == ESP_OK) {
        err = esp_wifi_start();
        if (err == ESP_OK) wifi_started = true;
    }
    if (err == ESP_OK) {
        err = esp_wifi_scan_start(NULL, true);
    }
    uint16_t ap_num = 0;
    if (err == ESP_OK) {
        err = esp_wifi_scan_get_ap_num(&ap_num);
        (void)esp_wifi_clear_ap_list();
    }

    if (wifi_started) (void)esp_wifi_stop();
    if (wifi_inited) (void)esp_wifi_deinit();
    esp_netif_destroy_default_wifi(sta);

    if (err == ESP_OK && out_ap_num) *out_ap_num = ap_num;
    return err;
}

static void worker_scan_wifi(void)
{
    if (bsp_lvgl_lock(300)) {
        s_busy = true;
        snprintf(s_wave_banner, sizeof(s_wave_banner), "SCANNING 2.4G...");
        refresh_all_ui();
        bsp_lvgl_unlock();
    }

    uint16_t ap_num = 0;
    esp_err_t err = one_shot_wifi_scan(&ap_num);

    bool mutated = false;
    if (bsp_lvgl_lock(500)) {
        s_busy = false;
        if (err == ESP_OK) {
            s_pet.last_ap_count = (uint8_t)(ap_num > 255u ? 255u : ap_num);
            uint8_t intensity = ap_num >= 12u ? 3u : (ap_num >= 5u ? 2u : 1u);
            mutated = qr_pet_feed(&s_pet, QR_PET_FEED_RADIO_SCAN, intensity);
            rebuild_fountain_payload();
        } else {
            snprintf(s_wave_banner, sizeof(s_wave_banner), "RF ERR: %s", esp_err_to_name(err));
        }
        refresh_all_ui();
        bsp_lvgl_unlock();
    }

    if (mutated) {
        nvs_save_specimen();
        worker_play_bibibi((uint32_t)esp_timer_get_time());
    }
}

static void handle_key(bsp_btn_t btn, bsp_btn_ev_t ev)
{
    if (ev == BSP_BTN_CLICK && btn == BSP_BTN_UP) {
        bool was_fountain = (s_view == QR_PET_VIEW_FOUNTAIN);
        if (bsp_lvgl_lock(400)) {
            s_view = qr_pet_view_prev(s_view);
            rebuild_fountain_payload();
            refresh_all_ui();
            bsp_lvgl_unlock();
        }
        if (was_fountain || s_view == QR_PET_VIEW_FOUNTAIN) {
            worker_play_sweep(s_view == QR_PET_VIEW_FOUNTAIN);
        }
        return;
    }

    if (ev == BSP_BTN_CLICK && btn == BSP_BTN_DOWN) {
        bool was_fountain = (s_view == QR_PET_VIEW_FOUNTAIN);
        if (bsp_lvgl_lock(400)) {
            s_view = qr_pet_view_next(s_view);
            rebuild_fountain_payload();
            refresh_all_ui();
            bsp_lvgl_unlock();
        }
        if (was_fountain || s_view == QR_PET_VIEW_FOUNTAIN) {
            worker_play_sweep(s_view == QR_PET_VIEW_FOUNTAIN);
        }
        return;
    }

    if (btn != BSP_BTN_OK) return;

    if (ev == BSP_BTN_CLICK) {
        switch (s_view) {
        case QR_PET_VIEW_MATRIX: {
            bool mutated = false;
            if (bsp_lvgl_lock(400)) {
                mutated = qr_pet_feed(&s_pet, QR_PET_FEED_PING, 1u);
                rebuild_fountain_payload();
                refresh_all_ui();
                bsp_lvgl_unlock();
            }
            if (mutated) {
                nvs_save_specimen();
                worker_play_bibibi((uint32_t)esp_timer_get_time());
            }
            break;
        }
        case QR_PET_VIEW_FEED:
            worker_feed_from_mic();
            break;
        case QR_PET_VIEW_WAVE:
            worker_scan_wifi();
            break;
        case QR_PET_VIEW_FOUNTAIN:
            if (bsp_lvgl_lock(400)) {
                s_fountain_bw = !s_fountain_bw;
                refresh_all_ui();
                bsp_lvgl_unlock();
            }
            break;
        default:
            break;
        }
        return;
    }

    if (ev == BSP_BTN_LONG) {
        if (s_view == QR_PET_VIEW_MATRIX) {
            if (bsp_lvgl_lock(400)) {
                s_view = QR_PET_VIEW_FOUNTAIN;
                rebuild_fountain_payload();
                refresh_all_ui();
                bsp_lvgl_unlock();
            }
            worker_play_sweep(true);
        } else if (s_view == QR_PET_VIEW_FEED) {
            // Deterministic synthetic sound cycle for silent-room testing
            static const qr_pet_feed_t SIM_CYCLE[3] = {
                QR_PET_FEED_AUDIO_LOW,
                QR_PET_FEED_AUDIO_PULSE,
                QR_PET_FEED_AUDIO_ORGANIC,
            };
            qr_pet_feed_t kind = SIM_CYCLE[s_pet.total_feeds % 3u];
            bool mutated = false;
            if (bsp_lvgl_lock(400)) {
                s_last_mic_pct = 72;
                mutated = qr_pet_feed(&s_pet, kind, 1u);
                snprintf(s_feed_banner, sizeof(s_feed_banner), "SIM: %s", qr_pet_feed_label(kind));
                rebuild_fountain_payload();
                refresh_all_ui();
                bsp_lvgl_unlock();
            }
            if (mutated) {
                nvs_save_specimen();
                worker_play_bibibi((uint32_t)esp_timer_get_time());
            }
        } else if (s_view == QR_PET_VIEW_FOUNTAIN) {
            if (bsp_lvgl_lock(400)) {
                s_fountain_fps = (s_fountain_fps == 4u) ? 6u : ((s_fountain_fps == 6u) ? 8u : 4u);
                if (s_anim_timer) lv_timer_set_period(s_anim_timer, 1000u / s_fountain_fps);
                refresh_all_ui();
                bsp_lvgl_unlock();
            }
        }
    }
}

static void worker_task(void *arg)
{
    (void)arg;
    work_msg_t msg;
    while (s_running) {
        if (xQueueReceive(s_queue, &msg, portMAX_DELAY) != pdTRUE) continue;
        if (msg.kind == WORK_STOP) break;
        if (msg.kind == WORK_KEY) handle_key(msg.btn, msg.ev);
    }
    xSemaphoreGive(s_worker_done);
    vTaskDelete(NULL);
}

// ---------------------------------------------------------------------------
// Public lifecycle API
// ---------------------------------------------------------------------------

esp_err_t qr_pet_app_start(bool audio_ok, bool battery_ok)
{
    if (s_running) return ESP_ERR_INVALID_STATE;
    s_audio_ok = audio_ok;
    s_battery_ok = battery_ok;
    s_view = QR_PET_VIEW_MATRIX;
    s_fountain_bw = false;
    s_fountain_fps = 6;
    s_droplet_seq = 0;
    s_anim_tick = 0;

    nvs_prepare_and_load();

    s_queue = xQueueCreate(WORKER_QUEUE_DEPTH, sizeof(work_msg_t));
    s_worker_done = xSemaphoreCreateBinary();
    if (!s_queue || !s_worker_done) {
        if (s_queue) { vQueueDelete(s_queue); s_queue = NULL; }
        if (s_worker_done) { vSemaphoreDelete(s_worker_done); s_worker_done = NULL; }
        return ESP_ERR_NO_MEM;
    }

    if (!bsp_lvgl_lock(1000)) {
        vQueueDelete(s_queue); s_queue = NULL;
        vSemaphoreDelete(s_worker_done); s_worker_done = NULL;
        return ESP_ERR_TIMEOUT;
    }
    ui_build();
    bsp_lvgl_unlock();

    s_running = true;
    if (xTaskCreate(worker_task, "qr_worker", WORKER_STACK_BYTES, NULL, 4, &s_worker_task) != pdPASS) {
        s_running = false;
        qr_pet_app_stop();
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void qr_pet_app_post_key(bsp_btn_t btn, bsp_btn_ev_t ev)
{
    if (!s_running || !s_queue) return;
    if (ev != BSP_BTN_CLICK && ev != BSP_BTN_LONG) return;
    const work_msg_t msg = { .kind = WORK_KEY, .btn = btn, .ev = ev };
    (void)xQueueSend(s_queue, &msg, 0);
}

void qr_pet_app_stop(void)
{
    s_running = false;
    if (s_worker_task && s_queue) {
        const work_msg_t stop = { .kind = WORK_STOP };
        (void)xQueueSend(s_queue, &stop, pdMS_TO_TICKS(100));
        if (s_worker_done) {
            (void)xSemaphoreTake(s_worker_done, pdMS_TO_TICKS(2000));
        }
        s_worker_task = NULL;
    }
    if (bsp_lvgl_lock(500)) {
        if (s_anim_timer) {
            lv_timer_delete(s_anim_timer);
            s_anim_timer = NULL;
        }
        if (s_scr) {
            lv_obj_delete(s_scr);
            s_scr = NULL;
        }
        bsp_lvgl_unlock();
    }
    if (s_queue) { vQueueDelete(s_queue); s_queue = NULL; }
    if (s_worker_done) { vSemaphoreDelete(s_worker_done); s_worker_done = NULL; }
}
