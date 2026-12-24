#ifndef DOCK_SIM_USB_H
#define DOCK_SIM_USB_H

#include "bot.h"
#include "sim_drive.h"

#include "nuno/rip_status.h"

/* USB drives made of software, strict about the order of things, and with faults. */

typedef struct SimUsb {
    BotDevice bot;            /* give this to the dock */

    SimDrive *cd;             /* it is a CD drive, or: */
    struct SimUsb *beside;    /* on the same hub. If this one stops answering, both are reset */
    uint8_t *image;           /* a player with this card in it */
    uint32_t sectors;
    bool old_player;          /* does not know the dock's own command */
    bool ejected, no_card, gone;
    unsigned busy_ejects;     /* refuse this many ejects first */
    unsigned fail_reads, fail_writes, fail_flushes;

    unsigned trouble_every;   /* every so many transfers, one goes wrong */

    /* What happened. */
    unsigned transfers, resets, protocol_errors, told;
    unsigned flushes, sense_requests;
    uint8_t stage_at_eject;
    uint32_t stages;          /* bit 1 << stage for each one it was told */
    bool bounced;             /* the hub was reset, but nobody took it away */
    RipStatus status;         /* the last one */
    uint32_t written;         /* sectors */
    uint32_t gone_after_writes; /* it is pulled out after this many sectors; 0 = never */

    /* Inside. */
    enum { WANT_COMMAND, WANT_DATA, WANT_STATUS } next;
    uint8_t command[16];
    uint32_t tag, size, residue, timeout_ms;
    bool to_drive, stall_in, stall_out, confused;
    uint8_t failed, sense[3];
    uint8_t buffer[65536];
} SimUsb;

void SimUsb_Init(SimUsb *usb);
/* The bus was cut and joined again. */
void SimUsb_PlugIn(SimUsb *usb);

#endif /* DOCK_SIM_USB_H */
