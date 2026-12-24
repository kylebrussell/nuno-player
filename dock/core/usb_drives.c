#include "usb_drives.h"

#include <string.h>

#define QUICK_MS 5000u
#define WRITE_MS 30000u
#define RETRIES  3u

/* --- CD drive --------------------------------------------------------- */

static MmcResult cd_command(void *context, const uint8_t cdb[12], void *data, uint32_t size, bool to_drive, uint32_t timeout_ms) {
    uint32_t moved;
    BotResult result = BOT_CONFUSED; /* that is about the cable, not the disc: ask again */
    for (unsigned attempt = 0; attempt < RETRIES && result == BOT_CONFUSED; attempt++) {
        result = Bot_Command(context, cdb, 12u, data, size, to_drive, &moved, timeout_ms);
    }
    switch (result) {
        case BOT_OK:
            /* Audio must be complete. Other answers say how long they are. */
            return cdb[0] == 0xBEu && moved != size ? MMC_REFUSED : MMC_OK;
        case BOT_GONE:
            return MMC_GONE;
        default:
            return MMC_REFUSED;
    }
}

void CdDrive_Init(MmcDrive *drive, BotDevice *device) {
    memset(drive, 0, sizeof(*drive));
    drive->command = cd_command;
    drive->context = device;
}

/* --- The player's card ------------------------------------------------ */

static uint32_t be32(const uint8_t *p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

/* A failed command leaves sense data in the player. TinyUSB won't even ask
 * the card to sync while that key is set. Consume it before any retry. */
static BotResult card_command(BotDevice *device, const uint8_t *command, uint8_t length, void *data,
                              uint32_t size, bool write, uint32_t *moved, uint32_t timeout_ms) {
    static const uint8_t sense[6] = { 0x03u, 0, 0, 0, 18 };
    static _Alignas(4) uint8_t answer[20];
    BotResult result = Bot_Command(device, command, length, data, size, write, moved, timeout_ms);
    if (result == BOT_REFUSED && Bot_Command(device, sense, 6u, answer, 18u, false, NULL, QUICK_MS) == BOT_GONE) {
        return BOT_GONE;
    }
    return result;
}

CardState CardDrive_Open(CardDrive *drive, BotDevice *device) {
    static _Alignas(4) uint8_t answer[36];
    static const uint8_t inquiry[6] = { 0x12u, 0, 0, 0, sizeof(answer) };
    static const uint8_t ready[6] = { 0x00u }, capacity[10] = { 0x25u };
    uint32_t moved;

    memset(drive, 0, sizeof(*drive));
    drive->device = device;
    memset(answer, 0, sizeof(answer));
    BotResult result = card_command(device, inquiry, 6u, answer, sizeof(answer), false, &moved, QUICK_MS);
    if (result != BOT_OK) {
        return result == BOT_GONE ? CARD_GONE : CARD_WAIT;
    }
    if ((answer[0] & 0x1Fu) != 0u) {
        return CARD_NOT_A_DRIVE;
    }
    drive->ours = memcmp(answer + 8, "nuno    ", 8u) == 0;

    result = card_command(device, ready, 6u, NULL, 0u, false, NULL, QUICK_MS);
    if (result != BOT_OK) {
        return result == BOT_GONE ? CARD_GONE : CARD_WAIT;
    }
    result = card_command(device, capacity, 10u, answer, 8u, false, &moved, QUICK_MS);
    if (result != BOT_OK || moved != 8u) {
        return result == BOT_GONE ? CARD_GONE : CARD_WAIT;
    }
    if (be32(answer + 4) != CARD_SECTOR || be32(answer) == 0u) {
        return CARD_NOT_A_DRIVE;
    }
    drive->sectors = be32(answer) + 1u;
    return CARD_READY;
}

static bool transfer(CardDrive *drive, uint32_t sector, uint32_t count, uint8_t *data, bool write) {
    if (sector > drive->sectors || count > drive->sectors - sector) {
        return false;
    }
    while (count > 0u) {
        uint32_t part = count < BOT_MAX_TRANSFER / CARD_SECTOR ? count : BOT_MAX_TRANSFER / CARD_SECTOR;
        const uint8_t command[10] = {
            write ? 0x2Au : 0x28u, 0, (uint8_t)(sector >> 24), (uint8_t)(sector >> 16), (uint8_t)(sector >> 8), (uint8_t)sector,
            0, (uint8_t)(part >> 8), (uint8_t)part,
        };
        uint32_t moved = 0;
        bool done = false;
        for (unsigned attempt = 0; attempt < RETRIES && !done; attempt++) {
            BotResult result = card_command(drive->device, command, 10u, data, part * CARD_SECTOR, write, &moved, WRITE_MS);
            if (result == BOT_GONE) {
                return false;
            }
            done = result == BOT_OK && moved == part * CARD_SECTOR;
        }
        if (!done) {
            return false;
        }
        sector += part;
        count -= part;
        data += part * CARD_SECTOR;
    }
    return true;
}

bool CardDrive_Read(CardDrive *drive, uint32_t sector, uint32_t count, void *data) {
    return transfer(drive, sector, count, data, false);
}

bool CardDrive_Write(CardDrive *drive, uint32_t sector, uint32_t count, const void *data) {
    return transfer(drive, sector, count, (uint8_t *)(uintptr_t)data, true);
}

bool CardDrive_Flush(CardDrive *drive) {
    static const uint8_t command[10] = { 0x35u };
    BotResult result = BOT_REFUSED;
    for (unsigned attempt = 0; attempt < RETRIES && result != BOT_OK && result != BOT_GONE; attempt++) {
        result = card_command(drive->device, command, 10u, NULL, 0u, false, NULL, WRITE_MS);
    }
    return result == BOT_OK;
}

bool CardDrive_Eject(CardDrive *drive) {
    static const uint8_t command[6] = { 0x1Bu, 0, 0, 0, 0x02u };
    return card_command(drive->device, command, 6u, NULL, 0u, false, NULL, WRITE_MS) == BOT_OK;
}

void CardDrive_Tell(CardDrive *drive, const RipStatus *status) {
    static _Alignas(4) RipStatus message;
    static const uint8_t command[6] = { RIP_STATUS_COMMAND };
    if (!drive->ours) {
        return;
    }
    message = *status;
    if (card_command(drive->device, command, 6u, &message, sizeof(message), true, NULL, QUICK_MS) == BOT_REFUSED) {
        drive->ours = false; /* an older player that does not know it */
    }
}
