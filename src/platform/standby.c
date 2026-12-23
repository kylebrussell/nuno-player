#include "nuno/standby.h"

#include "nuno/apple_wheel.h"
#include "nuno/board_config.h"
#include "nuno/platform.h"
#include "nuno/sleep.h"

/* A backup register survives the restart but not a flat battery. */
#define STANDBY_REGISTER (TAMP->BKP0R)
#define STANDBY_MARK     0x6F666621u

/* Long enough for a sliding switch or a plug to stop bouncing, and at most as long
 * as a wheel needs to start up and be understood. */
#define SETTLE_MS     30u
#define SETTLE_MAX_MS 200u
#define POLL_MS       5u

static volatile bool s_changed;

static void note_change(uint8_t pin) {
    (void)pin;
    s_changed = true;
}

static void unlock_backup_registers(void) {
    HAL_PWR_EnableBkUpAccess();
    __HAL_RCC_RTCAPB_CLK_ENABLE();
}

void Standby_Enter(void) {
    unlock_backup_registers();
    STANDBY_REGISTER = STANDBY_MARK;
    __DSB();
    NVIC_SystemReset();
}

static StandbyInput read_inputs(void) {
    StandbyInput input = {
        .usb = !platform_gpio_read(PLATFORM_PIN_USB_POWER_N),
        .hold = !platform_gpio_read(PLATFORM_PIN_HOLD_N),
        .battery_low = !platform_gpio_read(PLATFORM_PIN_BATTERY_LOW_N),
    };
    AppleWheel_SetPower(!input.hold, HAL_GetTick());
    while (AppleWheel_Update(HAL_GetTick())) {
        input.buttons |= AppleWheel_GetState().buttons;
    }
    return input;
}

/* The switches as they end up, and every button seen on the way. */
static StandbyInput settle(void) {
    uint8_t buttons = 0u;
    StandbyInput input;
    uint32_t start = HAL_GetTick(), elapsed;
    do {
        HAL_Delay(POLL_MS);
        input = read_inputs();
        buttons |= input.buttons;
        elapsed = HAL_GetTick() - start;
    } while (elapsed < SETTLE_MS ||
             (elapsed < SETTLE_MAX_MS && buttons == 0u && !AppleWheel_IsQuiet()));
    input.buttons = buttons;
    return input;
}

static void sleep_until_change(void) {
    __disable_irq();
    if (!s_changed) {
        HAL_SuspendTick();
        HAL_NVIC_ClearPendingIRQ(TIM7_IRQn);
        Sleep_Stop2();
        HAL_ResumeTick();
    }
    __enable_irq(); /* the interrupt that ended the sleep runs now */
    __ISB();
    s_changed = false;
}

void Standby_Wait(void) {
    unlock_backup_registers();
    if (STANDBY_REGISTER != STANDBY_MARK) {
        return;
    }

    Board_WatchInputs(note_change);
    Standby standby;
    StandbyInput input = settle();
    Standby_Init(&standby, &input);
    while (!Standby_ShouldStart(&standby, &input)) {
        sleep_until_change();
        input = settle();
    }
    STANDBY_REGISTER = 0u;
}
