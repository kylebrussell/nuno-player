#include "sim_drive.h"

#include <string.h>

static uint32_t mix(uint32_t a, uint32_t b) {
    uint32_t h = a * 0x9E3779B1u ^ b * 0x85EBCA77u;
    h = (h ^ h >> 15) * 0x2C1B3C6Du;
    h = (h ^ h >> 12) * 0x297A2D39u;
    return h ^ h >> 15;
}

static double chance(uint32_t a, uint32_t b) {
    return mix(a, b) / 4294967296.0;
}

static uint32_t be32(const uint8_t *p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static MmcResult refuse(SimDrive *drive, uint8_t key, uint8_t code, uint8_t qualifier) {
    drive->sense[0] = key, drive->sense[1] = code, drive->sense[2] = qualifier;
    return MMC_REFUSED;
}

static MmcResult read_toc(SimDrive *drive, uint8_t *data, uint32_t size) {
    uint8_t answer[4 + 8 * 101] = {0};
    unsigned at = 4;
    for (unsigned i = 0; i <= drive->tracks; i++, at += 8) {
        answer[at + 1] = (uint8_t)(0x10u | (drive->data[i] ? 4u : 0u) | (drive->pre_emphasis && !drive->data[i] ? 1u : 0u));
        answer[at + 2] = i == drive->tracks ? 0xAAu : (uint8_t)(i + 1);
        for (unsigned k = 0; k < 4; k++) answer[at + 4 + k] = (uint8_t)(drive->start[i] >> (24 - 8 * k));
    }
    answer[0] = (uint8_t)((at - 2) >> 8), answer[1] = (uint8_t)(at - 2);
    answer[2] = 1, answer[3] = (uint8_t)drive->tracks;
    memcpy(data, answer, size < at ? size : at);
    return MMC_OK;
}

/* One sector as this drive sees it, shifted by its offset. */
static void clean_sector(const SimDrive *drive, uint32_t sector, uint8_t *out) {
    int64_t from = ((int64_t)sector * 588 - drive->offset) * 4;
    int64_t end = (int64_t)drive->start[drive->tracks] * 2352;
    for (int64_t i = 0; i < 2352; i++) {
        out[i] = from + i >= 0 && from + i < end ? drive->pcm[from + i] : 0;
    }
}

static MmcResult read_cd(SimDrive *drive, const uint8_t *cdb, uint8_t *data, uint32_t size, uint32_t timeout_ms) {
    uint32_t sector = be32(cdb + 2), count = (uint32_t)cdb[6] << 16 | (uint32_t)cdb[7] << 8 | cdb[8];
    bool c2 = (cdb[9] & 0x06u) != 0;
    uint32_t each = c2 ? 2646u : 2352u;
    if (drive->refuse_audio) return refuse(drive, 5, 0x20, 0);
    if (c2 && !drive->has_c2) return refuse(drive, 5, 0x24, 0);
    if (sector + count > drive->start[drive->tracks]) return refuse(drive, 5, 0x21, 0);
    if (count * each != size) return refuse(drive, 5, 0x24, 0);

    uint32_t jump = sector > drive->position ? sector - drive->position : drive->position - sector;
    if (drive->memory == 0 || jump > drive->memory) drive->epoch++;
    drive->busy_us += jump > 100 ? 120000 : 0;
    uint32_t slow = 0;

    for (uint32_t i = 0; i < count; i++) {
        uint32_t at = sector + i;
        for (unsigned t = 0; t < drive->tracks; t++) {
            if (drive->data[t] && at >= drive->start[t] && at < drive->start[t + 1]) return refuse(drive, 5, 0x64, 0);
        }
        uint8_t *out = data + i * each;
        clean_sector(drive, at, out);
        if (c2) memset(out + 2352, 0, 294);
        for (unsigned s = 0; s < drive->scratches; s++) {
            const Scratch *scratch = &drive->scratch[s];
            if (at < scratch->first || at >= scratch->first + scratch->count) continue;
            slow += scratch->slow_ms;
            if (slow > timeout_ms && timeout_ms > 0) {
                drive->busy_us += timeout_ms * 1000ull;
                drive->timeouts++;
                drive->gone = true;
                return MMC_GONE;
            }
            drive->busy_us += scratch->slow_ms * 1000ull;
            if (scratch->unreadable) {
                drive->busy_us += 1000000;
                return refuse(drive, 3, 0x11, 0);
            }
            uint32_t luck = scratch->stuck ? 7u : drive->epoch;
            if (chance(at, luck) >= scratch->wrong) continue;
            uint32_t byte = mix(at, luck + 1000u) % 2300u;
            bool noticed = c2 && chance(at + 77u, luck) >= drive->c2_misses;
            for (unsigned k = byte; k < byte + 40u; k++) {
                out[k] ^= (uint8_t)(mix(at + k, luck) | 1u);
                if (noticed) out[2352 + k / 8] |= (uint8_t)(0x80u >> k % 8);
            }
        }
        drive->sectors_read++;
        if (drive->gone_after && drive->sectors_read >= drive->gone_after) {
            drive->gone = true;
            return MMC_GONE;
        }
    }
    /* A slim drive: 10x at the middle of the disc, 24x at the edge. */
    double speed = 10.0 + 14.0 * sector / 333000.0;
    if (drive->speed && drive->speed < speed) speed = drive->speed;
    drive->busy_us += (uint64_t)(count * 1e6 / 75.0 / speed);
    drive->position = sector + count;
    return MMC_OK;
}

static MmcResult command(void *context, const uint8_t cdb[12], void *data, uint32_t size, bool to_drive, uint32_t timeout_ms) {
    SimDrive *drive = context;
    (void)to_drive;
    if (drive->silent_on && cdb[0] == drive->silent_on) {
        drive->busy_us += timeout_ms * 1000ull;
        drive->timeouts++;
        drive->gone = true;
    }
    if (drive->gone) return MMC_GONE;
    switch (cdb[0]) {
        case 0x03: {
            uint8_t sense[18] = { 0x70, 0, drive->sense[0], 0, 0, 0, 0, 10 };
            sense[12] = drive->sense[1], sense[13] = drive->sense[2];
            memcpy(data, sense, size < 18 ? size : 18);
            return MMC_OK;
        }
        case 0x12: {
            uint8_t answer[36] = { 5, 0x80, 0, 0, 31 };
            memset(answer + 8, ' ', 28);
            memcpy(answer + 8, "HL-DT-ST", 8);
            memcpy(answer + 16, drive->model, strlen(drive->model));
            memcpy(answer + 32, "1.00", 4);
            memcpy(data, answer, size < 36 ? size : 36);
            return MMC_OK;
        }
        case 0x1B:
            if (cdb[4] == 2) {
                if (drive->locked) return refuse(drive, 5, 0x53, 2);
                drive->open = true;
            } else if (cdb[4] == 3) {
                drive->open = false;
            }
            return MMC_OK;
        case 0x4A: {
            if (drive->no_events) return refuse(drive, 5, 0x20, 0);
            bool there = !drive->open && !drive->empty && !drive->waking;
            uint8_t answer[8] = { 0, 6, 4, 0x10, 0, (uint8_t)((there ? 2 : 0) | (drive->open ? 1 : 0)) };
            memcpy(data, answer, size < 8 ? size : 8);
            return MMC_OK;
        }
        case 0x1E: drive->locked = cdb[4] & 1; return MMC_OK;
        case 0xBB: drive->speed = cdb[2] == 0xFF ? 0 : ((unsigned)cdb[2] << 8 | cdb[3]) * 10 / 1764; return MMC_OK;
        default: break;
    }
    if (drive->open) return refuse(drive, 2, 0x3A, drive->vague ? 0 : 2);
    if (drive->waking > 0) return --drive->waking % 2 ? refuse(drive, 2, 0x3A, 1) : refuse(drive, 2, 0x04, 1);
    if (drive->empty) return refuse(drive, 2, 0x3A, 1);
    switch (cdb[0]) {
        case 0x00: return MMC_OK;
        case 0x43:
            if ((cdb[2] & 15) == 0) return read_toc(drive, data, size);
            if ((cdb[2] & 15) == 5 && drive->cd_text) {
                memcpy(data, drive->cd_text, size < drive->cd_text_size ? size : drive->cd_text_size);
                return MMC_OK;
            }
            return refuse(drive, 5, 0x24, 0);
        case 0xBE: return read_cd(drive, cdb, data, size, timeout_ms);
        default: return refuse(drive, 5, 0x20, 0);
    }
}

void SimDrive_Init(SimDrive *drive) {
    memset(drive, 0, sizeof(*drive));
    drive->mmc.command = command;
    drive->mmc.context = drive;
    strcpy(drive->model, "DVDRAM GS40N");
    drive->offset = 6;
    drive->has_c2 = true;
    drive->memory = 900;
}

static void put_pack(uint8_t *out, uint32_t *size, uint8_t type, uint8_t track, uint8_t number, const uint8_t text[12]) {
    uint8_t *pack = out + *size;
    pack[0] = type, pack[1] = track, pack[2] = number, pack[3] = 0;
    memcpy(pack + 4, text, 12);
    uint16_t crc = 0;
    for (unsigned i = 0; i < 16; i++) {
        crc ^= (uint16_t)(pack[i] << 8);
        for (unsigned b = 0; b < 8; b++) crc = (uint16_t)(crc << 1 ^ (crc & 0x8000 ? 0x1021 : 0));
    }
    crc = (uint16_t)~crc;
    pack[16] = (uint8_t)(crc >> 8), pack[17] = (uint8_t)crc;
    *size += 18;
}

uint32_t SimDrive_MakeCdText(uint8_t *out, uint32_t room, const char *title, const char *artist,
                             const char *const *track_titles, const char *const *track_artists, unsigned tracks) {
    uint32_t size = 4;
    uint8_t number = 0;
    for (uint8_t type = 0x80; type <= 0x81; type++) {
        const char *const *names = type == 0x80 ? track_titles : track_artists;
        uint8_t text[12] = {0};
        unsigned held = 0, first = 0;
        for (unsigned t = 0; t <= tracks; t++) {
            const char *name = t == 0 ? (type == 0x80 ? title : artist) : names ? names[t - 1] : "";
            for (size_t i = 0; i <= strlen(name); i++) {
                if (held == 0) first = t;
                text[held++] = (uint8_t)name[i];
                if (held == 12) {
                    if (size + 18 > room) return 0;
                    put_pack(out, &size, type, (uint8_t)first, number++, text);
                    memset(text, 0, 12);
                    held = 0;
                }
            }
        }
        if (held > 0 && size + 18 <= room) put_pack(out, &size, type, (uint8_t)first, number++, text);
    }
    out[0] = (uint8_t)((size - 2) >> 8), out[1] = (uint8_t)(size - 2), out[2] = 1, out[3] = 1;
    return size;
}
