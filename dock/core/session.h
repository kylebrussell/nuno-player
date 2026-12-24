#ifndef DOCK_SESSION_H
#define DOCK_SESSION_H

#include "lights.h"
#include "ripper.h"
#include "usb_drives.h"

/*
 * What the dock does all day: waits for a disc and a player, copies the one to the
 * other, and gives the player back.
 */

typedef enum { BUTTON_NONE, BUTTON_PRESS, BUTTON_HOLD } DockButton;

typedef struct {
    void *context;
    uint32_t (*now_ms)(void *context);
    void (*wait)(void *context, uint32_t ms);
    DockButton (*button)(void *context);        /* what happened since the last call */
    void (*show)(void *context, const DockView *view);

    MmcDrive *(*cd_drive)(void *context);       /* NULL while there is none */
    void (*restart_cd_drive)(void *context);    /* off and on again */

    bool (*player_here)(void *context);         /* something stands in the cradle */
    void (*player_power)(void *context, bool on);
    void (*player_fast_charge)(void *context, bool on);
    CardDrive *(*card)(void *context);          /* NULL until the player shows its card */
    bool (*weak_power)(void *context);

    /* Installs /.nuno/dock.bin if there is one. Restarts the dock if so. */
    void (*update)(void *context, const DockFiles *files);
} DockHost;

typedef struct {
    const DockHost *host;
    RipHost rip;
    DockView view;
    CardDrive *card;           /* mounted while copying */
    uint32_t *seen;

    bool handled;              /* the disc in the tray has had its turn */
    bool again;                /* copy it even if it is there already */
    bool player;               /* in the cradle, with power */
    bool fast;                 /* currently offering 1.5 A */
    bool given_back;           /* the player has its card again */
    bool looked;               /* for an update, since the player was put here */
    uint32_t asked_at;         /* when the player was last asked for its card */
    uint32_t disc_checked_at;
    DiscState disc;
    bool stop;                 /* the button was pressed while copying */
    bool partly;               /* some songs could not be read: say so until the next disc */
    uint32_t told_at;
    RipStatus told;
    RipResult result;          /* of the last disc */

    /* The drive stopped answering. It gets restarted, and the copy goes on by itself. */
    ReaderSilences silences;
    unsigned stops;            /* on this disc */
    bool waiting;              /* for the drive to come back */
    uint32_t waiting_since;
    bool starting;             /* neither a ready disc nor an open tray since the restart */
    bool tray_query_failed;    /* GET EVENT reset the USB, so skip it even after a restart */
    bool open_tray;            /* as soon as it can */
    bool word_left;            /* `told` is for the player, once its card is back */

    Ripper ripper;
} DockSession;

void Dock_Init(DockSession *session, const DockHost *host, uint32_t *seen);
/* Looks at everything once, and copies a disc if it can. Call it for ever. */
void Dock_Step(DockSession *session);

#endif /* DOCK_SESSION_H */
