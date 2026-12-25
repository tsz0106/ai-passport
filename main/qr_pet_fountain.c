// main/qr_pet_fountain.c
#include "qr_pet_fountain.h"

#include <string.h>

static bool is_finder_area(unsigned x, unsigned y)
{
    if (x < 7u && y < 7u) return true;
    if (x >= QR_FOUNTAIN_MATRIX_N - 7u && y < 7u) return true;
    if (x < 7u && y >= QR_FOUNTAIN_MATRIX_N - 7u) return true;
    return false;
}

static bool finder_module_on(unsigned lx, unsigned ly)
{
    bool border = (lx == 0u || lx == 6u || ly == 0u || ly == 6u);
    bool inner = (lx >= 2u && lx <= 4u && ly >= 2u && ly <= 4u);
    return border || inner;
}

bool qr_fountain_encoder_init(qr_fountain_encoder_t *enc,
                              const uint8_t *payload, size_t payload_len,
                              uint32_t seed_int)
{
    if (!enc || !payload || payload_len == 0u || payload_len > QR_FOUNTAIN_MAX_PAYLOAD) {
        return false;
    }
    memset(enc, 0, sizeof(*enc));
    enc->payload_len = (uint16_t)payload_len;
    enc->chunk_len = (uint8_t)((payload_len + QR_FOUNTAIN_K - 1u) / QR_FOUNTAIN_K);
    enc->seed_int = seed_int;

    for (unsigned k = 0; k < QR_FOUNTAIN_K; k++) {
        for (unsigned j = 0; j < enc->chunk_len; j++) {
            size_t idx = (size_t)k * enc->chunk_len + j;
            enc->chunks[k][j] = (idx < payload_len) ? payload[idx] : 0u;
        }
    }
    return true;
}

uint8_t qr_fountain_droplet_mask(uint32_t seed_int, uint32_t seq)
{
    unsigned slot = seq % 12u;
    if (slot < QR_FOUNTAIN_K) {
        return (uint8_t)(1u << ((slot + seed_int) % QR_FOUNTAIN_K));
    }
    uint32_t x = seed_int ^ (seq * 2654435761u);
    if (x == 0u) x = 1u;
    unsigned deg = (slot % 3u != 0u) ? 2u : 3u;
    uint8_t mask = 0u;
    unsigned picked = 0u;
    while (picked < deg) {
        x = x * 1664525u + 1013904223u;
        unsigned bit = (x >> 16) % QR_FOUNTAIN_K;
        if ((mask & (uint8_t)(1u << bit)) == 0u) {
            mask |= (uint8_t)(1u << bit);
            picked++;
        }
    }
    return mask;
}

static void xor_chunks(const qr_fountain_encoder_t *enc, uint8_t mask, uint8_t *dst)
{
    memset(dst, 0, enc->chunk_len);
    for (unsigned b = 0; b < QR_FOUNTAIN_K; b++) {
        if (mask & (uint8_t)(1u << b)) {
            for (unsigned j = 0; j < enc->chunk_len; j++) {
                dst[j] ^= enc->chunks[b][j];
            }
        }
    }
}

void qr_fountain_emit(const qr_fountain_encoder_t *enc, uint32_t seq,
                      qr_fountain_droplet_t *out)
{
    if (!enc || !out) return;
    memset(out, 0, sizeof(*out));
    out->mask = qr_fountain_droplet_mask(enc->seed_int, seq);
    out->seq_lo = (uint8_t)(seq & 0xFFu);
    out->chunk_len = enc->chunk_len;
    xor_chunks(enc, out->mask, out->data);
}

void qr_fountain_emit_static(const qr_fountain_encoder_t *enc, uint8_t rev_lo,
                             qr_fountain_droplet_t *out)
{
    if (!enc || !out) return;
    memset(out, 0, sizeof(*out));
    out->mask = 0xFFu;
    out->seq_lo = rev_lo;
    out->chunk_len = enc->chunk_len;
    xor_chunks(enc, 0xFFu, out->data);
}

void qr_fountain_render_matrix(const qr_fountain_droplet_t *d, uint32_t color_phase,
                               qr_fountain_matrix_t *out)
{
    if (!d || !out) return;
    memset(out, 0, sizeof(*out));

    // Three 7x7 corner finders
    const unsigned corners[3][2] = {
        { 0u, 0u },
        { QR_FOUNTAIN_MATRIX_N - 7u, 0u },
        { 0u, QR_FOUNTAIN_MATRIX_N - 7u },
    };
    for (unsigned c = 0; c < 3u; c++) {
        for (unsigned ly = 0; ly < 7u; ly++) {
            for (unsigned lx = 0; lx < 7u; lx++) {
                out->cells[corners[c][1] + ly][corners[c][0] + lx] =
                    finder_module_on(lx, ly) ? 4u : 0u;
            }
        }
    }

    uint8_t stream[2u + QR_FOUNTAIN_MAX_CHUNK];
    size_t stream_len = (size_t)d->chunk_len + 2u;
    if (stream_len > sizeof(stream)) stream_len = sizeof(stream);
    stream[0] = d->mask;
    stream[1] = d->seq_lo;
    memcpy(stream + 2, d->data, stream_len - 2u);

    unsigned bit_idx = 0u;
    for (unsigned y = 0; y < QR_FOUNTAIN_MATRIX_N; y++) {
        for (unsigned x = 0; x < QR_FOUNTAIN_MATRIX_N; x++) {
            if (is_finder_area(x, y)) continue;
            uint8_t b = stream[(bit_idx >> 3) % stream_len];
            uint8_t bit = (uint8_t)((b >> (bit_idx & 7u)) & 1u);
            bit_idx++;
            if (bit) {
                out->cells[y][x] = (uint8_t)(1u + ((x + y + color_phase) % 3u));
            }
        }
    }
}

void qr_fountain_decoder_init(qr_fountain_decoder_t *dec, uint8_t chunk_len)
{
    if (!dec) return;
    memset(dec, 0, sizeof(*dec));
    dec->chunk_len = chunk_len <= QR_FOUNTAIN_MAX_CHUNK ? chunk_len : QR_FOUNTAIN_MAX_CHUNK;
}

static uint8_t lowest_set_bit(uint8_t mask)
{
    for (uint8_t b = 0; b < QR_FOUNTAIN_K; b++) {
        if (mask & (uint8_t)(1u << b)) return b;
    }
    return 0u;
}

bool qr_fountain_decoder_feed(qr_fountain_decoder_t *dec, const qr_fountain_droplet_t *d)
{
    if (!dec || !d || d->chunk_len != dec->chunk_len || d->mask == 0u) return false;
    if (qr_fountain_decoder_complete(dec)) return true;

    uint8_t mask = d->mask;
    uint8_t buf[QR_FOUNTAIN_MAX_CHUNK];
    memcpy(buf, d->data, dec->chunk_len);

    for (unsigned b = 0; b < QR_FOUNTAIN_K; b++) {
        if ((mask & (uint8_t)(1u << b)) && (dec->solved_mask & (uint8_t)(1u << b))) {
            mask ^= (uint8_t)(1u << b);
            for (unsigned j = 0; j < dec->chunk_len; j++) buf[j] ^= dec->solved[b][j];
        }
    }

    if (mask != 0u && dec->eq_count < QR_FOUNTAIN_MAX_EQS) {
        dec->eqs[dec->eq_count].mask = mask;
        memcpy(dec->eqs[dec->eq_count].data, buf, dec->chunk_len);
        dec->eq_count++;
    }

    bool progress = true;
    while (progress) {
        progress = false;
        unsigned write_idx = 0u;
        for (unsigned i = 0; i < dec->eq_count; i++) {
            qr_fountain_eq_t *eq = &dec->eqs[i];
            for (unsigned b = 0; b < QR_FOUNTAIN_K; b++) {
                if ((eq->mask & (uint8_t)(1u << b)) && (dec->solved_mask & (uint8_t)(1u << b))) {
                    eq->mask ^= (uint8_t)(1u << b);
                    for (unsigned j = 0; j < dec->chunk_len; j++) eq->data[j] ^= dec->solved[b][j];
                }
            }
            if (eq->mask == 0u) {
                continue;
            }
            if ((eq->mask & (uint8_t)(eq->mask - 1u)) == 0u) {
                uint8_t bit = lowest_set_bit(eq->mask);
                memcpy(dec->solved[bit], eq->data, dec->chunk_len);
                dec->solved_mask |= (uint8_t)(1u << bit);
                progress = true;
            } else {
                if (write_idx != i) dec->eqs[write_idx] = *eq;
                write_idx++;
            }
        }
        dec->eq_count = (uint8_t)write_idx;
    }

    return qr_fountain_decoder_complete(dec);
}

bool qr_fountain_decoder_complete(const qr_fountain_decoder_t *dec)
{
    return dec && dec->solved_mask == 0xFFu;
}

size_t qr_fountain_decoder_extract(const qr_fountain_decoder_t *dec,
                                   uint8_t *out, size_t expected_len)
{
    if (!qr_fountain_decoder_complete(dec) || !out) return 0u;
    size_t max_bytes = (size_t)QR_FOUNTAIN_K * dec->chunk_len;
    size_t copy_len = expected_len < max_bytes ? expected_len : max_bytes;
    for (size_t i = 0; i < copy_len; i++) {
        out[i] = dec->solved[i / dec->chunk_len][i % dec->chunk_len];
    }
    return copy_len;
}
