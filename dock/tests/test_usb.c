#include "sim_usb.h"
#include "usb_drives.h"
#include "../firmware/usb_job.h"
#include "unity.h"

#include <string.h>

static SimUsb s_player;
static CardDrive s_card;

void setUp(void) {
    static uint8_t image[4 * CARD_SECTOR];
    SimUsb_Init(&s_player);
    s_player.image = image;
    s_player.sectors = sizeof(image) / CARD_SECTOR;
    TEST_ASSERT_EQUAL(CARD_READY, CardDrive_Open(&s_card, &s_player.bot));
}
void tearDown(void) {}

static void test_retry_reaches_storage_after_sync_error(void) {
    s_player.fail_flushes = 1;
    TEST_ASSERT_TRUE(CardDrive_Flush(&s_card));
    TEST_ASSERT_EQUAL(2, s_player.flushes);
    TEST_ASSERT_EQUAL(1, s_player.sense_requests);
    TEST_ASSERT_EQUAL(0, s_player.sense[0]);
}

static void test_recovered_io_does_not_poison_next_sync(void) {
    uint8_t data[CARD_SECTOR];
    memset(data, 0x6A, sizeof(data));
    s_player.fail_writes = s_player.fail_reads = 1;
    TEST_ASSERT_TRUE(CardDrive_Write(&s_card, 1, 1, data));
    TEST_ASSERT_EQUAL(1, s_player.sense_requests);
    memset(data, 0, sizeof(data));
    TEST_ASSERT_TRUE(CardDrive_Read(&s_card, 1, 1, data));
    TEST_ASSERT_EQUAL(2, s_player.sense_requests);
    TEST_ASSERT_EACH_EQUAL_UINT8(0x6A, data, sizeof(data));
    TEST_ASSERT_TRUE(CardDrive_Flush(&s_card));
    TEST_ASSERT_EQUAL(1, s_player.flushes);
    TEST_ASSERT_EQUAL(0, s_player.protocol_errors);
}

static void test_exhausted_retries_leave_a_clean_session(void) {
    s_player.fail_flushes = 3;
    TEST_ASSERT_FALSE(CardDrive_Flush(&s_card));
    TEST_ASSERT_EQUAL(3, s_player.flushes);
    TEST_ASSERT_EQUAL(3, s_player.sense_requests);
    TEST_ASSERT_TRUE(CardDrive_Flush(&s_card));
    s_player.busy_ejects = 1;
    TEST_ASSERT_FALSE(CardDrive_Eject(&s_card));
    TEST_ASSERT_EQUAL(4, s_player.sense_requests);
    TEST_ASSERT_TRUE(CardDrive_Eject(&s_card));
}

/* Model an interrupt queued just before reset. TinyUSB looks up the current
 * endpoint callback only when the queued event is processed. */
static UsbJob s_job;
static bool s_queued, s_dma_running;

static void reset_host(void) {
    TEST_ASSERT_TRUE(s_job.active);
    TEST_ASSERT_TRUE(s_dma_running);
    TEST_ASSERT_FALSE(UsbJob_Complete(&s_job, s_job.number)); /* teardown callback */
    s_dma_running = s_queued = false;
}

static void test_timeout_holds_buffer_until_host_reset(void) {
    uint32_t old = UsbJob_Start(&s_job);
    s_dma_running = s_queued = true;
    TEST_ASSERT_FALSE(UsbJob_Recover(&s_job, reset_host));
    atomic_store(&s_job.cancelled, true);
    TEST_ASSERT_FALSE(UsbJob_Complete(&s_job, old));
    TEST_ASSERT_TRUE(s_job.active);
    TEST_ASSERT_TRUE(UsbJob_Recover(&s_job, reset_host));
    TEST_ASSERT_FALSE(s_job.active);
    TEST_ASSERT_FALSE(s_dma_running);
    TEST_ASSERT_FALSE(s_queued);
    TEST_ASSERT_FALSE(UsbJob_Recover(&s_job, reset_host));

    atomic_store(&s_job.cancelled, false);
    uint32_t next = UsbJob_Start(&s_job);
    TEST_ASSERT_FALSE(UsbJob_Complete(&s_job, old));
    TEST_ASSERT_TRUE(UsbJob_Complete(&s_job, next));
    TEST_ASSERT_FALSE(UsbJob_Complete(&s_job, next)); /* exactly one wakeup */
    atomic_store(&s_job.cancelled, true); /* timeout raced a completed request */
    TEST_ASSERT_FALSE(UsbJob_Recover(&s_job, reset_host));
}

#ifdef TEST_USB_FIFO
/* Compile the patched TinyUSB initializer on the host. STM32U5A5 has 16
 * host channels and a 1024-word shared RAM (including DMA metadata). */
typedef struct { uint16_t otg_dfifo_depth; } dwc2_controller_t;
typedef struct { uint32_t gdfifocfg, grxfsiz, gnptxfsiz, hptxfsiz; } dwc2_regs_t;
static const dwc2_controller_t _dwc2_controller[] = { { 1024 } };
static dwc2_regs_t s_regs;
static bool s_dma;
#define DWC2_REG(port) (&s_regs)
#define dwc2_channel_count(regs) 16u
#define dma_host_enabled(regs) s_dma
#define TU_ASSERT(condition, ignored) TEST_ASSERT_TRUE(condition)
#define TUSB_EPSIZE_BULK_HS 512u
#define TUSB_EPSIZE_BULK_FS 64u
#define TUSB_EPSIZE_ISO_HS_MAX 1024u
#define GDFIFOCFG_EPINFOBASE_SHIFT 16
static uint32_t tu_u32_from_u16(uint16_t high, uint16_t low) { return (uint32_t)high << 16 | low; }
#include "usb_fifo.inc"

static void test_fifo_regions(void) {
    for (unsigned dma = 0; dma <= 1; dma++) {
        s_dma = dma != 0;
        dfifo_host_init(0, true);
        uint32_t ptx = s_regs.hptxfsiz & 0xFFFFu, nptx = s_regs.gnptxfsiz & 0xFFFFu;
        uint32_t end = s_regs.gdfifocfg >> 16;
        TEST_ASSERT_EQUAL(532, s_regs.grxfsiz);
        TEST_ASSERT_EQUAL(s_regs.grxfsiz, ptx);
        TEST_ASSERT_EQUAL(nptx, ptx + (s_regs.hptxfsiz >> 16));
        TEST_ASSERT_EQUAL(256, s_regs.gnptxfsiz >> 16);
        TEST_ASSERT_EQUAL(end, nptx + (s_regs.gnptxfsiz >> 16));
        TEST_ASSERT_EQUAL(1024u - 16u * dma, end);
    }
}
#endif

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_retry_reaches_storage_after_sync_error);
    RUN_TEST(test_recovered_io_does_not_poison_next_sync);
    RUN_TEST(test_exhausted_retries_leave_a_clean_session);
    RUN_TEST(test_timeout_holds_buffer_until_host_reset);
#ifdef TEST_USB_FIFO
    RUN_TEST(test_fifo_regions);
#endif
    return UNITY_END();
}
