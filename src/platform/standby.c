#include "nuno/standby.h"

#include "nuno/apple_wheel.h"
#include "nuno/board_config.h"
#include "nuno/bq25622.h"
#include "nuno/platform.h"
#include "nuno/power.h"
#include "nuno/sleep.h"

#include "FreeRTOS.h"
#include "task.h"

#include <stdatomic.h>

/* A backup register survives the restart but not a flat battery. */
#define STANDBY_REGISTER (TAMP->BKP0R)
#define STANDBY_MARK     0x6F666620u
#define WAS_PLUGGED      1u
#define WAS_LOCKED       2u
#define WAS_EMPTY        4u
#define STANDBY_FLAGS    (WAS_PLUGGED | WAS_LOCKED | WAS_EMPTY)

/* The watchdog runs even in Stop 2. Periodically check the cell as a fallback
 * for a missing alert, and retry a failed I2C transaction sooner. */
#define CHECK_MS         60000u
#define RETRY_MS         1000u
#define LIMIT_RETRY_MS   100u

/* Long enough for a sliding switch or a plug to stop bouncing, and at most as long
 * as a wheel needs to start up and be understood. */
#define SETTLE_MS     30u
#define SETTLE_MAX_MS 200u
#define POLL_MS       5u

static TaskHandle_t s_waiter;
static atomic_bool s_power_changed;

static void note_change(uint8_t pin) {
    if (pin == PLATFORM_PIN_USB_POWER_N) {
        atomic_store(&s_power_changed, true);
    }
    BaseType_t woken = pdFALSE;
    vTaskNotifyGiveFromISR(s_waiter, &woken);
    portYIELD_FROM_ISR(woken);
}

static void unlock_backup_registers(void) {
    HAL_PWR_EnableBkUpAccess();
    __HAL_RCC_RTCAPB_CLK_ENABLE();
}

void Standby_Enter(bool battery_empty) {
    unlock_backup_registers();
    /* A cable plugged in during the restart is a new connection. */
    STANDBY_REGISTER = STANDBY_MARK |
                       (platform_gpio_read(PLATFORM_PIN_USB_POWER_N) ? 0u : WAS_PLUGGED) |
                       (platform_gpio_read(PLATFORM_PIN_HOLD_N) ? 0u : WAS_LOCKED) |
                       (battery_empty ? WAS_EMPTY : 0u);
    __DSB();
    NVIC_SystemReset();
}

static StandbyInput read_inputs(void) {
    StandbyInput input = {
        .usb = !platform_gpio_read(PLATFORM_PIN_USB_POWER_N),
        .hold = !platform_gpio_read(PLATFORM_PIN_HOLD_N),
    };
    AppleWheel_SetPower(!input.hold, platform_get_time_ms());
    while (AppleWheel_Update(platform_get_time_ms())) {
        input.buttons |= AppleWheel_GetState().buttons;
    }
    return input;
}

/* The switches as they end up, and every button seen on the way. */
static StandbyInput settle(bool *limited) {
    uint8_t buttons = 0u;
    StandbyInput input;
    uint32_t start = platform_get_time_ms(), elapsed;
    do {
        platform_delay_ms(POLL_MS);
        /* A quick reconnect can leave the sampled level unchanged but reset
         * the charger limit. Never debounce away the need to restore it. */
        if (atomic_exchange(&s_power_changed, false)) {
            *limited = Power_RestoreDefaultInput();
        }
        input = read_inputs();
        buttons |= input.buttons;
        elapsed = platform_get_time_ms() - start;
    } while (elapsed < SETTLE_MS ||
             (elapsed < SETTLE_MAX_MS && buttons == 0u && !AppleWheel_IsQuiet()));
    input.buttons = buttons;
    return input;
}

void Standby_Wait(void) {
    unlock_backup_registers();
    uint32_t mark = STANDBY_REGISTER;
    if ((mark & ~STANDBY_FLAGS) != STANDBY_MARK) {
        return;
    }

    s_waiter = xTaskGetCurrentTaskHandle();
    Board_WatchInputs(note_change);
    Standby standby;
    Standby_Init(&standby, &(StandbyInput){
        .usb = (mark & WAS_PLUGGED) != 0u,
        .hold = (mark & WAS_LOCKED) != 0u,
    });
    bool empty = (mark & WAS_EMPTY) != 0u;
    bool requested = false;
    bool changed = true;
    for (;;) {
        Board_FeedWatchdog();
        atomic_store(&s_power_changed, false);
        bool limited = Power_RestoreDefaultInput();
        /* Only a cable can revive an empty player. Do not start the display,
         * audio or a card scan just because the gauge woke us. */
        PowerStandbyStatus status = POWER_STANDBY_EMPTY;
        if (!empty || !platform_gpio_read(PLATFORM_PIN_USB_POWER_N)) {
            StandbyInput input = changed ? settle(&limited) : read_inputs();
            requested |= Standby_ShouldStart(&standby, &input);
            status = Power_CheckStandby();
            if (requested && (status == POWER_STANDBY_READY || status == POWER_STANDBY_POLL)) {
                break;
            }
        }
        empty = status == POWER_STANDBY_EMPTY;
        if (empty) {
            AppleWheel_SetPower(false, platform_get_time_ms());
            if (platform_gpio_read(PLATFORM_PIN_USB_POWER_N)) {
                (void)BQ25622_EnterShipMode(); /* retry if still powered */
            }
        }

        uint32_t wait = limited && status == POWER_STANDBY_READY ? CHECK_MS : RETRY_MS;
        if (!limited && !platform_gpio_read(PLATFORM_PIN_USB_POWER_N)) {
            wait = LIMIT_RETRY_MS;
        }
        Sleep_Release();
        changed = ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(wait)) != 0u;
        Sleep_Hold();
    }
    STANDBY_REGISTER = 0u;
}
