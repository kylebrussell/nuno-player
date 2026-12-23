#include "nuno/usb_share.h"
#include "unity.h"

static UsbShare s_share;

void setUp(void) { s_share = (UsbShare){0}; }
void tearDown(void) {}

static bool at(uint32_t ms, bool cable, bool configured, bool ejected) {
    return UsbShare_Update(&s_share, &(UsbShareInput){ cable, configured, ejected }, ms);
}

static void test_a_charger_changes_nothing(void) {
    for (uint32_t ms = 0; ms < 60000; ms += 100) TEST_ASSERT_FALSE(at(ms, true, false, false));
}

static void test_a_computer_gets_the_card_until_it_ejects(void) {
    TEST_ASSERT_FALSE(at(0, true, false, false));
    TEST_ASSERT_TRUE(at(100, true, true, false));
    TEST_ASSERT_TRUE(at(90000, true, true, false));
    TEST_ASSERT_FALSE(at(90100, true, true, true));
    /* The computer may set the drive up again, but the player has the card now. */
    TEST_ASSERT_FALSE(at(90200, true, false, false));
    TEST_ASSERT_FALSE(at(90300, true, true, false));
    /* Until the cable has been out. */
    TEST_ASSERT_FALSE(at(90400, false, false, false));
    TEST_ASSERT_TRUE(at(90500, true, true, false));
}

static void test_unplugging_gives_the_card_back_at_once(void) {
    TEST_ASSERT_TRUE(at(0, true, true, false));
    TEST_ASSERT_FALSE(at(10, false, true, false));
}

static void test_a_bus_reset_does_not_interrupt_a_copy(void) {
    TEST_ASSERT_TRUE(at(0, true, true, false));
    TEST_ASSERT_TRUE(at(1000, true, false, false));
    TEST_ASSERT_TRUE(at(2500, true, false, false));
    TEST_ASSERT_TRUE(at(2600, true, true, false));
    /* The wait starts afresh the next time. */
    TEST_ASSERT_TRUE(at(9000, true, false, false));
    TEST_ASSERT_TRUE(at(11900, true, false, false));
    TEST_ASSERT_FALSE(at(12000, true, false, false));
    /* A computer that comes back later still gets it. */
    TEST_ASSERT_TRUE(at(20000, true, true, false));
}

static void test_the_clock_may_wrap(void) {
    TEST_ASSERT_TRUE(at(0xFFFFFF00u, true, true, false));
    TEST_ASSERT_TRUE(at(0xFFFFFF00u, true, false, false));
    TEST_ASSERT_TRUE(at(1000u, true, false, false));
    TEST_ASSERT_FALSE(at(3000u, true, false, false));
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_a_charger_changes_nothing);
    RUN_TEST(test_a_computer_gets_the_card_until_it_ejects);
    RUN_TEST(test_unplugging_gives_the_card_back_at_once);
    RUN_TEST(test_a_bus_reset_does_not_interrupt_a_copy);
    RUN_TEST(test_the_clock_may_wrap);
    return UNITY_END();
}
