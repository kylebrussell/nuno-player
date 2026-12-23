#ifndef NUNO_POWER_H
#define NUNO_POWER_H

#include <stdbool.h>
#include <stdint.h>

/* Battery, charger and switching the player off. */

typedef struct {
    bool usb;             /* running from USB */
    bool battery_known;   /* the fuel gauge answered */
    bool battery_empty;   /* on battery and too low to carry on */
    uint8_t battery_percent;
} PowerStatus;

/* Needs platform_i2c_init(). Returns false if a chip did not answer; the player
 * still runs, but its battery reading or charging limits may be wrong. */
bool Power_Init(void);

/* Call about once a second. Also tells the charger how much current the USB
 * source offers, which it forgets each time the cable is pulled out. */
PowerStatus Power_Poll(void);

/* Disconnect the battery. Playback must be stopped and the card unmounted. On USB
 * power the player idles dark instead until the cable is pulled out or Play is
 * pressed, which restarts it. Does not return. */
void Power_Off(void) __attribute__((noreturn));

#endif /* NUNO_POWER_H */
