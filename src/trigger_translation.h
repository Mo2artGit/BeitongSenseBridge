#pragma once

#include <array>
#include <cstdint>
#include <optional>

namespace bsb {

enum class TriggerMode : std::uint8_t {
    Normal = 0,      // Clear / off
    Race = 1,        // Continuous resistance: params = {start, force}
    SniperBreak = 2, // Breakpoint / shot:     params = {start, range, force}
    RecoilRattle = 3 // Gun / vibration:       params = {start, force1, force2, frequency}
};

struct ForceTriggerCommand {
    std::uint8_t side = 0; // 0 = left, 1 = right
    TriggerMode mode = TriggerMode::Normal;
    std::array<std::uint8_t, 4> params{};

    bool operator==(const ForceTriggerCommand&) const = default;
};

[[nodiscard]] std::optional<ForceTriggerCommand> translate_adaptive_trigger(
    std::uint8_t side, const std::array<std::uint8_t, 11>& effect) noexcept;

// Stateful dynamic adaptive trigger engine (handles static effects plus live
// Bow rupture/rearm, multi-zone graded resistance/vibration, and Galloping/Machine
// periodic effects without needing any extra worker threads).
class AdaptiveTriggerEngine {
public:
    AdaptiveTriggerEngine() = default;

    void reset() noexcept;

    // Submit a new 11-byte DualSense trigger effect block for side (0=L, 1=R).
    // Returns a new ForceTriggerCommand if hardware should be updated immediately.
    [[nodiscard]] std::optional<ForceTriggerCommand> apply_effect(
        std::uint8_t side,
        const std::array<std::uint8_t, 11>& effect,
        std::uint64_t now_ms) noexcept;

    // Step dynamic emulations (Bow, Zone, Periodic) given current trigger position (0..255).
    // Returns a new ForceTriggerCommand if hardware should be updated.
    [[nodiscard]] std::optional<ForceTriggerCommand> step(
        std::uint8_t side,
        std::uint8_t trigger_pos,
        std::uint64_t now_ms) noexcept;

private:
    struct BowState {
        ForceTriggerCommand draw;
        ForceTriggerCommand rupture;
        std::uint8_t rupture_axis = 0;
        std::uint8_t rearm_axis = 0;
        bool ruptured = false;
    };

    struct ZoneState {
        std::array<std::uint8_t, 10> strength{};
        std::uint8_t frequency = 0;
        unsigned current_zone = 0;
    };

    struct PeriodicState {
        bool is_machine = false;
        unsigned first_zone = 0;
        unsigned last_zone = 0;
        unsigned first_foot = 0;
        unsigned second_foot = 0;
        unsigned amp_a = 0;
        unsigned amp_b = 0;
        unsigned period_tenths = 0;
        std::uint8_t frequency = 0;
        unsigned current_zone = 0;
        bool pressed = false;
        std::uint64_t epoch_ms = 0;
        std::uint64_t last_send_ms = 0;
    };

    struct SideState {
        bool has_effect = false;
        std::array<std::uint8_t, 11> raw_effect{};
        std::optional<ForceTriggerCommand> last_cmd;
        std::optional<BowState> bow;
        std::optional<ZoneState> zone;
        std::optional<PeriodicState> periodic;
        std::uint64_t pending_clear_at_ms = 0;
        std::uint8_t last_pos = 0;
    };

    SideState sides_[2]{};
};

} // namespace bsb
