// tests/test_qr_pet_core.c
// Host unit tests for qr_pet_core and qr_pet_synth (pure C11, zero ESP-IDF/LVGL).
#include "qr_pet_core.h"
#include "qr_pet_synth.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_init_and_validation(void)
{
    qr_pet_state_t st;
    qr_pet_init(&st, 0x112233445566ULL);
    assert(qr_pet_validate(&st));
    assert(st.stage == QR_PET_STAGE_DORMANT);
    assert(st.rev == 1u);
    assert(st.mech + st.non_mech + st.matter == 100u);
    assert(strncmp(st.genesis_seed, "GEN-", 4) == 0);
    assert(strncmp(st.specimen_id, "QR-", 3) == 0);

    // Determinism for same hardware UID
    qr_pet_state_t st2;
    qr_pet_init(&st2, 0x112233445566ULL);
    assert(strcmp(st.genesis_seed, st2.genesis_seed) == 0);
    assert(strcmp(st.specimen_id, st2.specimen_id) == 0);

    // Corrupt blobs must fail validation
    qr_pet_state_t bad = st;
    bad.magic = 0xDEADBEEFu;
    assert(!qr_pet_validate(&bad));

    bad = st;
    bad.mech = 50; bad.non_mech = 50; bad.matter = 50;
    assert(!qr_pet_validate(&bad));

    bad = st;
    bad.layers[2] = 4;
    assert(!qr_pet_validate(&bad));
}

static void test_feeding_and_awakening_arc(void)
{
    qr_pet_state_t st;
    qr_pet_init(&st, 0xABCDEF012345ULL);

    // Silence must not mutate specimen
    assert(!qr_pet_feed(&st, QR_PET_FEED_SILENCE, 1));
    assert(st.total_feeds == 0u);

    const qr_pet_feed_t seq[] = {
        QR_PET_FEED_PING,
        QR_PET_FEED_AUDIO_LOW,
        QR_PET_FEED_AUDIO_PULSE,
        QR_PET_FEED_AUDIO_ORGANIC,
        QR_PET_FEED_RADIO_SCAN,
    };

    for (unsigned i = 0; i < 12; i++) {
        assert(qr_pet_feed(&st, seq[i % 5u], (uint8_t)(1u + (i % 3u))));
        assert(qr_pet_validate(&st));
        assert(st.mech + st.non_mech + st.matter == 100u);
        assert(st.mech >= 5u && st.non_mech >= 5u && st.matter >= 5u);
        if (i + 1u == 3u) assert(st.stage == QR_PET_STAGE_STIRRING);
        if (i + 1u == 6u) assert(st.stage == QR_PET_STAGE_MUTATING);
        if (i + 1u == 10u) assert(st.stage == QR_PET_STAGE_AWAKE);
    }

    // Stress 200 organic feeds to ensure spectrum and wave stay clamped cleanly
    for (unsigned i = 0; i < 200; i++) {
        assert(qr_pet_feed(&st, QR_PET_FEED_AUDIO_ORGANIC, 3));
        assert(qr_pet_validate(&st));
    }
    assert(st.spectrum == -100);
}

static void test_audio_classifier_and_dna(void)
{
    assert(qr_pet_classify_audio(60, 500, 10) == QR_PET_FEED_SILENCE);
    assert(qr_pet_classify_audio(900, 420, 40) == QR_PET_FEED_AUDIO_LOW);
    assert(qr_pet_classify_audio(900, 2100, 80) == QR_PET_FEED_AUDIO_PULSE);
    assert(qr_pet_classify_audio(900, 900, 380) == QR_PET_FEED_AUDIO_ORGANIC);

    qr_pet_state_t st;
    qr_pet_init(&st, 0x010203040506ULL);
    char dna[192];
    size_t len = qr_pet_format_dna(&st, dna, sizeof(dna));
    assert(len > 40u && len < sizeof(dna));
    assert(strstr(dna, "\"v\":\"0.1.0\"") != NULL);
    assert(strstr(dna, st.genesis_seed) != NULL);
    // Tiny buffer fails safely
    assert(qr_pet_format_dna(&st, dna, 10) == 0u);

    // Navigation wraps cleanly
    assert(qr_pet_view_next(QR_PET_VIEW_FOUNTAIN) == QR_PET_VIEW_MATRIX);
    assert(qr_pet_view_prev(QR_PET_VIEW_MATRIX) == QR_PET_VIEW_FOUNTAIN);
}

static void test_bibibi_synth(void)
{
    qr_pet_state_t st;
    qr_pet_init(&st, 0xCAFEBABE1234ULL);

    qr_synth_note_t notes[4];
    size_t count = qr_synth_plan_bibibi(&st, 99u, notes, 4);
    assert(count >= 2u && count <= 4u);

    int16_t pcm[4096];
    size_t n = qr_synth_render_note(&notes[0], pcm, 4096);
    assert(n > 0u && n <= 4096u);

    int non_zero = 0;
    for (size_t i = 0; i < n; i++) {
        if (pcm[i] != 0) non_zero++;
        assert(pcm[i] >= -12000 && pcm[i] <= 12000);
    }
    assert(non_zero > 100);

    size_t sn = qr_synth_render_sweep(true, pcm, 4096);
    assert(sn > 1000u && sn <= 4096u);
}

int main(void)
{
    test_init_and_validation();
    test_feeding_and_awakening_arc();
    test_audio_classifier_and_dna();
    test_bibibi_synth();
    printf("QR pet core & synth host tests: PASS\n");
    return 0;
}
