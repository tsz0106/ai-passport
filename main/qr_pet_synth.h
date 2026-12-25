// main/qr_pet_synth.h
// Pure integer procedural bi-bi-bi & fold-sweep PCM synthesizer (16 kHz, 16-bit mono).
#pragma once

#include "qr_pet_core.h"

#include <stddef.h>
#include <stdint.h>

#define QR_SYNTH_SAMPLE_RATE 16000u

typedef enum {
    QR_SYNTH_WAVE_SOFT_TRI = 0, /* Mechanical dominant: warm low chirp */
    QR_SYNTH_WAVE_SQUARE   = 1, /* Non-mechanical dominant: crisp retro pulse */
    QR_SYNTH_WAVE_CRYSTAL  = 2, /* Matter dominant: fluttering overtone glide */
} qr_synth_wave_t;

typedef struct {
    uint16_t freq_start_hz;
    uint16_t freq_end_hz;
    uint16_t duration_ms;
    uint16_t gap_ms;
    qr_synth_wave_t wave;
    int16_t amplitude;
} qr_synth_note_t;

// Build a 2..4 chirp bi-bi-bi phrase driven by the specimen's wave balance and spectrum.
size_t qr_synth_plan_bibibi(const qr_pet_state_t *st, uint32_t salt,
                            qr_synth_note_t *notes, size_t max_notes);

// Render one note into a PCM buffer (returns samples written). Zero heap usage.
size_t qr_synth_render_note(const qr_synth_note_t *note,
                            int16_t *pcm, size_t max_samples);

// Render a short frequency sweep when folding to 2D Fountain mode or unfolding back.
size_t qr_synth_render_sweep(bool to_fountain, int16_t *pcm, size_t max_samples);
