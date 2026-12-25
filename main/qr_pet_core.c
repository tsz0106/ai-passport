// main/qr_pet_core.c
#include "qr_pet_core.h"

#include <stdio.h>
#include <string.h>

static int clamp_int(int v, int lo, int hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

uint32_t qr_pet_fnv1a32(const uint8_t *data, size_t len)
{
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < len; i++) {
        h ^= data[i];
        h *= 16777619u;
    }
    return h;
}

static void normalize_wave(int mech, int non_mech, int matter,
                           uint8_t *out_m, uint8_t *out_n, uint8_t *out_t)
{
    int m = mech < 5 ? 5 : mech;
    int n = non_mech < 5 ? 5 : non_mech;
    int t = matter < 5 ? 5 : matter;
    int total = m + n + t;

    int mo = (m * 100 + total / 2) / total;
    int no = (n * 100 + total / 2) / total;
    if (mo < 5) mo = 5;
    if (no < 5) no = 5;
    int to = 100 - mo - no;
    if (to < 5) {
        int deficit = 5 - to;
        if (mo >= no) mo -= deficit;
        else no -= deficit;
        to = 5;
    }
    *out_m = (uint8_t)mo;
    *out_n = (uint8_t)no;
    *out_t = (uint8_t)to;
}

uint8_t qr_pet_stage_for_feeds(uint16_t total_feeds)
{
    if (total_feeds >= 10) return QR_PET_STAGE_AWAKE;
    if (total_feeds >= 6) return QR_PET_STAGE_MUTATING;
    if (total_feeds >= 3) return QR_PET_STAGE_STIRRING;
    return QR_PET_STAGE_DORMANT;
}

void qr_pet_init(qr_pet_state_t *st, uint64_t device_uid)
{
    if (!st) return;
    memset(st, 0, sizeof(*st));
    st->magic = QR_PET_MAGIC;
    st->version = QR_PET_STATE_VER;

    uint8_t uid_bytes[8];
    for (int i = 0; i < 8; i++) {
        uid_bytes[i] = (uint8_t)((device_uid >> (i * 8)) & 0xFFu);
    }
    uint32_t h1 = qr_pet_fnv1a32(uid_bytes, sizeof(uid_bytes));
    uint32_t h2 = qr_pet_fnv1a32((const uint8_t *)&h1, sizeof(h1)) ^ 0xA53C19E7u;
    uint16_t hi = (uint16_t)((h1 >> 16) ^ (h1 & 0xFFFFu));
    uint16_t lo = (uint16_t)((h2 >> 16) ^ (h2 & 0xFFFFu));

    snprintf(st->genesis_seed, sizeof(st->genesis_seed), "GEN-%04X-%04X", hi, lo);
    snprintf(st->specimen_id, sizeof(st->specimen_id), "QR-%04X", lo);

    st->rev = 1;
    st->stage = QR_PET_STAGE_DORMANT;
    st->mech = 34;
    st->non_mech = 33;
    st->matter = 33;
    st->spectrum = 0;
    st->bpm = 72;
    st->palette = (uint8_t)(h1 % QR_PET_PALETTES);
    st->harmonic_l = (uint8_t)(3u + (hi % 5u));
    st->harmonic_m = (uint8_t)(2u + (lo % 5u));
    st->last_sound_kind = QR_PET_FEED_SILENCE;
}

bool qr_pet_validate(const qr_pet_state_t *st)
{
    if (!st) return false;
    if (st->magic != QR_PET_MAGIC || st->version != QR_PET_STATE_VER) return false;
    if (st->rev < 1u || st->stage > QR_PET_STAGE_AWAKE) return false;
    if (st->mech < 5u || st->non_mech < 5u || st->matter < 5u) return false;
    if ((unsigned)st->mech + (unsigned)st->non_mech + (unsigned)st->matter != 100u) return false;
    if (st->spectrum < -100 || st->spectrum > 100) return false;
    if (st->bpm < 40u || st->bpm > 200u) return false;
    if (st->palette >= QR_PET_PALETTES) return false;
    if (st->harmonic_l < 2u || st->harmonic_l > 7u) return false;
    if (st->harmonic_m < 2u || st->harmonic_m > 7u) return false;
    for (size_t i = 0; i < QR_PET_LAYERS; i++) {
        if (st->layers[i] > 3u) return false;
    }
    if (st->genesis_seed[0] == '\0' || st->specimen_id[0] == '\0') return false;
    return true;
}

bool qr_pet_feed(qr_pet_state_t *st, qr_pet_feed_t kind, uint8_t intensity)
{
    if (!st || !qr_pet_validate(st)) return false;
    if (kind == QR_PET_FEED_SILENCE) return false;

    int scale = clamp_int((int)intensity, 1, 3);
    int dm = 0, dn = 0, dt = 0, ds = 0, db = 0;

    switch (kind) {
    case QR_PET_FEED_PING:
        dm = 2; dn = 1; dt = -3; ds = -2; db = 2;
        st->button_pings++;
        break;
    case QR_PET_FEED_AUDIO_LOW:
        dm = 8; dn = -4; dt = -4; ds = 6; db = -3;
        st->audio_feeds++;
        break;
    case QR_PET_FEED_AUDIO_PULSE:
        dm = -4; dn = 9; dt = -5; ds = 5; db = 7;
        st->audio_feeds++;
        break;
    case QR_PET_FEED_AUDIO_ORGANIC:
        dm = 2; dn = -6; dt = 4; ds = -11; db = 3;
        st->audio_feeds++;
        break;
    case QR_PET_FEED_RADIO_SCAN:
        dm = -5; dn = 8; dt = -3; ds = -4; db = 5;
        st->radio_scans++;
        break;
    default:
        return false;
    }

    st->total_feeds++;
    st->rev++;
    st->last_sound_kind = (uint8_t)kind;

    normalize_wave((int)st->mech + dm * scale,
                   (int)st->non_mech + dn * scale,
                   (int)st->matter + dt * scale,
                   &st->mech, &st->non_mech, &st->matter);

    st->spectrum = (int8_t)clamp_int((int)st->spectrum + ds * scale, -100, 100);
    st->bpm = (uint8_t)clamp_int((int)st->bpm + db, 52, 172);
    st->stage = qr_pet_stage_for_feeds(st->total_feeds);

    // Deterministic procedural layer evolution
    uint8_t mix[8];
    mix[0] = (uint8_t)(st->rev & 0xFFu);
    mix[1] = (uint8_t)((st->rev >> 8) & 0xFFu);
    mix[2] = st->mech;
    mix[3] = st->non_mech;
    mix[4] = st->matter;
    mix[5] = (uint8_t)(st->spectrum + 100);
    mix[6] = (uint8_t)kind;
    mix[7] = (uint8_t)st->genesis_seed[4];
    uint32_t h = qr_pet_fnv1a32(mix, sizeof(mix));

    if (st->stage >= QR_PET_STAGE_STIRRING && (st->total_feeds % 2u) == 0u) {
        size_t idx = h % QR_PET_LAYERS;
        st->layers[idx] = (uint8_t)((st->layers[idx] + 1u) % 4u);
    }
    if (st->stage >= QR_PET_STAGE_MUTATING) {
        uint8_t abs_sp = (uint8_t)(st->spectrum < 0 ? -st->spectrum : st->spectrum);
        st->palette = (uint8_t)((qr_pet_fnv1a32((const uint8_t *)st->genesis_seed,
                                                strlen(st->genesis_seed)) + abs_sp / 25u) %
                                QR_PET_PALETTES);
        st->harmonic_l = (uint8_t)(3u + (st->mech % 5u));
        st->harmonic_m = (uint8_t)(2u + (st->matter % 5u));
    }
    return true;
}

qr_pet_feed_t qr_pet_classify_audio(uint16_t avg_amp, uint16_t zcr_hz, uint16_t env_var)
{
    if (avg_amp < 140u) {
        return QR_PET_FEED_SILENCE;
    }
    if (env_var >= 260u) {
        return QR_PET_FEED_AUDIO_ORGANIC;
    }
    if (zcr_hz >= 1400u) {
        return QR_PET_FEED_AUDIO_PULSE;
    }
    return QR_PET_FEED_AUDIO_LOW;
}

size_t qr_pet_format_dna(const qr_pet_state_t *st, char *out, size_t cap)
{
    if (!st || !out || cap == 0) return 0;
    int n = snprintf(
        out, cap,
        "{\"hm\":[%u,%u],\"id\":\"%s\",\"l5\":[%u,%u,%u,%u,%u],"
        "\"pal\":%u,\"rev\":%lu,\"seed\":\"%s\",\"sp\":%d,\"st\":%u,"
        "\"v\":\"0.1.0\",\"w\":[%u,%u,%u]}",
        (unsigned)st->harmonic_l, (unsigned)st->harmonic_m,
        st->specimen_id,
        (unsigned)st->layers[0], (unsigned)st->layers[1], (unsigned)st->layers[2],
        (unsigned)st->layers[3], (unsigned)st->layers[4],
        (unsigned)st->palette,
        (unsigned long)st->rev,
        st->genesis_seed,
        (int)st->spectrum,
        (unsigned)st->stage,
        (unsigned)st->mech, (unsigned)st->non_mech, (unsigned)st->matter
    );
    if (n < 0 || (size_t)n >= cap) return 0;
    return (size_t)n;
}

const char *qr_pet_status_label(uint8_t stage)
{
    switch (stage) {
    case QR_PET_STAGE_DORMANT:  return "STATIC/DORMANT";
    case QR_PET_STAGE_STIRRING: return "STIRRING";
    case QR_PET_STAGE_MUTATING: return "MUTATING bi-bi";
    case QR_PET_STAGE_AWAKE:    return "ENTITY AWAKE";
    default:                    return "UNKNOWN";
    }
}

const char *qr_pet_ecc_label(uint8_t stage)
{
    switch (stage) {
    case QR_PET_STAGE_DORMANT:  return "ECC-L 7%";
    case QR_PET_STAGE_STIRRING: return "ECC-M 15%";
    case QR_PET_STAGE_MUTATING: return "ECC-Q 25%";
    case QR_PET_STAGE_AWAKE:    return "ECC-H 30%";
    default:                    return "ECC-L";
    }
}

const char *qr_pet_archetype_label(const qr_pet_state_t *st)
{
    if (!st) return "IDLE";
    if (st->mech >= 48u) return "DAMPED-LOW";
    if (st->non_mech >= 48u) return "PULSE-FAST";
    if (st->matter >= 48u) return "DRIFT-CLOUD";
    if ((unsigned)st->mech + (unsigned)st->non_mech >= 76u) return "PIEZO-ARC";
    if ((unsigned)st->non_mech + (unsigned)st->matter >= 76u) return "PRISM-ECHO";
    if ((unsigned)st->matter + (unsigned)st->mech >= 76u) return "SUPER-CORE";
    return "FULL-BAND";
}

const char *qr_pet_feed_label(qr_pet_feed_t kind)
{
    switch (kind) {
    case QR_PET_FEED_PING:          return "PULSE PING";
    case QR_PET_FEED_AUDIO_LOW:     return "LOW HUM";
    case QR_PET_FEED_AUDIO_PULSE:   return "HI-FREQ TAP";
    case QR_PET_FEED_AUDIO_ORGANIC: return "ORGANIC NOISE";
    case QR_PET_FEED_RADIO_SCAN:    return "2.4G RF WAVE";
    case QR_PET_FEED_SILENCE:       return "QUIET ROOM";
    default:                        return "SIGNAL";
    }
}

qr_pet_view_t qr_pet_view_next(qr_pet_view_t current)
{
    return (qr_pet_view_t)(((unsigned)current + 1u) % (unsigned)QR_PET_VIEW_COUNT);
}

qr_pet_view_t qr_pet_view_prev(qr_pet_view_t current)
{
    return (qr_pet_view_t)(((unsigned)current + (unsigned)QR_PET_VIEW_COUNT - 1u) %
                           (unsigned)QR_PET_VIEW_COUNT);
}
