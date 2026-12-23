#ifndef DOCK_USB_JOB_H
#define DOCK_USB_JOB_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

/* Only the USB task starts and finishes transfers. The copying task can
 * request cancellation, but must wait for the USB task to release the buffer. */
typedef struct {
    uint32_t number;
    bool active;
    atomic_bool cancelled;
} UsbJob;

static inline uint32_t UsbJob_Start(UsbJob *job) {
    job->active = true;
    return ++job->number;
}

static inline bool UsbJob_Complete(UsbJob *job, uint32_t number) {
    if (!job->active || job->number != number || atomic_load(&job->cancelled)) {
        return false;
    }
    job->active = false;
    return true;
}

/* The reset must stop DMA and discard queued completions before another
 * transfer can reuse this endpoint. Even callbacks during teardown are stale. */
static inline bool UsbJob_Recover(UsbJob *job, void (*reset_host)(void)) {
    if (!job->active || !atomic_load(&job->cancelled)) {
        return false;
    }
    reset_host();
    job->active = false;
    return true;
}

#endif
