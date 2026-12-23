#ifndef NUNO_MAX17048_H
#define NUNO_MAX17048_H

#include <stdbool.h>
#include <stdint.h>

/* Analog Devices MAX17048 single-cell fuel gauge. */

#define MAX17048_I2C_ADDR 0x36u

bool MAX17048_Init(void);
/* Keep the fractional charge and voltage for comparisons with the alert
 * thresholds. Only the number shown on the screen should be rounded. */
typedef struct {
    uint16_t percent_256;
    uint16_t vcell; /* 78.125 uV per count */
} MAX17048_Sample;

bool MAX17048_Read(MAX17048_Sample *sample);
uint8_t MAX17048_Percent(const MAX17048_Sample *sample);
bool MAX17048_IsLow(const MAX17048_Sample *sample, uint8_t percent, uint16_t millivolts);

/* Clear pending alerts and arm the charge (1..32%) and voltage thresholds.
 * Read back the cell afterwards. Charge only alerts on a falling crossing. */
bool MAX17048_SetLowAlert(uint8_t percent, uint16_t millivolts);

#endif /* NUNO_MAX17048_H */
