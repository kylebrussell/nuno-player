/* The USB drive as a computer sees it: TinyUSB and the USB and SD drivers on
 * a simulated port, with a memory card made of RAM. */

#include "../../src/platform/usb_drive.c"

#include "nuno/platform.h"
#include "nuno/sleep.h"
#include "device/dcd.h"
#include "unity.h"

#include <stdlib.h>

#define SECTORS 4096u

static uint32_t s_now;
static bool s_sleep_held;

uint32_t HAL_GetTick(void) { return s_now; }
void vTaskDelay(TickType_t ticks) { s_now += ticks; }
void platform_delay_ms(uint32_t ms) { s_now += ms; }
void Sleep_Hold(void) { TEST_ASSERT_FALSE(s_sleep_held); s_sleep_held = true; }
void Sleep_Release(void) { TEST_ASSERT_TRUE(s_sleep_held); s_sleep_held = false; }

BaseType_t xSemaphoreTake(SemaphoreHandle_t lock, TickType_t ticks) {
    if (!*lock) {
        TEST_ASSERT_NOT_EQUAL(portMAX_DELAY, ticks); /* recursive lock */
        s_now += ticks;
        return pdFALSE;
    }
    *lock = 0;
    return pdTRUE;
}
void xSemaphoreGive(SemaphoreHandle_t lock) {
    TEST_ASSERT_EQUAL(0, *lock);
    *lock = 1;
}

/* --- Card: DMA completes immediately, programming can take longer ------ */

static uint8_t s_card[SECTORS * SECTOR_SIZE];
static bool s_card_present, s_card_fails, s_status_error;
static uint32_t s_write_ms, s_busy_ms;

bool platform_gpio_read(uint8_t pin) {
    TEST_ASSERT_EQUAL(PLATFORM_PIN_SD_DETECT_N, pin);
    return !s_card_present;
}
void platform_gpio_write(uint8_t pin, bool state) { (void)pin; (void)state; }
HAL_StatusTypeDef HAL_SD_GetCardInfo(SD_HandleTypeDef *sd, HAL_SD_CardInfoTypeDef *info) {
    (void)sd;
    info->LogBlockNbr = SECTORS;
    return HAL_OK;
}
uint32_t HAL_SD_GetCardState(SD_HandleTypeDef *sd) {
    /* The HAL keeps status errors until the next DMA transfer starts. */
    if (s_status_error) sd->ErrorCode = 1u;
    if (s_busy_ms) {
        --s_busy_ms;
        return HAL_SD_CARD_PROGRAMMING;
    }
    return HAL_SD_CARD_TRANSFER;
}
uint32_t HAL_SD_GetError(const SD_HandleTypeDef *sd) {
    return sd->ErrorCode;
}
HAL_StatusTypeDef HAL_SD_ReadBlocks_DMA(SD_HandleTypeDef *sd, uint8_t *data, uint32_t sector, uint32_t count) {
    sd->ErrorCode = HAL_SD_ERROR_NONE;
    if (!s_card_present || s_card_fails || sector >= SECTORS || count > SECTORS - sector) {
        sd->ErrorCode = 1u;
        return HAL_ERROR;
    }
    memcpy(data, s_card + sector * SECTOR_SIZE, count * SECTOR_SIZE);
    HAL_SD_RxCpltCallback(sd);
    return HAL_OK;
}
HAL_StatusTypeDef HAL_SD_WriteBlocks_DMA(SD_HandleTypeDef *sd, const uint8_t *data, uint32_t sector, uint32_t count) {
    sd->ErrorCode = HAL_SD_ERROR_NONE;
    if (!s_card_present || s_card_fails || sector >= SECTORS || count > SECTORS - sector) {
        sd->ErrorCode = 1u;
        return HAL_ERROR;
    }
    memcpy(s_card + sector * SECTOR_SIZE, data, count * SECTOR_SIZE);
    s_busy_ms = s_write_ms;
    HAL_SD_TxCpltCallback(sd);
    return HAL_OK;
}

/* --- Simulated port: one pending transfer per endpoint and direction ---- */

typedef struct {
    bool active, stalled;
    uint8_t *buffer;
    uint16_t length;
} Pipe;
static Pipe s_pipes[3][2];
static bool s_connected;

uint32_t tusb_time_millis_api(void) { static uint32_t now; return ++now; }
bool dcd_configure(uint8_t port, uint32_t id, const void *settings) {
    (void)port;
    /* The board has no 5 V sensing on the port itself. */
    return id == TUD_CFGID_DWC2 && !((const tud_configure_param_t *)settings)->dwc2.vbus_sensing;
}
bool dcd_init(uint8_t port, const tusb_rhport_init_t *init) { (void)port; (void)init; s_connected = true; return true; }
bool dcd_deinit(uint8_t port) { (void)port; return true; }
void dcd_int_handler(uint8_t port) { (void)port; }
void dcd_int_enable(uint8_t port) { (void)port; }
void dcd_int_disable(uint8_t port) { (void)port; }
void dcd_connect(uint8_t port) { (void)port; s_connected = true; }
void dcd_disconnect(uint8_t port) { (void)port; s_connected = false; }
void dcd_remote_wakeup(uint8_t port) { (void)port; }
void dcd_sof_enable(uint8_t port, bool on) { (void)port; (void)on; }
void dcd_set_address(uint8_t port, uint8_t address) { (void)address; dcd_edpt_xfer(port, 0x80, NULL, 0, false); }
bool dcd_edpt_open(uint8_t port, const tusb_desc_endpoint_t *endpoint) {
    (void)port;
    s_pipes[endpoint->bEndpointAddress & 15][endpoint->bEndpointAddress >> 7] = (Pipe){0};
    return true;
}
void dcd_edpt_close_all(uint8_t port) { (void)port; memset(&s_pipes[1], 0, 2 * sizeof(s_pipes[0])); }
bool dcd_edpt_xfer(uint8_t port, uint8_t address, uint8_t *buffer, uint16_t length, bool in_isr) {
    (void)port; (void)in_isr;
    Pipe *pipe = &s_pipes[address & 15][address >> 7];
    TEST_ASSERT_FALSE(pipe->active);
    *pipe = (Pipe){ .active = true, .buffer = buffer, .length = length };
    return true;
}
void dcd_edpt_stall(uint8_t port, uint8_t address) { (void)port; s_pipes[address & 15][address >> 7] = (Pipe){ .stalled = true }; }
void dcd_edpt_clear_stall(uint8_t port, uint8_t address) { (void)port; s_pipes[address & 15][address >> 7].stalled = false; }

/* Only audio and video devices use these. */
bool dcd_edpt_iso_alloc(uint8_t port, uint8_t address, uint16_t size) { (void)port; (void)address; (void)size; return false; }
bool dcd_edpt_iso_activate(uint8_t port, const tusb_desc_endpoint_t *endpoint) { (void)port; (void)endpoint; return false; }

/* --- The computer ------------------------------------------------------- */

static void run(void) { tud_task_ext(0u, false); }

static int transfer_in(uint8_t endpoint, void *data, int size) {
    Pipe *pipe = &s_pipes[endpoint][1];
    int total = 0;
    for (;;) {
        run();
        if (!pipe->active) return pipe->stalled ? -1 : total;
        int length = pipe->length;
        TEST_ASSERT_LESS_OR_EQUAL(size, total + length);
        if (length) memcpy((uint8_t *)data + total, pipe->buffer, length);
        total += length;
        pipe->active = false;
        dcd_event_xfer_complete(0, (uint8_t)(endpoint | 0x80), length, XFER_RESULT_SUCCESS, false);
        if (total >= size || length % 512 != 0 || length == 0) { run(); return total; }
    }
}
static bool transfer_out(uint8_t endpoint, const void *data, int size) {
    Pipe *pipe = &s_pipes[endpoint][0];
    int done = 0;
    do {
        run();
        if (!pipe->active) return false;
        int length = size - done < pipe->length ? size - done : pipe->length;
        if (length) memcpy(pipe->buffer, (const uint8_t *)data + done, length);
        done += length;
        pipe->active = false;
        dcd_event_xfer_complete(0, endpoint, length, XFER_RESULT_SUCCESS, false);
    } while (done < size);
    run();
    return true;
}

/* Returns the bytes received, or -1 if the player refused. */
static int control(uint8_t type, uint8_t request, uint16_t value, uint16_t index, void *data, uint16_t length) {
    const uint8_t setup[8] = { type, request, (uint8_t)value, (uint8_t)(value >> 8), (uint8_t)index,
                               (uint8_t)(index >> 8), (uint8_t)length, (uint8_t)(length >> 8) };
    s_pipes[0][0] = s_pipes[0][1] = (Pipe){0};
    dcd_event_setup_received(0, setup, false);
    int got = 0;
    if (length) {
        got = transfer_in(0, data, length);
        if (got < 0) return -1;
        TEST_ASSERT_TRUE(transfer_out(0, NULL, 0));
    } else {
        uint8_t nothing[1];
        got = transfer_in(0, nothing, 0);
    }
    return got;
}

/* One SCSI command over the bulk-only protocol. Returns its status byte. */
static int s_received;
static int scsi(const uint8_t *command, int command_length, void *in, const void *out, uint32_t length) {
    static uint32_t tag;
    msc_cbw_t cbw = { .signature = MSC_CBW_SIGNATURE, .tag = ++tag, .total_bytes = length,
                      .dir = in ? 0x80 : 0, .cmd_len = (uint8_t)command_length };
    memcpy(cbw.command, command, command_length);
    if (s_pipes[1][0].stalled) control(0x02, 1, 0, 0x01, NULL, 0); /* left by a failed write */
    TEST_ASSERT_TRUE(transfer_out(1, &cbw, sizeof(cbw)));
    s_received = 0;
    if (length && in) {
        s_received = transfer_in(1, in, length);
        if (s_received < 0) control(0x02, 1, 0, 0x81, NULL, 0); /* clear the halt */
    } else if (length && !transfer_out(1, out, length)) {
        control(0x02, 1, 0, 0x01, NULL, 0);
    }
    msc_csw_t csw;
    TEST_ASSERT_EQUAL(sizeof(csw), transfer_in(1, &csw, sizeof(csw)));
    TEST_ASSERT_EQUAL_HEX32(MSC_CSW_SIGNATURE, csw.signature);
    TEST_ASSERT_EQUAL(cbw.tag, csw.tag);
    return csw.status;
}
static int ready(void) { return scsi((uint8_t[6]){ 0x00 }, 6, NULL, NULL, 0); }
static int flush(void) { return scsi((uint8_t[10]){ 0x35 }, 10, NULL, NULL, 0); }
static int eject(void) { return scsi((uint8_t[6]){ 0x1B, 0, 0, 0, 2 }, 6, NULL, NULL, 0); }
static int read10(uint32_t sector, uint16_t count, void *data) {
    uint8_t c[10] = { 0x28, 0, (uint8_t)(sector >> 24), (uint8_t)(sector >> 16), (uint8_t)(sector >> 8), (uint8_t)sector, 0, (uint8_t)(count >> 8), (uint8_t)count };
    return scsi(c, 10, data, NULL, count * SECTOR_SIZE);
}
static int write10(uint32_t sector, uint16_t count, const void *data) {
    uint8_t c[10] = { 0x2A, 0, (uint8_t)(sector >> 24), (uint8_t)(sector >> 16), (uint8_t)(sector >> 8), (uint8_t)sector, 0, (uint8_t)(count >> 8), (uint8_t)count };
    return scsi(c, 10, NULL, data, count * SECTOR_SIZE);
}
static int sense(uint8_t *additional) {
    uint8_t data[18] = {0};
    TEST_ASSERT_EQUAL(0, scsi((uint8_t[6]){ 0x03, 0, 0, 0, 18 }, 6, data, NULL, sizeof(data)));
    if (additional) *additional = data[12];
    return data[2] & 15;
}

static void connect_at(tusb_speed_t speed) {
    uint8_t data[256];
    dcd_event_bus_reset(0, speed, false);
    run();
    TEST_ASSERT_EQUAL(18, control(0x80, 6, 0x0100, 0, data, 18));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(((uint8_t[]){ 18, 1, 0x00, 0x02 }), data, 4);
    control(0x00, 5, 7, 0, NULL, 0); /* SET_ADDRESS */
    int length = control(0x80, 6, 0x0200, 0, data, 255);
    TEST_ASSERT_EQUAL(32, length);
    TEST_ASSERT_EQUAL(32, data[2] | data[3] << 8);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(((uint8_t[]){ 8, 6, 0x50 }), data + 14, 3); /* SCSI drive, bulk only */
    TEST_ASSERT_EQUAL(speed == TUSB_SPEED_HIGH ? 512 : 64, data[22] | data[23] << 8);
    TEST_ASSERT_FALSE(UsbDrive_IsConfigured());
    control(0x00, 9, 1, 0, NULL, 0); /* SET_CONFIGURATION */
    TEST_ASSERT_TRUE(UsbDrive_IsConfigured());
}

void setUp(void) {
    memset(s_pipes, 0, sizeof(s_pipes));
    s_rip = (RipStatus){0};
    s_rip_news = 0;
    for (size_t i = 0; i < sizeof(s_card); ++i) s_card[i] = (uint8_t)(i * 7u + (i >> 9));
    s_card_present = true;
    s_card_fails = false;
    s_status_error = false;
    s_now = s_write_ms = s_busy_ms = 0;
    TEST_ASSERT_TRUE(SdCard_OpenRaw());
    TEST_ASSERT_TRUE(UsbDrive_Init());
    UsbDrive_SetCable(true);
    TEST_ASSERT_TRUE(start_port());
    TEST_ASSERT_TRUE(s_connected);
}
void tearDown(void) {
    UsbDrive_ShareCard(false);
    SdCard_Unmount();
    TEST_ASSERT_FALSE(s_sleep_held);
    UsbDrive_SetCable(false);
    TEST_ASSERT_TRUE(tusb_deinit(0));
    TEST_ASSERT_FALSE(UsbDrive_IsConfigured());
}

static void test_describes_itself(void) {
    uint8_t data[256];
    connect_at(TUSB_SPEED_FULL);
    connect_at(TUSB_SPEED_HIGH);
    TEST_ASSERT_EQUAL(10, control(0x80, 6, 0x0600, 0, data, 10));   /* qualifier */
    TEST_ASSERT_EQUAL(32, control(0x80, 6, 0x0700, 0, data, 255));  /* other speed */
    TEST_ASSERT_EQUAL(7, data[1]);
    TEST_ASSERT_EQUAL(64, data[22] | data[23] << 8);
    TEST_ASSERT_EQUAL(50, control(0x80, 6, 0x0303, 0x0409, data, 255));
    for (int i = 0; i < 24; ++i) TEST_ASSERT_EQUAL("123456789ABCDEF00BADF00D"[i], data[2 + 2 * i]);
    TEST_ASSERT_EQUAL(-1, control(0x80, 6, 0x0309, 0x0409, data, 255)); /* no such string */
    TEST_ASSERT_EQUAL(1, control(0xA1, 0xFE, 0, 0, data, 1)); /* GET_MAX_LUN */
    TEST_ASSERT_EQUAL(0, data[0]);
}

static void test_has_no_card_until_shared(void) {
    uint8_t additional = 0, data[SECTOR_SIZE];
    connect_at(TUSB_SPEED_HIGH);
    TEST_ASSERT_EQUAL(1, ready());
    TEST_ASSERT_EQUAL(2, sense(&additional));
    TEST_ASSERT_EQUAL_HEX8(0x3A, additional);
    TEST_ASSERT_EQUAL(1, read10(0, 1, data));

    UsbDrive_ShareCard(true);
    TEST_ASSERT_EQUAL(0, ready());
    TEST_ASSERT_EQUAL(0, scsi((uint8_t[10]){ 0x25 }, 10, data, NULL, 8)); /* capacity */
    TEST_ASSERT_EQUAL_HEX8_ARRAY(((uint8_t[]){ 0, 0, 0x0F, 0xFF, 0, 0, 2, 0 }), data, 8);
    TEST_ASSERT_EQUAL(0, scsi((uint8_t[6]){ 0x12, 0, 0, 0, 36 }, 6, data, NULL, 36));
    TEST_ASSERT_EQUAL_HEX8(0x80, data[1]); /* removable */
    TEST_ASSERT_EQUAL_MEMORY("nuno    nuno mini       1.0 ", data + 8, 28);
}

static void test_reads_and_writes(void) {
    static uint8_t data[200 * SECTOR_SIZE];
    connect_at(TUSB_SPEED_HIGH);
    UsbDrive_ShareCard(true);
    static const uint16_t counts[] = { 1, 63, 64, 65, 200 }; /* the buffer holds 64 */
    for (size_t i = 0; i < sizeof(counts) / sizeof(counts[0]); ++i) {
        memset(data, 0, sizeof(data));
        TEST_ASSERT_EQUAL(0, read10(300u + i, counts[i], data));
        TEST_ASSERT_EQUAL(counts[i] * SECTOR_SIZE, s_received);
        TEST_ASSERT_EQUAL_MEMORY(s_card + (300u + i) * SECTOR_SIZE, data, counts[i] * SECTOR_SIZE);
        for (size_t b = 0; b < sizeof(data); ++b) data[b] = (uint8_t)rand();
        TEST_ASSERT_EQUAL(0, write10(1000u, counts[i], data));
        TEST_ASSERT_EQUAL_MEMORY(data, s_card + 1000u * SECTOR_SIZE, counts[i] * SECTOR_SIZE);
    }
    TEST_ASSERT_EQUAL(0, flush());
}

static void test_waits_for_programming_after_dma(void) {
    uint8_t data[SECTOR_SIZE] = {0};
    connect_at(TUSB_SPEED_HIGH);
    UsbDrive_ShareCard(true);
    s_write_ms = 12;
    uint32_t start = s_now;
    TEST_ASSERT_EQUAL(0, write10(1, 1, data));
    TEST_ASSERT_EQUAL(s_write_ms, s_now - start);
    TEST_ASSERT_EQUAL(0, s_busy_ms);
}

static void test_programming_timeout_fails_write_flush_and_eject(void) {
    uint8_t data[SECTOR_SIZE] = {0};
    connect_at(TUSB_SPEED_HIGH);
    UsbDrive_ShareCard(true);
    s_write_ms = 5000;
    uint32_t start = s_now;
    TEST_ASSERT_EQUAL(1, write10(1, 1, data));
    TEST_ASSERT_EQUAL(1000, s_now - start);
    TEST_ASSERT_EQUAL(2, sense(NULL));
    TEST_ASSERT_EQUAL(1, flush());
    TEST_ASSERT_EQUAL(SCSI_SENSE_MEDIUM_ERROR, sense(NULL));
    TEST_ASSERT_EQUAL(1, eject());
    TEST_ASSERT_EQUAL(SCSI_SENSE_MEDIUM_ERROR, sense(NULL));
    TEST_ASSERT_FALSE(UsbDrive_IsEjected());

    s_busy_ms = 0;
    TEST_ASSERT_EQUAL(0, flush());
    TEST_ASSERT_EQUAL(0, eject());
    TEST_ASSERT_TRUE(UsbDrive_IsEjected());
}

static void test_reports_status_error_after_dma(void) {
    uint8_t data[SECTOR_SIZE] = {0};
    connect_at(TUSB_SPEED_HIGH);
    UsbDrive_ShareCard(true);
    s_status_error = true;
    TEST_ASSERT_EQUAL(1, write10(1, 1, data));
    TEST_ASSERT_EQUAL(2, sense(NULL));
    TEST_ASSERT_EQUAL(1, flush());
    TEST_ASSERT_EQUAL(SCSI_SENSE_MEDIUM_ERROR, sense(NULL));
    TEST_ASSERT_EQUAL(1, eject());
    TEST_ASSERT_EQUAL(SCSI_SENSE_MEDIUM_ERROR, sense(NULL));
    TEST_ASSERT_FALSE(UsbDrive_IsEjected());
    s_status_error = false;
    TEST_ASSERT_EQUAL(0, write10(1, 1, data));
    TEST_ASSERT_EQUAL(0, flush());
    TEST_ASSERT_EQUAL(0, eject());
    TEST_ASSERT_TRUE(UsbDrive_IsEjected());
}

static void test_reports_a_failing_card(void) {
    static uint8_t data[4 * SECTOR_SIZE];
    connect_at(TUSB_SPEED_HIGH);
    UsbDrive_ShareCard(true);
    s_card_fails = true;
    TEST_ASSERT_EQUAL(1, read10(0, 4, data));
    TEST_ASSERT_EQUAL(2, sense(NULL));
    TEST_ASSERT_EQUAL(1, write10(0, 4, data));
    TEST_ASSERT_EQUAL(2, sense(NULL));
    s_card_fails = false;
    TEST_ASSERT_EQUAL(0, read10(0, 4, data));
    s_card_present = false;
    TEST_ASSERT_EQUAL(1, ready());
    TEST_ASSERT_EQUAL(2, sense(NULL));
    TEST_ASSERT_EQUAL(1, flush());
    TEST_ASSERT_EQUAL(2, sense(NULL));
    TEST_ASSERT_EQUAL(1, eject());
    TEST_ASSERT_EQUAL(2, sense(NULL));
    TEST_ASSERT_FALSE(UsbDrive_IsEjected());
}

static void test_eject(void) {
    connect_at(TUSB_SPEED_HIGH);
    UsbDrive_ShareCard(true);
    TEST_ASSERT_EQUAL(0, scsi((uint8_t[6]){ 0x1B, 0, 0, 0, 1 }, 6, NULL, NULL, 0)); /* spin up */
    TEST_ASSERT_FALSE(UsbDrive_IsEjected());
    TEST_ASSERT_EQUAL(0, eject());
    TEST_ASSERT_TRUE(UsbDrive_IsEjected());
    TEST_ASSERT_EQUAL(1, ready()); /* at once, before the player takes the card back */
    TEST_ASSERT_EQUAL(2, sense(NULL));
    /* The next connection starts afresh. */
    UsbDrive_SetCable(false);
    UsbDrive_SetCable(true);
    TEST_ASSERT_FALSE(UsbDrive_IsEjected());
    UsbDrive_ShareCard(true);
    TEST_ASSERT_EQUAL(0, ready());
}

static void test_past_errors_do_not_block_eject(void) {
    uint8_t data[SECTOR_SIZE] = {0};
    connect_at(TUSB_SPEED_HIGH);
    UsbDrive_ShareCard(true);
    s_status_error = true; /* for one status reply */
    TEST_ASSERT_EQUAL(1, flush());
    TEST_ASSERT_EQUAL(SCSI_SENSE_MEDIUM_ERROR, sense(NULL)); /* a computer always asks */
    s_status_error = false;
    TEST_ASSERT_EQUAL(0, flush());

    s_card_fails = true;
    TEST_ASSERT_EQUAL(1, read10(1, 1, data));
    TEST_ASSERT_EQUAL(SCSI_SENSE_NOT_READY, sense(NULL));
    s_card_fails = false;
    TEST_ASSERT_EQUAL(0, eject());
    TEST_ASSERT_TRUE(UsbDrive_IsEjected());
}

static void test_eject_blocks_writes_before_the_app_polls(void) {
    uint8_t data[SECTOR_SIZE] = {0};
    connect_at(TUSB_SPEED_HIGH);
    UsbDrive_ShareCard(true);
    TEST_ASSERT_EQUAL(0, eject());
    TEST_ASSERT_EQUAL(1, ready());
    TEST_ASSERT_EQUAL(2, sense(NULL));
    uint8_t before = s_card[SECTOR_SIZE];
    TEST_ASSERT_EQUAL(1, write10(1, 1, data));
    TEST_ASSERT_EQUAL_UINT8(before, s_card[SECTOR_SIZE]);
    TEST_ASSERT_EQUAL(2, sense(NULL));
    TEST_ASSERT_EQUAL(1, read10(1, 1, data));
    TEST_ASSERT_EQUAL(2, sense(NULL));
    TEST_ASSERT_EQUAL(1, scsi((uint8_t[10]){ 0x25 }, 10, data, NULL, 8)); /* capacity */
    TEST_ASSERT_EQUAL(2, sense(NULL));
    TEST_ASSERT_EQUAL(1, flush());
    TEST_ASSERT_EQUAL(2, sense(NULL));
}

static void test_eject_prevents_a_pending_share(void) {
    connect_at(TUSB_SPEED_HIGH);
    TEST_ASSERT_EQUAL(0, eject());
    UsbDrive_ShareCard(true);
    TEST_ASSERT_EQUAL(1, ready());
    TEST_ASSERT_EQUAL(2, sense(NULL));
    uint8_t data[SECTOR_SIZE] = {0};
    TEST_ASSERT_EQUAL(1, write10(1, 1, data));
}

/* What the disc dock tells about the CD that it is copying. */
static int tell(const void *data, uint32_t size) { return scsi((uint8_t[6]){ RIP_STATUS_COMMAND }, 6, NULL, data, size); }

static void test_hears_from_the_disc_dock(void) {
    RipStatus sent = { .magic = RIP_STATUS_MAGIC, .version = RIP_STATUS_VERSION, .stage = RIP_STAGE_COPYING, .track = 3,
                       .tracks = 12, .permille = 250, .seconds_left = 400, .album = "Album", .artist = "Artist", .title = "Song" };
    RipStatus got = {0};
    uint32_t seen = 0;
    connect_at(TUSB_SPEED_HIGH);
    TEST_ASSERT_FALSE(UsbDrive_GetRip(&got, &seen));
    TEST_ASSERT_EQUAL(0, tell(&sent, sizeof(sent))); /* also without a card */
    UsbDrive_ShareCard(true);
    TEST_ASSERT_TRUE(UsbDrive_GetRip(&got, &seen));
    TEST_ASSERT_EQUAL_MEMORY(&sent, &got, sizeof(sent));
    TEST_ASSERT_FALSE(UsbDrive_GetRip(&got, &seen)); /* no news */

    /* Text without an end, and more than all of it. */
    RipStatus wild = sent;
    memset(wild.album, 'a', sizeof(wild.album));
    memset(wild.message, 'm', sizeof(wild.message));
    wild.permille = 65000;
    TEST_ASSERT_EQUAL(0, tell(&wild, sizeof(wild)));
    TEST_ASSERT_TRUE(UsbDrive_GetRip(&got, &seen));
    TEST_ASSERT_EQUAL(sizeof(got.album) - 1u, strlen(got.album));
    TEST_ASSERT_EQUAL(sizeof(got.message) - 1u, strlen(got.message));
    TEST_ASSERT_EQUAL(1000, got.permille);

    /* Not from a dock that we know. */
    RipStatus other[4] = { sent, sent, sent, sent };
    other[0].magic ^= 1u, other[1].version++, other[2].stage = 99;
    for (int i = 0; i < 3; i++) TEST_ASSERT_EQUAL(1, tell(&other[i], sizeof(sent)));
    TEST_ASSERT_EQUAL(1, tell(&sent, 100));
    TEST_ASSERT_EQUAL(1, tell(other, 2u * sizeof(sent)));
    TEST_ASSERT_EQUAL(1, scsi((uint8_t[6]){ RIP_STATUS_COMMAND }, 6, NULL, NULL, 0));
    TEST_ASSERT_EQUAL(SCSI_SENSE_ILLEGAL_REQUEST, sense(NULL));
    TEST_ASSERT_FALSE(UsbDrive_GetRip(&got, &seen));

    uint8_t sector[SECTOR_SIZE]; /* and it is still a drive */
    TEST_ASSERT_EQUAL(0, write10(5, 1, &sent));
    TEST_ASSERT_EQUAL(0, read10(5, 1, sector));
    TEST_ASSERT_EQUAL_MEMORY(&sent, sector, sizeof(sector));
}

static void test_a_new_computer_clears_the_dock_result(void) {
    RipStatus sent = { .magic = RIP_STATUS_MAGIC, .version = RIP_STATUS_VERSION, .stage = RIP_STAGE_FINISHING };
    RipStatus got;
    uint32_t seen = 0;
    connect_at(TUSB_SPEED_HIGH);
    UsbDrive_ShareCard(true);
    TEST_ASSERT_EQUAL(0, tell(&sent, sizeof(sent)));
    TEST_ASSERT_TRUE(UsbDrive_GetRip(&got, &seen));
    TEST_ASSERT_EQUAL(RIP_STAGE_FINISHING, got.stage);

    TEST_ASSERT_EQUAL(0, eject());
    sent.stage = RIP_STAGE_DONE; /* the dock waits for the eject to succeed */
    TEST_ASSERT_EQUAL(0, tell(&sent, sizeof(sent)));
    TEST_ASSERT_TRUE(UsbDrive_GetRip(&got, &seen));
    TEST_ASSERT_EQUAL(RIP_STAGE_DONE, got.stage);
    connect_at(TUSB_SPEED_HIGH);
    TEST_ASSERT_FALSE(UsbDrive_GetRip(&got, &seen)); /* a bus reset after eject keeps the result */
    UsbDrive_SetCable(false);
    TEST_ASSERT_FALSE(UsbDrive_GetRip(&got, &seen)); /* leave the result up when lifted off */
    UsbDrive_SetCable(true);
    TEST_ASSERT_FALSE(UsbDrive_GetRip(&got, &seen)); /* a charger is fine too */

    connect_at(TUSB_SPEED_HIGH);
    UsbDrive_ShareCard(true);
    TEST_ASSERT_EQUAL(0, ready());
    TEST_ASSERT_TRUE(UsbDrive_GetRip(&got, &seen));
    TEST_ASSERT_EQUAL(RIP_STAGE_IDLE, got.stage); /* show the computer's eject warning */
    TEST_ASSERT_FALSE(UsbDrive_GetRip(&got, &seen));
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_describes_itself);
    RUN_TEST(test_has_no_card_until_shared);
    RUN_TEST(test_reads_and_writes);
    RUN_TEST(test_waits_for_programming_after_dma);
    RUN_TEST(test_programming_timeout_fails_write_flush_and_eject);
    RUN_TEST(test_reports_status_error_after_dma);
    RUN_TEST(test_reports_a_failing_card);
    RUN_TEST(test_eject);
    RUN_TEST(test_past_errors_do_not_block_eject);
    RUN_TEST(test_eject_blocks_writes_before_the_app_polls);
    RUN_TEST(test_eject_prevents_a_pending_share);
    RUN_TEST(test_hears_from_the_disc_dock);
    RUN_TEST(test_a_new_computer_clears_the_dock_result);
    return UNITY_END();
}
