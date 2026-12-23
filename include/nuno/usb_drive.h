#ifndef NUNO_USB_DRIVE_H
#define NUNO_USB_DRIVE_H

#include "nuno/rip_status.h"

#include <stdbool.h>
#include <stdint.h>

/*
 * The player as a USB drive. A task of its own answers the computer; the card is
 * handed over and taken back by the App task, following UsbShare.
 */

bool UsbDrive_Init(void);

/* Switches the USB port on and off. Harmless to repeat. */
void UsbDrive_SetCable(bool present);

bool UsbDrive_IsConfigured(void);
/* The computer ejected the drive since the cable was plugged in. */
bool UsbDrive_IsEjected(void);

/* Let the computer at the card, which must be open with SdCard_OpenRaw(). When
 * taking it away this waits for a transfer in progress. After a successful
 * eject, sharing stays off until the next connection. */
void UsbDrive_ShareCard(bool shared);

/* The disc dock tells what it is copying. True if there is something newer than
 * `seen`, which starts at 0 and is updated. RIP_STAGE_IDLE clears a previous
 * dock's status when the next USB host configures the drive. */
bool UsbDrive_GetRip(RipStatus *status, uint32_t *seen);

#endif /* NUNO_USB_DRIVE_H */
