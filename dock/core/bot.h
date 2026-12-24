#ifndef DOCK_BOT_H
#define DOCK_BOT_H

#include <stdbool.h>
#include <stdint.h>

/*
 * USB drives ("bulk-only transport"): one command, its data, its status, one after
 * the other. TinyUSB has this too, but it waits for a disc before it accepts a drive
 * at all, and does not recover when a drive turns a command down half way.
 */

typedef enum { PIPE_OK, PIPE_STALLED, PIPE_TROUBLE /* error or no answer in time */, PIPE_GONE } PipeResult;

typedef struct {
    void *context;
    /* Moves up to `size` bytes; `moved` says how many it was. */
    PipeResult (*bulk)(void *context, bool in, void *data, uint32_t size, uint32_t *moved, uint32_t timeout_ms);
    bool (*clear_stall)(void *context, bool in);
    bool (*reset)(void *context); /* the class's own reset, not the bus's */
    uint32_t tag;
} BotDevice;

typedef enum {
    BOT_OK,
    BOT_REFUSED,  /* the drive said no: ask it why */
    BOT_CONFUSED, /* the talk went wrong, and it was reset */
    BOT_GONE,
} BotResult;

#define BOT_MAX_TRANSFER 65024u /* TinyUSB counts in 16 bits; this is 127 sectors */

/* `data` must be somewhere the USB controller can reach, and word aligned. */
BotResult Bot_Command(BotDevice *device, const uint8_t *command, uint8_t length, void *data, uint32_t size,
                      bool to_drive, uint32_t *moved, uint32_t timeout_ms);

#endif /* DOCK_BOT_H */
