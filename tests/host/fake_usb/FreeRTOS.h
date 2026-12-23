#ifndef FAKE_FREERTOS_H
#define FAKE_FREERTOS_H

/* The USB and SD drivers run in one thread here. */
#include <stddef.h>
#include <stdint.h>

typedef uint32_t StackType_t;
typedef uint32_t TickType_t;
typedef int BaseType_t;
typedef void *TaskHandle_t;
typedef int StaticSemaphore_t;
typedef StaticSemaphore_t *SemaphoreHandle_t;

#define pdPASS           1
#define pdTRUE           1
#define pdFALSE          0
#define pdMS_TO_TICKS(ms) (ms)
#define portYIELD_FROM_ISR(woken) ((void)(woken))
#define portMAX_DELAY    0xFFFFFFFFu
#define tskIDLE_PRIORITY 0

static inline uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t ticks) { (void)clear; (void)ticks; return 0u; }
static inline void xTaskNotifyGive(TaskHandle_t task) { (void)task; }
static inline BaseType_t xTaskCreate(void (*code)(void *), const char *name, size_t words, void *parameters, int priority, TaskHandle_t *task) {
    (void)code; (void)name; (void)words; (void)parameters; (void)priority;
    *task = task;
    return pdPASS;
}
static inline SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t *storage) { *storage = 1; return storage; }
static inline SemaphoreHandle_t xSemaphoreCreateBinaryStatic(StaticSemaphore_t *storage) { *storage = 0; return storage; }

void vTaskDelay(TickType_t ticks);
BaseType_t xSemaphoreTake(SemaphoreHandle_t lock, TickType_t ticks);
void xSemaphoreGive(SemaphoreHandle_t lock);
#define xSemaphoreGiveFromISR(lock, woken) xSemaphoreGive(lock)

#endif
