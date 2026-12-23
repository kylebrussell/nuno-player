#ifndef NUNO_APPLE_WHEEL_H
#define NUNO_APPLE_WHEEL_H

#include <stdbool.h>
#include <stdint.h>

/*
 * An original Click Wheel from a second-generation iPod mini.
 *
 * Apple never published how it talks. This follows what Rockbox's driver and the
 * clickwheel_reverse_eng project found on wheels of the same family: the wheel
 * sends a 32-bit word whenever something changes, at most every 15 ms or so, and
 * nothing while it is left alone.
 */

#define APPLE_WHEEL_POSITIONS 96u /* per turn, clockwise, 0 at Menu */

typedef struct {
    uint8_t buttons;  /* CONTROL_* bits, see nuno/controls.h */
    bool    touched;
    uint8_t position; /* of the finger; the last one when not touched */
    bool    confirmed; /* a valid report since power-up or the last link error */
} AppleWheelState;

/* Switch the wheel's supply. It draws nothing when off and reports nothing, which
 * is how the hold switch worked on the iPod as well. Repeating a call is harmless. */
void AppleWheel_SetPower(bool on, uint32_t now_ms);

/* Take in at most one word. Returns true if there was one: handle the state and
 * call again. Call it every 10 ms or so while the wheel is in use. */
bool AppleWheel_Update(uint32_t now_ms);

AppleWheelState AppleWheel_GetState(void);

/* No button, no finger and nothing left to do until the next word arrives. */
bool AppleWheel_IsQuiet(void);

#endif /* NUNO_APPLE_WHEEL_H */
