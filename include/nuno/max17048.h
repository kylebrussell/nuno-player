#ifndef NUNO_MAX17048_H
#define NUNO_MAX17048_H

#include <stdbool.h>
#include <stdint.h>

/* Analog Devices MAX17048 single-cell fuel gauge. */

#define MAX17048_I2C_ADDR 0x36u

bool MAX17048_Init(void);
bool MAX17048_ReadPercent(uint8_t *percent);
bool MAX17048_ReadMillivolts(uint16_t *millivolts);

#endif /* NUNO_MAX17048_H */
