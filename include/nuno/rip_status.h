#ifndef NUNO_RIP_STATUS_H
#define NUNO_RIP_STATUS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * What the disc dock tells the player while a CD is being copied. It arrives over
 * USB as one 512-byte SCSI command (see dock/DESIGN.md), so the layout must not
 * change without a new version. Little-endian, UTF-8, strings end with a zero.
 */

#define RIP_STATUS_COMMAND 0xC1u
#define RIP_STATUS_SIZE    512u
#define RIP_STATUS_MAGIC   0x5049524Eu /* "NRIP" */
#define RIP_STATUS_VERSION 1u

typedef enum {
    RIP_STAGE_IDLE = 0,    /* waiting for a disc */
    RIP_STAGE_IDENTIFYING, /* reading the disc's contents list */
    RIP_STAGE_COPYING,
    RIP_STAGE_REPAIRING,   /* reading a damaged spot again */
    RIP_STAGE_FINISHING,
    RIP_STAGE_DONE,        /* but look at `unread` */
    RIP_STAGE_ALREADY,     /* this disc is on the card */
    RIP_STAGE_FAILED,      /* message says why */
} RipStage;

typedef struct {
    uint32_t magic;
    uint8_t version;
    uint8_t stage;         /* RipStage */
    uint8_t track;         /* being copied, counted from 1 */
    uint8_t tracks;
    uint16_t permille;     /* of the whole disc */
    uint16_t seconds_left; /* 0 = not known yet */
    uint32_t doubtful;     /* sectors (1/75 s) that never read the same way often enough */
    char album[128];
    char artist[128];
    char title[128];       /* of the track */
    char message[96];
    uint8_t unread;        /* songs that could not be read; the message says which */
    uint8_t reserved[15];
} RipStatus;

_Static_assert(sizeof(RipStatus) == RIP_STATUS_SIZE, "RipStatus is sent as it is");

/* For the player, which believes nothing that comes in from outside. False leaves
 * `status` as it was. */
bool RipStatus_Read(RipStatus *status, const void *data, size_t size);

#endif /* NUNO_RIP_STATUS_H */
