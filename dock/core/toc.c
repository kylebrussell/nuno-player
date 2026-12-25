#include "toc.h"

#include <stdio.h>
#include <string.h>

#define LEADOUT_TRACK 0xAAu
#define PREGAP        150u    /* two seconds that addresses on a disc do not count */
#define SESSION_GAP   11400u  /* between the audio and a data session after it */

static uint32_t be32(const uint8_t *p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

bool Toc_Parse(Toc *toc, const uint8_t *answer, size_t size) {
    memset(toc, 0, sizeof(*toc));
    if (size < 4u) {
        return false;
    }
    size_t told = ((size_t)answer[0] << 8 | answer[1]) + 2u;
    size = told < size ? told : size;
    toc->first = answer[2];
    toc->last = answer[3];

    bool ended = false;
    for (size_t at = 4u; at + 8u <= size && !ended; at += 8u) {
        const uint8_t *entry = answer + at;
        uint32_t start = be32(entry + 4);
        if (entry[2] == LEADOUT_TRACK) {
            toc->leadout = start;
            ended = true;
        } else if (entry[2] != toc->first + toc->count || toc->count == TOC_MAX_TRACKS) {
            return false;
        } else {
            toc->track[toc->count++] = (TocTrack){
                .number = entry[2],
                .data = (entry[1] & 0x04u) != 0u,
                .pre_emphasis = (entry[1] & 0x05u) == 0x01u,
                .start = start,
            };
        }
    }
    return ended && toc->last == toc->first + toc->count - 1u && Toc_Measure(toc);
}

bool Toc_Measure(Toc *toc) {
    if (toc->count == 0u || toc->first == 0u || toc->first + toc->count - 1u > TOC_MAX_TRACKS) {
        return false;
    }
    toc->last = (uint8_t)(toc->first + toc->count - 1u);
    toc->audio_tracks = 0u;
    toc->audio_end = toc->audio_sectors = 0u;
    for (unsigned i = 0; i < toc->count; i++) {
        TocTrack *track = &toc->track[i];
        bool is_last = i + 1u == toc->count;
        uint32_t end = is_last ? toc->leadout : toc->track[i + 1u].start;
        if (end <= track->start) {
            return false;
        }
        if (track->data) {
            continue;
        }
        /* An audio track in front of a data track ends where its session does. Data
         * at the end of a music disc always has a session of its own. */
        if (!is_last && track[1].data && end - track->start > SESSION_GAP) {
            end -= SESSION_GAP;
        }
        track->sectors = end - track->start;
        toc->audio_end = end;
        toc->audio_sectors += track->sectors;
        toc->audio_tracks++;
    }
    return true;
}

static void spell(const uint8_t digest[20], char out[DISC_ID_LENGTH + 1u]) {
    static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._";
    size_t n = 0;
    for (unsigned i = 0; i < 20u; i += 3u) {
        uint32_t bits = (uint32_t)digest[i] << 16 | (uint32_t)digest[i + 1u] << 8 | (i + 2u < 20u ? digest[i + 2u] : 0u);
        out[n++] = alphabet[bits >> 18];
        out[n++] = alphabet[bits >> 12 & 63u];
        out[n++] = alphabet[bits >> 6 & 63u];
        out[n++] = i + 2u < 20u ? alphabet[bits & 63u] : '-';
    }
    out[n] = '\0';
}

void Toc_Identify(const Toc *toc, DiscIds *ids) {
    memset(ids, 0, sizeof(*ids));

    /* MusicBrainz leaves out a data session at the end of the disc. */
    unsigned count = toc->count;
    uint32_t end = toc->leadout;
    while (count > 1u && toc->track[count - 1u].data) {
        count--;
        end = toc->track[count].start - SESSION_GAP;
    }
    char text[4u + 100u * 8u + 1u];
    int n = snprintf(text, sizeof(text), "%02X%02X%08X", toc->first, toc->first + count - 1u, (unsigned)(end + PREGAP));
    for (unsigned number = 1; number <= TOC_MAX_TRACKS; number++) {
        bool there = number >= toc->first && number < toc->first + count;
        n += snprintf(text + n, sizeof(text) - (size_t)n, "%08X",
                      there ? (unsigned)(toc->track[number - toc->first].start + PREGAP) : 0u);
    }
    Sha1((const uint8_t *)text, (size_t)n, ids->sha1);
    spell(ids->sha1, ids->musicbrainz);

    uint32_t digits = 0;
    for (unsigned i = 0; i < toc->count; i++) {
        for (uint32_t s = (toc->track[i].start + PREGAP) / SECTORS_PER_SECOND; s > 0u; s /= 10u) {
            digits += s % 10u;
        }
    }
    uint32_t seconds = (toc->leadout + PREGAP) / SECTORS_PER_SECOND - (toc->track[0].start + PREGAP) / SECTORS_PER_SECOND;
    ids->freedb = digits % 255u << 24 | seconds << 8 | toc->count;

    for (unsigned i = 0; i < toc->count; i++) {
        const TocTrack *track = &toc->track[i];
        if (!track->data) {
            ids->accuraterip[0] += track->start;
            ids->accuraterip[1] += (track->start ? track->start : 1u) * track->number;
        }
    }
    ids->accuraterip[0] += toc->leadout;
    ids->accuraterip[1] += toc->leadout * (toc->audio_tracks + 1u);
}

/* --- SHA-1 ------------------------------------------------------------ */

static uint32_t rotate(uint32_t x, unsigned n) {
    return x << n | x >> (32u - n);
}

static void sha1_block(uint32_t state[5], const uint8_t block[64]) {
    uint32_t w[80];
    for (unsigned i = 0; i < 16u; i++) {
        w[i] = be32(block + 4u * i);
    }
    for (unsigned i = 16; i < 80u; i++) {
        w[i] = rotate(w[i - 3u] ^ w[i - 8u] ^ w[i - 14u] ^ w[i - 16u], 1);
    }
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3], e = state[4];
    for (unsigned i = 0; i < 80u; i++) {
        uint32_t f, k;
        if (i < 20u) {
            f = (b & c) | (~b & d), k = 0x5A827999u;
        } else if (i < 40u) {
            f = b ^ c ^ d, k = 0x6ED9EBA1u;
        } else if (i < 60u) {
            f = (b & c) | (b & d) | (c & d), k = 0x8F1BBCDCu;
        } else {
            f = b ^ c ^ d, k = 0xCA62C1D6u;
        }
        uint32_t next = rotate(a, 5) + f + e + k + w[i];
        e = d, d = c, c = rotate(b, 30), b = a, a = next;
    }
    state[0] += a, state[1] += b, state[2] += c, state[3] += d, state[4] += e;
}

void Sha1(const uint8_t *data, size_t size, uint8_t digest[20]) {
    uint32_t state[5] = { 0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u };
    size_t left = size;
    for (; left >= 64u; left -= 64u, data += 64) {
        sha1_block(state, data);
    }
    uint8_t tail[128] = {0};
    memcpy(tail, data, left);
    tail[left] = 0x80u;
    size_t total = left < 56u ? 64u : 128u;
    uint64_t bits = (uint64_t)size * 8u;
    for (unsigned i = 0; i < 8u; i++) {
        tail[total - 1u - i] = (uint8_t)(bits >> 8u * i);
    }
    for (size_t at = 0; at < total; at += 64u) {
        sha1_block(state, tail + at);
    }
    for (unsigned i = 0; i < 20u; i++) {
        digest[i] = (uint8_t)(state[i / 4u] >> (24u - 8u * (i % 4u)));
    }
}
