#pragma once

#include "config.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace bsb {

enum class BridgeState : std::uint8_t {
    Idle = 0,
    WaitingForDevice,
    Connecting,
    Connected,
    Paused,
    Error
};

struct BridgeStatus {
    BridgeState state = BridgeState::Idle;
    std::uint16_t product_id = 0;
    bool has_shoulders = false;
    bool uac_cancelled = false;
    std::string detail;
};

class BridgeSession {
public:
    using StatusCallback = std::function<void(const BridgeStatus&)>;

    BridgeSession() = default;
    ~BridgeSession() { stop(); }

    BridgeSession(const BridgeSession&) = delete;
    BridgeSession& operator=(const BridgeSession&) = delete;

    void start(const AppConfig& initial_cfg, StatusCallback on_status);
    void stop() noexcept;

    // Live-update settings without restarting the bridge.
    void update_config(const AppConfig& cfg) noexcept;

    // Wake up immediately when a USB device arrives.
    void notify_device_change() noexcept;

    // Manually clear an error latch and retry connecting immediately.
    void retry_now() noexcept;

    [[nodiscard]] BridgeStatus current_status() const;

private:
    void worker_loop() noexcept;
    bool run_single_session() noexcept; // returns true if fatal error latched (do not auto-retry)
    void publish_status(BridgeState state, const std::string& detail,
                        std::uint16_t pid = 0, bool shoulders = false,
                        bool uac_cancelled = false);

    StatusCallback on_status_;
    mutable std::mutex status_mutex_;
    BridgeStatus status_{};

    std::atomic_bool stop_flag_{false};
    std::atomic_bool device_ping_{false};
    std::atomic_bool manual_retry_{false};
    std::atomic_bool error_latched_{false};
    std::atomic_bool auto_bridge_{true};
    std::atomic_bool enable_triggers_{true};
    std::atomic_bool enable_grips_{true};
    std::atomic_bool enable_shoulders_{true};
    std::atomic_bool enable_audio_haptics_{true};
    std::atomic_int grip_gain_pct_{80};
    std::atomic_int shoulder_gain_pct_{65};

    std::thread worker_;
};

} // namespace bsb
