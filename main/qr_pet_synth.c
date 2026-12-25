// main/qr_pet_synth.c
#include "qr_pet_synth.h"

#include <string.h>

static uint32_t next_prng(uint32_t *state)
{
    uint32_t x = *state;
    if (x == 0u) x = 0x6D2B79F5u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

static int16_t sample_osc(qr_synth_wave_t wave, uint32_t phase, int16_t amp)
{
    // phase is full 32-bit unsigned cycle [0 .. 0xFFFFFFFF]
    uint32_t q = phase >> 16; // 0..65535
    switch (wave) {
    case QR_SYNTH_WAVE_SQUARE:
        return (q < 32768u) ? amp : (int16_t)-amp;
    case QR_SYNTH_WAVE_SOFT_TRI: {
        // Triangle wave in [-32768 .. +32767]
        int32_t tri = (q < 32768u)
                          ? ((int32_t)q * 2 - 32768)
                          : (32767 - ((int32_t)(q - 32768u) * 2));
        return (int16_t)((tri * amp) / 32768);
    }
    case QR_SYNTH_WAVE_CRYSTAL: {
        // Fundamental + subtle 3rd harmonic triangle shimmer
        uint32_t q3 = (phase * 3u) >> 16;
        int32_t t1 = (q < 32768u) ? ((int32_t)q * 2 - 32768)
                                  : (32767 - ((int32_t)(q - 32768u) * 2));
        int32_t t3 = (q3 < 32768u) ? ((int32_t)q3 * 2 - 32768)
                                   : (32767 - ((int32_t)(q3 - 32768u) * 2));
        int32_t mix = (t1 * 3 + t3) / 4;
        return (int16_t)((mix * amp) / 32768);
    }
    default:
        return 0;
    }
}

size_t qr_synth_plan_bibibi(const qr_pet_state_t *st, uint32_t salt,
                            qr_synth_note_t *notes, size_t max_notes)
{
    if (!st || !notes || max_notes == 0u) return 0u;

    qr_synth_wave_t wave = QR_SYNTH_WAVE_CRYSTAL;
    uint16_t base_hz = 520u;
    if (st->mech >= st->non_mech && st->mech >= st->matter) {
        wave = QR_SYNTH_WAVE_SOFT_TRI;
        base_hz = 290u;
    } else if (st->non_mech >= st->mech && st->non_mech >= st->matter) {
        wave = QR_SYNTH_WAVE_SQUARE;
        base_hz = 660u;
    }

    uint32_t prng = salt ^ (st->rev * 2654435761u) ^ (uint32_t)st->bpm;
    size_t count = 2u + (next_prng(&prng) % 3u); /* 2..4 chirps */
    if (count > max_notes) count = max_notes;

    bool organic = st->spectrum < 0;
    int abs_sp = organic ? -st->spectrum : st->spectrum;

    for (size_t i = 0; i < count; i++) {
        uint32_t r = next_prng(&prng);
        // Ordered mode locks cleanly to pentatonic ratios; organic allows free drift.
        static const uint16_t RATIOS_NUM[5] = { 100, 112, 125, 150, 168 };
        uint16_t f0 = (uint16_t)((base_hz * RATIOS_NUM[r % 5u]) / 100u);
        uint16_t f1 = f0;
        if (organic && abs_sp > 10) {
            int drift = (int)((r >> 8) % 35u) - 17; /* -17% .. +17% */
            int scaled = (int)f0 + ((int)f0 * drift * abs_sp) / 10000;
            if (scaled < 160) scaled = 160;
            if (scaled > 2400) scaled = 2400;
            f1 = (uint16_t)scaled;
        }
        notes[i].freq_start_hz = f0;
        notes[i].freq_end_hz = f1;
        notes[i].duration_ms = (uint16_t)(42u + ((r >> 16) % 34u));
        notes[i].gap_ms = (uint16_t)(30u + ((r >> 24) % 28u));
        notes[i].wave = wave;
        notes[i].amplitude = (wave == QR_SYNTH_WAVE_SQUARE) ? 4500 : 7200;
    }
    return count;
}

size_t qr_synth_render_note(const qr_synth_note_t *note,
                            int16_t *pcm, size_t max_samples)
{
    if (!note || !pcm || max_samples == 0u) return 0u;
    size_t tone_samples = ((size_t)QR_SYNTH_SAMPLE_RATE * note->duration_ms) / 1000u;
    size_t gap_samples = ((size_t)QR_SYNTH_SAMPLE_RATE * note->gap_ms) / 1000u;
    size_t total = tone_samples + gap_samples;
    if (total > max_samples) {
        total = max_samples;
        if (tone_samples > total) tone_samples = total;
    }
    if (tone_samples == 0u) return 0u;

    uint32_t phase = 0u;
    size_t attack = tone_samples / 8u;
    size_t release = tone_samples / 4u;
    if (attack == 0u) attack = 1u;
    if (release == 0u) release = 1u;

    for (size_t i = 0; i < tone_samples; i++) {
        int32_t f = (int32_t)note->freq_start_hz +
                    ((int32_t)((int32_t)note->freq_end_hz - (int32_t)note->freq_start_hz) *
                     (int32_t)i) / (int32_t)tone_samples;
        if (f < 80) f = 80;
        uint32_t step = (uint32_t)(((uint64_t)(uint32_t)f << 32) / QR_SYNTH_SAMPLE_RATE);
        phase += step;

        int32_t env = 256;
        if (i < attack) {
            env = (int32_t)((i * 256u) / attack);
        } else if (i + release >= tone_samples) {
            size_t rem = tone_samples - i;
            env = (int32_t)((rem * 256u) / release);
        }
        int16_t raw = sample_osc(note->wave, phase, note->amplitude);
        pcm[i] = (int16_t)(((int32_t)raw * env) / 256);
    }
    if (total > tone_samples) {
        memset(pcm + tone_samples, 0, (total - tone_samples) * sizeof(int16_t));
    }
    return total;
}

size_t qr_synth_render_sweep(bool to_fountain, int16_t *pcm, size_t max_samples)
{
    qr_synth_note_t sweep = {
        .freq_start_hz = to_fountain ? 760u : 180u,
        .freq_end_hz = to_fountain ? 180u : 760u,
        .duration_ms = 220u,
        .gap_ms = 20u,
        .wave = QR_SYNTH_WAVE_SOFT_TRI,
        .amplitude = 5600,
    };
    return qr_synth_render_note(&sweep, pcm, max_samples);
}
