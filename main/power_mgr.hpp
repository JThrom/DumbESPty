#ifndef POWER_MGR_HPP
#define POWER_MGR_HPP

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Idle low-power management.
//
// The device enters a low-power state when no user HID input, no SSH terminal
// output, and no touchscreen activity have occurred for the configured idle
// timeout. Low power means:
//   - display backlight turned off
//   - main loop slowed (longer vTaskDelay) to reduce CPU wakeups
// Any subsequent activity (key press, touch, or SSH output) restores full
// brightness and the fast loop cadence immediately.
//
// The idle timeout is runtime-configurable (via the `idleTimeout` shell
// command, persisted in NVS); a timeout of 0 disables auto low-power entirely.
//
// The decision logic is hardware-independent and host-unit-testable: time and
// the backlight are injected via the hooks below. console_base.cpp wires the
// real FreeRTOS tick clock and the Waveshare backlight driver at startup; the
// host tests inject deterministic fakes.

// Default idle timeout in milliseconds (used until overridden at runtime).
#define POWER_IDLE_TIMEOUT_MS 30000

// Loop delay (milliseconds) returned by power_mgr_step() in each state.
#define POWER_LOOP_DELAY_ACTIVE_MS 10
#define POWER_LOOP_DELAY_IDLE_MS 100

// Injected dependencies.
//   now_ms()              -> a monotonic millisecond clock.
//   get_brightness()      -> current backlight percent (0..100).
//   set_brightness(p)     -> apply backlight percent (0 == off).
//   brightness_supported  -> if false, backlight control is skipped.
//   panel_sleep(s)        -> put the display panel into (s=true) / out of
//                            (s=false) its low-power sleep state. Optional
//                            (may be NULL); called on the sleep-enter and wake
//                            transitions in addition to set_brightness.
typedef struct {
    uint32_t (*now_ms)(void);
    int (*get_brightness)(void);
    void (*set_brightness)(int percent);
    bool brightness_supported;
    void (*panel_sleep)(bool sleep);
} power_mgr_hooks_t;

// Install the hooks and reset internal state to "active". Call once at startup
// (and in test setup). Marks current time as the last activity.
void power_mgr_init(const power_mgr_hooks_t *hooks);

// Record user activity (HID key, touch). Resets the idle timer; if currently in
// low-power, restores the saved brightness and returns to the active state
// immediately.
void power_mark_activity(void);

// Record REMOTE (SSH terminal output) activity. Unlike user activity, this
// wakes the device only on the sleep->wake transition and does NOT keep the
// device awake while output flows continuously:
//   - If currently low-power: restore brightness AND reset the idle timer
//     (a fresh full idle timeout begins from this wake).
//   - If already active: no-op (does not reset the timer), so a continuous
//     remote stream still sleeps after the idle timeout measured from the last
//     real user activity.
// Gated by the "SSH remote awake" flag: when disabled, this is a full no-op
// (remote output neither wakes nor affects the idle timer). See
// power_mgr_set/get_ssh_remote_awake below. Default: enabled.
void power_mark_activity_remote(void);

// Enable/disable remote (SSH output) wake behavior. Does not persist; the
// caller (shell) owns NVS persistence. Default is enabled.
void power_mgr_set_ssh_remote_awake(bool enabled);
bool power_mgr_get_ssh_remote_awake(void);

// Run one idle-management step. Returns the recommended loop delay in ms for
// this iteration (short when active, long when idle). Call once per main loop.
unsigned power_mgr_step(void);

// True when currently in the low-power (backlight-off) state. Exposed for
// tests and diagnostics.
bool power_mgr_is_low_power(void);

// Set/get the idle timeout in milliseconds. A value of 0 disables automatic
// low-power entry (the device never sleeps on its own). Setting a new timeout
// also resets the idle timer (treated as activity) so the change takes effect
// from "now" rather than retroactively. Does not persist; the caller (shell)
// owns NVS persistence.
void power_mgr_set_idle_timeout_ms(uint32_t timeout_ms);
uint32_t power_mgr_get_idle_timeout_ms(void);

#ifdef __cplusplus
}
#endif

#endif
