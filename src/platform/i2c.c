#include "nuno/platform.h"

#include "nuno/board_config.h"
#include "nuno/cs43131.h"

#include "FreeRTOS.h"
#include "semphr.h"
#include "task.h"

/* 400 kHz from the 16 MHz HSI (RM0456 table of timing examples). */
#define I2C_TIMING_400KHZ 0x10320309u
#define I2C_TIMEOUT_MS    20u

typedef struct {
    I2C_HandleTypeDef hal;
    SemaphoreHandle_t lock;
    StaticSemaphore_t lock_storage;
} Bus;

static Bus s_shared; /* I2C1, 3.3 V: charger, fuel gauge */
static Bus s_dac;    /* I2C3, 1.8 V: DAC */

static Bus *bus_for(uint8_t address) {
    return (address == CS43131_I2C_ADDR) ? &s_dac : &s_shared;
}

static void short_delay(void) {
    for (volatile uint32_t i = 0; i < 200u; ++i) {
    }
}

/* A chip reset halfway through a byte can hold SDA low for ever. Clock it until
 * it lets go, then finish with a STOP. */
static void release_bus(GPIO_TypeDef *scl_port, uint32_t scl,
                        GPIO_TypeDef *sda_port, uint32_t sda) {
    HAL_GPIO_WritePin(scl_port, (uint16_t)scl, GPIO_PIN_SET);
    HAL_GPIO_WritePin(sda_port, (uint16_t)sda, GPIO_PIN_SET);
    Board_PinAlternate(scl_port, scl, 0u, GPIO_MODE_OUTPUT_OD, GPIO_NOPULL, GPIO_SPEED_FREQ_LOW);
    Board_PinAlternate(sda_port, sda, 0u, GPIO_MODE_OUTPUT_OD, GPIO_NOPULL, GPIO_SPEED_FREQ_LOW);
    for (int i = 0; i < 9 && HAL_GPIO_ReadPin(sda_port, (uint16_t)sda) == GPIO_PIN_RESET; ++i) {
        HAL_GPIO_WritePin(scl_port, (uint16_t)scl, GPIO_PIN_RESET);
        short_delay();
        HAL_GPIO_WritePin(scl_port, (uint16_t)scl, GPIO_PIN_SET);
        short_delay();
    }
    HAL_GPIO_WritePin(sda_port, (uint16_t)sda, GPIO_PIN_RESET);
    short_delay();
    HAL_GPIO_WritePin(sda_port, (uint16_t)sda, GPIO_PIN_SET);
    short_delay();
}

static bool start_bus(Bus *bus) {
    if (bus == &s_shared) {
        __HAL_RCC_I2C1_CLK_ENABLE();
        __HAL_RCC_I2C1_FORCE_RESET();
        __HAL_RCC_I2C1_RELEASE_RESET();
        release_bus(BOARD_PIN_I2C1_SCL, BOARD_PIN_I2C1_SDA);
        Board_PinAlternate(BOARD_PIN_I2C1_SCL, GPIO_AF4_I2C1, GPIO_MODE_AF_OD, GPIO_NOPULL, GPIO_SPEED_FREQ_LOW);
        Board_PinAlternate(BOARD_PIN_I2C1_SDA, GPIO_AF4_I2C1, GPIO_MODE_AF_OD, GPIO_NOPULL, GPIO_SPEED_FREQ_LOW);
        bus->hal.Instance = I2C1;
    } else {
        __HAL_RCC_I2C3_CLK_ENABLE();
        __HAL_RCC_I2C3_FORCE_RESET();
        __HAL_RCC_I2C3_RELEASE_RESET();
        release_bus(BOARD_PIN_I2C3_SCL, BOARD_PIN_I2C3_SDA);
        Board_PinAlternate(BOARD_PIN_I2C3_SCL, GPIO_AF4_I2C3, GPIO_MODE_AF_OD, GPIO_NOPULL, GPIO_SPEED_FREQ_LOW);
        Board_PinAlternate(BOARD_PIN_I2C3_SDA, GPIO_AF4_I2C3, GPIO_MODE_AF_OD, GPIO_NOPULL, GPIO_SPEED_FREQ_LOW);
        bus->hal.Instance = I2C3;
    }
    bus->hal.State = HAL_I2C_STATE_RESET;
    bus->hal.Init.Timing = I2C_TIMING_400KHZ;
    bus->hal.Init.AddressingMode = I2C_ADDRESSINGMODE_7BIT;
    bus->hal.Init.DualAddressMode = I2C_DUALADDRESS_DISABLE;
    bus->hal.Init.GeneralCallMode = I2C_GENERALCALL_DISABLE;
    bus->hal.Init.NoStretchMode = I2C_NOSTRETCH_DISABLE;
    return HAL_I2C_Init(&bus->hal) == HAL_OK;
}

bool Board_InitPowerBus(void) {
    if (!s_shared.lock) {
        s_shared.lock = xSemaphoreCreateMutexStatic(&s_shared.lock_storage);
    }
    return s_shared.hal.State == HAL_I2C_STATE_READY || start_bus(&s_shared);
}

/* The 1.8 V rail and VDDIO2 must be up first: the DAC's bus runs from them. */
bool platform_i2c_init(void) {
    bool shared_ok = Board_InitPowerBus();
    s_dac.lock = xSemaphoreCreateMutexStatic(&s_dac.lock_storage);
    bool dac_ok = start_bus(&s_dac);
    return shared_ok && dac_ok;
}

static bool finish(Bus *bus, HAL_StatusTypeDef status) {
    /* A missing acknowledge is an answer; anything else means a stuck bus. */
    if (status != HAL_OK && HAL_I2C_GetError(&bus->hal) != HAL_I2C_ERROR_AF) {
        (void)start_bus(bus);
    }
    xSemaphoreGive(bus->lock);
    return status == HAL_OK;
}

bool platform_i2c_write(uint8_t addr, const uint8_t *data, size_t len) {
    Bus *bus = bus_for(addr);
    xSemaphoreTake(bus->lock, portMAX_DELAY);
    return finish(bus, HAL_I2C_Master_Transmit(&bus->hal, (uint16_t)(addr << 1),
                                               (uint8_t *)data, (uint16_t)len,
                                               I2C_TIMEOUT_MS));
}

bool platform_i2c_read(uint8_t addr, uint8_t *data, size_t len) {
    Bus *bus = bus_for(addr);
    xSemaphoreTake(bus->lock, portMAX_DELAY);
    return finish(bus, HAL_I2C_Master_Receive(&bus->hal, (uint16_t)(addr << 1), data,
                                              (uint16_t)len, I2C_TIMEOUT_MS));
}

bool platform_i2c_write_read(uint8_t addr, const uint8_t *reg, size_t reg_len,
                             uint8_t *data, size_t len) {
    if (reg_len != 1u && reg_len != 2u) {
        return false;
    }
    uint16_t address = (reg_len == 1u) ? reg[0] : (uint16_t)((reg[0] << 8) | reg[1]);
    Bus *bus = bus_for(addr);
    xSemaphoreTake(bus->lock, portMAX_DELAY);
    return finish(bus, HAL_I2C_Mem_Read(&bus->hal, (uint16_t)(addr << 1), address,
                                        (reg_len == 1u) ? I2C_MEMADD_SIZE_8BIT
                                                        : I2C_MEMADD_SIZE_16BIT,
                                        data, (uint16_t)len, I2C_TIMEOUT_MS));
}

/* --- Time ------------------------------------------------------------- */

void platform_delay_ms(uint32_t ms) {
    /* One extra tick, because the current one is already partly over. */
    vTaskDelay(pdMS_TO_TICKS(ms) + 1u);
}

uint32_t platform_get_time_ms(void) {
    return HAL_GetTick();
}
