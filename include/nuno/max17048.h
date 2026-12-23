#ifndef NUNO_MAX17048_H
#define NUNO_MAX17048_H

#include <stdbool.h>
#include <stdint.h>

/* Analog Devices MAX17048 single-cell fuel gauge. */

#define MAX17048_I2C_ADDR 0x36u

bool MAX17048_Init(void);
bool MAX17048_ReadPercent(uint8_t *percent);
bool MAX17048_ReadMillivolts(uint16_t *millivolts);

/* Release the alert pin, and pull it low once the charge drops below `percent`
 * (1 to 32) or the cell below `millivolts`. */
bool MAX17048_SetLowAlert(uint8_t percent, uint16_t millivolts);

#endif /* NUNO_MAX17048_H */
