#ifndef DOCK_UPDATE_H
#define DOCK_UPDATE_H

#include "files.h"

/*
 * New firmware for the dock, carried there on a player's card as /.nuno/dock.bin:
 * the image, then 16 bytes that dock/tools/pack_firmware.py adds. It goes into the
 * half of the flash that is not running, is read back, and only then switched to.
 */

#define UPDATE_PATH  "/.nuno/dock.bin"
#define UPDATE_MAGIC 0x314B444Eu /* "NDK1": this kind of board */
#define UPDATE_BLOCK 128u        /* the flash is written this many bytes at a time */

typedef struct {
    void *context;
    const uint8_t *running;   /* the half in use, as memory */
    const uint8_t *spare;     /* the other */
    uint32_t capacity;        /* of each */
    bool (*erase)(void *context, uint32_t size);
    bool (*write)(void *context, uint32_t offset, const void *block); /* UPDATE_BLOCK bytes, word aligned */
} UpdateFlash;

typedef enum {
    UPDATE_NONE,       /* no file */
    UPDATE_INSTALLED,  /* restart into the other half now */
    UPDATE_SAME,       /* it is running already */
    UPDATE_BAD_FILE,   /* damaged, or not for this dock; renamed so that it is not tried again */
    UPDATE_FAILED,     /* card or flash trouble: worth another try */
} UpdateResult;

UpdateResult Update_Install(const DockFiles *files, const UpdateFlash *flash);

#endif /* DOCK_UPDATE_H */
