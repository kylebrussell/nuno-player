#ifndef DOCK_MMC_H
#define DOCK_MMC_H

#include "toc.h"

/* The few commands a CD drive needs to hear, over whatever carries them. */

typedef enum {
    MMC_OK = 0,
    MMC_REFUSED,   /* the drive answered with an error: see sense */
    MMC_GONE,      /* no answer at all */
} MmcResult;

typedef struct {
    /* Sends one command and moves `size` bytes to or from `data`. */
    MmcResult (*command)(void *context, const uint8_t cdb[12], void *data, uint32_t size, bool to_drive, uint32_t timeout_ms);
    void *context;
    uint8_t sense_key, sense_code, sense_qualifier; /* of the last refusal */
} MmcDrive;

typedef enum { DISC_READY, DISC_LOADING, DISC_NONE, DISC_TRAY_OPEN, DISC_UNREADABLE, DISC_DRIVE_GONE } DiscState;

typedef struct {
    bool is_cd_drive;
    char vendor[9], model[17], revision[5]; /* without the padding */
} DriveIdentity;

#define C2_BYTES (SECTOR_WITH_C2 - 2352u) /* one bit for each byte of the sector */
#define SECTOR_WITH_C2 2646u

MmcResult Mmc_Identify(MmcDrive *drive, DriveIdentity *identity);
DiscState Mmc_DiscState(MmcDrive *drive);
/* After DISC_NONE, ask specifically whether the tray is open. Optional:
 * some drives time out on this command even though they can read discs. */
DiscState Mmc_TrayState(MmcDrive *drive);
MmcResult Mmc_ReadToc(MmcDrive *drive, Toc *toc);
/* Returns the size of the CD-Text, 0 if there is none. */
uint32_t Mmc_ReadCdText(MmcDrive *drive, uint8_t *buffer, uint32_t room);
/* Audio sectors as they are. With `c2`, each is followed by its error flags. */
MmcResult Mmc_ReadAudio(MmcDrive *drive, uint32_t sector, uint32_t count, bool c2, uint8_t *out);
/* In multiples of playing speed; 0 = as fast as it goes. */
MmcResult Mmc_SetSpeed(MmcDrive *drive, unsigned speed);
MmcResult Mmc_OpenTray(MmcDrive *drive);
MmcResult Mmc_LockTray(MmcDrive *drive, bool locked);

#endif /* DOCK_MMC_H */
