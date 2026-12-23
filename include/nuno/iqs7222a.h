#ifndef NUNO_IQS7222A_H
#define NUNO_IQS7222A_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Azoteq IQS7222A capacitive controller behind the click wheel.
 *
 * The chip can track a slider by itself, but only a straight one with two ends.
 * Four electrodes in a closed ring have none, so this driver reports the four
 * raw signals and ClickWheel (nuno/click_wheel.h) turns them into rotation.
 */

#define IQS7222A_I2C_ADDR 0x44u

typedef struct {
    int16_t north;
    int16_t east;
    int16_t south;
    int16_t west;
} IQS7222A_Pads;

typedef struct {
    IQS7222A_Pads pads;  /* signal per electrode, larger = more finger */
    bool touched;        /* any electrode past the chip's touch threshold */
    bool needs_init;     /* chip reset itself; call IQS7222A_Init() again */
    bool tuning_error;   /* an electrode failed the chip's self-calibration */
} IQS7222A_Sample;

bool IQS7222A_Init(void);

/* True while the chip holds its ready line low with data waiting. */
bool IQS7222A_Ready(void);

/* Read one sample. Only valid while IQS7222A_Ready(). */
bool IQS7222A_Read(IQS7222A_Sample *sample);

#endif /* NUNO_IQS7222A_H */
