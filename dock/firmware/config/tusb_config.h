#ifndef TUSB_CONFIG_H
#define TUSB_CONFIG_H

/* TinyUSB: a high-speed host with one hub, and on that the CD drive and the player. */
#define CFG_TUSB_MCU              OPT_MCU_STM32U5
#define CFG_TUSB_OS               OPT_OS_FREERTOS

#define CFG_TUH_ENABLED           1
#define CFG_TUSB_RHPORT0_MODE     (OPT_MODE_HOST | OPT_MODE_HIGH_SPEED)
#define CFG_TUH_MAX_SPEED         OPT_MODE_HIGH_SPEED

/* The controller fetches the data itself. Without that, every "not yet" from a drive
 * that is searching would interrupt the processor. */
#define CFG_TUH_DWC2_DMA_ENABLE   1
#define CFG_TUH_DWC2_SLAVE_ENABLE 1 /* the code for both; the chip decides */

#define CFG_TUH_HUB               1
#define CFG_TUH_DEVICE_MAX        4
#define CFG_TUH_ENUMERATION_BUFSIZE 512
#define CFG_TUH_API_EDPT_XFER     1
/* Its own drive class (CFG_TUH_MSC) stays off: usb_ports.c says why. */

#endif /* TUSB_CONFIG_H */
