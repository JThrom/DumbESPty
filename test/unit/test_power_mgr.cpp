/* Unit tests for main/power_mgr.cpp.
 *
 * The idle low-power decision logic is hardware-independent: the clock and the
 * backlight are injected via power_mgr_hooks_t. These tests drive a fake clock
 * and a fake backlight to verify the full state machine deterministically (no
 * FreeRTOS, no display driver, no real time). */
#include "gtest/gtest.h"

extern "C" {
#include "power_mgr.hpp"
}

namespace {

// Fake injected dependencies, shared via file-static state because the hooks
// are plain C function pointers.
uint32_t g_now = 0;
int g_brightness = 25;
int g_set_calls = 0;
int g_last_set = -999;
int g_panel_sleep_calls = 0;
int g_panel_last_sleep = -1;  // -1 none, 0 wake, 1 sleep

uint32_t fake_now_ms(void) { return g_now; }
int fake_get_brightness(void) { return g_brightness; }
void fake_set_brightness(int p) {
    g_set_calls++;
    g_last_set = p;
    g_brightness = p;
}
void fake_panel_sleep(bool s) {
    g_panel_sleep_calls++;
    g_panel_last_sleep = s ? 1 : 0;
}

class PowerMgrTest : public ::testing::Test {
protected:
    void SetUp() override {
        g_now = 1000;            // arbitrary non-zero start
        g_brightness = 25;
        g_set_calls = 0;
        g_last_set = -999;
        g_panel_sleep_calls = 0;
        g_panel_last_sleep = -1;
        installHooks(true);
        // Timeout is module-static and persists across tests; reset to default.
        power_mgr_set_idle_timeout_ms(POWER_IDLE_TIMEOUT_MS);
        // Remote-awake flag is also module-static; reset to its default (on).
        power_mgr_set_ssh_remote_awake(true);
    }

    void installHooks(bool brightness_supported) {
        power_mgr_hooks_t hooks = {};
        hooks.now_ms = fake_now_ms;
        hooks.get_brightness = fake_get_brightness;
        hooks.set_brightness = fake_set_brightness;
        hooks.brightness_supported = brightness_supported;
        hooks.panel_sleep = fake_panel_sleep;
        power_mgr_init(&hooks);
    }

    void advance(uint32_t ms) { g_now += ms; }
};

TEST_F(PowerMgrTest, StartsActive) {
    EXPECT_FALSE(power_mgr_is_low_power());
    EXPECT_EQ(power_mgr_step(), POWER_LOOP_DELAY_ACTIVE_MS);
}

TEST_F(PowerMgrTest, StaysActiveBeforeTimeout) {
    advance(POWER_IDLE_TIMEOUT_MS - 1);
    EXPECT_EQ(power_mgr_step(), POWER_LOOP_DELAY_ACTIVE_MS);
    EXPECT_FALSE(power_mgr_is_low_power());
    EXPECT_EQ(g_set_calls, 0);
}

TEST_F(PowerMgrTest, EntersLowPowerExactlyAtTimeout) {
    advance(POWER_IDLE_TIMEOUT_MS);
    EXPECT_EQ(power_mgr_step(), POWER_LOOP_DELAY_IDLE_MS);
    EXPECT_TRUE(power_mgr_is_low_power());
}

TEST_F(PowerMgrTest, TurnsBacklightOffOnEntry) {
    advance(POWER_IDLE_TIMEOUT_MS);
    power_mgr_step();
    EXPECT_EQ(g_last_set, 0);          // backlight off
    EXPECT_EQ(g_set_calls, 1);
}

TEST_F(PowerMgrTest, SavesAndRestoresBrightness) {
    g_brightness = 70;                 // user-set brightness before idle
    advance(POWER_IDLE_TIMEOUT_MS);
    power_mgr_step();
    EXPECT_TRUE(power_mgr_is_low_power());
    EXPECT_EQ(g_brightness, 0);

    power_mark_activity();             // wake
    EXPECT_FALSE(power_mgr_is_low_power());
    EXPECT_EQ(g_brightness, 70);       // restored to saved value
}

TEST_F(PowerMgrTest, ActivityResetsIdleTimer) {
    advance(POWER_IDLE_TIMEOUT_MS - 5);
    power_mgr_step();
    EXPECT_FALSE(power_mgr_is_low_power());

    power_mark_activity();             // reset timer
    advance(POWER_IDLE_TIMEOUT_MS - 5);
    EXPECT_EQ(power_mgr_step(), POWER_LOOP_DELAY_ACTIVE_MS);
    EXPECT_FALSE(power_mgr_is_low_power());
}

TEST_F(PowerMgrTest, ActivityWhileActiveDoesNotTouchBacklight) {
    power_mark_activity();
    EXPECT_EQ(g_set_calls, 0);         // no backlight call when already active
}

TEST_F(PowerMgrTest, WakeOnlySetsBrightnessOnce) {
    advance(POWER_IDLE_TIMEOUT_MS);
    power_mgr_step();                  // off (1 call)
    power_mark_activity();             // restore (2nd call)
    EXPECT_EQ(g_set_calls, 2);
    power_mark_activity();             // already active, no further call
    EXPECT_EQ(g_set_calls, 2);
}

TEST_F(PowerMgrTest, ReentersLowPowerAfterWake) {
    advance(POWER_IDLE_TIMEOUT_MS);
    power_mgr_step();
    EXPECT_TRUE(power_mgr_is_low_power());

    power_mark_activity();
    EXPECT_FALSE(power_mgr_is_low_power());

    advance(POWER_IDLE_TIMEOUT_MS);
    EXPECT_EQ(power_mgr_step(), POWER_LOOP_DELAY_IDLE_MS);
    EXPECT_TRUE(power_mgr_is_low_power());
}

TEST_F(PowerMgrTest, StepIsIdempotentWhileIdle) {
    advance(POWER_IDLE_TIMEOUT_MS);
    power_mgr_step();                  // enter (1 set call)
    advance(5000);
    power_mgr_step();                  // still idle, no extra backlight calls
    power_mgr_step();
    EXPECT_EQ(g_set_calls, 1);
    EXPECT_TRUE(power_mgr_is_low_power());
}

TEST_F(PowerMgrTest, NoBacklightCallsWhenUnsupported) {
    installHooks(/*brightness_supported=*/false);
    g_set_calls = 0;
    advance(POWER_IDLE_TIMEOUT_MS);
    EXPECT_EQ(power_mgr_step(), POWER_LOOP_DELAY_IDLE_MS);
    EXPECT_TRUE(power_mgr_is_low_power());  // still tracks state...
    power_mark_activity();
    EXPECT_FALSE(power_mgr_is_low_power());
    EXPECT_EQ(g_set_calls, 0);              // ...but never touches backlight
}

TEST_F(PowerMgrTest, ClockWrapAroundIsHandled) {
    // Start the activity timestamp near UINT32_MAX, then wrap the clock.
    g_now = 0xFFFFFFF0u;
    installHooks(true);                // last_activity = 0xFFFFFFF0
    power_mgr_set_idle_timeout_ms(POWER_IDLE_TIMEOUT_MS);
    g_now += POWER_IDLE_TIMEOUT_MS;    // wraps past zero
    EXPECT_EQ(power_mgr_step(), POWER_LOOP_DELAY_IDLE_MS);
    EXPECT_TRUE(power_mgr_is_low_power());
}

// --- configurable / disable-able timeout -------------------------------------

TEST_F(PowerMgrTest, DefaultTimeoutGetterMatchesDefine) {
    EXPECT_EQ(power_mgr_get_idle_timeout_ms(), (uint32_t)POWER_IDLE_TIMEOUT_MS);
}

TEST_F(PowerMgrTest, CustomTimeoutIsHonored) {
    power_mgr_set_idle_timeout_ms(5000);
    EXPECT_EQ(power_mgr_get_idle_timeout_ms(), 5000u);

    advance(4999);
    EXPECT_EQ(power_mgr_step(), POWER_LOOP_DELAY_ACTIVE_MS);
    EXPECT_FALSE(power_mgr_is_low_power());

    advance(1);                        // total 5000
    EXPECT_EQ(power_mgr_step(), POWER_LOOP_DELAY_IDLE_MS);
    EXPECT_TRUE(power_mgr_is_low_power());
}

TEST_F(PowerMgrTest, ZeroTimeoutDisablesLowPower) {
    power_mgr_set_idle_timeout_ms(0);
    EXPECT_EQ(power_mgr_get_idle_timeout_ms(), 0u);

    advance(POWER_IDLE_TIMEOUT_MS * 10);   // far beyond any normal timeout
    EXPECT_EQ(power_mgr_step(), POWER_LOOP_DELAY_ACTIVE_MS);
    EXPECT_FALSE(power_mgr_is_low_power());
    EXPECT_EQ(g_set_calls, 0);             // backlight never touched
}

TEST_F(PowerMgrTest, SettingTimeoutResetsIdleTimer) {
    advance(POWER_IDLE_TIMEOUT_MS - 5);    // almost idle on the default timeout
    power_mgr_set_idle_timeout_ms(POWER_IDLE_TIMEOUT_MS);  // resets the timer
    advance(10);                           // would have tripped the old deadline
    EXPECT_EQ(power_mgr_step(), POWER_LOOP_DELAY_ACTIVE_MS);
    EXPECT_FALSE(power_mgr_is_low_power());
}

TEST_F(PowerMgrTest, DisablingWhileIdleStopsFurtherSleepButKeepsState) {
    // Enter low-power on a short timeout, then disable.
    power_mgr_set_idle_timeout_ms(1000);
    advance(1000);
    power_mgr_step();
    EXPECT_TRUE(power_mgr_is_low_power());

    // Disabling does not force a wake on its own; activity (key/touch) does.
    power_mgr_set_idle_timeout_ms(0);
    power_mark_activity();
    EXPECT_FALSE(power_mgr_is_low_power());

    // With timeout disabled it never re-sleeps.
    advance(POWER_IDLE_TIMEOUT_MS * 10);
    EXPECT_EQ(power_mgr_step(), POWER_LOOP_DELAY_ACTIVE_MS);
    EXPECT_FALSE(power_mgr_is_low_power());
}

// --- panel sleep hook --------------------------------------------------------

TEST_F(PowerMgrTest, PanelSleepsOnIdleEntry) {
    advance(POWER_IDLE_TIMEOUT_MS);
    power_mgr_step();
    EXPECT_TRUE(power_mgr_is_low_power());
    EXPECT_EQ(g_panel_last_sleep, 1);      // panel put to sleep
    EXPECT_EQ(g_panel_sleep_calls, 1);
}

TEST_F(PowerMgrTest, PanelWakesOnActivity) {
    advance(POWER_IDLE_TIMEOUT_MS);
    power_mgr_step();                       // sleep (panel sleep=1)
    power_mark_activity();                  // wake
    EXPECT_FALSE(power_mgr_is_low_power());
    EXPECT_EQ(g_panel_last_sleep, 0);       // panel woken
    EXPECT_EQ(g_panel_sleep_calls, 2);      // one sleep + one wake
}

TEST_F(PowerMgrTest, PanelWakesOnRemoteOutput) {
    advance(POWER_IDLE_TIMEOUT_MS);
    power_mgr_step();                       // sleep
    power_mark_activity_remote();           // remote wake
    EXPECT_FALSE(power_mgr_is_low_power());
    EXPECT_EQ(g_panel_last_sleep, 0);
    EXPECT_EQ(g_panel_sleep_calls, 2);
}

TEST_F(PowerMgrTest, NoPanelSleepHookIsSafe) {
    // Hook omitted (NULL): must not crash and state machine still works.
    power_mgr_hooks_t hooks = {};
    hooks.now_ms = fake_now_ms;
    hooks.get_brightness = fake_get_brightness;
    hooks.set_brightness = fake_set_brightness;
    hooks.brightness_supported = true;
    hooks.panel_sleep = nullptr;
    power_mgr_init(&hooks);
    power_mgr_set_idle_timeout_ms(POWER_IDLE_TIMEOUT_MS);

    advance(POWER_IDLE_TIMEOUT_MS);
    power_mgr_step();
    EXPECT_TRUE(power_mgr_is_low_power());
    power_mark_activity();
    EXPECT_FALSE(power_mgr_is_low_power());
    EXPECT_EQ(g_panel_sleep_calls, 0);      // never called (NULL hook)
}

// --- remote (SSH output) wake behavior ---------------------------------------

TEST_F(PowerMgrTest, RemoteAwakeDefaultsOn) {
    EXPECT_TRUE(power_mgr_get_ssh_remote_awake());
}

TEST_F(PowerMgrTest, RemoteWakeRestoresBacklightFromSleep) {
    g_brightness = 70;
    advance(POWER_IDLE_TIMEOUT_MS);
    power_mgr_step();                       // sleep
    EXPECT_TRUE(power_mgr_is_low_power());
    EXPECT_EQ(g_brightness, 0);

    power_mark_activity_remote();           // remote output wakes it
    EXPECT_FALSE(power_mgr_is_low_power());
    EXPECT_EQ(g_brightness, 70);            // restored
}

TEST_F(PowerMgrTest, RemoteWakeStartsFreshIdleTimeout) {
    advance(POWER_IDLE_TIMEOUT_MS);
    power_mgr_step();                       // sleep
    EXPECT_TRUE(power_mgr_is_low_power());

    power_mark_activity_remote();           // wake + reset timer
    EXPECT_FALSE(power_mgr_is_low_power());

    advance(POWER_IDLE_TIMEOUT_MS - 1);     // just short of the fresh timeout
    EXPECT_EQ(power_mgr_step(), POWER_LOOP_DELAY_ACTIVE_MS);
    EXPECT_FALSE(power_mgr_is_low_power());

    advance(1);                             // now reaches the fresh timeout
    EXPECT_EQ(power_mgr_step(), POWER_LOOP_DELAY_IDLE_MS);
    EXPECT_TRUE(power_mgr_is_low_power());
}

TEST_F(PowerMgrTest, RemoteOutputWhileActiveDoesNotResetTimer) {
    // The key A2 behavior: continuous remote output must NOT keep the device
    // awake. While active, remote activity is a no-op on the timer.
    advance(POWER_IDLE_TIMEOUT_MS - 5);
    power_mark_activity_remote();           // should NOT reset the timer
    EXPECT_EQ(g_set_calls, 0);              // and must not touch the backlight
    advance(5);                             // reaches the original deadline
    EXPECT_EQ(power_mgr_step(), POWER_LOOP_DELAY_IDLE_MS);
    EXPECT_TRUE(power_mgr_is_low_power());  // slept despite remote output
}

TEST_F(PowerMgrTest, RemoteWakeDisabledIsNoOp) {
    power_mgr_set_ssh_remote_awake(false);
    EXPECT_FALSE(power_mgr_get_ssh_remote_awake());

    g_brightness = 70;
    advance(POWER_IDLE_TIMEOUT_MS);
    power_mgr_step();                       // sleep
    EXPECT_TRUE(power_mgr_is_low_power());

    power_mark_activity_remote();           // disabled: no wake
    EXPECT_TRUE(power_mgr_is_low_power());
    EXPECT_EQ(g_brightness, 0);            // still off

    // Real user activity still wakes it.
    power_mark_activity();
    EXPECT_FALSE(power_mgr_is_low_power());
    EXPECT_EQ(g_brightness, 70);
}

TEST_F(PowerMgrTest, RemoteWakeTogglable) {
    power_mgr_set_ssh_remote_awake(false);
    EXPECT_FALSE(power_mgr_get_ssh_remote_awake());
    power_mgr_set_ssh_remote_awake(true);
    EXPECT_TRUE(power_mgr_get_ssh_remote_awake());
}

}  // namespace
