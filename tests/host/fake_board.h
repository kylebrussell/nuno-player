#ifndef FAKE_BOARD_H
#define FAKE_BOARD_H

#include "nuno/platform.h"

#include <stdint.h>

/*
 * Stand-in for the nuno-mini board: implements platform.h with small models of
 * the chips on its I2C buses and of the Click Wheel. The chip models follow the
 * datasheets, including the parts that bite (status bits that clear on read), and
 * count protocol violations. The wheel follows Rockbox and clickwheel_reverse_eng.
 */

void Fake_Reset(void);
extern int g_fake_violations;
extern const char *g_fake_violation; /* the first one */

void Fake_SetPin(PlatformPin pin, bool level);
bool Fake_GetPin(PlatformPin pin);

/* CS43131 */
uint8_t Fake_DacReg(uint32_t reg);
void Fake_DacSetReg(uint32_t reg, uint8_t value);
extern bool g_fake_dac_missing;
extern bool g_fake_dac_pdn_timeout;
extern bool g_fake_dac_pdn_read_error;

/* Click Wheel: what it puts on the wire, least significant bit first. Bits sent
 * while nobody listens are lost. */
void Fake_WheelSend(uint32_t word);
void Fake_WheelSendBits(uint32_t word, int bits);
void Fake_WheelOverrun(void);
void Fake_Wait(uint32_t ms);

/* BQ25622 and MAX17048: plain register files */
extern uint8_t g_fake_charger[64];
extern bool g_fake_charger_write_error;
extern uint8_t g_fake_gauge[64];
extern bool g_fake_gauge_read_error;
extern bool g_fake_gauge_write_error;

#endif
