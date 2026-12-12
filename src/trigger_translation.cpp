#include "trigger_translation.h"

#include <algorithm>
#include <cmath>

namespace bsb {
namespace {

constexpr std::uint8_t kMaxStroke = 192;
constexpr std::array<std::uint8_t, 8> kForceTable{1, 16, 32, 64, 96, 128, 160, 192};
constexpr std::array<std::uint8_t, 8> kVibTable{1, 15, 25, 35, 45, 55, 65, 80};

inline ForceTriggerCommand make_cmd(std::uint8_t side, TriggerMode mode,
                                    std::array<std::uint8_t, 4> params = {}) noexcept {
    return ForceTriggerCommand{side, mode, params};
}

inline std::uint8_t stroke_for_zone(unsigned zone) noexcept {
    return static_cast<std::uint8_t>((zone * kMaxStroke + 5u) / 10u);
}

inline unsigned axis_for_stroke(unsigned stroke) noexcept {
    return std::min<unsigned>(255u, (stroke * 255u) / kMaxStroke);
}

inline unsigned stroke_at_or_after_axis(unsigned axis) noexcept {
    return (axis * kMaxStroke + 254u) / 255u;
}

inline unsigned zone_for_axis(unsigned axis) noexcept {
    for (unsigned z = 9; z > 0; --z) {
        if (axis >= axis_for_stroke(stroke_for_zone(z))) return z;
    }
    return 0;
}

inline unsigned update_zone(unsigned current, std::uint8_t axis, unsigned hysteresis) noexcept {
    const unsigned raised = zone_for_axis(axis);
    if (raised > current) return raised;
    const unsigned lowered = zone_for_axis(std::min<unsigned>(255u, axis + hysteresis));
    if (lowered < current) return lowered;
    return current;
}

inline bool pressed_with_hysteresis(bool was_pressed, std::uint8_t pos) noexcept {
    return was_pressed ? (pos >= 12) : (pos >= 20);
}

struct ZoneRange {
    unsigned first = 10;
    unsigned last = 0;
    unsigned active = 0;
};

ZoneRange scan_zones(unsigned mask) noexcept {
    ZoneRange r;
    for (unsigned z = 0; z < 10; ++z) {
        if ((mask & (1u << z)) == 0) continue;
        r.first = std::min(r.first, z);
        r.last = z;
        ++r.active;
    }
    return r;
}

inline std::uint32_t packed_strengths(const std::array<std::uint8_t, 11>& e) noexcept {
    return static_cast<std::uint32_t>(e[3]) |
           (static_cast<std::uint32_t>(e[4]) << 8) |
           (static_cast<std::uint32_t>(e[5]) << 16) |
           (static_cast<std::uint32_t>(e[6]) << 24);
}

std::optional<std::uint8_t> limited_force(std::uint8_t strength) noexcept {
    if (strength > 10) return std::nullopt;
    return static_cast<std::uint8_t>((strength * 64u + 5u) / 10u);
}

ForceTriggerCommand make_break(std::uint8_t side, ZoneRange zones, unsigned strength) noexcept {
    if (zones.first == zones.last) {
        zones.last = std::min<unsigned>(zones.first + 1u, 9u);
        zones.first = zones.last - 1u;
    }
    const auto start = stroke_for_zone(zones.first);
    const auto length = static_cast<std::uint8_t>(stroke_for_zone(zones.last) - start);
    return make_cmd(side, TriggerMode::SniperBreak,
                    {start, length, static_cast<std::uint8_t>(strength * 8u), 0});
}

ForceTriggerCommand make_bow_static(std::uint8_t side, ZoneRange zones,
                                    unsigned draw_strength, unsigned snap_force) noexcept {
    const auto start = stroke_for_zone(zones.first);
    const auto resistance = static_cast<std::uint8_t>(draw_strength * 8u);
    if (zones.first >= zones.last || zones.last >= 9 || snap_force < 7) {
        return make_cmd(side, TriggerMode::Race, {start, resistance, 0, 0});
    }
    const auto length = static_cast<std::uint8_t>(stroke_for_zone(zones.last) - start);
    return make_cmd(side, TriggerMode::SniperBreak, {start, length, resistance, 0});
}

std::optional<ForceTriggerCommand> translate_native(
    std::uint8_t side, const std::array<std::uint8_t, 11>& e) noexcept {
    const unsigned mask = static_cast<unsigned>(e[1]) | (static_cast<unsigned>(e[2]) << 8);
    if ((mask & ~0x03FFu) != 0) return std::nullopt;
    if (mask == 0) return make_cmd(side, TriggerMode::Normal);

    const ZoneRange zones = scan_zones(mask);
    const std::uint8_t start = stroke_for_zone(zones.first);

    switch (e[0]) {
    case 0x22: // Bow
        return make_bow_static(side, zones, (e[3] & 0x07u) + 1u, ((e[3] >> 3) & 0x07u) + 1u);
    case 0x25: // Weapon
        return make_break(side, zones, (e[3] & 0x07u) + 1u);
    case 0x23: // Galloping
        if (e[4] == 0) return make_cmd(side, TriggerMode::Normal);
        return make_cmd(side, TriggerMode::RecoilRattle, {start, 1, 60, e[4]});
    case 0x27: { // Machine
        if (e[4] == 0) return make_cmd(side, TriggerMode::Normal);
        const unsigned avg = ((e[3] & 0x07u) + ((e[3] >> 3) & 0x07u)) / 2u + 1u;
        return make_cmd(side, TriggerMode::RecoilRattle,
                        {start, 1, static_cast<std::uint8_t>(avg * 10u), e[4]});
    }
    default:
        break;
    }

    const std::uint32_t packed = packed_strengths(e);
    std::array<unsigned, 10> strengths{};
    unsigned peak = 0;
    for (unsigned z = 0; z < 10; ++z) {
        if ((mask & (1u << z)) == 0) continue;
        strengths[z] = ((packed >> (z * 3u)) & 0x07u) + 1u;
        peak = std::max(peak, strengths[z]);
    }

    if (e[0] == 0x21) { // Feedback
        return make_cmd(side, TriggerMode::Race,
                        {start, static_cast<std::uint8_t>(peak * 8u), 0, 0});
    }

    // 0x26: Vibration
    const std::uint8_t freq = e[9];
    if (freq == 0) return make_cmd(side, TriggerMode::Normal);
    unsigned first = zones.first;
    while (first < 10 && strengths[first] * 2u < peak) ++first;
    unsigned sum = 0;
    unsigned count = 0;
    for (unsigned z = first; z < 10; ++z) {
        if (strengths[z] == 0) continue;
        sum += strengths[z];
        ++count;
    }
    if (count == 0) return make_cmd(side, TriggerMode::Normal);
    unsigned amp = (sum * 10u + count / 2u) / count;
    if (freq < 10) amp /= 2u;
    return make_cmd(side, TriggerMode::RecoilRattle,
                    {stroke_for_zone(first), 1,
                     static_cast<std::uint8_t>(std::max<unsigned>(amp, 1u)), freq});
}

ForceTriggerCommand render_zone_cmd(std::uint8_t side,
                                    const std::array<std::uint8_t, 10>& strength_arr,
                                    std::uint8_t freq, unsigned zone) noexcept {
    unsigned target = std::min<unsigned>(zone, 9u);
    while (target < 10 && strength_arr[target] == 0) ++target;
    if (target == 10) return make_cmd(side, TriggerMode::Normal);

    const std::uint8_t s = strength_arr[target];
    unsigned run_start = target;
    if (freq != 0) {
        while (run_start > 0 && strength_arr[run_start - 1] != 0) --run_start;
    } else {
        while (run_start > 0 && strength_arr[run_start - 1] == s) --run_start;
    }
    const unsigned boundary = stroke_for_zone(run_start);
    const std::uint8_t start = static_cast<std::uint8_t>(boundary > 5u ? boundary - 5u : 0u);
    const std::size_t idx = static_cast<std::size_t>(s - 1u) % 8u;

    if (freq != 0) {
        return make_cmd(side, TriggerMode::RecoilRattle,
                        {start, 1, std::max<std::uint8_t>(kVibTable[idx], 1), freq});
    }
    return make_cmd(side, TriggerMode::Race, {start, kForceTable[idx], 0, 0});
}

ForceTriggerCommand render_periodic_cmd(std::uint8_t side,
                                        bool is_machine,
                                        unsigned first_zone,
                                        unsigned first_foot, unsigned second_foot,
                                        unsigned amp_a, unsigned amp_b,
                                        unsigned period_tenths, std::uint8_t freq,
                                        double seconds, bool in_range,
                                        std::uint8_t pos) noexcept {
    if (!in_range || seconds < 0.0) return make_cmd(side, TriggerMode::Normal);
    const unsigned boundary = stroke_for_zone(first_zone);
    const std::uint8_t start = static_cast<std::uint8_t>(boundary > 5u ? boundary - 5u : 0u);
    const bool at_bottom = pos >= 235;

    if (!is_machine) { // Galloping
        const double cycle_s = 1.0 / static_cast<double>(freq);
        const double slot_s = cycle_s / 8.0;
        const double cycle = seconds * static_cast<double>(freq);
        const double phase_s = (cycle - std::floor(cycle)) * cycle_s;
        const double min_beat = at_bottom ? 0.04 : 0.15;
        const double width = std::max(0.6 * slot_s, min_beat);
        const auto beat = [&](unsigned foot) {
            const double begin = static_cast<double>(foot) * slot_s;
            return (phase_s >= begin && phase_s < begin + width) ||
                   (phase_s + cycle_s >= begin && phase_s + cycle_s < begin + width);
        };
        if (!beat(first_foot) && !beat(second_foot)) {
            return make_cmd(side, TriggerMode::Normal);
        }
        return make_cmd(side, TriggerMode::RecoilRattle, {start, 1, 60, 30});
    }

    // Machine
    constexpr double kTwoPi = 6.283185307179586;
    const double period = static_cast<double>(period_tenths) / 10.0;
    const double phase = seconds / period - std::floor(seconds / period);
    const double mix = 0.5 - 0.5 * std::cos(kTwoPi * phase);
    const double level = static_cast<double>(amp_a) +
                         (static_cast<double>(amp_b) - static_cast<double>(amp_a)) * mix;
    if (level < 0.35) return make_cmd(side, TriggerMode::Normal);

    const unsigned lo = std::min<unsigned>(static_cast<unsigned>(level), 7u);
    const unsigned hi = std::min<unsigned>(lo + 1u, 7u);
    const double amp = static_cast<double>(kVibTable[lo]) +
                       (static_cast<double>(kVibTable[hi]) - static_cast<double>(kVibTable[lo])) *
                       (level - static_cast<double>(lo));
    const long floor_amp = at_bottom ? 0L : 40L;
    const long rounded = std::max(std::lround(amp), floor_amp);
    return make_cmd(side, TriggerMode::RecoilRattle,
                    {start, 1, static_cast<std::uint8_t>(std::clamp(rounded, 1L, 80L)), freq});
}

bool meaningfully_different(const ForceTriggerCommand& a, const ForceTriggerCommand& b) noexcept {
    if (a.mode != b.mode || a.params[0] != b.params[0] || a.params[3] != b.params[3]) return true;
    const int d1 = std::abs(static_cast<int>(a.params[1]) - static_cast<int>(b.params[1]));
    const int d2 = std::abs(static_cast<int>(a.params[2]) - static_cast<int>(b.params[2]));
    return d1 >= 4 || d2 >= 4;
}

} // namespace

std::optional<ForceTriggerCommand> translate_adaptive_trigger(
    std::uint8_t side, const std::array<std::uint8_t, 11>& e) noexcept {
    const std::uint8_t type = e[0];
    if (type == 0x01) {
        return make_cmd(side, TriggerMode::Race, {e[1], e[2], 0, 0});
    }
    if (type == 0x11) {
        const auto f = limited_force(e[2]);
        if (!f) return std::nullopt;
        return *f == 0 ? make_cmd(side, TriggerMode::Normal)
                       : make_cmd(side, TriggerMode::Race, {e[1], *f, 0, 0});
    }
    if (type == 0x02 || type == 0x12) {
        if (e[2] < e[1]) return std::nullopt;
        const auto len = static_cast<std::uint8_t>(std::max<int>(e[2] - e[1], 1));
        if (type == 0x02) {
            return make_cmd(side, TriggerMode::SniperBreak, {e[1], len, e[3], 0});
        }
        const auto f = limited_force(e[3]);
        if (!f) return std::nullopt;
        return *f == 0 ? make_cmd(side, TriggerMode::Normal)
                       : make_cmd(side, TriggerMode::SniperBreak, {e[1], len, *f, 0});
    }
    if (type == 0x05 || type == 0x20) {
        return make_cmd(side, TriggerMode::Normal);
    }
    if (type == 0x06) {
        return make_cmd(side, TriggerMode::RecoilRattle, {e[3], e[2], e[2], e[1]});
    }
    if ((type >= 0x21 && type <= 0x23) || type == 0x25 || type == 0x26 || type == 0x27) {
        return translate_native(side, e);
    }
    return std::nullopt;
}

void AdaptiveTriggerEngine::reset() noexcept {
    sides_[0] = SideState{};
    sides_[1] = SideState{};
}

std::optional<ForceTriggerCommand> AdaptiveTriggerEngine::apply_effect(
    std::uint8_t side, const std::array<std::uint8_t, 11>& effect,
    std::uint64_t now_ms) noexcept {
    if (side > 1) return std::nullopt;
    auto& st = sides_[side];

    // WebHID / DualSense testers often turn adaptive triggers off by sending 0x00,
    // while some games (e.g. Call of Duty) briefly interleave 0x00 between active frames.
    // Debounce 0x00 clears by 120 ms so testers release cleanly without game oscillation.
    if (effect[0] == 0x00) {
        if (st.last_cmd && st.last_cmd->mode != TriggerMode::Normal && st.pending_clear_at_ms == 0) {
            st.pending_clear_at_ms = now_ms + 120u;
        }
        return std::nullopt;
    }

    st.pending_clear_at_ms = 0;

    if (st.has_effect && st.raw_effect == effect) {
        return std::nullopt;
    }

    auto translated = translate_adaptive_trigger(side, effect);
    if (!translated) {
        return std::nullopt;
    }

    st.has_effect = true;
    st.raw_effect = effect;
    st.bow.reset();
    st.zone.reset();
    st.periodic.reset();

    const unsigned mask = static_cast<unsigned>(effect[1]) | (static_cast<unsigned>(effect[2]) << 8);
    const bool valid_mask = (mask != 0 && (mask & ~0x03FFu) == 0);

    // 1. Dynamic Bow emulation (two-stage draw -> snap rupture -> rearm)
    if (effect[0] == 0x22 && valid_mask) {
        const ZoneRange zr = scan_zones(mask);
        const unsigned draw_s = (effect[3] & 0x07u) + 1u;
        const unsigned snap_f = ((effect[3] >> 3) & 0x07u) + 1u;
        if (zr.first < zr.last && zr.last < 9 && snap_f >= 7 && (zr.last - zr.first) >= 4) {
            const std::uint8_t start = stroke_for_zone(zr.first);
            const std::uint8_t end = stroke_for_zone(zr.last);
            const std::uint8_t res = static_cast<std::uint8_t>(draw_s * 8u);
            BowState bow{};
            bow.draw = make_cmd(side, TriggerMode::Race, {start, res, 0, 0});
            bow.rupture_axis = static_cast<std::uint8_t>((axis_for_stroke(end) * 85u) / 100u);
            const auto rup_start = static_cast<std::uint8_t>(std::clamp<unsigned>(
                stroke_at_or_after_axis(bow.rupture_axis), start, end - 1u));
            bow.rupture = make_cmd(side, TriggerMode::SniperBreak,
                                   {rup_start, static_cast<std::uint8_t>(end - rup_start), res, 0});
            const unsigned start_axis = axis_for_stroke(start);
            bow.rearm_axis = static_cast<std::uint8_t>(start_axis > 20u ? start_axis - 10u : 10u);
            bow.ruptured = false;
            st.bow = bow;
            *translated = bow.draw;
        }
    }

    // 2. Dynamic Zone emulation (graded multi-zone 0x21 / 0x26)
    if ((effect[0] == 0x21 || (effect[0] == 0x26 && effect[9] >= 25)) && valid_mask) {
        const ZoneRange zr = scan_zones(mask);
        const std::uint32_t packed = packed_strengths(effect);
        ZoneState zs{};
        zs.frequency = (effect[0] == 0x26) ? effect[9] : std::uint8_t{0};
        bool graded = false;
        for (unsigned z = 0; z < 10; ++z) {
            if ((mask & (1u << z)) == 0) continue;
            zs.strength[z] = static_cast<std::uint8_t>(((packed >> (z * 3u)) & 0x07u) + 1u);
            if (zs.strength[z] != zs.strength[zr.first]) graded = true;
        }
        const bool contiguous = (zr.active == zr.last - zr.first + 1u);
        if (graded || !contiguous || zr.last != 9) {
            zs.current_zone = zone_for_axis(st.last_pos);
            st.zone = zs;
            *translated = render_zone_cmd(side, zs.strength, zs.frequency, zs.current_zone);
        }
    }

    // 3. Dynamic Periodic emulation (Galloping 0x23 / Machine 0x27)
    if ((effect[0] == 0x23 || effect[0] == 0x27) && valid_mask && effect[4] != 0) {
        const ZoneRange zr = scan_zones(mask);
        if (zr.first < zr.last) {
            PeriodicState ps{};
            ps.first_zone = zr.first;
            ps.last_zone = zr.last;
            ps.frequency = effect[4];
            ps.current_zone = zone_for_axis(st.last_pos);
            ps.pressed = pressed_with_hysteresis(false, st.last_pos);
            ps.epoch_ms = now_ms;
            ps.last_send_ms = now_ms;

            bool ok = false;
            if (effect[0] == 0x23) {
                ps.is_machine = false;
                ps.second_foot = effect[3] & 0x07u;
                ps.first_foot = (effect[3] >> 3) & 0x07u;
                ok = (ps.first_foot < ps.second_foot && effect[4] <= 8);
            } else {
                ps.is_machine = true;
                ps.amp_a = effect[3] & 0x07u;
                ps.amp_b = (effect[3] >> 3) & 0x07u;
                ps.period_tenths = effect[5];
                ok = (ps.amp_a != ps.amp_b && ps.period_tenths >= 4);
            }

            if (ok) {
                const bool in_range = ps.pressed && ps.current_zone >= ps.first_zone &&
                                      ps.current_zone <= ps.last_zone;
                st.periodic = ps;
                *translated = render_periodic_cmd(
                    side, ps.is_machine, ps.first_zone, ps.first_foot, ps.second_foot,
                    ps.amp_a, ps.amp_b, ps.period_tenths, ps.frequency,
                    0.0, in_range, st.last_pos);
            }
        }
    }

    if (st.last_cmd && *st.last_cmd == *translated) {
        return std::nullopt;
    }
    st.last_cmd = *translated;
    return translated;
}

std::optional<ForceTriggerCommand> AdaptiveTriggerEngine::step(
    std::uint8_t side, std::uint8_t trigger_pos, std::uint64_t now_ms) noexcept {
    if (side > 1) return std::nullopt;
    auto& st = sides_[side];
    st.last_pos = trigger_pos;

    if (st.pending_clear_at_ms != 0 && now_ms >= st.pending_clear_at_ms) {
        st.pending_clear_at_ms = 0;
        st.has_effect = false;
        st.raw_effect.fill(0);
        st.bow.reset();
        st.zone.reset();
        st.periodic.reset();
        const auto off = make_cmd(side, TriggerMode::Normal);
        if (!st.last_cmd || *st.last_cmd != off) {
            st.last_cmd = off;
            return off;
        }
        return std::nullopt;
    }

    std::optional<ForceTriggerCommand> next;

    if (st.bow) {
        if (!st.bow->ruptured && trigger_pos >= st.bow->rupture_axis) {
            st.bow->ruptured = true;
            next = st.bow->rupture;
        } else if (st.bow->ruptured && trigger_pos <= st.bow->rearm_axis) {
            st.bow->ruptured = false;
            next = st.bow->draw;
        }
    } else if (st.zone) {
        const unsigned hyst = (st.zone->frequency != 0) ? 30u : 6u;
        st.zone->current_zone = update_zone(st.zone->current_zone, trigger_pos, hyst);
        const auto rendered = render_zone_cmd(side, st.zone->strength, st.zone->frequency,
                                              st.zone->current_zone);
        if (!st.last_cmd || rendered != *st.last_cmd) {
            next = rendered;
        }
    } else if (st.periodic) {
        auto& ps = *st.periodic;
        ps.current_zone = update_zone(ps.current_zone, trigger_pos, 30u);
        ps.pressed = pressed_with_hysteresis(ps.pressed, trigger_pos);
        const bool in_range = ps.pressed && ps.current_zone >= ps.first_zone &&
                              ps.current_zone <= ps.last_zone;
        const double seconds = static_cast<double>(now_ms - ps.epoch_ms) / 1000.0;
        const auto rendered = render_periodic_cmd(
            side, ps.is_machine, ps.first_zone, ps.first_foot, ps.second_foot,
            ps.amp_a, ps.amp_b, ps.period_tenths, ps.frequency,
            seconds, in_range, trigger_pos);
        if ((!st.last_cmd || meaningfully_different(rendered, *st.last_cmd)) &&
            (now_ms - ps.last_send_ms) >= 20u) {
            ps.last_send_ms = now_ms;
            next = rendered;
        }
    }

    if (next) {
        st.last_cmd = *next;
    }
    return next;
}

} // namespace bsb
