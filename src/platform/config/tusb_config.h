#ifndef TUSB_CONFIG_H
#define TUSB_CONFIG_H

/* TinyUSB: one high-speed device port with a single drive on it. */

#define CFG_TUSB_MCU            OPT_MCU_STM32U5
#define CFG_TUSB_OS             OPT_OS_FREERTOS
#define CFG_TUSB_RHPORT0_MODE   (OPT_MODE_DEVICE | OPT_MODE_HIGH_SPEED)

#define CFG_TUD_ENABLED         1
#define CFG_TUD_ENDPOINT0_SIZE  64
#define CFG_TUD_MSC             1
/* Bytes per card access. Larger is faster, and always whole sectors. */
#define CFG_TUD_MSC_EP_BUFSIZE  32768

#endif /* TUSB_CONFIG_H */
