#ifndef FREERTOS_CONFIG_H
#define FREERTOS_CONFIG_H

/* FreeRTOS on the STM32U5A5 (Cortex-M33, TrustZone left disabled). */

#include <stdint.h>
extern uint32_t SystemCoreClock;
extern void Board_Fault(void) __attribute__((noreturn));

/* Core */
#define configENABLE_FPU                        1
#define configENABLE_MPU                        0
#define configENABLE_TRUSTZONE                  0
#define configRUN_FREERTOS_SECURE_ONLY          0

/* Scheduler */
#define configCPU_CLOCK_HZ                      SystemCoreClock
#define configTICK_RATE_HZ                      1000
#define configTICK_TYPE_WIDTH_IN_BITS           TICK_TYPE_WIDTH_32_BITS
#define configUSE_PREEMPTION                    1
#define configUSE_TIME_SLICING                  1
#define configMAX_PRIORITIES                    5
#define configMINIMAL_STACK_SIZE                256
#define configMAX_TASK_NAME_LEN                 12
#define configUSE_TASK_NOTIFICATIONS            1
#define configUSE_MUTEXES                       1
#define configUSE_RECURSIVE_MUTEXES             1
#define configUSE_NEWLIB_REENTRANT              1
#define configUSE_TIMERS                        0

/* Memory: heap_3, which is malloc() */
#define configSUPPORT_DYNAMIC_ALLOCATION        1
#define configSUPPORT_STATIC_ALLOCATION         1
#define configKERNEL_PROVIDED_STATIC_MEMORY     1

/* Hooks and checks */
#define configUSE_IDLE_HOOK                     1
#define configUSE_TICK_HOOK                     0
#define configUSE_MALLOC_FAILED_HOOK            1
#define configCHECK_FOR_STACK_OVERFLOW          2
#define configASSERT(x)                         do { if (!(x)) { Board_Fault(); } } while (0)

/* Interrupts with a priority number below 5 may not call FreeRTOS. The U5 has
 * four priority bits, held in the top of the byte. */
#define configKERNEL_INTERRUPT_PRIORITY         (15 << 4)
#define configMAX_SYSCALL_INTERRUPT_PRIORITY    (5 << 4)

/* Stop 2 between events, see src/platform/sleep.c. Shorter gaps are not worth
 * the 2 ms it takes to restart the clocks. */
extern void Sleep_SuppressTicks(uint32_t ticks);
#define configUSE_TICKLESS_IDLE                 2
#define configEXPECTED_IDLE_TIME_BEFORE_SLEEP   20
#define portSUPPRESS_TICKS_AND_SLEEP(ticks)     Sleep_SuppressTicks(ticks)

#define INCLUDE_vTaskDelay                      1
#define INCLUDE_xTaskDelayUntil                 1
#define INCLUDE_vTaskSuspend                    1
#define INCLUDE_xTaskGetSchedulerState          1
#define INCLUDE_uxTaskGetStackHighWaterMark     1

#endif /* FREERTOS_CONFIG_H */
