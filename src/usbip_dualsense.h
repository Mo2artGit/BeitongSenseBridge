#pragma once

#include "dualsense_types.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace bsb {

[[nodiscard]] bool is_usbip_driver_installed() noexcept;
[[nodiscard]] bool is_usbip_service_registered() noexcept;
[[nodiscard]] bool is_virtual_dualsense_present() noexcept;

// Pure-helper functions exposed for unit testing
[[nodiscard]] bool parse_dualsense_output_report(
    const std::uint8_t* data, std::size_t len, DualSenseHidFeedback& out) noexcept;

void synthesize_trigger_feedback_status(
    const std::array<std::uint8_t, 11>& effect,
    std::uint8_t position,
    std::uint8_t& out_feedback,
    std::uint8_t& out_effect_nibble) noexcept;

[[nodiscard]] std::vector<std::uint8_t> build_dualsense_config_descriptor(bool include_audio);
[[nodiscard]] const std::uint8_t* dualsense_hid_report_descriptor(std::size_t& size) noexcept;

struct VirtualDualSenseStats {
    std::uint64_t input_reports = 0;
    std::uint64_t output_reports = 0;
    std::uint64_t trigger_reports = 0;
    std::uint64_t audio_frames = 0;
};

class NativeUsbipDualSense {
public:
    using HidFeedbackCallback = std::function<void(const DualSenseHidFeedback&)>;
    using AudioWaveformCallback = std::function<void(const DualSenseAudioWaveform&)>;

    NativeUsbipDualSense() = default;
    ~NativeUsbipDualSense();

    NativeUsbipDualSense(const NativeUsbipDualSense&) = delete;
    NativeUsbipDualSense& operator=(const NativeUsbipDualSense&) = delete;

    bool start(bool enable_audio_haptics,
               HidFeedbackCallback on_hid,
               AudioWaveformCallback on_audio,
               std::string& error);
    void stop() noexcept;

    void set_input(const DualSenseInput& input) noexcept;
    [[nodiscard]] bool is_running() const noexcept { return running_.load(std::memory_order_acquire); }
    [[nodiscard]] VirtualDualSenseStats stats() const noexcept;

private:
    struct PendingIsoReply {
        std::uint32_t seqnum = 0;
        std::chrono::steady_clock::time_point due{};
        std::vector<std::uint8_t> wire_bytes;
    };

    void server_loop() noexcept;
    void handle_connection(std::uintptr_t sock) noexcept;
    void iso_pacing_loop() noexcept;

    bool send_locked(std::uintptr_t sock, const std::uint8_t* data, std::size_t len) noexcept;
    void build_usb_input_report(std::uint8_t out[64]) noexcept;
    void handle_ep0(const std::uint8_t setup[8],
                    const std::uint8_t* out_data, std::size_t out_len,
                    std::vector<std::uint8_t>& resp) noexcept;
    void handle_hid_output(const std::uint8_t* data, std::size_t len) noexcept;
    void consume_audio_iso_out(const std::uint8_t* data, std::size_t len) noexcept;

    bool attach_vhci(std::uint16_t port, std::string& error) noexcept;
    void detach_vhci() noexcept;

    bool include_audio_ = true;
    std::vector<std::uint8_t> config_descriptor_;

    HidFeedbackCallback on_hid_;
    AudioWaveformCallback on_audio_;

    std::atomic_bool running_{false};
    std::atomic_bool stop_requested_{false};
    std::uintptr_t listen_sock_ = ~static_cast<std::uintptr_t>(0);
    std::uintptr_t client_sock_ = ~static_cast<std::uintptr_t>(0);
    std::mutex sock_write_mutex_;
    int attached_vhci_port_ = 0;

    std::thread server_thread_;
    std::thread iso_thread_;

    // Input & DualSense device state
    std::mutex state_mutex_;
    void* input_event_ = nullptr; // Win32 HANDLE
    DualSenseInput input_{};
    std::uint64_t input_version_ = 0;
    std::uint64_t last_sent_input_version_ = 0;
    std::chrono::steady_clock::time_point last_input_sent_at_{};
    std::array<std::uint8_t, 11> right_trigger_effect_{};
    std::array<std::uint8_t, 11> left_trigger_effect_{};
    std::uint32_t host_timestamp_ = 0;
    std::uint8_t subcommand_[2]{};
    std::uint8_t interface_alt_[4]{};
    std::uint8_t seq_counter_ = 0;
    std::uint32_t usb_timestamp_ = 0;

    // 48 kHz -> 1 kHz audio haptic decimator (8-sample window)
    std::int64_t decimate_left_ = 0;
    std::int64_t decimate_right_ = 0;
    std::uint32_t decimate_frames_ = 0;
    std::uint64_t audio_front_sum_ = 0;
    std::uint64_t audio_haptic_sum_ = 0;
    std::uint16_t audio_front_peak_ = 0;
    std::uint16_t audio_haptic_peak_ = 0;
    std::uint32_t audio_window_frames_ = 0;
    DualSenseAudioWaveform wave_accum_{};
    std::uint8_t wave_samples_ = 0;

    // Paced ISO OUT queue
    std::mutex iso_mutex_;
    std::condition_variable iso_cv_;
    std::deque<PendingIsoReply> iso_queue_;
    std::chrono::steady_clock::time_point next_iso_deadline_{};

    std::atomic_uint64_t stat_inputs_{0};
    std::atomic_uint64_t stat_outputs_{0};
    std::atomic_uint64_t stat_triggers_{0};
    std::atomic_uint64_t stat_audio_{0};
};

} // namespace bsb
