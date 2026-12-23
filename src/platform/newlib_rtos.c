/*
 * The heap that newlib's malloc() takes from, and its locks, backed by FreeRTOS.
 * The dock's firmware uses this file too.
 */

#include "FreeRTOS.h"
#include "semphr.h"
#include "task.h"

#include <errno.h>
#include <reent.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/lock.h>

void *_sbrk(ptrdiff_t increment);

/* --- Heap ------------------------------------------------------------- */

/* Interrupts keep using the start-up stack at the top of RAM. */
#define INTERRUPT_STACK_BYTES 4096u

void *_sbrk(ptrdiff_t increment) {
    extern char _end[], _estack[]; /* from the linker script */
    static uintptr_t s_top = 0u;

    if (s_top == 0u) {
        s_top = (uintptr_t)_end;
    }
    uintptr_t limit = (uintptr_t)_estack - INTERRUPT_STACK_BYTES;
    if (increment > (ptrdiff_t)(limit - s_top)) {
        errno = ENOMEM;
        return (void *)-1;
    }
    uintptr_t previous = s_top;
    s_top += (uintptr_t)increment;
    return (void *)previous;
}

/* --- Locks ------------------------------------------------------------ */

static bool scheduler_started(void) {
    return xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED;
}

/* FreeRTOS allocates (heap_3) with the scheduler suspended, where a mutex could
 * not be waited for, so malloc uses the same kind of lock. It nests. */
void __malloc_lock(struct _reent *reent) {
    (void)reent;
    if (scheduler_started()) {
        vTaskSuspendAll();
    }
}

void __malloc_unlock(struct _reent *reent) {
    (void)reent;
    if (scheduler_started()) {
        (void)xTaskResumeAll();
    }
}

struct __lock {
    SemaphoreHandle_t handle;
    StaticSemaphore_t storage;
};

struct __lock __lock___sfp_recursive_mutex;
struct __lock __lock___atexit_recursive_mutex;
struct __lock __lock___at_quick_exit_mutex;
struct __lock __lock___malloc_recursive_mutex;
struct __lock __lock___env_recursive_mutex;
struct __lock __lock___tz_mutex;
struct __lock __lock___dd_hash_mutex;
struct __lock __lock___arc4random_mutex;

/* All locks are recursive, which also serves the callers that do not need it.
 * The static ones above are created on first use. */
static void create(struct __lock *lock) {
    taskENTER_CRITICAL();
    if (!lock->handle) {
        lock->handle = xSemaphoreCreateRecursiveMutexStatic(&lock->storage);
    }
    taskEXIT_CRITICAL();
}

static int acquire(struct __lock *lock, TickType_t ticks) {
    if (!scheduler_started()) {
        return 1;
    }
    if (!lock->handle) {
        create(lock);
    }
    return xSemaphoreTakeRecursive(lock->handle, ticks) == pdTRUE;
}

static void release(struct __lock *lock) {
    if (scheduler_started() && lock->handle) {
        (void)xSemaphoreGiveRecursive(lock->handle);
    }
}

void __retarget_lock_init_recursive(_LOCK_T *lock) {
    struct __lock *created = pvPortMalloc(sizeof(*created));
    configASSERT(created);
    created->handle = xSemaphoreCreateRecursiveMutexStatic(&created->storage);
    *lock = created;
}

void __retarget_lock_close_recursive(_LOCK_T lock) {
    vSemaphoreDelete(lock->handle);
    vPortFree(lock);
}

void __retarget_lock_init(_LOCK_T *lock) { __retarget_lock_init_recursive(lock); }
void __retarget_lock_close(_LOCK_T lock) { __retarget_lock_close_recursive(lock); }
void __retarget_lock_acquire(_LOCK_T lock) { (void)acquire(lock, portMAX_DELAY); }
void __retarget_lock_acquire_recursive(_LOCK_T lock) { (void)acquire(lock, portMAX_DELAY); }
int __retarget_lock_try_acquire(_LOCK_T lock) { return acquire(lock, 0u); }
int __retarget_lock_try_acquire_recursive(_LOCK_T lock) { return acquire(lock, 0u); }
void __retarget_lock_release(_LOCK_T lock) { release(lock); }
void __retarget_lock_release_recursive(_LOCK_T lock) { release(lock); }
