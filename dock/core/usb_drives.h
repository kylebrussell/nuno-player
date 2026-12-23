#ifndef DOCK_USB_DRIVES_H
#define DOCK_USB_DRIVES_H

#include "bot.h"
#include "mmc.h"

#include "nuno/rip_status.h"

/* What the dock says to the two drives on its hub: the CD drive and the player. */

void CdDrive_Init(MmcDrive *drive, BotDevice *device);

#define CARD_SECTOR 512u

typedef struct {
    BotDevice *device;
    uint32_t sectors;
    bool ours;           /* it is a nuno, so it knows our extra command */
} CardDrive;

typedef enum { CARD_READY, CARD_WAIT, CARD_NOT_A_DRIVE, CARD_GONE } CardState;

/* Asks who it is, whether it has a card, and how big that is. */
CardState CardDrive_Open(CardDrive *drive, BotDevice *device);
bool CardDrive_Read(CardDrive *drive, uint32_t sector, uint32_t count, void *data);
bool CardDrive_Write(CardDrive *drive, uint32_t sector, uint32_t count, const void *data);
bool CardDrive_Flush(CardDrive *drive);
/* The player takes its card back. */
bool CardDrive_Eject(CardDrive *drive);
void CardDrive_Tell(CardDrive *drive, const RipStatus *status);

#endif /* DOCK_USB_DRIVES_H */
