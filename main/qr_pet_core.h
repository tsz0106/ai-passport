// main/qr_pet_core.h
// Pure C11 state machine, 3x2 wave physics, audio classifier, and compact DNA
// serializer for the Living QR Passport specimen. Independent of ESP-IDF/LVGL.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define QR_PET_MAGIC       0x51525031u /* "QRP1" */
#define QR_PET_STATE_VER   1u
#define QR_PET_LAYERS      5u
#define QR_PET_PALETTES    5u

typedef enum {
    QR_PET_STAGE_DORMANT  = 0,
    QR_PET_STAGE_STIRRING = 1,
    QR_PET_STAGE_MUTATING = 2,
    QR_PET_STAGE_AWAKE    = 3,
} qr_pet_stage_t;

typedef enum {
    QR_PET_FEED_PING          = 0,
    QR_PET_FEED_AUDIO_LOW     = 1,
    QR_PET_FEED_AUDIO_PULSE   = 2,
    QR_PET_FEED_AUDIO_ORGANIC = 3,
    QR_PET_FEED_RADIO_SCAN    = 4,
    QR_PET_FEED_SILENCE       = 5,
} qr_pet_feed_t;

typedef enum {
    QR_PET_VIEW_MATRIX   = 0,
    QR_PET_VIEW_FEED     = 1,
    QR_PET_VIEW_WAVE     = 2,
    QR_PET_VIEW_FOUNTAIN = 3,
    QR_PET_VIEW_COUNT    = 4,
} qr_pet_view_t;

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t reserved;
    char genesis_seed[16]; /* "GEN-XXXX-XXXX" */
    char specimen_id[16];  /* "QR-XXXX" */
    uint32_t rev;
    uint16_t total_feeds;
    uint16_t audio_feeds;
    uint16_t radio_scans;
    uint16_t button_pings;
    uint8_t stage;         /* qr_pet_stage_t 0..3 */
    uint8_t mech;          /* 5..90, mech + non_mech + matter == 100 */
    uint8_t non_mech;
    uint8_t matter;
    int8_t spectrum;       /* -100 (organic) .. +100 (ordered) */
    uint8_t bpm;           /* 52..172 */
    uint8_t layers[QR_PET_LAYERS]; /* each 0..3 */
    uint8_t palette;       /* 0..4 */
    uint8_t harmonic_l;    /* 3..7 */
    uint8_t harmonic_m;    /* 2..6 */
    uint8_t last_ap_count;
    uint8_t last_sound_kind;
} qr_pet_state_t;

// Initialize a fresh dormant specimen deterministically from a 64-bit hardware/fork UID.
void qr_pet_init(qr_pet_state_t *st, uint64_t device_uid);

// Verify invariants on a loaded NVS state blob.
bool qr_pet_validate(const qr_pet_state_t *st);

// Apply a nutrient feed event; intensity is 1..3 (clamped). Returns true if state mutated.
bool qr_pet_feed(qr_pet_state_t *st, qr_pet_feed_t kind, uint8_t intensity);

// Classify a short streaming audio window (avg_amp 0..32767, zcr_hz 0..8000, env_var 0..1000).
qr_pet_feed_t qr_pet_classify_audio(uint16_t avg_amp, uint16_t zcr_hz, uint16_t env_var);

// Compute stage (0..3) from total feeds.
uint8_t qr_pet_stage_for_feeds(uint16_t total_feeds);

// Format compact JSON DNA wire string shared with passport/feed_qr.py.
// Returns length written (excluding NUL), or 0 if buffer is too small.
size_t qr_pet_format_dna(const qr_pet_state_t *st, char *out, size_t cap);

// Neutral technical display labels (ASCII-only for built-in LVGL Montserrat fonts).
const char *qr_pet_status_label(uint8_t stage);
const char *qr_pet_ecc_label(uint8_t stage);
const char *qr_pet_archetype_label(const qr_pet_state_t *st);
const char *qr_pet_feed_label(qr_pet_feed_t kind);

// Wrap-around view navigation helpers.
qr_pet_view_t qr_pet_view_next(qr_pet_view_t current);
qr_pet_view_t qr_pet_view_prev(qr_pet_view_t current);

// FNV-1a 32-bit hash utility shared with the fountain module.
uint32_t qr_pet_fnv1a32(const uint8_t *data, size_t len);
