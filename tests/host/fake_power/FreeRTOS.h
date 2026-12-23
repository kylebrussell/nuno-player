#ifndef FAKE_POWER_FREERTOS_H
#define FAKE_POWER_FREERTOS_H

#include <stdint.h>

typedef int BaseType_t;
typedef void *TaskHandle_t;
#define pdTRUE 1
#define pdFALSE 0
#define pdMS_TO_TICKS(ms) (ms)
#define portYIELD_FROM_ISR(woken) ((void)(woken))

#endif
