#include "nuno/usb_drive.h"

#include "nuno/board_config.h"
#include "nuno/sd_card.h"

#include "FreeRTOS.h"
#include "semphr.h"
#include "task.h"
#include "tusb.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#define USB_STACK_WORDS (4u * 1024u / sizeof(StackType_t))
#define USB_PRIORITY    (tskIDLE_PRIORITY + 2)
#define SECTOR_SIZE     512u

/* A shared test identity from pid.codes. Fine on your own desk, but a player that
 * is given or sold to anyone needs numbers of its own. */
#define USB_VENDOR_ID   0x1209u
#define USB_PRODUCT_ID  0x0001u

static TaskHandle_t s_task = NULL;
static SemaphoreHandle_t s_card_lock = NULL;
static StaticSemaphore_t s_card_lock_storage;
static bool s_shared = false; /* guarded by s_card_lock */
static atomic_bool s_cable;
static atomic_bool s_ejected;

/* --- Port ------------------------------------------------------------- */

static bool power_port(void) {
    /* The built-in high-speed transceiver runs from the 16 MHz crystal. */
    RCC_PeriphCLKInitTypeDef clock = {0};
    clock.PeriphClockSelection = RCC_PERIPHCLK_USBPHY;
    clock.UsbPhyClockSelection = RCC_USBPHYCLKSOURCE_HSE;
    if (HAL_RCCEx_PeriphCLKConfig(&clock) != HAL_OK) {
        return false;
    }
    __HAL_RCC_SYSCFG_CLK_ENABLE();
    HAL_SYSCFG_SetOTGPHYReferenceClockSelection(SYSCFG_OTG_HS_PHY_CLK_SELECT_1);

    __HAL_RCC_GPIOA_CLK_ENABLE();
    Board_PinAlternate(BOARD_PIN_USB_DM, GPIO_AF10_USB_HS, GPIO_MODE_AF_PP, GPIO_NOPULL, GPIO_SPEED_FREQ_VERY_HIGH);
    Board_PinAlternate(BOARD_PIN_USB_DP, GPIO_AF10_USB_HS, GPIO_MODE_AF_PP, GPIO_NOPULL, GPIO_SPEED_FREQ_VERY_HIGH);

    HAL_PWREx_EnableVddUSB();
    if (HAL_PWREx_EnableUSBHSTranceiverSupply() != HAL_OK) {
        return false;
    }
    uint32_t start = HAL_GetTick();
    while (!(PWR->VOSR & PWR_VOSR_USBBOOSTRDY)) {
        if (HAL_GetTick() - start > 10u) {
            return false;
        }
    }

    __HAL_RCC_USB_OTG_HS_CLK_ENABLE();
    __HAL_RCC_USBPHYC_CLK_ENABLE();
    HAL_SYSCFG_EnableOTGPHY(SYSCFG_OTG_HS_PHY_ENABLE);
    return true;
}

static void unpower_port(void) {
    HAL_SYSCFG_EnableOTGPHY(SYSCFG_OTG_HS_PHY_UNDERRESET);
    __HAL_RCC_USBPHYC_CLK_DISABLE();
    __HAL_RCC_USB_OTG_HS_CLK_DISABLE();
    HAL_PWREx_DisableUSBHSTranceiverSupply();
    HAL_PWREx_DisableVddUSB();
}

void OTG_HS_IRQHandler(void) {
    tusb_int_handler(0u, true);
}

static bool start_port(void) {
    /* The charger already watches the 5 V line, so the port need not. */
    tud_configure_dwc2_t config = CFG_TUD_CONFIGURE_DWC2_DEFAULT;
    config.vbus_sensing = false;
    const tusb_rhport_init_t init = { .role = TUSB_ROLE_DEVICE, .speed = TUSB_SPEED_HIGH };

    HAL_NVIC_SetPriority(OTG_HS_IRQn, BOARD_IRQ_PRIORITY_USB, 0u);
    return power_port() && tud_configure(0u, TUD_CFGID_DWC2, &config) && tusb_init(0u, &init);
}

static void usb_task(void *parameters) {
    (void)parameters;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (!atomic_load(&s_cable)) {
            continue;
        }
        if (start_port()) {
            while (atomic_load(&s_cable)) {
                tud_task_ext(100u, false);
            }
        }
        if (tusb_inited()) {
            (void)tusb_deinit(0u);
        }
        unpower_port();
    }
}

bool UsbDrive_Init(void) {
    s_card_lock = xSemaphoreCreateMutexStatic(&s_card_lock_storage);
    return xTaskCreate(usb_task, "USB", USB_STACK_WORDS, NULL, USB_PRIORITY, &s_task) == pdPASS;
}

void UsbDrive_SetCable(bool present) {
    if (!s_task || atomic_load(&s_cable) == present) {
        return;
    }
    xSemaphoreTake(s_card_lock, portMAX_DELAY);
    s_shared = false;
    if (present) {
        atomic_store(&s_ejected, false);
    }
    atomic_store(&s_cable, present);
    xSemaphoreGive(s_card_lock);
    if (present) {
        xTaskNotifyGive(s_task);
    }
}

bool UsbDrive_IsConfigured(void) {
    return atomic_load(&s_cable) && tud_mounted();
}

bool UsbDrive_IsEjected(void) {
    return atomic_load(&s_ejected);
}

void UsbDrive_ShareCard(bool shared) {
    xSemaphoreTake(s_card_lock, portMAX_DELAY);
    /* An eject can arrive while the App task is opening the card. */
    s_shared = shared && atomic_load(&s_cable) && !atomic_load(&s_ejected);
    xSemaphoreGive(s_card_lock);
}

/* --- Disc dock -------------------------------------------------------- */

static RipStatus s_rip;
static uint32_t s_rip_news;

/* Keep the result through eject, unplug and charging. A host configuring the
 * drive for a new session needs its own screen, even if the App has yet to
 * pick up the previous dock's last message. */
void tud_mount_cb(void) {
    taskENTER_CRITICAL();
    if (!atomic_load(&s_ejected) && s_rip.stage != RIP_STAGE_IDLE) {
        s_rip = (RipStatus){ .magic = RIP_STATUS_MAGIC, .version = RIP_STATUS_VERSION, .stage = RIP_STAGE_IDLE };
        ++s_rip_news;
    }
    taskEXIT_CRITICAL();
}

static bool take_rip(const void *data, size_t size) {
    static RipStatus status; /* only the USB task gets here */
    if (!RipStatus_Read(&status, data, size)) {
        return false;
    }
    taskENTER_CRITICAL();
    s_rip = status;
    ++s_rip_news;
    taskEXIT_CRITICAL();
    return true;
}

bool UsbDrive_GetRip(RipStatus *status, uint32_t *seen) {
    taskENTER_CRITICAL();
    bool news = s_rip_news != *seen;
    if (news) {
        *status = s_rip;
        *seen = s_rip_news;
    }
    taskEXIT_CRITICAL();
    return news;
}

/* --- Drive ------------------------------------------------------------ */

void tud_msc_inquiry_cb(uint8_t lun, uint8_t vendor[8], uint8_t product[16], uint8_t revision[4]) {
    (void)lun;
    memcpy(vendor, "nuno    ", 8u);
    memcpy(product, "nuno mini       ", 16u);
    memcpy(revision, "1.0 ", 4u);
}

static uint32_t sector_count(void) {
    xSemaphoreTake(s_card_lock, portMAX_DELAY);
    uint32_t count = s_shared ? SdCard_SectorCount() : 0u;
    xSemaphoreGive(s_card_lock);
    return count;
}

bool tud_msc_test_unit_ready_cb(uint8_t lun) {
    if (sector_count() == 0u) {
        (void)tud_msc_set_sense(lun, SCSI_SENSE_NOT_READY, 0x3Au, 0x00u); /* no medium */
        return false;
    }
    return true;
}

void tud_msc_capacity_cb(uint8_t lun, uint32_t *block_count, uint16_t *block_size) {
    (void)lun;
    *block_count = sector_count();
    *block_size = SECTOR_SIZE;
}

static bool sync_card(uint8_t lun, bool eject) {
    xSemaphoreTake(s_card_lock, portMAX_DELAY);
    /* An empty drive can be ejected even before the App shares a card. */
    bool ok = s_shared ? SdCard_SyncRaw() : eject;
    if (ok && eject) {
        s_shared = false;
        atomic_store(&s_ejected, true);
    }
    if (!ok) {
        if (!s_shared || !SdCard_Present()) {
            (void)tud_msc_set_sense(lun, SCSI_SENSE_NOT_READY, 0x3Au, 0x00u);
        } else {
            (void)tud_msc_set_sense(lun, SCSI_SENSE_MEDIUM_ERROR, 0x0Cu, 0x00u); /* write error */
        }
    }
    xSemaphoreGive(s_card_lock);
    return ok;
}

bool tud_msc_start_stop_cb(uint8_t lun, uint8_t power_condition, bool start, bool load_eject) {
    (void)power_condition;
    return !load_eject || start || sync_card(lun, true);
}

/* A failed transfer always reaches the computer as "no card": TinyUSB does not pass
 * on a more exact reason. */
static int32_t transfer(bool write, uint32_t sector, uint32_t offset, void *buffer, uint32_t size) {
    if (offset != 0u || size == 0u || size % SECTOR_SIZE != 0u) {
        return TUD_MSC_RET_ERROR; /* cannot happen with a buffer of whole sectors */
    }
    xSemaphoreTake(s_card_lock, portMAX_DELAY);
    bool ok = s_shared && (write ? SdCard_WriteRaw(buffer, sector, size / SECTOR_SIZE)
                                 : SdCard_ReadRaw(buffer, sector, size / SECTOR_SIZE));
    xSemaphoreGive(s_card_lock);
    return ok ? (int32_t)size : TUD_MSC_RET_ERROR;
}

int32_t tud_msc_read10_cb(uint8_t lun, uint32_t lba, uint32_t offset, void *buffer, uint32_t bufsize) {
    (void)lun;
    return transfer(false, lba, offset, buffer, bufsize);
}

int32_t tud_msc_write10_cb(uint8_t lun, uint32_t lba, uint32_t offset, uint8_t *buffer, uint32_t bufsize) {
    (void)lun;
    return transfer(true, lba, offset, buffer, bufsize);
}

int32_t tud_msc_scsi_cb(uint8_t lun, const uint8_t command[16], void *buffer, uint16_t bufsize) {
    if (command[0] == 0x35u) { /* SYNCHRONIZE CACHE */
        return sync_card(lun, false) ? 0 : -1;
    }
    if (command[0] == RIP_STATUS_COMMAND && take_rip(buffer, bufsize)) {
        return bufsize;
    }
    (void)tud_msc_set_sense(lun, SCSI_SENSE_ILLEGAL_REQUEST, 0x20u, 0x00u);
    return -1;
}

/* --- Descriptors ------------------------------------------------------ */

enum { STRING_LANGUAGE, STRING_MAKER, STRING_PRODUCT, STRING_SERIAL };

#define CONFIG_LENGTH (TUD_CONFIG_DESC_LEN + TUD_MSC_DESC_LEN)
#define MAX_POWER_MA  500 /* the charger's limit until it learns better, see power.c */

static const tusb_desc_device_t s_device = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = USB_VENDOR_ID,
    .idProduct = USB_PRODUCT_ID,
    .bcdDevice = 0x0100,
    .iManufacturer = STRING_MAKER,
    .iProduct = STRING_PRODUCT,
    .iSerialNumber = STRING_SERIAL,
    .bNumConfigurations = 1,
};

/* What the port would be at its other speed. */
static const tusb_desc_device_qualifier_t s_qualifier = {
    .bLength = sizeof(tusb_desc_device_qualifier_t),
    .bDescriptorType = TUSB_DESC_DEVICE_QUALIFIER,
    .bcdUSB = 0x0200,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .bNumConfigurations = 1,
};

static const uint8_t s_high_speed[] = {
    TUD_CONFIG_DESCRIPTOR(1, 1, 0, CONFIG_LENGTH, 0x00, MAX_POWER_MA),
    TUD_MSC_DESCRIPTOR(0, 0, 0x01, 0x81, 512),
};
static const uint8_t s_full_speed[] = {
    TUD_CONFIG_DESCRIPTOR(1, 1, 0, CONFIG_LENGTH, 0x00, MAX_POWER_MA),
    TUD_MSC_DESCRIPTOR(0, 0, 0x01, 0x81, 64),
};

const uint8_t *tud_descriptor_device_cb(void) {
    return (const uint8_t *)&s_device;
}

const uint8_t *tud_descriptor_device_qualifier_cb(void) {
    return (const uint8_t *)&s_qualifier;
}

const uint8_t *tud_descriptor_configuration_cb(uint8_t index) {
    (void)index;
    return (tud_speed_get() == TUSB_SPEED_HIGH) ? s_high_speed : s_full_speed;
}

const uint8_t *tud_descriptor_other_speed_configuration_cb(uint8_t index) {
    static uint8_t other[CONFIG_LENGTH];
    (void)index;
    memcpy(other, (tud_speed_get() == TUSB_SPEED_HIGH) ? s_full_speed : s_high_speed, sizeof(other));
    other[1] = TUSB_DESC_OTHER_SPEED_CONFIG;
    return other;
}

const uint16_t *tud_descriptor_string_cb(uint8_t index, uint16_t language) {
    static uint16_t descriptor[1 + 24];
    char text[25] = "";
    (void)language;
    switch (index) {
        case STRING_LANGUAGE:
            descriptor[0] = (uint16_t)((TUSB_DESC_STRING << 8) | 4);
            descriptor[1] = 0x0409u; /* English */
            return descriptor;
        case STRING_MAKER:
            strcpy(text, "nuno");
            break;
        case STRING_PRODUCT:
            strcpy(text, "nuno mini");
            break;
        case STRING_SERIAL: /* lets a computer tell two players apart */
            snprintf(text, sizeof(text), "%08lX%08lX%08lX", (unsigned long)HAL_GetUIDw0(),
                     (unsigned long)HAL_GetUIDw1(), (unsigned long)HAL_GetUIDw2());
            break;
        default:
            return NULL;
    }
    size_t length = strlen(text);
    for (size_t i = 0u; i < length; ++i) {
        descriptor[1u + i] = (uint8_t)text[i];
    }
    descriptor[0] = (uint16_t)((TUSB_DESC_STRING << 8) | (2u * length + 2u));
    return descriptor;
}
