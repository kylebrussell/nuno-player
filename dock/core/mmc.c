#include "mmc.h"

#include <string.h>

#define QUICK_MS 5000u
#define READ_MS  30000u /* a drive can fight with a scratch for a long time */

static MmcResult send(MmcDrive *drive, const uint8_t cdb[12], void *data, uint32_t size, bool to_drive, uint32_t timeout_ms) {
    drive->sense_key = drive->sense_code = drive->sense_qualifier = 0u;
    MmcResult result = drive->command(drive->context, cdb, data, size, to_drive, timeout_ms);
    if (result == MMC_REFUSED) {
        uint8_t sense[18] = {0};
        const uint8_t request[12] = { 0x03u, 0, 0, 0, sizeof(sense) };
        if (drive->command(drive->context, request, sense, sizeof(sense), false, QUICK_MS) == MMC_OK) {
            drive->sense_key = sense[2] & 0x0Fu;
            drive->sense_code = sense[12];
            drive->sense_qualifier = sense[13];
        }
    }
    return result;
}

static void copy_padded(char *out, const uint8_t *in, size_t size) {
    while (size > 0u && (in[size - 1u] == ' ' || in[size - 1u] == '\0')) {
        size--;
    }
    for (size_t i = 0; i < size; i++) {
        out[i] = in[i] >= 0x20u && in[i] < 0x7Fu ? (char)in[i] : '?';
    }
    out[size] = '\0';
}

MmcResult Mmc_Identify(MmcDrive *drive, DriveIdentity *identity) {
    uint8_t answer[36] = {0};
    const uint8_t cdb[12] = { 0x12u, 0, 0, 0, sizeof(answer) };
    memset(identity, 0, sizeof(*identity));
    MmcResult result = send(drive, cdb, answer, sizeof(answer), false, QUICK_MS);
    if (result == MMC_OK) {
        identity->is_cd_drive = (answer[0] & 0x1Fu) == 5u;
        copy_padded(identity->vendor, answer + 8, 8);
        copy_padded(identity->model, answer + 16, 16);
        copy_padded(identity->revision, answer + 32, 4);
    }
    return result;
}

/* Not every drive tells an open tray from an empty one when it refuses a command, but
 * all are supposed to answer this. Older ones may refuse it. */
static DiscState tray_or_empty(MmcDrive *drive) {
    uint8_t answer[8] = {0};
    const uint8_t cdb[12] = { 0x4Au, 0x01u /* at once */, 0, 0, 0x10u /* about the disc */, 0, 0, 0, sizeof(answer) };
    MmcResult result = send(drive, cdb, answer, sizeof(answer), false, QUICK_MS);
    if (result == MMC_GONE) {
        return DISC_DRIVE_GONE;
    }
    bool valid = result == MMC_OK && ((uint32_t)answer[0] << 8 | answer[1]) >= 4u && (answer[2] & 0x87u) == 0x04u;
    return valid && (answer[5] & 0x01u) ? DISC_TRAY_OPEN : DISC_NONE;
}

DiscState Mmc_DiscState(MmcDrive *drive) {
    const uint8_t cdb[12] = { 0x00u };
    MmcResult result = send(drive, cdb, NULL, 0u, false, QUICK_MS);
    if (result != MMC_REFUSED) {
        return result == MMC_OK ? DISC_READY : DISC_DRIVE_GONE;
    }
    if (drive->sense_code == 0x3Au) {
        return drive->sense_qualifier == 0x02u ? DISC_TRAY_OPEN : tray_or_empty(drive);
    }
    if (drive->sense_key == 0x06u || drive->sense_code == 0x04u) {
        return DISC_LOADING; /* just changed, or still spinning up */
    }
    return DISC_UNREADABLE;
}

MmcResult Mmc_ReadToc(MmcDrive *drive, Toc *toc) {
    uint8_t answer[4u + 8u * (TOC_MAX_TRACKS + 1u)] = {0};
    const uint8_t cdb[12] = { 0x43u, 0, 0, 0, 0, 0, 0, sizeof(answer) >> 8, sizeof(answer) & 0xFFu };
    MmcResult result = send(drive, cdb, answer, sizeof(answer), false, READ_MS);
    if (result == MMC_OK && !Toc_Parse(toc, answer, sizeof(answer))) {
        return MMC_REFUSED;
    }
    return result;
}

uint32_t Mmc_ReadCdText(MmcDrive *drive, uint8_t *buffer, uint32_t room) {
    uint8_t cdb[12] = { 0x43u, 0, 0x05u, 0, 0, 0, 0, 0, 4 };
    uint8_t head[4] = {0};
    /* Drives without CD-Text refuse this, and so do some with it when asked for too much. */
    if (send(drive, cdb, head, sizeof(head), false, QUICK_MS) != MMC_OK) {
        return 0u;
    }
    uint32_t size = ((uint32_t)head[0] << 8 | head[1]) + 2u;
    if (size <= 4u) {
        return 0u;
    }
    size = size < room ? size : room;
    cdb[7] = (uint8_t)(size >> 8);
    cdb[8] = (uint8_t)size;
    memset(buffer, 0, size);
    return send(drive, cdb, buffer, size, false, READ_MS) == MMC_OK ? size : 0u;
}

MmcResult Mmc_ReadAudio(MmcDrive *drive, uint32_t sector, uint32_t count, bool c2, uint8_t *out) {
    const uint8_t cdb[12] = {
        0xBEu, 0x04u /* only audio */,
        (uint8_t)(sector >> 24), (uint8_t)(sector >> 16), (uint8_t)(sector >> 8), (uint8_t)sector,
        (uint8_t)(count >> 16), (uint8_t)(count >> 8), (uint8_t)count,
        c2 ? 0x12u : 0x10u,
    };
    return send(drive, cdb, out, count * (c2 ? SECTOR_WITH_C2 : 2352u), false, READ_MS);
}

MmcResult Mmc_SetSpeed(MmcDrive *drive, unsigned speed) {
    unsigned rate = speed ? speed * 1764u / 10u : 0xFFFFu; /* kB/s */
    const uint8_t cdb[12] = { 0xBBu, 0, (uint8_t)(rate >> 8), (uint8_t)rate, 0xFFu, 0xFFu };
    return send(drive, cdb, NULL, 0u, false, QUICK_MS);
}

MmcResult Mmc_OpenTray(MmcDrive *drive) {
    const uint8_t cdb[12] = { 0x1Bu, 0, 0, 0, 0x02u };
    return send(drive, cdb, NULL, 0u, false, READ_MS);
}

MmcResult Mmc_LockTray(MmcDrive *drive, bool locked) {
    const uint8_t cdb[12] = { 0x1Eu, 0, 0, 0, locked ? 1u : 0u };
    return send(drive, cdb, NULL, 0u, false, QUICK_MS);
}
