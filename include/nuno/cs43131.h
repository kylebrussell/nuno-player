#ifndef NUNO_CS43131_H
#define NUNO_CS43131_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Cirrus Logic CS43131 DAC + headphone amplifier.
 *
 * On the nuno-mini board the DAC owns the audio clock: its 22.5792 MHz crystal
 * drives the converter and the DAC is the I2S master, so the MCU's PLLs add no
 * jitter. The 44.1 kHz family runs straight from the crystal; the 48 kHz family
 * uses the DAC's own PLL. Register numbers and sequences follow Cirrus DS1155F2.
 */

#define CS43131_I2C_ADDR 0x30u

#define CS43131_REG_DEVID_AB        0x10000u
#define CS43131_REG_SYS_CLK_CTRL    0x10006u
#define CS43131_REG_ASP_RATE        0x1000Bu
#define CS43131_REG_ASP_BITSIZE     0x1000Cu
#define CS43131_REG_PAD_INTF        0x1000Du
#define CS43131_REG_POPFREE_1       0x10010u
#define CS43131_REG_PWDN_CTRL       0x20000u
#define CS43131_REG_CRYSTAL_SET     0x20052u
#define CS43131_REG_PLL_START       0x30001u
#define CS43131_REG_PLL_FRAC_0      0x30002u
#define CS43131_REG_PLL_FRAC_1      0x30003u
#define CS43131_REG_PLL_FRAC_2      0x30004u
#define CS43131_REG_PLL_INT         0x30005u
#define CS43131_REG_PLL_OUT_DIV     0x30008u
#define CS43131_REG_PLL_CAL_RATIO   0x3000Au
#define CS43131_REG_PLL_MODE        0x3001Bu
#define CS43131_REG_PLL_PREDIV      0x40002u
#define CS43131_REG_ASP_NUM_1       0x40010u
#define CS43131_REG_ASP_DEN_1       0x40012u
#define CS43131_REG_ASP_LRCK_HI_1   0x40014u
#define CS43131_REG_ASP_LRCK_PER_1  0x40016u
#define CS43131_REG_ASP_CLOCK       0x40018u
#define CS43131_REG_ASP_FRAME       0x40019u
#define CS43131_REG_ASP_CH1_LOC     0x50000u
#define CS43131_REG_ASP_CH2_LOC     0x50001u
#define CS43131_REG_ASP_CH1_EN      0x5000Au
#define CS43131_REG_ASP_CH2_EN      0x5000Bu
#define CS43131_REG_HP_OUT_CTRL     0x80000u
#define CS43131_REG_POPFREE_2       0x80032u
#define CS43131_REG_PCM_FILTER      0x90000u
#define CS43131_REG_PCM_VOL_B       0x90001u
#define CS43131_REG_PCM_VOL_A       0x90002u
#define CS43131_REG_PCM_PATH_1      0x90003u
#define CS43131_REG_PCM_PATH_2      0x90004u
#define CS43131_REG_CLASS_H         0xB0000u
#define CS43131_REG_HP_DETECT       0xD0000u
#define CS43131_REG_HP_STATUS       0xD0001u
#define CS43131_REG_INT_STATUS_1    0xF0000u
#define CS43131_REG_INT_MASK_1      0xF0010u

/* Attenuation is in 0.5 dB steps: 0 is full scale, 0xFE is -127 dB. */
#define CS43131_ATTENUATION_MAX     0xFEu

/* Reset, identify and configure. The headphone output stays powered down. */
bool CS43131_Init(uint32_t sample_rate);
bool CS43131_SupportsRate(uint32_t sample_rate);

/* Change rate; the output must be powered down. */
bool CS43131_SetSampleRate(uint32_t sample_rate);

/* Pop-free power sequencing of the serial port and headphone amplifier. */
bool CS43131_PowerUp(void);
bool CS43131_PowerDown(void);
bool CS43131_IsPoweredUp(void);

/* Digital volume, soft-ramped by the DAC. Remembered across CS43131_Init(). */
bool CS43131_SetAttenuation(uint8_t half_db_steps);
bool CS43131_SetMute(bool mute);

/* 0..100 % to half-dB steps, matching the software curve gain = (p/100)^2. */
uint8_t CS43131_PercentToAttenuation(uint8_t percent);

/* Jack state, debounced by the DAC. */
bool CS43131_HeadphonesPresent(bool *present);

#endif /* NUNO_CS43131_H */
