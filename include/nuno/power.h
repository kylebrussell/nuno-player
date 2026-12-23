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

/* Needs the power I2C bus. Returns false if a chip did not answer; the player
 * still runs, but its battery reading or charging limits may be wrong. */
bool Power_Init(void);

/* Charger task only. Pass true at startup and on any power-good edge, false
 * on timeout. Returns milliseconds until the next check, or 0 to wait for USB. */
uint32_t Power_ServiceCharger(bool power_changed);

/* Sample the battery about once a second during normal use. */
PowerStatus Power_Poll(void);

/* Use the default USB current on every power-good edge, including an unplug.
 * Only the standby loop and the charger task (once started) own the limit. */
bool Power_RestoreDefaultInput(void);

/* Before sleeping or switching on from standby, arm the gauge and check the
 * cell. A failed check needs a short retry. A flat cell needs a cable. */
typedef enum {
    POWER_STANDBY_READY,
    POWER_STANDBY_POLL,  /* good sample, alert not armed, safe to start */
    POWER_STANDBY_RETRY, /* no sample yet */
    POWER_STANDBY_EMPTY  /* low or no longer measurable */
} PowerStandbyStatus;

PowerStandbyStatus Power_CheckStandby(void);

/* Playback must be stopped and the card unmounted. Goes into standby (see
 * nuno/standby.h), or with an empty battery disconnects it, which only a cable
 * undoes. Does not return. */
void Power_Off(bool battery_empty) __attribute__((noreturn));

#endif /* NUNO_POWER_H */
