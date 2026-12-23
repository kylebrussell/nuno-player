#ifndef NUNO_USB_SHARE_H
#define NUNO_USB_SHARE_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Decides who has the memory card: the player, or a computer that sees it as a
 * USB drive. Never both, since each would change files behind the other's back.
 * No hardware access, so the rules are testable off the device.
 */

typedef struct {
    bool cable;       /* 5 V present */
    bool configured;  /* a computer has set up the drive; chargers never do */
    bool ejected;     /* the computer has let go of it since the cable went in */
} UsbShareInput;

/* Start from all zeroes. */
typedef struct {
    bool host;
    bool done;        /* ejected: the player keeps the card until the cable is out */
    bool dropped;
    uint32_t dropped_ms;
} UsbShare;

/* True while the card belongs to the computer. */
bool UsbShare_Update(UsbShare *share, const UsbShareInput *input, uint32_t now_ms);

#endif /* NUNO_USB_SHARE_H */
