// main/qr_pet_fountain.h
// Zero-allocation LT-Code (K=8) XOR Fountain Code encoder, 21x21 optical matrix
// rasterizer, and XOR peeling decoder shared between firmware and host tests.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define QR_FOUNTAIN_K            8u
#define QR_FOUNTAIN_MATRIX_N     21u
#define QR_FOUNTAIN_MAX_PAYLOAD  192u
#define QR_FOUNTAIN_MAX_CHUNK    ((QR_FOUNTAIN_MAX_PAYLOAD + QR_FOUNTAIN_K - 1u) / QR_FOUNTAIN_K)
#define QR_FOUNTAIN_MAX_EQS      24u

typedef struct {
    uint8_t chunks[QR_FOUNTAIN_K][QR_FOUNTAIN_MAX_CHUNK];
    uint16_t payload_len;
    uint8_t chunk_len;
    uint32_t seed_int;
} qr_fountain_encoder_t;

typedef struct {
    uint8_t mask;
    uint8_t seq_lo;
    uint8_t chunk_len;
    uint8_t data[QR_FOUNTAIN_MAX_CHUNK];
} qr_fountain_droplet_t;

typedef struct {
    // 0 = background, 1..3 = active data module (palette slot 0..2), 4 = finder pattern
    uint8_t cells[QR_FOUNTAIN_MATRIX_N][QR_FOUNTAIN_MATRIX_N];
} qr_fountain_matrix_t;

typedef struct {
    uint8_t mask;
    uint8_t data[QR_FOUNTAIN_MAX_CHUNK];
} qr_fountain_eq_t;

typedef struct {
    uint8_t solved_mask;
    uint8_t solved[QR_FOUNTAIN_K][QR_FOUNTAIN_MAX_CHUNK];
    qr_fountain_eq_t eqs[QR_FOUNTAIN_MAX_EQS];
    uint8_t eq_count;
    uint8_t chunk_len;
} qr_fountain_decoder_t;

// Prepare K=8 equal zero-padded chunks from payload bytes.
bool qr_fountain_encoder_init(qr_fountain_encoder_t *enc,
                              const uint8_t *payload, size_t payload_len,
                              uint32_t seed_int);

// Deterministic soliton-like bitmask (identical rule to passport/feed_qr.py).
uint8_t qr_fountain_droplet_mask(uint32_t seed_int, uint32_t seq);

// Emit one XOR droplet for sequence index `seq`.
void qr_fountain_emit(const qr_fountain_encoder_t *enc, uint32_t seq,
                      qr_fountain_droplet_t *out);

// Emit a static all-chunk XOR snapshot (mask=0xFF) for dormant/mutating stages.
void qr_fountain_emit_static(const qr_fountain_encoder_t *enc, uint8_t rev_lo,
                             qr_fountain_droplet_t *out);

// Rasterize a droplet into a 21x21 matrix with three 7x7 corner finder patterns.
void qr_fountain_render_matrix(const qr_fountain_droplet_t *d, uint32_t color_phase,
                               qr_fountain_matrix_t *out);

// Pure XOR peeling decoder (used by host tests and optional optical verification).
void qr_fountain_decoder_init(qr_fountain_decoder_t *dec, uint8_t chunk_len);
bool qr_fountain_decoder_feed(qr_fountain_decoder_t *dec, const qr_fountain_droplet_t *d);
bool qr_fountain_decoder_complete(const qr_fountain_decoder_t *dec);
size_t qr_fountain_decoder_extract(const qr_fountain_decoder_t *dec,
                                   uint8_t *out, size_t expected_len);
