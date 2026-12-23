#include "nuno/input_mapper.h"

#include "nuno/input.h"
#include "ui_tasks.h"

#include <stdatomic.h>

#define INPUT_EVENT_QUEUE_CAPACITY 32U

/*
 * Single producer (the input task), single consumer (the UI task). Each index is
 * written by one side only, so no lock is needed. That is also why a full queue
 * drops the new event rather than the oldest: the oldest is the consumer's.
 */
static struct {
    InputEvent events[INPUT_EVENT_QUEUE_CAPACITY];
    atomic_uint_fast8_t head;
    atomic_uint_fast8_t tail;
} inputQueue;

bool Input_PushEvent(const InputEvent *event) {
    if (!event) {
        return false;
    }

    uint_fast8_t head = atomic_load_explicit(&inputQueue.head, memory_order_relaxed);
    uint_fast8_t next_head = (uint_fast8_t)((head + 1U) % INPUT_EVENT_QUEUE_CAPACITY);
    if (next_head == atomic_load_explicit(&inputQueue.tail, memory_order_acquire)) {
        return false;
    }

    inputQueue.events[head] = *event;
    atomic_store_explicit(&inputQueue.head, next_head, memory_order_release);
    return true;
}

bool Input_PopEvent(InputEvent *event) {
    uint_fast8_t tail = atomic_load_explicit(&inputQueue.tail, memory_order_relaxed);
    if (!event || tail == atomic_load_explicit(&inputQueue.head, memory_order_acquire)) {
        return false;
    }

    *event = inputQueue.events[tail];
    atomic_store_explicit(&inputQueue.tail,
                          (uint_fast8_t)((tail + 1U) % INPUT_EVENT_QUEUE_CAPACITY),
                          memory_order_release);
    return true;
}

size_t Input_GetPendingCount(void) {
    uint_fast8_t head = atomic_load(&inputQueue.head);
    uint_fast8_t tail = atomic_load(&inputQueue.tail);
    return (size_t)((head + INPUT_EVENT_QUEUE_CAPACITY - tail) % INPUT_EVENT_QUEUE_CAPACITY);
}

static uint8_t map_zone_to_button(InputTapZone zone) {
    switch (zone) {
        case INPUT_TAP_ZONE_MENU:
            return BUTTON_MENU;
        case INPUT_TAP_ZONE_PREV:
            return BUTTON_PREV;
        case INPUT_TAP_ZONE_NEXT:
            return BUTTON_NEXT;
        case INPUT_TAP_ZONE_PLAY:
            return BUTTON_PLAY;
        default:
            return 0U;
    }
}

void InputMapper_ProcessEvents(void) {
    InputEvent event;
    while (Input_PopEvent(&event)) {
        switch (event.type) {
            case INPUT_EVENT_SCROLL:
                if (event.data.scroll.delta != 0) {
                    handleRotation(event.data.scroll.delta, event.timestamp_ms);
                }
                break;
            case INPUT_EVENT_TAP_ZONE: {
                uint8_t button = map_zone_to_button(event.data.tap.zone);
                if (button != 0U && event.data.tap.pressed) {
                    handleButtonPress(button, event.timestamp_ms);
                } else if (button != 0U) {
                    handleButtonRelease(button, event.timestamp_ms);
                }
                break;
            }
            case INPUT_EVENT_CLICK:
                if (event.data.click.pressed) {
                    handleButtonPress(BUTTON_CENTER, event.timestamp_ms);
                } else {
                    handleButtonRelease(BUTTON_CENTER, event.timestamp_ms);
                }
                break;
            case INPUT_EVENT_NONE:
            default:
                break;
        }
    }
}
