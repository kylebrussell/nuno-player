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
    bool battery_low;
    uint8_t buttons;
} StandbyInput;

typedef struct {
    bool usb;
    bool hold;
} Standby;

void Standby_Init(Standby *standby, const StandbyInput *input);

/* True to switch on: a button, a cable plugged in, or the hold switch released,
 * which works even if the wheel does not. A low battery also needs the firmware,
 * to disconnect it before it is damaged. */
bool Standby_ShouldStart(Standby *standby, const StandbyInput *input);

/* --- Doing it (src/platform/standby.c) --- */

/* Restart into standby: a restart leaves nothing running by accident. */
void Standby_Enter(void) __attribute__((noreturn));

/* First thing after the clocks and pins are set up, before the scheduler. Returns
 * straight away unless Standby_Enter() caused this start. The wheel stays on. */
void Standby_Wait(void);

#endif /* NUNO_STANDBY_H */
