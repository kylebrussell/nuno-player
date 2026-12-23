#ifndef NUNO_BQ25622_H
#define NUNO_BQ25622_H

#include <stdbool.h>
#include <stdint.h>

/* TI BQ25622 single-cell charger with power path. */

#define BQ25622_I2C_ADDR 0x6Bu
#define BQ25622_DEFAULT_INPUT_MA 500u

typedef enum {
    BQ25622_IDLE = 0,     /* not charging, or finished */
    BQ25622_CHARGING,     /* constant current */
    BQ25622_TAPER,        /* constant voltage */
    BQ25622_TOP_OFF
} BQ25622_ChargeState;

typedef struct {
    BQ25622_ChargeState charge;
    bool input_present;
    bool fault;           /* input, battery, system or over-temperature */
    bool battery_too_cold;
    bool battery_too_hot;
} BQ25622_Status;

/* Identify the charger, limit the input to 500 mA and set the cell limits. */
bool BQ25622_Init(void);

/* The charger forgets this when the cable is unplugged, so set it on every
 * connection. Clamped to 100..1500 mA; the board's ILIM resistor also caps the
 * input at 1.5 A in hardware. */
bool BQ25622_SetInputLimit(uint16_t milliamps);

bool BQ25622_GetStatus(BQ25622_Status *status);

/* Disconnect the battery about 25 ms after this returns. Only works on battery
 * power. Holding Play for a second or plugging in USB turns the player on. */
bool BQ25622_EnterShipMode(void);

#endif /* NUNO_BQ25622_H */
