#include "sim_usb.h"

#include <string.h>

static uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

static bool fail(SimUsb *usb, uint8_t key, uint8_t code) {
    usb->sense[0] = key, usb->sense[1] = code, usb->sense[2] = 0;
    return false;
}

/* Runs a command. Data for the host goes into the buffer, `size` says how much. */
static bool run(SimUsb *usb, uint32_t *size) {
    const uint8_t *cdb = usb->command;
    if (usb->cd) {
        MmcDrive *drive = &usb->cd->mmc;
        MmcResult result = drive->command(drive->context, cdb, usb->buffer, usb->size, usb->to_drive, usb->timeout_ms);
        if (result == MMC_GONE) {
            usb->gone = true;
            if (usb->beside && usb->cd->timeouts > 0) usb->beside->gone = usb->beside->bounced = true;
        }
        return result == MMC_OK;
    }
    bool ready = !usb->ejected && !usb->no_card;
    uint32_t sector = be32(cdb + 2), count = (uint32_t)cdb[7] << 8 | cdb[8];
    switch (cdb[0]) {
        case 0x00: *size = 0; return ready || fail(usb, 2, 0x3A);
        case 0x03:
            memset(usb->buffer, 0, 18);
            usb->buffer[0] = 0x70, usb->buffer[2] = usb->sense[0], usb->buffer[7] = 10, usb->buffer[12] = usb->sense[1];
            memset(usb->sense, 0, sizeof(usb->sense));
            usb->sense_requests++;
            *size = 18;
            return true;
        case 0x12:
            memset(usb->buffer, 0, 36);
            usb->buffer[1] = 0x80, usb->buffer[4] = 31;
            memcpy(usb->buffer + 8, "nuno    nuno mini       1.0 ", 28);
            *size = 36;
            return true;
        case 0x1B:
            *size = 0;
            if (cdb[4] == 2) {
                usb->stage_at_eject = usb->status.stage;
                if (usb->busy_ejects > 0) { usb->busy_ejects--; return fail(usb, 3, 0x0C); }
                usb->ejected = true;
            }
            return true;
        case 0x25:
            if (!ready) return fail(usb, 2, 0x3A);
            for (unsigned k = 0; k < 4; k++) {
                usb->buffer[k] = (uint8_t)((usb->sectors - 1) >> (24 - 8 * k));
                usb->buffer[4 + k] = (uint8_t)(512u >> (24 - 8 * k));
            }
            *size = 8;
            return true;
        case 0x28:
            if (!ready) return fail(usb, 2, 0x3A);
            if (usb->fail_reads) { usb->fail_reads--; return fail(usb, 3, 0x11); }
            if (sector + count > usb->sectors || count * 512u != usb->size) return fail(usb, 5, 0x21);
            memcpy(usb->buffer, usb->image + sector * 512ull, count * 512u);
            *size = count * 512u;
            return true;
        case 0x2A:
            if (!ready) return fail(usb, 2, 0x3A);
            if (usb->fail_writes) { usb->fail_writes--; return fail(usb, 3, 0x0C); }
            if (sector + count > usb->sectors || count * 512u != usb->size) return fail(usb, 5, 0x21);
            memcpy(usb->image + sector * 512ull, usb->buffer, count * 512u);
            usb->written += count;
            if (usb->gone_after_writes && usb->written >= usb->gone_after_writes) usb->gone = true;
            return true;
        case 0x35:
            *size = 0;
            if (usb->sense[0]) return false; /* TinyUSB skips the player's callback */
            usb->flushes++;
            if (usb->fail_flushes) { usb->fail_flushes--; return fail(usb, 3, 0x0C); }
            return ready || fail(usb, 2, 0x3A);
        case RIP_STATUS_COMMAND:
            if (usb->old_player || usb->size != sizeof(RipStatus)) return fail(usb, 5, 0x20);
            memcpy(&usb->status, usb->buffer, sizeof(RipStatus));
            usb->stages |= 1u << usb->status.stage;
            usb->told++;
            return true;
        default: return fail(usb, 5, 0x20);
    }
}

static PipeResult bulk(void *context, bool in, void *data, uint32_t size, uint32_t *moved, uint32_t timeout_ms) {
    SimUsb *usb = context;
    usb->timeout_ms = timeout_ms;
    *moved = 0;
    if (usb->gone) return PIPE_GONE;
    if (in ? usb->stall_in : usb->stall_out) return PIPE_STALLED;
    if (usb->trouble_every && ++usb->transfers % usb->trouble_every == 0) {
        usb->confused = true; /* it wants a reset after this */
        return PIPE_TROUBLE;
    }
    if (usb->confused) return PIPE_TROUBLE;

    if (usb->next == WANT_COMMAND) {
        const uint8_t *block = data;
        if (in || size != 31 || le32(block) != 0x43425355u) {
            usb->protocol_errors++;
            usb->confused = usb->stall_in = usb->stall_out = true;
            return PIPE_STALLED;
        }
        usb->tag = le32(block + 4), usb->size = le32(block + 8);
        usb->to_drive = !(block[12] & 0x80);
        memcpy(usb->command, block + 15, 16);
        usb->residue = 0, usb->failed = 0;
        usb->next = usb->size ? WANT_DATA : WANT_STATUS;
        uint32_t none = 0;
        if (!usb->size) usb->failed = !run(usb, &none);
        *moved = size;
        return usb->gone ? PIPE_GONE : PIPE_OK;
    }
    if (usb->next == WANT_DATA) {
        if (in == usb->to_drive || size != usb->size) usb->protocol_errors++;
        usb->next = WANT_STATUS;
        uint32_t count = usb->size;
        if (usb->to_drive) memcpy(usb->buffer, data, size);
        usb->failed = !run(usb, &count);
        if (usb->gone) return PIPE_GONE;
        if (usb->to_drive) {
            *moved = size;
            return PIPE_OK;
        }
        count = usb->failed ? 0 : count < usb->size ? count : usb->size;
        memcpy(data, usb->buffer, count);
        *moved = count;
        usb->residue = usb->size - count;
        if (count == 0) { /* nothing to send: it stalls */
            usb->stall_in = true;
            return PIPE_STALLED;
        }
        return PIPE_OK;
    }
    if (!in || size < 13) {
        usb->protocol_errors++;
        return PIPE_TROUBLE;
    }
    uint8_t status[13] = { 'U', 'S', 'B', 'S' };
    for (unsigned k = 0; k < 4; k++) status[4 + k] = (uint8_t)(usb->tag >> 8 * k), status[8 + k] = (uint8_t)(usb->residue >> 8 * k);
    status[12] = usb->failed;
    memcpy(data, status, 13);
    *moved = 13;
    usb->next = WANT_COMMAND;
    return PIPE_OK;
}

static bool clear_stall(void *context, bool in) {
    SimUsb *usb = context;
    if (in) usb->stall_in = false;
    else usb->stall_out = false;
    return !usb->gone;
}

static bool reset(void *context) {
    SimUsb *usb = context;
    usb->resets++;
    memset(usb->sense, 0, sizeof(usb->sense));
    usb->confused = false;
    usb->next = WANT_COMMAND;
    return !usb->gone;
}

void SimUsb_Init(SimUsb *usb) {
    memset(usb, 0, sizeof(*usb));
    usb->bot = (BotDevice){ .context = usb, .bulk = bulk, .clear_stall = clear_stall, .reset = reset };
}

void SimUsb_PlugIn(SimUsb *usb) {
    memset(usb->sense, 0, sizeof(usb->sense));
    usb->next = WANT_COMMAND;
    usb->stall_in = usb->stall_out = usb->confused = usb->ejected = usb->gone = usb->bounced = false;
    usb->gone_after_writes = 0;
}
