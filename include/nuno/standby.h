#ifndef NUNO_STANDBY_H
#define NUNO_STANDBY_H

#include <stdbool.h>
#include <stdint.h>

/*
 * "Off". The Click Wheel can only report a press while it has power, so the
 * player keeps it and a sleeping processor supplied, as an iPod does.
 */

/* --- When to come back on (src/core/standby.c) --- */

typedef struct {
    bool usb;
    bool hold;
    uint8_t buttons;
} StandbyInput;

typedef struct {
    bool usb;
    bool hold;
} Standby;

void Standby_Init(Standby *standby, const StandbyInput *input);

/* True to switch on: a button, a cable plugged in, or the hold switch released,
 * which works even if the wheel does not. The gauge wakes only the power check. */
bool Standby_ShouldStart(Standby *standby, const StandbyInput *input);

/* --- Doing it (src/platform/standby.c) --- */

/* Restart into standby: a restart leaves nothing running by accident. */
void Standby_Enter(bool battery_empty) __attribute__((noreturn));

/* App task, after the power bus and sleep timer are ready, before any other
 * tasks or rails. Returns straight away unless Standby_Enter() caused this start. */
void Standby_Wait(void);

#endif /* NUNO_STANDBY_H */
