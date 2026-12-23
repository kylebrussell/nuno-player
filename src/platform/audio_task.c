#include "nuno/audio_task.h"
#include "nuno/audio_buffer.h"

#include "FreeRTOS.h"
#include "semphr.h"
#include "task.h"

/*
 * FreeRTOS audio producer task. See nuno/audio_task.h for the model. The work
 * (decode/fill) is portable and lives in AudioBuffer_Service(); this file only
 * provides the platform plumbing: a binary semaphore the DMA ISR gives, and a
 * task that drains it.
 */

/* minimp3 keeps about 21 KB of working data on the stack, and opening the next
 * track happens here too. */
#define AUDIO_PRODUCER_STACK_WORDS (NUNO_DECODER_STACK_BYTES / sizeof(StackType_t))
#define AUDIO_PRODUCER_PRIORITY    (tskIDLE_PRIORITY + 4)  /* above everything else */

static TaskHandle_t s_task = NULL;
static SemaphoreHandle_t s_sem = NULL;
static SemaphoreHandle_t s_lock = NULL;

/*
 * Registered as the AudioBuffer producer wake. Normally runs in the DMA
 * interrupt (reached via AudioBuffer_Done()), but also in a task when the ring
 * is primed before the DMA starts.
 */
static void audio_task_wake(void) {
    if (xPortIsInsideInterrupt()) {
        BaseType_t higher_priority_woken = pdFALSE;
        xSemaphoreGiveFromISR(s_sem, &higher_priority_woken);
        portYIELD_FROM_ISR(higher_priority_woken);
    } else {
        xSemaphoreGive(s_sem);
    }
}

static void audio_producer_task(void *parameters) {
    (void)parameters;
    for (;;) {
        /* Block until the ISR signals a freed buffer, then decode/refill it
         * off the interrupt. AudioBuffer_Service() is a no-op if nothing is
         * pending, so a spurious wake is harmless. */
        if (xSemaphoreTake(s_sem, portMAX_DELAY) == pdTRUE) {
            AudioTask_Lock();
            AudioBuffer_Service();
            AudioTask_Unlock();
        }
    }
}

bool AudioTask_Start(void) {
    if (s_task != NULL) {
        return true;  /* already started */
    }

    s_sem = xSemaphoreCreateBinary();
    s_lock = xSemaphoreCreateMutex();
    if (s_sem == NULL || s_lock == NULL) {
        return false;
    }

    /* Register the wake before the task exists; it only gives the semaphore,
     * which is valid as soon as it is created. */
    AudioBuffer_SetProducerWake(audio_task_wake);

    return xTaskCreate(audio_producer_task, "AudioProd", AUDIO_PRODUCER_STACK_WORDS,
                       NULL, AUDIO_PRODUCER_PRIORITY, &s_task) == pdPASS;
}

void AudioTask_Lock(void) {
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
}

void AudioTask_Unlock(void) {
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
}
