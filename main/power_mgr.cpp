// Idle low-power manager. See power_mgr.hpp for the contract.
//
// Pure decision logic kept free of FreeRTOS/display includes so it can be
// exercised by the host unit tests (test/unit/test_power_mgr.cpp) with injected
// fakes for the clock and backlight. console_base.cpp installs the real hooks.

#include "power_mgr.hpp"

#include <stddef.h>

namespace {

power_mgr_hooks_t s_hooks = {};
bool s_have_hooks = false;

uint32_t s_last_activity_ms = 0;
uint32_t s_idle_timeout_ms = POWER_IDLE_TIMEOUT_MS;
bool s_low_power = false;
int s_saved_brightness = -1;
bool s_ssh_remote_awake = true;

// Restore the backlight captured at sleep entry and return to the active state.
void wake_restore_backlight(void) {
    // Wake the panel first (it may need a settle delay) so it is displaying
    // before the backlight turns back on, avoiding a flash of a blank panel.
    if (s_have_hooks && s_hooks.panel_sleep) {
        s_hooks.panel_sleep(false);
    }
    if (s_have_hooks && s_hooks.brightness_supported && s_hooks.set_brightness) {
        int restore = (s_saved_brightness > 0) ? s_saved_brightness : 25;
        s_hooks.set_brightness(restore);
    }
    s_low_power = false;
}

uint32_t now_ms(void) {
    return (s_have_hooks && s_hooks.now_ms) ? s_hooks.now_ms() : 0;
}

}  // namespace

void power_mgr_init(const power_mgr_hooks_t *hooks) {
    if (hooks) {
        s_hooks = *hooks;
        s_have_hooks = true;
    } else {
        s_have_hooks = false;
    }
    s_low_power = false;
    s_saved_brightness = -1;
    s_last_activity_ms = now_ms();
}

void power_mark_activity(void) {
    s_last_activity_ms = now_ms();
    if (!s_low_power) return;
    wake_restore_backlight();
}

void power_mark_activity_remote(void) {
    // Disabled: remote output has no effect on power state.
    if (!s_ssh_remote_awake) return;

    // Only act on the sleep->wake transition. While already active, do NOT
    // reset the idle timer, so a continuous remote stream still sleeps after
    // the idle timeout measured from the last real user activity.
    if (!s_low_power) return;

    // Wake and start a fresh idle timeout from this moment.
    s_last_activity_ms = now_ms();
    wake_restore_backlight();
}

void power_mgr_set_ssh_remote_awake(bool enabled) {
    s_ssh_remote_awake = enabled;
}

bool power_mgr_get_ssh_remote_awake(void) {
    return s_ssh_remote_awake;
}

unsigned power_mgr_step(void) {
    // A timeout of 0 disables automatic low-power entry entirely.
    if (s_idle_timeout_ms == 0) {
        return s_low_power ? POWER_LOOP_DELAY_IDLE_MS : POWER_LOOP_DELAY_ACTIVE_MS;
    }

    const uint32_t now = now_ms();
    // Unsigned subtraction is wrap-safe for a monotonic millisecond clock.
    const uint32_t idle = now - s_last_activity_ms;

    if (!s_low_power && idle >= s_idle_timeout_ms) {
        if (s_have_hooks && s_hooks.brightness_supported &&
            s_hooks.get_brightness && s_hooks.set_brightness) {
            s_saved_brightness = s_hooks.get_brightness();
            s_hooks.set_brightness(0);  // backlight off
        }
        // Then put the panel itself to sleep (backlight already off, so no
        // visible artifact from stopping the panel source drivers).
        if (s_have_hooks && s_hooks.panel_sleep) {
            s_hooks.panel_sleep(true);
        }
        s_low_power = true;
    }

    return s_low_power ? POWER_LOOP_DELAY_IDLE_MS : POWER_LOOP_DELAY_ACTIVE_MS;
}

bool power_mgr_is_low_power(void) {
    return s_low_power;
}

void power_mgr_set_idle_timeout_ms(uint32_t timeout_ms) {
    s_idle_timeout_ms = timeout_ms;
    // Treat the change as activity so it applies from now, not retroactively.
    s_last_activity_ms = now_ms();
}

uint32_t power_mgr_get_idle_timeout_ms(void) {
    return s_idle_timeout_ms;
}
