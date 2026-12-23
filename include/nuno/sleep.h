#ifndef NUNO_SLEEP_H
#define NUNO_SLEEP_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Between interrupts the processor always sleeps lightly. In Stop 2 mode it also
 * switches its clocks off and keeps only its memory, which uses far less power
 * but stops nearly every peripheral. That suits a dark, silent player: the wheel,
 * the hold switch, the card slot, the 5 V input or a timer brings it back in about
 * 2 ms.
 */

bool Sleep_Init(void);

/* Stop 2 is only entered when nobody holds it off. Hold it off around anything a
 * peripheral does by itself while its task waits. The App task holds it from the
 * start, and lets go when there is nothing to do. */
void Sleep_Hold(void);
void Sleep_Release(void);

/* Stop now, until an interrupt. They must be masked, and are handled once the
 * caller unmasks them. */
void Sleep_Stop2(void);

/* Called by FreeRTOS when no task is due for `ticks` ms. */
void Sleep_SuppressTicks(uint32_t ticks);

#endif /* NUNO_SLEEP_H */
