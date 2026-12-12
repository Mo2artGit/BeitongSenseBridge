#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace bsb {

struct HapticLevels {
    std::array<std::uint8_t, 2> shoulders{};
    std::array<std::uint16_t, 2> grips{};
};

[[nodiscard]] inline double kunpeng_grip_curve(double gain) noexcept {
    constexpr std::array<double, 5> kLevels{0.0, 0.2, 0.4, 0.8, 1.0};
    gain = std::clamp(gain, 0.0, 2.0);
    if (gain >= 1.0) return gain;
    const double index = gain * static_cast<double>(kLevels.size() - 1);
    const auto lo = static_cast<std::size_t>(index);
    return kLevels[lo] + (kLevels[lo + 1] - kLevels[lo]) * (index - static_cast<double>(lo));
}

[[nodiscard]] inline std::uint16_t shape_grip_drive(std::uint16_t level, double gain) noexcept {
    if (level == 0 || !std::isfinite(gain) || gain <= 0.0) return 0;
    constexpr double kDeadZone = 0.02;
    constexpr double kMax = 65535.0;
    const double signal = std::max(0.0, (static_cast<double>(level) / kMax - kDeadZone) / (1.0 - kDeadZone));
    const double amplified = std::cbrt(signal) * kMax * kunpeng_grip_curve(gain);
    return static_cast<std::uint16_t>(std::lround(std::min(amplified, kMax)));
}

[[nodiscard]] inline HapticLevels map_haptics_8(
    const std::array<std::array<float, 2>, 8>& frames,
    bool shoulders_enabled, float shoulder_gain,
    bool grips_enabled, float grip_gain) noexcept {
    HapticLevels out{};
    std::array<double, 2> energy{};
    std::array<double, 2> peak{};

    for (const auto& f : frames) {
        for (std::size_t side = 0; side < 2; ++side) {
            if (!std::isfinite(f[side])) continue;
            const double s = std::clamp<double>(f[side], -1.0, 1.0);
            energy[side] += s * s;
            peak[side] = std::max(peak[side], std::abs(s));
        }
    }

    std::array<double, 2> rms{};
    for (std::size_t side = 0; side < 2; ++side) {
        rms[side] = std::sqrt(energy[side] / 8.0);
        if (shoulders_enabled && shoulder_gain > 0.0f) {
            const double v = (0.75 * rms[side] + 0.25 * peak[side]) * static_cast<double>(shoulder_gain);
            out.shoulders[side] = static_cast<std::uint8_t>(std::lround(std::clamp(v, 0.0, 1.0) * 255.0));
        }
    }

    if (grips_enabled && grip_gain > 0.0f) {
        const double body = 0.65 * std::max(rms[0], rms[1]) + 0.35 * std::min(rms[0], rms[1]);
        const double accent = std::max(peak[0] - rms[0], peak[1] - rms[1]);
        out.grips[0] = static_cast<std::uint16_t>(std::lround(std::clamp(body, 0.0, 1.0) * 65535.0));
        out.grips[1] = static_cast<std::uint16_t>(
            std::lround(std::clamp(0.75 * accent + 0.25 * body, 0.0, 1.0) * 65535.0));
    }
    return out;
}

} // namespace bsb
