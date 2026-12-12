#pragma once

#include <array>
#include <cstdint>

namespace bsb {

namespace ds_button {
inline constexpr std::uint32_t kSquare   = 0x00000010u;
inline constexpr std::uint32_t kCross    = 0x00000020u;
inline constexpr std::uint32_t kCircle   = 0x00000040u;
inline constexpr std::uint32_t kTriangle = 0x00000080u;
inline constexpr std::uint32_t kL1       = 0x00000100u;
inline constexpr std::uint32_t kR1       = 0x00000200u;
inline constexpr std::uint32_t kL2       = 0x00000400u;
inline constexpr std::uint32_t kR2       = 0x00000800u;
inline constexpr std::uint32_t kCreate   = 0x00001000u;
inline constexpr std::uint32_t kOptions  = 0x00002000u;
inline constexpr std::uint32_t kL3       = 0x00004000u;
inline constexpr std::uint32_t kR3       = 0x00008000u;
inline constexpr std::uint32_t kPS       = 0x00010000u;
inline constexpr std::uint32_t kTouchpad = 0x00020000u;
inline constexpr std::uint32_t kMicMute  = 0x00040000u;
} // namespace ds_button

namespace ds_dpad {
inline constexpr std::uint8_t kUp    = 0x01;
inline constexpr std::uint8_t kDown  = 0x02;
inline constexpr std::uint8_t kLeft  = 0x04;
inline constexpr std::uint8_t kRight = 0x08;
} // namespace ds_dpad

struct DualSenseInput {
    std::uint8_t lx = 0x80;
    std::uint8_t ly = 0x80;
    std::uint8_t rx = 0x80;
    std::uint8_t ry = 0x80;
    std::uint8_t l2 = 0;
    std::uint8_t r2 = 0;
    std::uint8_t dpad = 0;
    std::uint32_t buttons = 0;
    std::int16_t gyro_x = 0;
    std::int16_t gyro_y = 0;
    std::int16_t gyro_z = 0;
    std::int16_t accel_x = 0;
    std::int16_t accel_y = 0;
    std::int16_t accel_z = -8192; // -1g resting orientation
};

struct XInputPadState {
    std::int16_t thumb_lx = 0;
    std::int16_t thumb_ly = 0;
    std::int16_t thumb_rx = 0;
    std::int16_t thumb_ry = 0;
    std::uint8_t left_trigger = 0;
    std::uint8_t right_trigger = 0;
    std::uint16_t buttons = 0;
};

[[nodiscard]] inline DualSenseInput map_xinput_to_dualsense(const XInputPadState& s) noexcept {
    constexpr std::uint8_t kTriggerThreshold = 30;
    const auto axis = [](std::int16_t v, bool invert) noexcept -> std::uint8_t {
        const auto shifted = static_cast<std::uint32_t>(static_cast<std::int32_t>(v) + 32768);
        const auto mapped = static_cast<std::uint8_t>((shifted * 255u + 32767u) / 65535u);
        return invert ? static_cast<std::uint8_t>(255u - mapped) : mapped;
    };

    DualSenseInput out{};
    out.lx = axis(s.thumb_lx, false);
    out.ly = axis(s.thumb_ly, true);
    out.rx = axis(s.thumb_rx, false);
    out.ry = axis(s.thumb_ry, true);
    out.l2 = s.left_trigger;
    out.r2 = s.right_trigger;

    if (s.buttons & 0x0001u) out.dpad |= ds_dpad::kUp;
    if (s.buttons & 0x0002u) out.dpad |= ds_dpad::kDown;
    if (s.buttons & 0x0004u) out.dpad |= ds_dpad::kLeft;
    if (s.buttons & 0x0008u) out.dpad |= ds_dpad::kRight;

    if (s.buttons & 0x4000u) out.buttons |= ds_button::kSquare;   // X
    if (s.buttons & 0x1000u) out.buttons |= ds_button::kCross;    // A
    if (s.buttons & 0x2000u) out.buttons |= ds_button::kCircle;   // B
    if (s.buttons & 0x8000u) out.buttons |= ds_button::kTriangle; // Y
    if (s.buttons & 0x0100u) out.buttons |= ds_button::kL1;       // LB
    if (s.buttons & 0x0200u) out.buttons |= ds_button::kR1;       // RB
    if (s.left_trigger > kTriggerThreshold)  out.buttons |= ds_button::kL2;
    if (s.right_trigger > kTriggerThreshold) out.buttons |= ds_button::kR2;
    // Map Back/View to DualSense Touchpad Click (standard for native PS5 PC ports)
    if (s.buttons & 0x0020u) out.buttons |= ds_button::kTouchpad;
    if (s.buttons & 0x0010u) out.buttons |= ds_button::kOptions;  // Start
    if (s.buttons & 0x0040u) out.buttons |= ds_button::kL3;
    if (s.buttons & 0x0080u) out.buttons |= ds_button::kR3;
    return out;
}

struct DualSenseHidFeedback {
    std::uint8_t enable_bits1 = 0;
    std::uint8_t enable_bits2 = 0;
    std::uint8_t enable_bits3 = 0;
    std::uint8_t rumble_right = 0; // high-frequency / small motor
    std::uint8_t rumble_left = 0;  // low-frequency / large motor
    std::array<std::uint8_t, 11> right_trigger{};
    std::array<std::uint8_t, 11> left_trigger{};
    std::uint32_t host_timestamp = 0;

    [[nodiscard]] bool has_rumble_update() const noexcept {
        return (enable_bits1 & 0x03u) != 0;
    }
    [[nodiscard]] bool has_right_trigger() const noexcept {
        return (enable_bits1 & 0x04u) != 0;
    }
    [[nodiscard]] bool has_left_trigger() const noexcept {
        return (enable_bits1 & 0x08u) != 0;
    }
};

struct DualSenseAudioWaveform {
    std::array<std::int16_t, 8> left{};
    std::array<std::int16_t, 8> right{};
};

} // namespace bsb
