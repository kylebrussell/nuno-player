#ifndef DOCK_POSIX_FILES_H
#define DOCK_POSIX_FILES_H

#include "files.h"

/* A folder of the computer in place of the player's card. */
typedef struct {
    char root[1024];
    uint64_t free_bytes;     /* what to claim; 0 = plenty */
    uint32_t writes_left;    /* fail after this many writes; 0 = never */
    bool broken;             /* every write fails from now on */
} PosixCard;

DockFiles PosixFiles(PosixCard *card);

#endif /* DOCK_POSIX_FILES_H */
