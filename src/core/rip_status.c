#include "nuno/rip_status.h"

#include <string.h>

bool RipStatus_Read(RipStatus *status, const void *data, size_t size) {
    if (size != sizeof(*status)) {
        return false;
    }
    RipStatus read;
    memcpy(&read, data, sizeof(read));
    if (read.magic != RIP_STATUS_MAGIC || read.version != RIP_STATUS_VERSION || read.stage > RIP_STAGE_FAILED) {
        return false;
    }
    read.permille = (read.permille > 1000u) ? 1000u : read.permille;
    read.album[sizeof(read.album) - 1u] = '\0';
    read.artist[sizeof(read.artist) - 1u] = '\0';
    read.title[sizeof(read.title) - 1u] = '\0';
    read.message[sizeof(read.message) - 1u] = '\0';
    *status = read;
    return true;
}
