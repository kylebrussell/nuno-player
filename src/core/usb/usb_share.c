#include "nuno/usb_share.h"

/* Computers reset their USB ports now and then, when they restart for example.
 * Taking the card back for a moment would interrupt a copy. */
#define DROP_MS 3000u

bool UsbShare_Update(UsbShare *share, const UsbShareInput *input, uint32_t now_ms) {
    if (!input->cable) {
        *share = (UsbShare){0};
        return false;
    }
    if (input->ejected) {
        share->done = true;
    }
    if (share->done) {
        share->host = false;
    } else if (input->configured) {
        share->host = true;
        share->dropped = false;
    } else if (share->host && !share->dropped) {
        share->dropped = true;
        share->dropped_ms = now_ms;
    } else if (share->host && now_ms - share->dropped_ms >= DROP_MS) {
        share->host = false;
    }
    return share->host;
}
