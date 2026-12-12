#include "bridge_session.h"

#include "audio_protection.h"
#include "dualsense_types.h"
#include "haptics.h"
#include "hidhide.h"
#include "kunpeng_device.h"
#include "trigger_translation.h"
#include "usb_reconnect.h"
#include "usbip_dualsense.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <xinput.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <mutex>

namespace bsb {
namespace {

void write_log_line(const char* tag, const std::string& msg) noexcept {
    static std::mutex log_mu;
    std::lock_guard lock(log_mu);
    auto path = get_config_ini_path();
    const auto slash = path.find_last_of(L"\\/");
    if (slash != std::wstring::npos) path.resize(slash + 1);
    path += L"bridge.log";

    FILE* f = _wfopen(path.c_str(), L"ab");
    if (!f) return;
    SYSTEMTIME st{};
    GetLocalTime(&st);
    std::fprintf(f, "%04u-%02u-%02u %02u:%02u:%02u.%03u [%s] %s\r\n",
                 st.wYear, st.wMonth, st.wDay,
                 st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
                 tag, msg.c_str());
    std::fclose(f);
}

bool apply_trigger_cmd(KunpengController& ctrl, const ForceTriggerCommand& cmd) noexcept {
    switch (cmd.mode) {
    case TriggerMode::Race:
        return ctrl.trigger_race(cmd.side, cmd.params[0], cmd.params[1]);
    case TriggerMode::SniperBreak:
        return ctrl.trigger_shot(cmd.side, cmd.params[0], cmd.params[2], cmd.params[1]);
    case TriggerMode::RecoilRattle:
        return ctrl.trigger_gun(cmd.side, cmd.params[0],
                                std::max(cmd.params[1], cmd.params[2]), cmd.params[3]);
    case TriggerMode::Normal:
    default:
        return ctrl.trigger_clear(cmd.side);
    }
}

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

struct HighResTimer {
    HANDLE handle = nullptr;
    HighResTimer() noexcept {
        handle = CreateWaitableTimerExW(
            nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        if (!handle) {
            handle = CreateWaitableTimerW(nullptr, TRUE, nullptr);
        }
    }
    ~HighResTimer() {
        if (handle) CloseHandle(handle);
    }
    void arm_us(std::int64_t microseconds) const noexcept {
        if (!handle) return;
        LARGE_INTEGER due{};
        due.QuadPart = -(microseconds * 10LL); // relative 100ns units
        SetWaitableTimer(handle, &due, 0, nullptr, nullptr, FALSE);
    }
};

struct SharedFeedback {
    std::mutex mutex;
    HANDLE wake_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    std::array<std::array<std::uint8_t, 11>, 2> pending_triggers{};
    std::array<bool, 2> trigger_dirty{false, false};
    std::array<std::uint8_t, 2> rumble{};
    ULONGLONG rumble_at = 0;
    DualSenseAudioWaveform audio{};
    bool audio_fresh = false;

    ~SharedFeedback() {
        if (wake_event) CloseHandle(wake_event);
    }

    void on_hid(const DualSenseHidFeedback& fb) noexcept {
        bool wake = false;
        {
            std::lock_guard lock(mutex);
            if (fb.has_left_trigger()) {
                pending_triggers[0] = fb.left_trigger;
                trigger_dirty[0] = true;
                wake = true;
            }
            if (fb.has_right_trigger()) {
                pending_triggers[1] = fb.right_trigger;
                trigger_dirty[1] = true;
                wake = true;
            }
            if (fb.has_rumble_update()) {
                rumble[0] = fb.rumble_left;
                rumble[1] = fb.rumble_right;
                rumble_at = GetTickCount64();
                wake = true;
            }
        }
        if (wake && wake_event) SetEvent(wake_event);
    }

    void on_audio(const DualSenseAudioWaveform& wf) noexcept {
        {
            std::lock_guard lock(mutex);
            audio = wf;
            audio_fresh = true;
        }
        if (wake_event) SetEvent(wake_event);
    }
};

} // namespace

void BridgeSession::start(const AppConfig& initial_cfg, StatusCallback on_status) {
    stop();
    update_config(initial_cfg);
    on_status_ = std::move(on_status);
    stop_flag_.store(false, std::memory_order_release);
    error_latched_.store(false, std::memory_order_release);
    manual_retry_.store(false, std::memory_order_release);
    device_ping_.store(true, std::memory_order_release);
    worker_ = std::thread(&BridgeSession::worker_loop, this);
}

void BridgeSession::stop() noexcept {
    stop_flag_.store(true, std::memory_order_release);
    if (worker_.joinable()) {
        worker_.join();
    }
    publish_status(BridgeState::Idle, "Stopped");
}

void BridgeSession::update_config(const AppConfig& cfg) noexcept {
    const bool was_enabled = auto_bridge_.load(std::memory_order_acquire);
    auto_bridge_.store(cfg.auto_bridge, std::memory_order_release);
    enable_triggers_.store(cfg.enable_triggers, std::memory_order_release);
    enable_grips_.store(cfg.enable_grips, std::memory_order_release);
    enable_shoulders_.store(cfg.enable_shoulders, std::memory_order_release);
    enable_audio_haptics_.store(cfg.enable_audio_haptics, std::memory_order_release);
    grip_gain_pct_.store(cfg.grip_gain_pct, std::memory_order_release);
    shoulder_gain_pct_.store(cfg.shoulder_gain_pct, std::memory_order_release);
    if (!was_enabled && cfg.auto_bridge) {
        error_latched_.store(false, std::memory_order_release);
        manual_retry_.store(true, std::memory_order_release);
    }
    device_ping_.store(true, std::memory_order_release);
}

void BridgeSession::notify_device_change() noexcept {
    device_ping_.store(true, std::memory_order_release);
}

void BridgeSession::retry_now() noexcept {
    error_latched_.store(false, std::memory_order_release);
    auto_bridge_.store(true, std::memory_order_release);
    manual_retry_.store(true, std::memory_order_release);
    device_ping_.store(true, std::memory_order_release);
}

BridgeStatus BridgeSession::current_status() const {
    std::lock_guard lock(status_mutex_);
    return status_;
}

void BridgeSession::publish_status(BridgeState state, const std::string& detail,
                                   std::uint16_t pid, bool shoulders, bool uac_cancelled) {
    const char* tag = "INFO";
    switch (state) {
    case BridgeState::Connected:        tag = "READY"; break;
    case BridgeState::Connecting:       tag = "CONN";  break;
    case BridgeState::WaitingForDevice: tag = "WAIT";  break;
    case BridgeState::Paused:           tag = "PAUSE"; break;
    case BridgeState::Error:            tag = "ERROR"; break;
    case BridgeState::Idle:             tag = "STOP";  break;
    }
    write_log_line(tag, detail);
    BridgeStatus snap{state, pid, shoulders, uac_cancelled, detail};
    {
        std::lock_guard lock(status_mutex_);
        status_ = snap;
    }
    if (on_status_) {
        on_status_(snap);
    }
}

void BridgeSession::worker_loop() noexcept {
    while (!stop_flag_.load(std::memory_order_acquire)) {
        if (!auto_bridge_.load(std::memory_order_acquire)) {
            if (current_status().state != BridgeState::Paused) {
                publish_status(BridgeState::Paused, "Paused");
            }
            Sleep(150);
            continue;
        }

        // If a previous attempt failed, do NOT spam retries / UAC prompts.
        // Wait for manual retry or physical unplug+replug of the controller.
        if (error_latched_.load(std::memory_order_acquire)) {
            if (manual_retry_.exchange(false, std::memory_order_acq_rel)) {
                error_latched_.store(false, std::memory_order_release);
            } else {
                // Only clear latch automatically if controller is physically unplugged.
                if (device_ping_.exchange(false, std::memory_order_acq_rel) &&
                    enumerate_kunpeng_devices().empty()) {
                    error_latched_.store(false, std::memory_order_release);
                    publish_status(BridgeState::WaitingForDevice,
                                   "Waiting for Kunpeng 70 (XInput mode)...");
                }
                Sleep(200);
                continue;
            }
        }

        const bool fatal_error = run_single_session();
        if (fatal_error) {
            error_latched_.store(true, std::memory_order_release);
            device_ping_.store(false, std::memory_order_release);
            continue;
        }

        // Normal wait while polling for device arrival.
        for (int i = 0; i < 15 && !stop_flag_.load(std::memory_order_acquire); ++i) {
            if (!auto_bridge_.load(std::memory_order_acquire)) break;
            if (device_ping_.exchange(false, std::memory_order_acq_rel)) {
                Sleep(350); // debounce USB enumeration
                break;
            }
            Sleep(100);
        }
    }
}

bool BridgeSession::run_single_session() noexcept {
    if (!is_hidhide_installed()) {
        publish_status(BridgeState::Error, "HidHide driver missing. Install HidHide first.");
        return true;
    }
    if (!is_usbip_driver_installed()) {
        publish_status(BridgeState::Error,
                       is_usbip_service_registered()
                           ? "usbip-win2 is installed but not loaded yet. Restart Windows (or re-enable 'USBip 3.X Emulated Host Controller' in Device Manager)."
                           : "usbip-win2 driver (usbip2_ude) missing. Install usbip-win2 first.");
        return true;
    }

    const auto candidates = enumerate_kunpeng_devices();
    std::string control_path;
    std::uint16_t product = 0;
    bool has_shoulders = false;
    for (const auto& c : candidates) {
        if (std::strcmp(c.access, "ready") == 0) {
            control_path = c.path;
            product = c.product;
            has_shoulders = c.has_shoulders;
            break;
        }
    }

    if (control_path.empty()) {
        if (current_status().state != BridgeState::WaitingForDevice) {
            publish_status(BridgeState::WaitingForDevice,
                           candidates.empty()
                               ? "Waiting for Kunpeng 70 (XInput mode)..."
                               : "Kunpeng 70 control interface busy. Close Beitong software.");
        }
        return false;
    }

    if (is_virtual_dualsense_present()) {
        publish_status(BridgeState::Error,
                       "A virtual DualSense is already active on usbip-win2.");
        return true;
    }

    publish_status(BridgeState::Connecting, "Isolating Kunpeng 70...", product, has_shoulders);

    const auto exe_path = get_executable_path();
    if (exe_path.empty()) {
        publish_status(BridgeState::Error, "Could not resolve executable path.");
        return true;
    }

    const auto targets = find_kunpeng_gamepad_nodes(control_path, product);
    if (targets.empty()) {
        publish_status(BridgeState::Error,
                       "Kunpeng XInput interface (MI_00) not found. Switch controller to XInput mode.");
        return true;
    }

    HidHideIsolation isolation;
    std::string err;
    if (!isolation.activate(exe_path, targets, err)) {
        publish_status(BridgeState::Error, err, product, has_shoulders);
        return true;
    }

    // Cycle ONLY this Kunpeng USB port so Windows/games drop existing XInput handles.
    const DWORD reconnect_err = request_kunpeng_usb_reconnect(exe_path, targets.front(), product);
    if (reconnect_err != ERROR_SUCCESS) {
        isolation.restore();
        if (reconnect_err == ERROR_CANCELLED) {
            auto_bridge_.store(false, std::memory_order_release);
            publish_status(BridgeState::Paused,
                           "Admin permission cancelled (needed to re-enumerate hidden USB port).",
                           product, has_shoulders, true);
            return false;
        }
        char msg[160];
        std::snprintf(msg, sizeof(msg),
                      "USB port reconnect failed (Win32 error %lu). Replug receiver or Retry.",
                      static_cast<unsigned long>(reconnect_err));
        publish_status(BridgeState::Error, msg, product, has_shoulders);
        return true;
    }

    // Wait for refreshed gamepad nodes AND HID control interface after port cycle.
    std::vector<std::wstring> refreshed;
    KunpengController controller;
    for (unsigned attempt = 0; attempt < 80 && !stop_flag_.load(std::memory_order_acquire); ++attempt) {
        if (!auto_bridge_.load(std::memory_order_acquire)) {
            isolation.restore();
            return false;
        }
        if (refreshed.size() < 3) {
            refreshed = find_kunpeng_gamepad_nodes(control_path, product);
            if (refreshed.size() < 3) {
                for (const auto& c : enumerate_kunpeng_devices()) {
                    if (c.product == product && std::strcmp(c.access, "ready") == 0) {
                        control_path = c.path;
                        refreshed = find_kunpeng_gamepad_nodes(control_path, product);
                        if (refreshed.size() >= 3) break;
                    }
                }
            }
        }
        if (refreshed.size() >= 3 && !controller.is_open()) {
            if (!controller.open(control_path, product)) {
                for (const auto& c : enumerate_kunpeng_devices()) {
                    if (c.product == product && std::strcmp(c.access, "ready") == 0) {
                        if (controller.open(c.path, product)) {
                            control_path = c.path;
                            break;
                        }
                    }
                }
            }
        }
        if (refreshed.size() >= 3 && controller.is_open()) break;
        Sleep(100);
    }

    if (refreshed.empty() || refreshed.front() != targets.front()) {
        controller.close();
        isolation.restore();
        publish_status(BridgeState::Error,
                       "Kunpeng XInput interface changed during reconnect.", product, has_shoulders);
        return true;
    }
    if (!isolation.activate(exe_path, refreshed, err)) {
        controller.close();
        isolation.restore();
        publish_status(BridgeState::Error, err, product, has_shoulders);
        return true;
    }
    if (!controller.is_open()) {
        isolation.restore();
        publish_status(BridgeState::Error,
                       "Could not reopen Kunpeng 70 HID control interface after USB reconnect.",
                       product, has_shoulders);
        return true;
    }

    // Pair XInput slot
    DWORD slot = XUSER_MAX_COUNT;
    XINPUT_STATE xstate{};
    for (unsigned attempt = 0; attempt < 50 && !stop_flag_.load(std::memory_order_acquire); ++attempt) {
        DWORD exact_slot = XUSER_MAX_COUNT;
        DWORD only_slot = XUSER_MAX_COUNT;
        unsigned exact_count = 0;
        unsigned connected = 0;

        for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i) {
            if (XInputGetState(i, &xstate) != ERROR_SUCCESS) continue;
            ++connected;
            only_slot = i;
            const auto id = query_xinput_identity(i);
            if (id.vendor == kBetopVendorId && id.product == product) {
                exact_slot = i;
                ++exact_count;
            }
        }
        if (exact_count == 1) {
            slot = exact_slot;
            break;
        }
        if (exact_count == 0 && connected == 1) {
            const auto id = query_xinput_identity(only_slot);
            if (id.vendor == 0 || id.vendor == 0x045Eu) {
                slot = only_slot;
                break;
            }
        }
        if (connected > 0 && exact_count > 1) break;
        Sleep(100);
    }

    if (slot >= XUSER_MAX_COUNT || XInputGetState(slot, &xstate) != ERROR_SUCCESS) {
        controller.close();
        isolation.restore();
        publish_status(BridgeState::Error,
                       "Could not pair Kunpeng 70 XInput slot after HidHide. Verify XInput mode.",
                       product, has_shoulders);
        return true;
    }

    const bool use_audio = enable_audio_haptics_.load(std::memory_order_acquire);
    AudioEndpointProtection audio_protect;
    if (use_audio) {
        audio_protect.capture();
    }

    SharedFeedback feedback;
    NativeUsbipDualSense virtual_ds;
    if (!virtual_ds.start(
            use_audio,
            [&](const DualSenseHidFeedback& fb) { feedback.on_hid(fb); },
            [&](const DualSenseAudioWaveform& wf) { feedback.on_audio(wf); },
            err)) {
        controller.close();
        isolation.restore();
        publish_status(BridgeState::Error, err, product, has_shoulders);
        return true;
    }

    // Protect default Windows audio playback device without blocking input startup.
    std::thread audio_guard_thread;
    if (use_audio) {
        audio_guard_thread = std::thread([&audio_protect]() noexcept {
            audio_protect.protect_after_attach(2500);
        });
    }

    {
        char ready_msg[96];
        std::snprintf(ready_msg, sizeof(ready_msg), "%s (PID %04X) -> DualSense Active",
                      kunpeng_model_name(product), static_cast<unsigned>(product));
        publish_status(BridgeState::Connected, ready_msg, product, has_shoulders);
    }

    // Main adaptive 500 Hz (2 ms active) / 125 Hz (8 ms idle) low-latency bridge loop.
    // Uses a high-resolution waitable timer + instant feedback wakeup event with zero
    // steady-state heap allocations and no global timeBeginPeriod(1) power penalty.
    HighResTimer loop_timer;
    const int prev_priority = GetThreadPriority(GetCurrentThread());
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);

    AdaptiveTriggerEngine trigger_engine;
    std::array<std::uint8_t, 2> applied_shoulders{};
    std::array<ULONGLONG, 2> shoulder_written_at{};
    std::array<std::uint16_t, 2> applied_grips{};
    ULONGLONG grip_written_at = 0;
    std::array<std::array<float, 2>, 8> haptic_frames{};
    ULONGLONG last_audio_at = 0;
    DWORD last_packet_num = 0;
    ULONGLONG last_activity_at = GetTickCount64();
    bool triggers_were_enabled = enable_triggers_.load(std::memory_order_relaxed);
    std::string runtime_error;

    while (!stop_flag_.load(std::memory_order_acquire) &&
           auto_bridge_.load(std::memory_order_acquire) &&
           virtual_ds.is_running()) {
        if (XInputGetState(slot, &xstate) != ERROR_SUCCESS) {
            runtime_error = "Kunpeng 70 disconnected.";
            break;
        }

        const ULONGLONG now = GetTickCount64();
        if (xstate.dwPacketNumber != last_packet_num) {
            last_packet_num = xstate.dwPacketNumber;
            last_activity_at = now;
        }

        const auto& gp = xstate.Gamepad;
        const XInputPadState pad{
            gp.sThumbLX, gp.sThumbLY, gp.sThumbRX, gp.sThumbRY,
            gp.bLeftTrigger, gp.bRightTrigger, gp.wButtons
        };
        virtual_ds.set_input(map_xinput_to_dualsense(pad));

        // Snapshot latest feedback under short lock
        std::array<std::array<std::uint8_t, 11>, 2> new_triggers{};
        std::array<bool, 2> has_new_trigger{false, false};
        std::array<std::uint8_t, 2> legacy_rumble{};
        ULONGLONG rumble_at = 0;
        {
            std::lock_guard lock(feedback.mutex);
            for (std::size_t s = 0; s < 2; ++s) {
                if (feedback.trigger_dirty[s]) {
                    new_triggers[s] = feedback.pending_triggers[s];
                    has_new_trigger[s] = true;
                    feedback.trigger_dirty[s] = false;
                }
            }
            if (feedback.audio_fresh) {
                last_audio_at = now;
                for (std::size_t i = 0; i < 8; ++i) {
                    haptic_frames[i][0] = static_cast<float>(feedback.audio.left[i]) / 32768.0f;
                    haptic_frames[i][1] = static_cast<float>(feedback.audio.right[i]) / 32768.0f;
                }
                feedback.audio_fresh = false;
            }
            legacy_rumble = feedback.rumble;
            rumble_at = feedback.rumble_at;
        }

        // 1. Adaptive Triggers (static + live Bow / Zone / Periodic emulation)
        const bool trig_on = enable_triggers_.load(std::memory_order_relaxed);
        if (!trig_on && triggers_were_enabled) {
            trigger_engine.reset();
            controller.trigger_clear(0);
            controller.trigger_clear(1);
        }
        triggers_were_enabled = trig_on;

        if (trig_on) {
            const std::uint8_t pos[2] = {gp.bLeftTrigger, gp.bRightTrigger};
            for (std::uint8_t side = 0; side < 2; ++side) {
                if (has_new_trigger[side]) {
                    if (auto cmd = trigger_engine.apply_effect(side, new_triggers[side], now)) {
                        if (!apply_trigger_cmd(controller, *cmd)) {
                            runtime_error = "Kunpeng trigger HID write failed.";
                            break;
                        }
                    }
                }
                if (auto dyn = trigger_engine.step(side, pos[side], now)) {
                    if (!apply_trigger_cmd(controller, *dyn)) {
                        runtime_error = "Kunpeng trigger HID write failed.";
                        break;
                    }
                }
            }
            if (!runtime_error.empty()) break;
        }

        // 2. Grip Rumble & KP70C Shoulder Haptics
        const bool grips_on = enable_grips_.load(std::memory_order_relaxed);
        const bool shoulders_on = has_shoulders && enable_shoulders_.load(std::memory_order_relaxed);
        const float grip_gain = grips_on ? (static_cast<float>(grip_gain_pct_.load(std::memory_order_relaxed)) / 100.0f) : 0.0f;
        const float shoulder_gain = shoulders_on ? (static_cast<float>(shoulder_gain_pct_.load(std::memory_order_relaxed)) / 100.0f) : 0.0f;

        const bool native_audio = (last_audio_at != 0) && ((now - last_audio_at) < 80u);
        if (!native_audio) {
            const std::array<float, 2> stereo{
                static_cast<float>(legacy_rumble[0]) / 255.0f,
                static_cast<float>(legacy_rumble[1]) / 255.0f
            };
            haptic_frames.fill(stereo);
        }

        HapticLevels levels = map_haptics_8(haptic_frames, shoulders_on, shoulder_gain, grips_on, grip_gain);
        if (grips_on && (!native_audio || (rumble_at != 0 && (now - rumble_at) < 150u))) {
            for (std::size_t side = 0; side < 2; ++side) {
                const auto leg = static_cast<std::uint16_t>(static_cast<unsigned>(legacy_rumble[side]) * 257u);
                levels.grips[side] = native_audio ? std::max(levels.grips[side], leg) : leg;
            }
        }
        for (std::size_t side = 0; side < 2; ++side) {
            levels.grips[side] = grips_on ? shape_grip_drive(levels.grips[side], grip_gain) : 0;
        }

        if (has_shoulders) {
            for (unsigned side = 0; side < 2; ++side) {
                const std::uint8_t lvl = shoulders_on ? levels.shoulders[side] : 0;
                if (lvl != applied_shoulders[side] || (lvl != 0 && (now - shoulder_written_at[side]) >= 250u)) {
                    if (!controller.shoulder_level(side, lvl)) {
                        runtime_error = "Kunpeng shoulder HID write failed.";
                        break;
                    }
                    applied_shoulders[side] = lvl;
                    shoulder_written_at[side] = now;
                }
            }
            if (!runtime_error.empty()) break;
        }

        const bool grips_active = (levels.grips[0] != 0 || levels.grips[1] != 0);
        if (applied_grips != levels.grips || (grips_active && (now - grip_written_at) >= 40u)) {
            XINPUT_VIBRATION vib{levels.grips[0], levels.grips[1]};
            if (XInputSetState(slot, &vib) != ERROR_SUCCESS) {
                runtime_error = "Kunpeng grip XInput write failed.";
                break;
            }
            applied_grips = levels.grips;
            grip_written_at = now;
        }

        // 2 ms (500 Hz) while active or receiving audio haptics; 8 ms (125 Hz) when idle > 2 s.
        // Wakes immediately (<0.1 ms) whenever DualSense trigger/rumble/audio feedback arrives.
        const bool active = ((now - last_activity_at) < 2000u) || native_audio || grips_active;
        const std::int64_t wait_us = active ? 2000LL : 8000LL;
        if (loop_timer.handle && feedback.wake_event) {
            loop_timer.arm_us(wait_us);
            const HANDLE handles[2] = {loop_timer.handle, feedback.wake_event};
            WaitForMultipleObjects(2, handles, FALSE, 16);
        } else {
            Sleep(active ? 2 : 8);
        }
    }

    SetThreadPriority(GetCurrentThread(), prev_priority);

    // Clean teardown in strict order
    controller.reset_all();
    XINPUT_VIBRATION zero_vib{};
    XInputSetState(slot, &zero_vib);
    controller.close();

    virtual_ds.stop();
    if (audio_guard_thread.joinable()) {
        audio_guard_thread.join();
    }
    isolation.restore();

    if (!stop_flag_.load(std::memory_order_acquire) &&
        auto_bridge_.load(std::memory_order_acquire) &&
        !runtime_error.empty()) {
        publish_status(BridgeState::WaitingForDevice, runtime_error);
    }
    return false;
}

} // namespace bsb
