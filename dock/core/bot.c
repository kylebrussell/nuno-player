#include "bot.h"

#include <string.h>

#define COMMAND_BYTES   31u
#define STATUS_BYTES    13u
#define COMMAND_MAGIC   0x43425355u
#define STATUS_MAGIC    0x53425355u
#define SHORT_MS        5000u

static void put32(uint8_t *p, uint32_t value) {
    p[0] = (uint8_t)value, p[1] = (uint8_t)(value >> 8), p[2] = (uint8_t)(value >> 16), p[3] = (uint8_t)(value >> 24);
}

static uint32_t get32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static BotResult start_afresh(BotDevice *device) {
    return device->reset(device->context) && device->clear_stall(device->context, true) &&
                   device->clear_stall(device->context, false)
               ? BOT_CONFUSED
               : BOT_GONE;
}

BotResult Bot_Command(BotDevice *device, const uint8_t *command, uint8_t length, void *data, uint32_t size,
                      bool to_drive, uint32_t *moved, uint32_t timeout_ms) {
    static _Alignas(4) uint8_t block[COMMAND_BYTES + 1u], status[64]; /* some drives send more than 13 bytes */
    uint32_t count = 0, tag = ++device->tag;
    if (moved) {
        *moved = 0u;
    }

    memset(block, 0, sizeof(block));
    put32(block, COMMAND_MAGIC);
    put32(block + 4, tag);
    put32(block + 8, size);
    block[12] = to_drive || size == 0u ? 0u : 0x80u;
    block[14] = length;
    memcpy(block + 15, command, length <= 16u ? length : 16u);
    PipeResult pipe = device->bulk(device->context, false, block, COMMAND_BYTES, &count, SHORT_MS);
    if (pipe == PIPE_GONE) {
        return BOT_GONE;
    }
    if (pipe != PIPE_OK || count != COMMAND_BYTES) {
        return start_afresh(device);
    }

    if (size > 0u) {
        pipe = device->bulk(device->context, !to_drive, data, size, &count, timeout_ms);
        if (pipe == PIPE_GONE) {
            return BOT_GONE;
        }
        if (pipe == PIPE_TROUBLE || (pipe == PIPE_STALLED && !device->clear_stall(device->context, !to_drive))) {
            return start_afresh(device);
        }
        if (moved) {
            *moved = count;
        }
    }

    for (unsigned attempt = 0;; attempt++) { /* the status may be stalled once */
        pipe = device->bulk(device->context, true, status, sizeof(status), &count, timeout_ms);
        if (pipe != PIPE_STALLED || attempt == 1u || !device->clear_stall(device->context, true)) {
            break;
        }
    }
    if (pipe == PIPE_GONE) {
        return BOT_GONE;
    }
    if (pipe != PIPE_OK || count != STATUS_BYTES || get32(status) != STATUS_MAGIC || get32(status + 4) != tag || status[12] > 1u) {
        return start_afresh(device);
    }
    uint32_t residue = get32(status + 8);
    if (moved && residue <= size && size - residue < *moved) {
        *moved = size - residue; /* it padded the rest */
    }
    return status[12] == 0u ? BOT_OK : BOT_REFUSED;
}
