#ifndef DOCK_FAT_FILES_H
#define DOCK_FAT_FILES_H

#include "files.h"
#include "usb_drives.h"

/* The player's card: a FAT32 or exFAT volume behind a CardDrive. One at a time. */

/* Only says which drive FatFs is to talk to. */
void FatFiles_Use(CardDrive *drive);
/* False if there is no such volume on it. */
bool FatFiles_Mount(CardDrive *drive, DockFiles *files);
/* Everything is on the card after this, unless it says false. */
bool FatFiles_Unmount(void);

#endif /* DOCK_FAT_FILES_H */
