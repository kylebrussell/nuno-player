#ifndef NUNO_SD_CARD_H
#define NUNO_SD_CARD_H

#include <stdbool.h>
#include <stdint.h>

/*
 * The microSD card. While it is mounted, fopen("0:/folder/song.mp3") and friends
 * read from it. FAT32 and exFAT cards work. The player itself never writes to the
 * card, so pulling it out then cannot corrupt it. Only a computer does, through
 * the sector functions below.
 */
bool SdCard_Present(void);
bool SdCard_IsMounted(void);
bool SdCard_Mount(void);

/* Close every file first. Ends sector access too, and cuts the card's power. */
void SdCard_Unmount(void);

/* Sector access, for USB: unmounts the card and keeps it from being mounted until
 * the next SdCard_Unmount(). Sectors are 512 bytes; buffers must be word-aligned. */
bool SdCard_OpenRaw(void);
uint32_t SdCard_SectorCount(void); /* 0 if there is no card */
bool SdCard_ReadRaw(void *buffer, uint32_t sector, uint32_t count);
/* Writes wait for the card to finish programming. Sync rechecks before eject. */
bool SdCard_WriteRaw(const void *buffer, uint32_t sector, uint32_t count);
bool SdCard_SyncRaw(void);

#endif /* NUNO_SD_CARD_H */
