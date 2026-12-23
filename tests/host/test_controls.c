#include "nuno/click_wheel.h"
#include "nuno/controls.h"
#include "nuno/input.h"
#include "ui_tasks.h"
#include "unity.h"

#include <math.h>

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

/* Pad signals for a fingertip at `degrees` clockwise from the top. Each pad
 * responds over its own quarter and fades into its neighbours. */
static float pad(float degrees, float centre) {
    float d = fmodf(fabsf(degrees - centre), 360.0f);
    if (d > 180.0f) d = 360.0f - d;
    return d < 90.0f ? 200.0f * (1.0f - d / 90.0f) : 0.0f;
}
static ControlsInput finger(float degrees) {
    ControlsInput in = { .wheel_fresh = true, .wheel_touched = true };
    degrees = fmodf(degrees + 720.0f, 360.0f);
    in.north = (int16_t)pad(degrees, 0.0f);
    in.east = (int16_t)pad(degrees, 90.0f);
    in.south = (int16_t)pad(degrees, 180.0f);
    in.west = (int16_t)pad(degrees, 270.0f);
    return in;
}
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

static void test_a_full_turn_is_24_steps_each_way(void) {
    int total = 0;
    step(finger(-20.0f), true);
    for (int d = -20; d <= 340; d += 3) {
        step(finger((float)d), true);
        total += sum_scroll();
    }
    TEST_ASSERT_INT_WITHIN(1, 23, total); /* the first step needs extra travel */

    step((ControlsInput){ .wheel_fresh = true }, true);
    total = 0;
    for (int d = 340; d >= -20; d -= 3) {
        step(finger((float)d), true);
        total += sum_scroll();
    }
    TEST_ASSERT_INT_WITHIN(1, -23, total);
}

static void test_no_jump_across_the_top(void) {
    for (int d = 340; d <= 380; d += 2) {
        step(finger((float)d), true);
        TEST_ASSERT_INT_WITHIN(1, 0, sum_scroll());
    }
}

static void test_resting_finger_and_lift_do_not_scroll(void) {
    for (int i = 0; i < 100; ++i) {
        step(finger(100.0f + (float)(i % 3) * 3.0f), true);
    }
    /* Signal collapses on lift-off and the angle swings wildly. */
    ControlsInput fading = { .wheel_fresh = true, .wheel_touched = true, .north = 2, .west = 3 };
    step(fading, true);
    step((ControlsInput){ .wheel_fresh = true }, true);
    TEST_ASSERT_EQUAL(0, sum_scroll());
}

static void test_putting_the_finger_down_elsewhere_does_not_scroll(void) {
    for (int i = 0; i < 5; ++i) step(finger(10.0f), true);
    step((ControlsInput){ .wheel_fresh = true }, true);
    for (int i = 0; i < 5; ++i) step(finger(200.0f), true);
    TEST_ASSERT_EQUAL(0, sum_scroll());
}

static void test_button_press_blocks_the_wheel_until_lift(void) {
    InputEvent event;
    for (int d = 0; d < 60; d += 2) {
        ControlsInput in = finger((float)d);
        in.buttons = CONTROL_MENU;
        step(in, true);
    }
    TEST_ASSERT_TRUE(Input_PopEvent(&event));
    TEST_ASSERT_EQUAL(INPUT_EVENT_TAP_ZONE, event.type);
    TEST_ASSERT_EQUAL(INPUT_TAP_ZONE_MENU, event.data.tap.zone);
    TEST_ASSERT_TRUE(event.data.tap.pressed);
    for (int d = 60; d < 160; d += 2) step(finger((float)d), true);
    TEST_ASSERT_TRUE(Input_PopEvent(&event));
    TEST_ASSERT_EQUAL(INPUT_TAP_ZONE_MENU, event.data.tap.zone);
    TEST_ASSERT_FALSE(event.data.tap.pressed);
    TEST_ASSERT_EQUAL(0, sum_scroll());
}

static void test_bounce_gives_one_press_and_one_release(void) {
    InputEvent event;
    static const uint8_t bounce[] = { 1, 0, 1, 1, 0, 1, 1, 1, 1, 1, 0, 1, 0, 0, 0, 0 };
    for (size_t i = 0; i < sizeof(bounce); ++i) {
        step((ControlsInput){ .buttons = bounce[i] ? CONTROL_CENTER : 0 }, true);
    }
    TEST_ASSERT_TRUE(Input_PopEvent(&event));
    TEST_ASSERT_EQUAL(INPUT_EVENT_CLICK, event.type);
    TEST_ASSERT_TRUE(event.data.click.pressed);
    TEST_ASSERT_TRUE(Input_PopEvent(&event));
    TEST_ASSERT_EQUAL(INPUT_EVENT_CLICK, event.type);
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

    TEST_ASSERT_TRUE(step(finger(0.0f), false).activity);
    for (int d = 0; d < 90; d += 2) step(finger((float)d), true);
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
    RUN_TEST(test_resting_finger_and_lift_do_not_scroll);
    RUN_TEST(test_putting_the_finger_down_elsewhere_does_not_scroll);
    RUN_TEST(test_button_press_blocks_the_wheel_until_lift);
    RUN_TEST(test_bounce_gives_one_press_and_one_release);
    RUN_TEST(test_play_tap_and_hold);
    RUN_TEST(test_the_press_that_wakes_the_player_is_ignored);
    RUN_TEST(test_dark_screen);
    RUN_TEST(test_hold_switch);
    RUN_TEST(test_hold_switch_lets_go_of_the_buttons);
    RUN_TEST(test_holding_a_button_keeps_the_screen_lit);
    RUN_TEST(test_queue_keeps_the_oldest_when_full);
    return UNITY_END();
}
