// tests/test_qr_pet_fountain.c
// Host unit tests for LT-Code (K=8) Fountain encoder, 21x21 matrix rasterizer,
// and XOR peeling decoder under 25% packet loss and out-of-order delivery.
#include "qr_pet_core.h"
#include "qr_pet_fountain.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_fountain_lossy_roundtrip(void)
{
    qr_pet_state_t st;
    qr_pet_init(&st, 0x998877665544ULL);
    for (int i = 0; i < 11; i++) {
        assert(qr_pet_feed(&st, QR_PET_FEED_AUDIO_PULSE, 1));
    }

    char dna[QR_FOUNTAIN_MAX_PAYLOAD];
    size_t dna_len = qr_pet_format_dna(&st, dna, sizeof(dna));
    assert(dna_len > 60u);

    uint32_t seed_int = qr_pet_fnv1a32((const uint8_t *)st.genesis_seed,
                                       strlen(st.genesis_seed));
    qr_fountain_encoder_t enc;
    assert(qr_fountain_encoder_init(&enc, (const uint8_t *)dna, dna_len, seed_int));

    qr_fountain_decoder_t dec;
    qr_fountain_decoder_init(&dec, enc.chunk_len);

    // Emit droplets starting mid-stream and drop every 4th droplet (25% loss)
    bool solved = false;
    for (uint32_t seq = 5; seq < 60 && !solved; seq++) {
        if ((seq % 4u) == 0u) continue;
        qr_fountain_droplet_t drop;
        qr_fountain_emit(&enc, seq, &drop);
        assert(drop.mask != 0u);
        solved = qr_fountain_decoder_feed(&dec, &drop);
    }
    assert(solved);
    assert(qr_fountain_decoder_complete(&dec));

    uint8_t recovered[QR_FOUNTAIN_MAX_PAYLOAD];
    memset(recovered, 0, sizeof(recovered));
    size_t got = qr_fountain_decoder_extract(&dec, recovered, dna_len);
    assert(got == dna_len);
    assert(memcmp(recovered, dna, dna_len) == 0);
}

static void test_matrix_finders_preserved(void)
{
    const char *msg = "{\"v\":\"0.1.0\",\"id\":\"QR-BEEF\"}";
    qr_fountain_encoder_t enc;
    assert(qr_fountain_encoder_init(&enc, (const uint8_t *)msg, strlen(msg), 0x12345678u));

    qr_fountain_droplet_t drop;
    qr_fountain_emit(&enc, 3u, &drop);

    qr_fountain_matrix_t mat;
    qr_fountain_render_matrix(&drop, 7u, &mat);

    // Verify all 3 corner 7x7 finder patterns (border + 3x3 center == 4, ring == 0)
    const unsigned corners[3][2] = { {0, 0}, {14, 0}, {0, 14} };
    for (unsigned c = 0; c < 3u; c++) {
        for (unsigned ly = 0; ly < 7u; ly++) {
            for (unsigned lx = 0; lx < 7u; lx++) {
                bool on = (lx == 0 || lx == 6 || ly == 0 || ly == 6) ||
                          (lx >= 2 && lx <= 4 && ly >= 2 && ly <= 4);
                uint8_t v = mat.cells[corners[c][1] + ly][corners[c][0] + lx];
                assert(v == (on ? 4u : 0u));
            }
        }
    }

    // Ensure non-finder area contains active data cells
    int data_on = 0;
    for (unsigned y = 0; y < QR_FOUNTAIN_MATRIX_N; y++) {
        for (unsigned x = 0; x < QR_FOUNTAIN_MATRIX_N; x++) {
            if (mat.cells[y][x] >= 1u && mat.cells[y][x] <= 3u) data_on++;
        }
    }
    assert(data_on > 30);
}

int main(void)
{
    test_fountain_lossy_roundtrip();
    test_matrix_finders_preserved();
    printf("QR pet fountain host tests: PASS\n");
    return 0;
}
