#include "secure_reader.h"

#include <string.h>

#define SLOW_AFTER  4u    /* attempts at full speed */
#define SLOW_SPEED  8u
#define C2_MARGIN   32u   /* bytes */
#define HOPELESS    3u    /* attempts in a row in which nothing at all came back */
#define AWAY        4500u /* sectors, a minute of music: far more than a drive remembers */
#define AWAY_PLACES 3u    /* on each side */
#define BARREN      (2u * READER_CHUNK) /* sectors in a row without anything before it stops trying each one */
#define LOOKS       16u   /* places to look at */

typedef enum { SECTOR_GOOD, SECTOR_UNSURE, SECTOR_MISSING } SectorState;

/* 0 means "no reading to compare with". */
static uint32_t checksum_of(const uint8_t *pcm) {
    uint32_t crc = Crc32(0u, pcm, SECTOR_BYTES);
    return crc ? crc : 1u;
}

/* Is the drive unsure of any of these bytes? It has one bit for each, highest first. */
static bool flagged(const uint8_t *c2, uint32_t from, uint32_t to) {
    for (uint32_t byte = from; byte < to;) {
        if (byte % 8u == 0u && byte + 8u <= to && c2[byte / 8u] == 0u) {
            byte += 8u;
        } else if (c2[byte / 8u] & (0x80u >> byte % 8u)) {
            return true;
        } else {
            byte++;
        }
    }
    return false;
}

/* No answer in time, or none at all. `skipped` sectors from `at` on are not asked for again. */
static bool fell_silent(SecureReader *reader, uint32_t track, uint32_t at, uint32_t skipped) {
    ReaderSilences *silences = reader->silences;
    if (silences && silences->count < READER_SILENCES) {
        silences->silence[silences->count].track = track;
        silences->silence[silences->count].at = at;
        silences->silence[silences->count++].skipped = skipped;
    }
    reader->trouble = MMC_GONE;
    return false;
}

static bool silent_at(const SecureReader *reader, uint32_t sector) {
    for (unsigned i = 0; reader->silences && i < reader->silences->count; i++) {
        if (sector - reader->silences->silence[i].at < reader->silences->silence[i].skipped) {
            return true;
        }
    }
    return false;
}

static bool set_speed(SecureReader *reader, unsigned speed) {
    return Mmc_SetSpeed(reader->drive, speed) != MMC_GONE || fell_silent(reader, reader->track_start, reader->track_start, 0u);
}

/* Has the drive fallen silent within this many sectors of here? */
static bool silent_near(const SecureReader *reader, uint32_t sector, uint32_t distance) {
    for (unsigned i = 0; reader->silences && i < reader->silences->count; i++) {
        uint32_t at = reader->silences->silence[i].at;
        if ((at > sector ? at - sector : sector - at) < distance) {
            return true;
        }
    }
    return false;
}

/* Reads raw sectors, one by one if the drive will not do them together. The first
 * `skip` bytes of each belong to the true sector before, the rest to its own. */
static bool read_raw(SecureReader *reader, int64_t first, uint32_t count, uint32_t skip, uint8_t *pcm,
                     SectorState *head, SectorState *body) {
    uint32_t size = reader->c2 ? SECTOR_WITH_C2 : SECTOR_BYTES;
    uint32_t before = first < 0 ? (uint32_t)-first : 0u;
    before = before < count ? before : count;
    uint32_t end = first + count > reader->disc_end ? (uint32_t)(reader->disc_end > first ? reader->disc_end - first : 0) : count;

    /* The few samples beyond the edges of the disc count as silence. */
    memset(pcm, 0, (size_t)count * SECTOR_BYTES);
    for (uint32_t i = 0; i < count; i++) {
        head[i] = body[i] = SECTOR_GOOD;
    }
    if (before >= end) {
        return true;
    }

    bool together = !reader->singly && end - before > 1u;
    for (uint32_t i = before; i < end && together; i++) {
        together = !silent_at(reader, (uint32_t)(first + i));
    }
    MmcResult result = !together ? MMC_REFUSED
        : Mmc_ReadAudio(reader->drive, (uint32_t)(first + before), end - before, reader->c2, reader->raw);
    if (result == MMC_GONE) {
        /* Any of them could have done it, so nothing is given up yet. */
        return fell_silent(reader, reader->track_start, (uint32_t)(first + before), 0u);
    }
    for (uint32_t i = before; i < end; i++) {
        uint8_t *raw = reader->raw + (i - before) * size;
        if (result != MMC_OK) {
            raw = reader->raw;
            if (silent_at(reader, (uint32_t)(first + i))) {
                head[i] = body[i] = SECTOR_MISSING;
                continue;
            }
            MmcResult single = Mmc_ReadAudio(reader->drive, (uint32_t)(first + i), 1u, reader->c2, raw);
            if (single == MMC_GONE) {
                return fell_silent(reader, reader->track_start, (uint32_t)(first + i), READER_CHUNK);
            }
            /* A command the drive cannot perform is not a scratch. Probe has
             * already tried C2 and dropped it if the drive refused it. Don't
             * mistake "illegal mode for this track" on a data track for this. */
            const MmcDrive *drive = reader->drive;
            bool unsupported = drive->sense_key == 0x05u && (drive->sense_code == 0x20u || drive->sense_code == 0x24u);
            if (single == MMC_REFUSED && (unsupported || drive->sense_code == 0x3Au)) {
                reader->trouble = single;
                return false;
            }
            if (single != MMC_OK) {
                head[i] = body[i] = SECTOR_MISSING;
                continue;
            }
        }
        memcpy(pcm + i * SECTOR_BYTES, raw, SECTOR_BYTES);
        if (reader->c2) {
            /* Some drives are a few bytes out with these, so a flag near the border
             * counts for both sides. */
            uint32_t up_to = skip + C2_MARGIN < SECTOR_BYTES ? skip + C2_MARGIN : SECTOR_BYTES;
            uint32_t from = skip > C2_MARGIN ? skip - C2_MARGIN : 0u;
            head[i] = skip && flagged(raw + SECTOR_BYTES, 0u, up_to) ? SECTOR_UNSURE : SECTOR_GOOD;
            body[i] = flagged(raw + SECTOR_BYTES, from, SECTOR_BYTES) ? SECTOR_UNSURE : SECTOR_GOOD;
        }
    }
    return true;
}

/* Where the drive has the start of a true sector: so many bytes into the raw sector returned. */
static int64_t raw_place(const SecureReader *reader, uint32_t sector, uint32_t *skip) {
    int64_t sample = (int64_t)sector * SECTOR_SAMPLES + reader->offset;
    int64_t first = sample >= 0 ? sample / SECTOR_SAMPLES : -((-sample + SECTOR_SAMPLES - 1) / SECTOR_SAMPLES);
    *skip = (uint32_t)(sample - first * SECTOR_SAMPLES) * 4u;
    return first;
}

/* A large drive offset can put whole sectors beyond the disc. Their padding
 * is expected, but tells us nothing about whether the track can be read. */
static bool has_audio(const SecureReader *reader, uint32_t sector, SectorState state) {
    int64_t sample = (int64_t)sector * SECTOR_SAMPLES + reader->offset;
    return state != SECTOR_MISSING && sample + SECTOR_SAMPLES > 0 && sample < (int64_t)reader->disc_end * SECTOR_SAMPLES;
}

/* Reads sectors as they were on the master, with the drive's offset taken out. */
static bool read_true(SecureReader *reader, uint32_t start, uint32_t count, uint8_t *out, SectorState *state) {
    static uint8_t pcm[READER_RAW_CHUNK * SECTOR_BYTES];
    SectorState head[READER_RAW_CHUNK], body[READER_RAW_CHUNK];
    uint32_t skip;
    int64_t first = raw_place(reader, start, &skip);

    if (!read_raw(reader, first, count + (skip ? 1u : 0u), skip, pcm, head, body)) {
        return false;
    }
    memcpy(out, pcm + skip, (size_t)count * SECTOR_BYTES);
    for (uint32_t i = 0; i < count; i++) {
        state[i] = skip && head[i + 1u] > body[i] ? head[i + 1u] : body[i];
        reader->alive = reader->alive || has_audio(reader, start + i, state[i]);
    }
    return true;
}

void Reader_Track(SecureReader *reader, uint32_t start, uint32_t sectors) {
    unsigned silences = 0;
    for (unsigned i = 0; reader->silences && i < reader->silences->count; i++) {
        silences += reader->silences->silence[i].track == start;
    }
    reader->track_start = start;
    reader->track_sectors = sectors;
    reader->trouble = MMC_OK;
    reader->have_audio = reader->alive = false;
    reader->barren = 0u;
    reader->singly = silences > 0u;
    reader->dead = silences >= READER_PATIENCE;
    memset(&reader->report, 0, sizeof(reader->report));
}

bool Reader_Probe(SecureReader *reader) {
    reader->c2 = false;
    if (silent_at(reader, reader->track_start)) {
        return false;
    }
    memset(reader->raw, 0, SECTOR_WITH_C2);
    MmcResult result = Mmc_ReadAudio(reader->drive, reader->track_start, 1u, true, reader->raw);
    if (result == MMC_GONE) {
        return fell_silent(reader, reader->track_start, reader->track_start, READER_CHUNK);
    }
    reader->c2 = result == MMC_OK;
    /* 3, 4 and 11: an unreadable place, a hardware error, a command it broke off. */
    uint8_t key = reader->drive->sense_key;
    return result == MMC_OK || (key != 0x03u && key != 0x04u && key != 0x0Bu);
}

/* The next sectors in order. A drive can spend seconds on each one that it can't read, so
 * once there were many it is only asked for the last of these, until there is something again. */
static bool read_on(SecureReader *reader, uint32_t start, uint32_t count, uint8_t *out, SectorState *state) {
    if (reader->barren >= BARREN) {
        uint32_t skip;
        SectorState head, body;
        int64_t first = raw_place(reader, start + count - 1u, &skip);
        if (!read_raw(reader, first, 1u, skip, out, &head, &body)) {
            return false;
        }
        if (body == SECTOR_MISSING) {
            memset(out, 0, (size_t)count * SECTOR_BYTES);
            for (uint32_t i = 0; i < count; i++) {
                state[i] = SECTOR_MISSING;
            }
            reader->barren += count;
            return true;
        }
    }
    if (!read_true(reader, start, count, out, state)) {
        return false;
    }
    for (uint32_t i = 0; i < count; i++) {
        reader->barren = state[i] == SECTOR_MISSING ? reader->barren + 1u : 0u;
    }
    return true;
}

/* Trying everything on a track that is all damage would take the drive hours. When its
 * start gives nothing at all, look at places all over it before going on. */
static bool worth_it(SecureReader *reader) {
    static uint8_t ignored[SECTOR_BYTES];
    if (reader->alive || reader->barren < BARREN) {
        return true;
    }
    for (uint32_t look = 0; look < LOOKS && !reader->alive; look++) {
        SectorState there;
        uint32_t sector = reader->track_start + (uint32_t)((uint64_t)reader->track_sectors * (2u * look + 1u) / (2u * LOOKS));
        if (!reader->going_on(reader->context, true) || !read_true(reader, sector, 1u, ignored, &there)) {
            return false;
        }
    }
    reader->dead = !reader->alive;
    return reader->alive;
}

bool Reader_Survey(SecureReader *reader, uint32_t start, uint32_t sectors) {
    SectorState state[READER_CHUNK];
    if (sectors > READER_WINDOW) {
        return false;
    }
    for (uint32_t at = 0; at < sectors; at += READER_CHUNK) {
        uint32_t count = sectors - at < READER_CHUNK ? sectors - at : READER_CHUNK;
        if (!reader->going_on(reader->context, false) || !read_on(reader, start + at, count, reader->fresh, state) ||
            !worth_it(reader)) {
            return false;
        }
        for (uint32_t i = 0; i < count; i++) {
            reader->seen[at + i] = state[i] == SECTOR_GOOD ? checksum_of(reader->fresh + i * SECTOR_BYTES) : 0u;
        }
    }
    return true;
}

/* Counts one more reading of sector `i`. An unsure one is kept, but has no vote. */
static void count_vote(SecureReader *reader, uint32_t i, uint32_t checksum, const uint8_t *pcm, bool sure) {
    unsigned slot = 0;
    while (slot < READER_CANDIDATES && reader->vote[i].checksum[slot] != checksum && reader->vote[i].checksum[slot] != 0u) {
        slot++;
    }
    if (slot == READER_CANDIDATES) { /* full: give up on the least likely one */
        slot = 0;
        for (unsigned k = 1; k < READER_CANDIDATES; k++) {
            if (reader->vote[i].votes[k] <= reader->vote[i].votes[slot]) {
                slot = k;
            }
        }
        reader->vote[i].votes[slot] = 0u;
        reader->vote[i].have[slot] = false;
    }
    reader->vote[i].checksum[slot] = checksum;
    if (pcm && !reader->vote[i].have[slot]) {
        memcpy(reader->vote[i].pcm[slot], pcm, SECTOR_BYTES);
        reader->vote[i].have[slot] = true;
    }
    if (sure) {
        reader->vote[i].votes[slot]++;
    }
}

/* The likeliest reading that there is a copy of, or -1. */
static int leader(const SecureReader *reader, uint32_t i, unsigned *votes) {
    int best = -1;
    *votes = 0u;
    for (unsigned slot = 0; slot < READER_CANDIDATES; slot++) {
        if (reader->vote[i].have[slot] && (best < 0 || reader->vote[i].votes[slot] > *votes)) {
            best = (int)slot;
            *votes = reader->vote[i].votes[slot];
        }
    }
    return best;
}

static void note_doubt(ReaderReport *report, uint32_t sector) {
    report->doubtful++;
    if (report->spots > 0u && report->spots <= READER_SPOTS &&
        report->spot[report->spots - 1u].first + report->spot[report->spots - 1u].count == sector) {
        report->spot[report->spots - 1u].count++;
        return;
    }
    if (report->spots < READER_SPOTS) {
        report->spot[report->spots].first = sector;
        report->spot[report->spots].count = 1u;
    }
    report->spots++; /* may go past the ones there is room for */
}

/* Try one, two or three minutes before or after. On a short disc try
 * the farther end first, then the other end, then a little way in. */
static uint32_t somewhere_else(const SecureReader *reader, uint32_t sector, unsigned place) {
    const uint32_t last = reader->disc_end > READER_RAW_CHUNK + 1u ? reader->disc_end - READER_RAW_CHUNK - 1u : 0u;
    uint32_t away, gap = AWAY / 2u;
    if (place < 2u * AWAY_PLACES) {
        uint32_t distance = AWAY * (place / 2u + 1u);
        bool after = place % 2u != 0u;
        if (after ? (sector > last || distance > last - sector) : sector < distance) {
            return UINT32_MAX;
        }
        away = after ? sector + distance : sector - distance;
    } else {
        /* Half a minute can cover a whole short disc. Reduce that margin,
         * but never let a seek overlap a request that timed out. */
        if (gap > last / 16u) {
            gap = last / 16u;
        }
        if (gap < READER_RAW_CHUNK) {
            gap = READER_RAW_CHUNK;
        }
        uint32_t inset = (place / 2u - AWAY_PLACES) * gap;
        if (inset > last / 2u) {
            return UINT32_MAX;
        }
        bool right = (sector <= last / 2u) == (place % 2u == 0u);
        away = right ? last - inset : inset;
        uint32_t distance = sector > away ? sector - away : away - sector;
        if (distance < AWAY / 2u && distance < last / 3u) {
            return UINT32_MAX;
        }
    }
    return silent_near(reader, away, gap) ? UINT32_MAX : away;
}

/* Makes the drive forget what it just read, so that it has to look again. What is wrong
 * with the place that it goes to instead is not this track's fault. */
static bool look_away(SecureReader *reader, uint32_t sector) {
    static uint8_t ignored[READER_CHUNK * SECTOR_BYTES];
    const unsigned places = 2u * AWAY_PLACES + 6u; /* three more choices at each end */
    const unsigned first = reader->away;
    for (unsigned i = 0; i < places; i++) {
        unsigned place = (first + i) % places;
        uint32_t away = somewhere_else(reader, sector, place);
        if (away == UINT32_MAX) {
            continue;
        }
        MmcResult result = Mmc_ReadAudio(reader->drive, away, READER_CHUNK, false, ignored);
        if (result == MMC_GONE) {
            return fell_silent(reader, READER_NO_TRACK, away, 0u);
        }
        if (result == MMC_OK) {
            reader->cached = false;
            return true;
        }
        reader->away = (place + 1u) % places;
    }
    return false; /* no seek succeeded, so the next read may come from memory */
}

bool Reader_Begin(SecureReader *reader, uint32_t start) {
    reader->barren = 0u;
    reader->cached = reader->twice && !look_away(reader, start);
    return reader->trouble != MMC_GONE;
}

bool Reader_Next(SecureReader *reader, uint32_t start, uint32_t at, uint32_t count, uint8_t *out) {
    SectorState state[READER_CHUNK];
    bool open[READER_CHUNK];
    uint32_t unsettled = 0;

    if (!reader->going_on(reader->context, false) || !read_on(reader, start + at, count, out, state) ||
        !worth_it(reader)) {
        return false;
    }
    for (uint32_t i = 0; i < count; i++) {
        uint32_t checksum = checksum_of(out + i * SECTOR_BYTES);
        uint32_t before = reader->twice && !reader->cached ? reader->seen[at + i] : 0u;
        open[i] = state[i] != SECTOR_GOOD || (reader->twice && checksum != before);
        reader->have_audio = reader->have_audio || has_audio(reader, start + at + i, state[i]);
        if (!open[i]) {
            continue;
        }
        unsettled++;
        reader->report.reread++;
        memset(reader->vote[i].checksum, 0, sizeof(reader->vote[i].checksum));
        memset(reader->vote[i].votes, 0, sizeof(reader->vote[i].votes));
        memset(reader->vote[i].have, 0, sizeof(reader->vote[i].have));
        if (before) {
            count_vote(reader, i, before, NULL, true);
        }
        if (state[i] != SECTOR_MISSING) {
            count_vote(reader, i, checksum, out + i * SECTOR_BYTES, state[i] == SECTOR_GOOD);
        }
    }

    bool slowed = false;
    unsigned nothing = reader->barren > BARREN ? HOPELESS : 0u; /* more of the same */
    for (unsigned attempt = 0; unsettled > 0u && attempt < reader->attempts && nothing < HOPELESS; attempt++) {
        if (attempt == SLOW_AFTER) {
            if (!set_speed(reader, SLOW_SPEED)) {
                return false;
            }
            slowed = true;
        }
        uint32_t first = 0, last = count - 1u;
        while (!open[first]) first++;
        while (!open[last]) last--;
        uint32_t span = last - first + 1u;
        if (!reader->going_on(reader->context, true)) {
            return false;
        }
        if (!look_away(reader, start + at)) {
            if (reader->trouble == MMC_GONE) {
                return false;
            }
            break; /* another copy from memory would not be an independent vote */
        }
        if (!read_true(reader, start + at + first, span, reader->fresh, state)) {
            return false;
        }
        nothing++;
        for (uint32_t k = 0; k < span; k++) {
            uint32_t i = first + k;
            if (!open[i] || state[k] == SECTOR_MISSING) {
                continue;
            }
            reader->have_audio = reader->have_audio || has_audio(reader, start + at + i, state[k]);
            nothing = 0u;
            const uint8_t *pcm = reader->fresh + k * SECTOR_BYTES;
            count_vote(reader, i, checksum_of(pcm), pcm, state[k] == SECTOR_GOOD);
            unsigned votes;
            int best = leader(reader, i, &votes);
            if (best >= 0 && votes >= reader->agree) {
                memcpy(out + i * SECTOR_BYTES, reader->vote[i].pcm[best], SECTOR_BYTES);
                open[i] = false;
                unsettled--;
            }
        }
    }
    if (slowed && !set_speed(reader, 0u)) {
        return false;
    }

    for (uint32_t i = 0; i < count && unsettled > 0u; i++) {
        if (!open[i]) {
            continue;
        }
        unsigned votes;
        int best = leader(reader, i, &votes);
        if (best >= 0) {
            memcpy(out + i * SECTOR_BYTES, reader->vote[i].pcm[best], SECTOR_BYTES);
        } else {
            memset(out + i * SECTOR_BYTES, 0, SECTOR_BYTES);
            reader->report.lost++;
        }
        note_doubt(&reader->report, start + at + i - reader->track_start);
    }
    return true;
}
