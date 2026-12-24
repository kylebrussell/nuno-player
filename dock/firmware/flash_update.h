#ifndef DOCK_FLASH_UPDATE_H
#define DOCK_FLASH_UPDATE_H

#include "files.h"

/* Call it first of all. New firmware that keeps crashing is replaced by the old. */
void FlashUpdate_CheckTrial(void);
/* And this once everything has run for a while. */
void FlashUpdate_Approve(void);

/* Installs what is on the card, if there is anything, and restarts into it. */
void FlashUpdate_Look(const DockFiles *files);

#endif /* DOCK_FLASH_UPDATE_H */
