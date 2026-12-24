#ifndef DOCK_USB_PORTS_H
#define DOCK_USB_PORTS_H

#include "usb_drives.h"

/* The hub's two ports, each with a drive on it or not. */

bool UsbPorts_Start(void);
/* The CD drive, or NULL while there is none. */
MmcDrive *UsbPorts_CdDrive(void);
/* The player's card, or NULL while it is not (or not yet) there. */
CardDrive *UsbPorts_Card(void);
/* Starts the hub, and with it everything on it, from the beginning. */
void UsbPorts_Restart(void);

#endif /* DOCK_USB_PORTS_H */
