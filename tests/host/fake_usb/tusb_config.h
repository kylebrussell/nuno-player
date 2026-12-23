#ifndef TUSB_CONFIG_H
#define TUSB_CONFIG_H

/* As src/platform/config/tusb_config.h, but on a simulated port and no RTOS. */
#define CFG_TUSB_MCU            OPT_MCU_NONE
#define CFG_TUSB_OS             OPT_OS_NONE
#define CFG_TUSB_RHPORT0_MODE   (OPT_MODE_DEVICE | OPT_MODE_HIGH_SPEED)
#define TUP_DCD_ENDPOINT_MAX    9

#define CFG_TUD_ENABLED         1
#define CFG_TUD_ENDPOINT0_SIZE  64
#define CFG_TUD_MSC             1
#define CFG_TUD_MSC_EP_BUFSIZE  32768

#endif
