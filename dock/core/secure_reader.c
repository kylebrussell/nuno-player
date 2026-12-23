#include "secure_reader.h"

#include <string.h>

#define SLOW_AFTER  4u    /* attempts at full speed */
#define SLOW_SPEED  8u
#define C2_MARGIN   32u   /* bytes */
#define HOPELESS    3u    /* attempts in a row in which nothing at all came back */
#define AWAY        4500u /* sectors, a minute of music: far more than a drive remembers */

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

    MmcResult result = Mmc_ReadAudio(reader->drive, (uint32_t)(first + before), end - before, reader->c2, reader->raw);
    for (uint32_t i = before; i < end; i++) {
        uint8_t *raw = reader->raw + (i - before) * size;
        if (result != MMC_OK) {
            raw = reader->raw;
            MmcResult single = result == MMC_GONE ? MMC_GONE
                : Mmc_ReadAudio(reader->drive, (uint32_t)(first + i), 1u, reader->c2, raw);
            /* A command the drive cannot perform is not a scratch. Probe has
             * already tried C2 and dropped it if the drive refused it. Don't
             * mistake "illegal mode for this track" on a data track for this. */
            const MmcDrive *drive = reader->drive;
            bool unsupported = drive->sense_key == 0x05u && (drive->sense_code == 0x20u || drive->sense_code == 0x24u);
            if (single == MMC_GONE || (single == MMC_REFUSED && (unsupported || drive->sense_code == 0x3Au))) {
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

/* Reads sectors as they were on the master, with the drive's offset taken out. */
static bool read_true(SecureReader *reader, uint32_t start, uint32_t count, uint8_t *out, SectorState *state) {
    static uint8_t pcm[READER_RAW_CHUNK * SECTOR_BYTES];
    SectorState head[READER_RAW_CHUNK], body[READER_RAW_CHUNK];
    int64_t sample = (int64_t)start * SECTOR_SAMPLES + reader->offset;
    int64_t first = sample >= 0 ? sample / SECTOR_SAMPLES : -((-sample + SECTOR_SAMPLES - 1) / SECTOR_SAMPLES);
    uint32_t skip = (uint32_t)(sample - first * SECTOR_SAMPLES) * 4u;

    if (!read_raw(reader, first, count + (skip ? 1u : 0u), skip, pcm, head, body)) {
        return false;
    }
    memcpy(out, pcm + skip, (size_t)count * SECTOR_BYTES);
    for (uint32_t i = 0; i < count; i++) {
        state[i] = skip && head[i + 1u] > body[i] ? head[i + 1u] : body[i];
    }
    return true;
}

void Reader_Probe(SecureReader *reader, uint32_t sector) {
    memset(reader->raw, 0, SECTOR_WITH_C2);
    reader->c2 = Mmc_ReadAudio(reader->drive, sector, 1u, true, reader->raw) == MMC_OK;
}

bool Reader_Survey(SecureReader *reader, uint32_t start, uint32_t sectors) {
    SectorState state[READER_CHUNK];
    if (sectors > READER_WINDOW) {
        return false;
    }
    for (uint32_t at = 0; at < sectors; at += READER_CHUNK) {
        uint32_t count = sectors - at < READER_CHUNK ? sectors - at : READER_CHUNK;
        if (!reader->going_on(reader->context, false) || !read_true(reader, start + at, count, reader->fresh, state)) {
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

/* Makes the drive forget what it just read, so that it has to look again. */
static bool look_away(SecureReader *reader, uint32_t sector) {
    static uint8_t ignored[READER_CHUNK * SECTOR_BYTES];
    SectorState state[READER_CHUNK];
    uint32_t away = sector >= AWAY ? sector - AWAY : sector + AWAY;
    if (away + READER_RAW_CHUNK >= reader->disc_end) {
        away = 0u;
    }
    return read_true(reader, away, READER_CHUNK, ignored, state);
}

void Reader_Track(SecureReader *reader, uint32_t start) {
    reader->track_start = start;
    reader->trouble = MMC_OK;
    reader->have_audio = false;
    memset(&reader->report, 0, sizeof(reader->report));
}

bool Reader_Begin(SecureReader *reader, uint32_t start) {
    return !reader->twice || look_away(reader, start); /* a short track could still be in its memory */
}

bool Reader_Next(SecureReader *reader, uint32_t start, uint32_t at, uint32_t count, uint8_t *out) {
    SectorState state[READER_CHUNK];
    bool open[READER_CHUNK];
    uint32_t unsettled = 0;

    if (!reader->going_on(reader->context, false) || !read_true(reader, start + at, count, out, state)) {
        return false;
    }
    for (uint32_t i = 0; i < count; i++) {
        uint32_t checksum = checksum_of(out + i * SECTOR_BYTES);
        uint32_t before = reader->twice ? reader->seen[at + i] : 0u;
        open[i] = state[i] != SECTOR_GOOD || (reader->twice && checksum != before);
        /* A large drive offset can put whole sectors beyond the disc. Those
         * zeros are expected, but they aren't evidence of a successful read. */
        int64_t sample = (int64_t)(start + at + i) * SECTOR_SAMPLES + reader->offset;
        if (state[i] != SECTOR_MISSING && sample + SECTOR_SAMPLES > 0 && sample < (int64_t)reader->disc_end * SECTOR_SAMPLES) {
            reader->have_audio = true;
        }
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
    unsigned nothing = 0u;
    for (unsigned attempt = 0; unsettled > 0u && attempt < reader->attempts && nothing < HOPELESS; attempt++) {
        if (attempt == SLOW_AFTER) {
            (void)Mmc_SetSpeed(reader->drive, SLOW_SPEED);
            slowed = true;
        }
        uint32_t first = 0, last = count - 1u;
        while (!open[first]) first++;
        while (!open[last]) last--;
        uint32_t span = last - first + 1u;
        if (!reader->going_on(reader->context, true) || !look_away(reader, start + at) ||
            !read_true(reader, start + at + first, span, reader->fresh, state)) {
            return false;
        }
        nothing++;
        for (uint32_t k = 0; k < span; k++) {
            uint32_t i = first + k;
            if (!open[i] || state[k] == SECTOR_MISSING) {
                continue;
            }
            reader->have_audio = true;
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
    if (slowed) {
        (void)Mmc_SetSpeed(reader->drive, 0u);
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
