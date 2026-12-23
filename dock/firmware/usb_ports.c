#include "usb_ports.h"

#include "front.h"
#include "pins.h"
#include "usb_job.h"

#include "FreeRTOS.h"
#include "semphr.h"
#include "task.h"

#include "tusb.h"
#include "host/hcd.h"
#include "host/usbh_pvt.h"

#include <stdatomic.h>
#include <string.h>

/*
 * TinyUSB looks after the hub and tells us which drives there are. Its own class for
 * drives is not used: it keeps asking a CD drive without a disc whether it is ready,
 * and lets nothing else on the hub start meanwhile. So this is a class of our own that
 * only opens the two pipes. What goes through them is in core/bot.c.
 *
 * Everything that touches TinyUSB runs in its task. The copying asks for one transfer
 * at a time and waits for the answer.
 */

#define PORTS        2u
#define PORT_CD      0u  /* the hub's port 1 */
#define PORT_PLAYER  1u  /* and port 2 */
#define PACKET       512u
#define LARGEST      65024u
#define CONTROL_MS   2000u
#define CARD_TRY_MS  400u

typedef enum { JOB_IN, JOB_OUT, JOB_CLEAR_IN, JOB_CLEAR_OUT, JOB_RESET } JobKind;

typedef struct {
    /* Set by the USB task. */
    _Atomic uint8_t address;       /* 0 = nothing there */
    _Atomic uint32_t arrivals;
    uint8_t root, interface, in, out;
    uint16_t in_packet;

    /* The one transfer. */
    JobKind kind;
    void *data;
    uint32_t size;
    UsbJob job;
    PipeResult result;
    uint32_t moved;
    SemaphoreHandle_t done;
    StaticSemaphore_t done_storage;

    uint32_t adopted;              /* the arrival that `bot` talks to */
    BotDevice bot;
    _Alignas(4) uint8_t bounce[PACKET];
} Port;

static Port s_ports[PORTS];

static Port *port_of(uint8_t address) {
    for (unsigned i = 0; i < PORTS; i++) {
        if (address != 0u && s_ports[i].address == address) {
            return &s_ports[i];
        }
    }
    return NULL;
}

/* --- In the USB task -------------------------------------------------- */

static void answer(Port *port, PipeResult result, uint32_t moved) {
    port->result = result;
    port->moved = moved;
    (void)xSemaphoreGive(port->done);
}

static void transfer_done(tuh_xfer_t *xfer) {
    Port *port = port_of(xfer->daddr);
    if (!port || !UsbJob_Complete(&port->job, xfer->user_data)) {
        return;
    }
    PipeResult result = xfer->result == XFER_RESULT_SUCCESS ? PIPE_OK
                      : xfer->result == XFER_RESULT_STALLED ? PIPE_STALLED : PIPE_TROUBLE;
    if (result == PIPE_OK && (port->kind == JOB_CLEAR_IN || port->kind == JOB_CLEAR_OUT)) {
        /* Both ends start counting packets afresh. */
        (void)hcd_edpt_clear_stall(port->root, xfer->daddr, port->kind == JOB_CLEAR_IN ? port->in : port->out);
    }
    answer(port, result, xfer->actual_len);
}

static void start_job(void *parameter) {
    Port *port = parameter;
    uint32_t job = UsbJob_Start(&port->job);
    if (atomic_load(&port->job.cancelled)) {
        return; /* timed out in the queue; the task will recover it */
    }
    uint8_t address = port->address;
    if (address == 0u || port->arrivals != port->adopted) {
        if (UsbJob_Complete(&port->job, job)) {
            answer(port, PIPE_GONE, 0u);
        }
        return;
    }
    tuh_xfer_t xfer = { .daddr = address, .complete_cb = transfer_done, .user_data = job };
    tusb_control_request_t request = {0};
    bool started;
    if (port->kind == JOB_IN || port->kind == JOB_OUT) {
        xfer.ep_addr = port->kind == JOB_IN ? port->in : port->out;
        xfer.buffer = port->data;
        xfer.buflen = port->size;
        started = tuh_edpt_xfer(&xfer);
    } else {
        if (port->kind == JOB_RESET) {
            request.bmRequestType = 0x21u; /* to the interface, a class request */
            request.bRequest = 0xFFu;
            request.wIndex = port->interface;
        } else {
            request.bmRequestType = 0x02u; /* to an endpoint */
            request.bRequest = TUSB_REQ_CLEAR_FEATURE;
            request.wValue = TUSB_REQ_FEATURE_EDPT_HALT;
            request.wIndex = port->kind == JOB_CLEAR_IN ? port->in : port->out;
        }
        xfer.setup = &request; /* copied at once */
        started = tuh_control_xfer(&xfer);
    }
    if (!started && UsbJob_Complete(&port->job, job)) {
        answer(port, PIPE_TROUBLE, 0u);
    }
}

static bool class_nothing(void) {
    return true;
}

static uint16_t class_open(uint8_t root, uint8_t address, const tusb_desc_interface_t *interface, uint16_t room) {
    tuh_bus_info_t place;
    if (interface->bInterfaceClass != TUSB_CLASS_MSC || interface->bInterfaceProtocol != 0x50u /* bulk only */ ||
        !tuh_bus_info_get(address, &place) || place.hub_addr == 0u || place.hub_port == 0u || place.hub_port > PORTS) {
        return 0u;
    }
    Port *port = &s_ports[place.hub_port - 1u];
    const uint8_t *start = (const uint8_t *)interface, *end = start + room;
    const tusb_desc_endpoint_t *pipes[2] = { NULL, NULL };
    const uint8_t *at = start + interface->bLength;
    while (at + 2 <= end && at[0] >= 2u && at + at[0] <= end && at[1] != TUSB_DESC_INTERFACE && !(pipes[0] && pipes[1])) {
        const tusb_desc_endpoint_t *pipe = (const tusb_desc_endpoint_t *)at;
        if (at[1] == TUSB_DESC_ENDPOINT && pipe->bmAttributes.xfer == TUSB_XFER_BULK) {
            pipes[tu_edpt_dir(pipe->bEndpointAddress)] = pipe;
        }
        at += at[0];
    }
    if (!pipes[TUSB_DIR_IN] || !pipes[TUSB_DIR_OUT] || !tuh_edpt_open(address, pipes[TUSB_DIR_IN]) ||
        !tuh_edpt_open(address, pipes[TUSB_DIR_OUT])) {
        return 0u;
    }
    port->root = root;
    port->interface = interface->bInterfaceNumber;
    port->in = pipes[TUSB_DIR_IN]->bEndpointAddress;
    port->out = pipes[TUSB_DIR_OUT]->bEndpointAddress;
    port->in_packet = tu_edpt_packet_size(pipes[TUSB_DIR_IN]);
    port->address = address;
    return (uint16_t)(at - start);
}

static bool class_ready(uint8_t address, uint8_t interface) {
    Port *port = port_of(address);
    if (port) {
        port->arrivals++;
    }
    usbh_driver_set_config_complete(address, interface);
    return true;
}

static bool class_transfer(uint8_t address, uint8_t endpoint, xfer_result_t result, uint32_t moved) {
    (void)address, (void)endpoint, (void)result, (void)moved;
    return true; /* ours all have a callback */
}

static void class_close(uint8_t address) {
    Port *port = port_of(address);
    if (port) {
        port->address = 0u;
        /* TinyUSB calls close before closing the controller endpoints. */
        if (port->job.active) {
            atomic_store(&port->job.cancelled, true);
        }
    }
}

const usbh_class_driver_t *usbh_app_driver_get_cb(uint8_t *count) {
    static const usbh_class_driver_t driver = {
        .name = "drive", .init = class_nothing, .deinit = class_nothing, .open = class_open,
        .set_config = class_ready, .xfer_cb = class_transfer, .close = class_close,
    };
    *count = 1u;
    return &driver;
}

static void start_host(void) {
    const tusb_rhport_init_t init = { .role = TUSB_ROLE_HOST, .speed = TUSB_SPEED_HIGH };
    HAL_NVIC_SetPriority(OTG_HS_IRQn, IRQ_PRIORITY_USB, 0u);
    if (!tusb_init(0u, &init)) {
        Board_Fault();
    }
    HAL_GPIO_WritePin(PIN_HUB_RESET_N, GPIO_PIN_SET);
}

/* TinyUSB 0.21's DWC2 abort requests a halt but doesn't wait for it. On a
 * timeout or mid-transfer detach reset the host outside tuh_task_ext, so no
 * queued event can pick up a later transfer's callback. Both drives re-enumerate. */
static void reset_host(void) {
    HAL_GPIO_WritePin(PIN_HUB_RESET_N, GPIO_PIN_RESET);
    if (!tusb_deinit(0u)) { /* waits for AHB idle, resets the core and deletes the event queues */
        Board_Fault();
    }
    __HAL_RCC_USB_OTG_HS_FORCE_RESET();
    __DSB();
    __HAL_RCC_USB_OTG_HS_RELEASE_RESET();
    HAL_NVIC_ClearPendingIRQ(OTG_HS_IRQn);
    start_host();
}

static void usb_task(void *parameters) {
    (void)parameters;
    start_host();
    for (;;) {
        tuh_task_ext(20u, false);
        for (unsigned i = 0; i < PORTS; i++) {
            Port *port = &s_ports[i];
            if (UsbJob_Recover(&port->job, reset_host)) {
                answer(port, PIPE_GONE, 0u);
            }
        }
    }
}

void OTG_HS_IRQHandler(void) {
    tusb_int_handler(0u, true);
}

/* --- In the task that copies ------------------------------------------ */

static PipeResult do_job(Port *port, JobKind kind, void *data, uint32_t size, uint32_t *moved, uint32_t timeout_ms) {
    Front_Alive();
    atomic_store(&port->job.cancelled, false);
    port->kind = kind;
    port->data = data;
    port->size = size;
    usbh_defer_func(start_job, port, false);
    if (xSemaphoreTake(port->done, pdMS_TO_TICKS(timeout_ms)) != pdTRUE) {
        atomic_store(&port->job.cancelled, true);
        /* A completion may already be on its way. Otherwise the USB task
         * releases us only after the controller and event queues are reset. */
        if (xSemaphoreTake(port->done, pdMS_TO_TICKS(CONTROL_MS)) != pdTRUE) {
            Board_Fault(); /* never return memory that DMA might still own */
        }
    }
    if (moved) {
        *moved = port->moved;
    }
    return port->result;
}

/* The controller stores whole packets at word boundaries, so whatever is smaller or
 * lies elsewhere goes through `bounce`. */
static PipeResult bulk(void *context, bool in, void *data, uint32_t size, uint32_t *moved, uint32_t timeout_ms) {
    Port *port = context;
    uint8_t *at = data;
    bool aligned = ((uintptr_t)data & 3u) == 0u;
    *moved = 0u;
    while (size > 0u) {
        uint32_t part, asked, got = 0;
        PipeResult result;
        if (aligned && (!in || size >= PACKET)) {
            part = asked = !in ? (size < LARGEST ? size : LARGEST) : size < LARGEST ? size - size % PACKET : LARGEST;
            result = do_job(port, in ? JOB_IN : JOB_OUT, at, part, &got, timeout_ms);
        } else {
            part = asked = size < PACKET ? size : PACKET;
            if (in) { /* room for a whole packet, should it send more than it was asked for */
                asked = (part + port->in_packet - 1u) / port->in_packet * port->in_packet;
            } else {
                memcpy(port->bounce, at, part);
            }
            result = do_job(port, in ? JOB_IN : JOB_OUT, port->bounce, asked, &got, timeout_ms);
            got = got < part ? got : part;
            if (in && result == PIPE_OK) {
                memcpy(at, port->bounce, got);
            }
        }
        if (result != PIPE_OK) {
            return result;
        }
        *moved += got;
        at += got;
        size -= got;
        if (got < part) {
            break; /* that was all it has */
        }
    }
    return PIPE_OK;
}

static bool clear_stall(void *context, bool in) {
    return do_job(context, in ? JOB_CLEAR_IN : JOB_CLEAR_OUT, NULL, 0u, NULL, CONTROL_MS) == PIPE_OK;
}

static bool reset(void *context) {
    return do_job(context, JOB_RESET, NULL, 0u, NULL, CONTROL_MS) == PIPE_OK;
}

/* True if this is a new arrival since the last call. */
static bool adopt(Port *port) {
    uint32_t arrivals = port->arrivals;
    if (arrivals == port->adopted) {
        return false;
    }
    port->adopted = arrivals;
    port->bot = (BotDevice){ .context = port, .bulk = bulk, .clear_stall = clear_stall, .reset = reset };
    return true;
}

MmcDrive *UsbPorts_CdDrive(void) {
    static MmcDrive drive;
    Port *port = &s_ports[PORT_CD];
    if (port->address == 0u || port->arrivals == 0u) {
        return NULL;
    }
    if (adopt(port)) {
        CdDrive_Init(&drive, &port->bot);
    }
    return &drive;
}

CardDrive *UsbPorts_Card(void) {
    static CardDrive card;
    static CardState state;
    static uint32_t tried;
    Port *port = &s_ports[PORT_PLAYER];
    if (port->address == 0u || port->arrivals == 0u) {
        return NULL;
    }
    if (adopt(port)) {
        state = CARD_WAIT;
        tried = xTaskGetTickCount() - CARD_TRY_MS;
    }
    if (state == CARD_WAIT && xTaskGetTickCount() - tried >= CARD_TRY_MS) {
        tried = xTaskGetTickCount();
        state = CardDrive_Open(&card, &port->bot);
        if (state == CARD_GONE) {
            state = CARD_WAIT; /* its next arrival will tell */
        }
    }
    return state == CARD_READY ? &card : NULL;
}

void UsbPorts_Restart(void) {
    HAL_GPIO_WritePin(PIN_HUB_RESET_N, GPIO_PIN_RESET);
    vTaskDelay(pdMS_TO_TICKS(20u));
    HAL_GPIO_WritePin(PIN_HUB_RESET_N, GPIO_PIN_SET);
}

/* The built-in high-speed transceiver runs from the 16 MHz crystal, as in the player. */
static bool power_port(void) {
    RCC_PeriphCLKInitTypeDef clock = { .PeriphClockSelection = RCC_PERIPHCLK_USBPHY, .UsbPhyClockSelection = RCC_USBPHYCLKSOURCE_HSE };
    if (HAL_RCCEx_PeriphCLKConfig(&clock) != HAL_OK) {
        return false;
    }
    __HAL_RCC_SYSCFG_CLK_ENABLE();
    HAL_SYSCFG_SetOTGPHYReferenceClockSelection(SYSCFG_OTG_HS_PHY_CLK_SELECT_1);
    Pin_Setup(PIN_USB_DM, GPIO_MODE_AF_PP, GPIO_NOPULL, GPIO_SPEED_FREQ_VERY_HIGH, GPIO_AF10_USB_HS);
    Pin_Setup(PIN_USB_DP, GPIO_MODE_AF_PP, GPIO_NOPULL, GPIO_SPEED_FREQ_VERY_HIGH, GPIO_AF10_USB_HS);
    HAL_PWREx_EnableVddUSB();
    if (HAL_PWREx_EnableUSBHSTranceiverSupply() != HAL_OK) {
        return false;
    }
    for (uint32_t start = HAL_GetTick(); !(PWR->VOSR & PWR_VOSR_USBBOOSTRDY);) {
        if (HAL_GetTick() - start > 10u) {
            return false;
        }
    }
    __HAL_RCC_USB_OTG_HS_CLK_ENABLE();
    __HAL_RCC_USBPHYC_CLK_ENABLE();
    HAL_SYSCFG_EnableOTGPHY(SYSCFG_OTG_HS_PHY_ENABLE);
    return true;
}

bool UsbPorts_Start(void) {
    static StaticTask_t task;
    static StackType_t stack[1024];
    for (unsigned i = 0; i < PORTS; i++) {
        s_ports[i].done = xSemaphoreCreateBinaryStatic(&s_ports[i].done_storage);
    }
    return power_port() && xTaskCreateStatic(usb_task, "usb", 1024u, NULL, 3u, stack, &task) != NULL;
}
