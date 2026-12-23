#include "nuno/click_wheel.h"
#include "nuno/controls.h"
#include "nuno/input.h"
#include "ui_tasks.h"
#include "unity.h"

/* input_mapper.c hands events on to these; the tests read the queue instead. */
void handleRotation(int8_t direction, uint32_t now) { (void)direction; (void)now; }
void handleButtonPress(uint8_t button, uint32_t now) { (void)button; (void)now; }
void handleButtonRelease(uint8_t button, uint32_t now) { (void)button; (void)now; }

static Controls s_controls;
static uint32_t s_now;

void setUp(void) {
    InputEvent event;
    while (Input_PopEvent(&event)) {}
    s_now = 5000u;
    Controls_Init(&s_controls, 0);
}
void tearDown(void) {}

/* A fingertip `at` a position, 0 to 95 clockwise from the top; may run past either
 * end. */
static ControlsInput finger(int at) {
    return (ControlsInput){ .wheel_touched = true, .wheel_position = (uint8_t)(((at % 96) + 96) % 96) };
}
static ControlsInput nothing(void) { return (ControlsInput){ 0 }; }
static ControlsOutput step(ControlsInput in, bool screen_on) {
    s_now += 10u;
    return Controls_Update(&s_controls, &in, screen_on, s_now);
}
static ControlsOutput hold_buttons(uint8_t buttons, uint32_t ms, bool screen_on) {
    ControlsOutput total = { false, false };
    for (uint32_t t = 0; t < ms; t += 10u) {
        ControlsOutput out = step((ControlsInput){ .buttons = buttons }, screen_on);
        total.activity |= out.activity;
        total.power_off |= out.power_off;
    }
    return total;
}
static int sum_scroll(void) {
    int sum = 0;
    InputEvent event;
    while (Input_PopEvent(&event)) {
        TEST_ASSERT_EQUAL(INPUT_EVENT_SCROLL, event.type);
        sum += event.data.scroll.delta;
    }
    return sum;
}

static void lift(uint32_t ms) {
    for (uint32_t t = 0; t < ms; t += 10u) step(nothing(), true);
}

static void test_a_full_turn_is_24_steps_each_way(void) {
    for (int speed = 1; speed <= 40; speed += 3) { /* positions between two readings */
        int total = 0, end = 96 * 5;
        for (int at = 0; at < end; at += speed) { step(finger(at), true); total += sum_scroll(); }
        step(finger(end), true);
        total += sum_scroll();
        TEST_ASSERT_INT_WITHIN(1, 5 * 24, total); /* the first step needs extra travel */
        lift(200u);

        total = 0;
        for (int at = end; at > 0; at -= speed) { step(finger(at), true); total += sum_scroll(); }
        step(finger(0), true);
        total += sum_scroll();
        TEST_ASSERT_INT_WITHIN(1, -5 * 24, total);
        lift(200u);
    }
}

static void test_no_jump_across_the_top(void) {
    for (int at = 90; at <= 102; ++at) {
        step(finger(at), true);
        TEST_ASSERT_INT_WITHIN(1, 0, sum_scroll());
    }
}

static void test_resting_finger_does_not_scroll(void) {
    for (int i = 0; i < 100; ++i) step(finger(27 + i % 3), true);
    lift(10u);
    TEST_ASSERT_EQUAL(0, sum_scroll());
}

static void test_putting_the_finger_down_elsewhere_does_not_scroll(void) {
    static const uint32_t gaps[] = { 10u, 100u, 200u };
    for (size_t i = 0; i < sizeof(gaps) / sizeof(gaps[0]); ++i) {
        for (int n = 0; n < 5; ++n) step(finger(3), true);
        lift(gaps[i]);
        for (int n = 0; n < 5; ++n) step(finger(53), true);
        lift(gaps[i]);
        TEST_ASSERT_EQUAL(0, sum_scroll());
    }
    /* Nor does tapping the same spot again after a while. */
    step(finger(10), true);
    lift(200u);
    step(finger(20), true);
    TEST_ASSERT_EQUAL(0, sum_scroll());
}

/* A quick stroke skips over the surface now and then. */
static void test_a_lost_contact_does_not_break_the_stroke(void) {
    int total = 0;
    for (int at = 0; at <= 96; at += 2) {
        step((at % 14 == 6) ? nothing() : finger(at), true);
        total += sum_scroll();
    }
    TEST_ASSERT_INT_WITHIN(1, 23, total);
}

static void test_button_press_blocks_the_wheel_until_lift(void) {
    InputEvent event;
    for (int d = 0; d < 16; ++d) {
        ControlsInput in = finger(d);
        in.buttons = CONTROL_MENU;
        step(in, true);
    }
    TEST_ASSERT_TRUE(Input_PopEvent(&event));
    TEST_ASSERT_EQUAL(INPUT_EVENT_TAP_ZONE, event.type);
    TEST_ASSERT_EQUAL(INPUT_TAP_ZONE_MENU, event.data.tap.zone);
    TEST_ASSERT_TRUE(event.data.tap.pressed);
    for (int d = 16; d < 60; ++d) step(finger(d), true);
    TEST_ASSERT_TRUE(Input_PopEvent(&event));
    TEST_ASSERT_EQUAL(INPUT_TAP_ZONE_MENU, event.data.tap.zone);
    TEST_ASSERT_FALSE(event.data.tap.pressed);
    TEST_ASSERT_EQUAL(0, sum_scroll());
}

/* The wheel's own words can follow each other within one 10 ms round. */
static void test_the_shortest_press_counts(void) {
    InputEvent event;
    ControlsInput in = { .buttons = CONTROL_CENTER };
    Controls_Update(&s_controls, &in, true, s_now);
    in.buttons = 0u;
    Controls_Update(&s_controls, &in, true, s_now);
    TEST_ASSERT_TRUE(Input_PopEvent(&event));
    TEST_ASSERT_EQUAL(INPUT_EVENT_CLICK, event.type);
    TEST_ASSERT_TRUE(event.data.click.pressed);
    TEST_ASSERT_TRUE(Input_PopEvent(&event));
    TEST_ASSERT_FALSE(event.data.click.pressed);
    TEST_ASSERT_FALSE(Input_PopEvent(&event));
}

static void test_play_tap_and_hold(void) {
    InputEvent event;
    TEST_ASSERT_FALSE(hold_buttons(CONTROL_PLAY, 200, true).power_off);
    TEST_ASSERT_FALSE(Input_PopEvent(&event)); /* waits for release */
    hold_buttons(0, 50, true);
    TEST_ASSERT_TRUE(Input_PopEvent(&event));
    TEST_ASSERT_EQUAL(INPUT_TAP_ZONE_PLAY, event.data.tap.zone);

    TEST_ASSERT_TRUE(hold_buttons(CONTROL_PLAY, 3000, true).power_off);
    hold_buttons(0, 50, true);
    TEST_ASSERT_FALSE(Input_PopEvent(&event)); /* no play/pause afterwards */
}

static void test_the_press_that_wakes_the_player_is_ignored(void) {
    InputEvent event;
    Controls_Init(&s_controls, CONTROL_PLAY);
    TEST_ASSERT_FALSE(hold_buttons(CONTROL_PLAY, 5000, true).power_off);
    hold_buttons(0, 50, true);
    TEST_ASSERT_FALSE(Input_PopEvent(&event));
    hold_buttons(CONTROL_PLAY, 100, true);
    hold_buttons(0, 50, true);
    TEST_ASSERT_TRUE(Input_PopEvent(&event));
}

static void test_dark_screen(void) {
    InputEvent event;
    TEST_ASSERT_TRUE(hold_buttons(CONTROL_CENTER, 50, false).activity);
    hold_buttons(0, 50, true);
    TEST_ASSERT_FALSE(Input_PopEvent(&event)); /* only woke the screen */

    hold_buttons(CONTROL_NEXT, 50, false);
    TEST_ASSERT_TRUE(Input_PopEvent(&event)); /* still skips in a pocket */
    TEST_ASSERT_EQUAL(INPUT_TAP_ZONE_NEXT, event.data.tap.zone);
    hold_buttons(0, 50, true);
    TEST_ASSERT_TRUE(Input_PopEvent(&event)); /* its release */

    TEST_ASSERT_TRUE(step(finger(0), false).activity);
    for (int d = 0; d < 24; ++d) step(finger(d), true);
    TEST_ASSERT_EQUAL(0, sum_scroll()); /* same touch must lift first */
}

static void test_hold_switch(void) {
    InputEvent event;
    ControlsInput in = { .buttons = CONTROL_NEXT, .hold = true };
    for (int i = 0; i < 10; ++i) {
        TEST_ASSERT_FALSE(step(in, true).activity);
    }
    in.hold = false;
    for (int i = 0; i < 10; ++i) step(in, true); /* still held from before */
    TEST_ASSERT_FALSE(Input_PopEvent(&event));
}

/* Without its release, a button would seem to be down until the next press. */
static void test_hold_switch_lets_go_of_the_buttons(void) {
    InputEvent event;
    hold_buttons(CONTROL_NEXT | CONTROL_CENTER, 50, true);
    TEST_ASSERT_TRUE(Input_PopEvent(&event) && Input_PopEvent(&event));
    step((ControlsInput){ .buttons = CONTROL_NEXT | CONTROL_CENTER, .hold = true }, true);
    TEST_ASSERT_TRUE(Input_PopEvent(&event));
    TEST_ASSERT_EQUAL(INPUT_TAP_ZONE_NEXT, event.data.tap.zone);
    TEST_ASSERT_FALSE(event.data.tap.pressed);
    TEST_ASSERT_TRUE(Input_PopEvent(&event));
    TEST_ASSERT_EQUAL(INPUT_EVENT_CLICK, event.type);
    TEST_ASSERT_FALSE(event.data.click.pressed);
    hold_buttons(CONTROL_NEXT | CONTROL_CENTER, 50, true);
    hold_buttons(0, 50, true);
    TEST_ASSERT_FALSE(Input_PopEvent(&event));
}

static void test_holding_a_button_keeps_the_screen_lit(void) {
    hold_buttons(CONTROL_NEXT, 50, true);
    TEST_ASSERT_TRUE(step((ControlsInput){ .buttons = CONTROL_NEXT }, true).activity);
    hold_buttons(0, 50, true);
    TEST_ASSERT_FALSE(step((ControlsInput){ .buttons = 0 }, true).activity);
}

static void test_queue_keeps_the_oldest_when_full(void) {
    InputEvent event = { .type = INPUT_EVENT_SCROLL };
    int accepted = 0;
    for (int i = 0; i < 100; ++i) {
        event.timestamp_ms = (uint32_t)i;
        accepted += Input_PushEvent(&event);
    }
    TEST_ASSERT_EQUAL(31, accepted);
    TEST_ASSERT_EQUAL(31, Input_GetPendingCount());
    TEST_ASSERT_TRUE(Input_PopEvent(&event));
    TEST_ASSERT_EQUAL(0, event.timestamp_ms);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_a_full_turn_is_24_steps_each_way);
    RUN_TEST(test_no_jump_across_the_top);
    RUN_TEST(test_resting_finger_does_not_scroll);
    RUN_TEST(test_putting_the_finger_down_elsewhere_does_not_scroll);
    RUN_TEST(test_a_lost_contact_does_not_break_the_stroke);
    RUN_TEST(test_button_press_blocks_the_wheel_until_lift);
    RUN_TEST(test_the_shortest_press_counts);
    RUN_TEST(test_play_tap_and_hold);
    RUN_TEST(test_the_press_that_wakes_the_player_is_ignored);
    RUN_TEST(test_dark_screen);
    RUN_TEST(test_hold_switch);
    RUN_TEST(test_hold_switch_lets_go_of_the_buttons);
    RUN_TEST(test_holding_a_button_keeps_the_screen_lit);
    RUN_TEST(test_queue_keeps_the_oldest_when_full);
    return UNITY_END();
}
