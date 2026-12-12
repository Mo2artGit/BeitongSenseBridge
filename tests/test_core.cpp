#include "../src/dualsense_types.h"
#include "../src/haptics.h"
#include "../src/trigger_translation.h"
#include "../src/usbip_dualsense.h"

#include <array>
#include <cstdio>
#include <cstring>

namespace {

int g_failures = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++g_failures;                                                        \
        }                                                                        \
    } while (0)

void test_xinput_mapping() {
    bsb::XInputPadState pad{};
    pad.thumb_lx = -32768;
    pad.thumb_ly = 32767; // up -> DualSense 0
    pad.thumb_rx = 32767;
    pad.thumb_ry = -32768; // down -> DualSense 255
    pad.left_trigger = 128;
    pad.right_trigger = 10;
    pad.buttons = 0x1000u | 0x0020u | 0x0001u | 0x0008u; // A + Back + Dpad Up+Right

    const auto ds = bsb::map_xinput_to_dualsense(pad);
    CHECK(ds.lx == 0);
    CHECK(ds.ly == 0);
    CHECK(ds.rx == 255);
    CHECK(ds.ry == 255);
    CHECK(ds.l2 == 128);
    CHECK(ds.r2 == 10);
    CHECK(ds.dpad == (bsb::ds_dpad::kUp | bsb::ds_dpad::kRight));
    CHECK((ds.buttons & bsb::ds_button::kCross) != 0);
    CHECK((ds.buttons & bsb::ds_button::kTouchpad) != 0);
    CHECK((ds.buttons & bsb::ds_button::kL2) != 0);
    CHECK((ds.buttons & bsb::ds_button::kR2) == 0);
}

void test_dualsense_descriptors_and_reports() {
    std::size_t rep_size = 0;
    const auto* rep = bsb::dualsense_hid_report_descriptor(rep_size);
    CHECK(rep != nullptr);
    CHECK(rep_size == 273);
    CHECK(rep[0] == 0x05 && rep[1] == 0x01 && rep[272] == 0xC0);

    const auto cfg_audio = bsb::build_dualsense_config_descriptor(true);
    CHECK(cfg_audio.size() > 150);
    CHECK(cfg_audio[0] == 9 && cfg_audio[1] == 2);
    CHECK(cfg_audio[4] == 4); // 4 interfaces
    const auto total_audio = static_cast<std::uint16_t>(cfg_audio[2] | (cfg_audio[3] << 8));
    CHECK(total_audio == cfg_audio.size());

    const auto cfg_hid = bsb::build_dualsense_config_descriptor(false);
    CHECK(cfg_hid[4] == 1); // 1 HID interface
    const auto total_hid = static_cast<std::uint16_t>(cfg_hid[2] | (cfg_hid[3] << 8));
    CHECK(total_hid == cfg_hid.size());

    // 48-byte USB output report (Call of Duty short SET_REPORT format)
    std::uint8_t out48[48]{};
    out48[0] = 0x02;
    out48[1] = 0x0F;
    out48[2] = 0xD7;
    out48[3] = 68;
    out48[4] = 215;
    out48[11] = 0x25;
    out48[21] = 0xAA;
    out48[22] = 0x21;
    out48[32] = 0xBB;
    out48[33] = 0x12; out48[34] = 0x34; out48[35] = 0x56; out48[36] = 0x78;
    out48[39] = 0x04;

    bsb::DualSenseHidFeedback fb{};
    CHECK(bsb::parse_dualsense_output_report(out48, sizeof(out48), fb));
    CHECK(fb.enable_bits1 == 0x0F);
    CHECK(fb.rumble_right == 68);
    CHECK(fb.rumble_left == 215);
    CHECK(fb.right_trigger[0] == 0x25 && fb.right_trigger[10] == 0xAA);
    CHECK(fb.left_trigger[0] == 0x21 && fb.left_trigger[10] == 0xBB);
    CHECK(fb.host_timestamp == 0x78563412u);

    // Weapon trigger feedback synthesis (zones 2..8)
    std::array<std::uint8_t, 11> weapon{};
    weapon[0] = 0x25;
    weapon[1] = 1u << 2;
    weapon[2] = 1u << 0; // zone 8
    std::uint8_t status = 0, nibble = 0;
    bsb::synthesize_trigger_feedback_status(weapon, 100, status, nibble);
    CHECK(status == 0x13 && nibble == 2);
    bsb::synthesize_trigger_feedback_status(weapon, 255, status, nibble);
    CHECK(status == 0x29 && nibble == 2);
}

void test_adaptive_triggers() {
    // Static Weapon effect (0x25)
    std::array<std::uint8_t, 11> weapon{};
    weapon[0] = 0x25;
    weapon[1] = (1u << 2) | (1u << 5);
    weapon[3] = 7; // max strength (7+1=8 -> 64)
    auto cmd = bsb::translate_adaptive_trigger(1, weapon);
    CHECK(cmd.has_value());
    CHECK(cmd->mode == bsb::TriggerMode::SniperBreak);
    CHECK(cmd->params[2] == 64);

    // Engine keeps active effect when 0x00 is briefly interleaved (<120ms),
    // and clears after 120ms when a WebHID tester turns triggers off via 0x00.
    bsb::AdaptiveTriggerEngine eng;
    auto c1 = eng.apply_effect(1, weapon, 100);
    CHECK(c1.has_value() && c1->mode == bsb::TriggerMode::SniperBreak);
    std::array<std::uint8_t, 11> noop{};
    CHECK(!eng.apply_effect(1, noop, 120).has_value());
    CHECK(!eng.step(1, 0, 150).has_value()); // still within 120ms debounce
    // Interleaved active effect cancels pending clear
    CHECK(!eng.apply_effect(1, weapon, 160).has_value());
    CHECK(!eng.step(1, 0, 300).has_value());
    // Sustained 0x00 clear (e.g. online DualSense tester "Off") releases after 120ms
    CHECK(!eng.apply_effect(1, noop, 320).has_value());
    auto c_zero_off = eng.step(1, 0, 450);
    CHECK(c_zero_off.has_value() && c_zero_off->mode == bsb::TriggerMode::Normal);
    // Re-engaging the same weapon effect afterwards works
    auto c_reengage = eng.apply_effect(1, weapon, 500);
    CHECK(c_reengage.has_value() && c_reengage->mode == bsb::TriggerMode::SniperBreak);
    // Extended Off (0x20) clears immediately
    std::array<std::uint8_t, 11> off20{};
    off20[0] = 0x20;
    auto c_off20 = eng.apply_effect(1, off20, 520);
    CHECK(c_off20.has_value() && c_off20->mode == bsb::TriggerMode::Normal);

    // Off (0x05) clears trigger immediately
    CHECK(eng.apply_effect(1, weapon, 540).has_value());
    std::array<std::uint8_t, 11> off{};
    off[0] = 0x05;
    auto c_off = eng.apply_effect(1, off, 560);
    CHECK(c_off.has_value() && c_off->mode == bsb::TriggerMode::Normal);

    // Dynamic Bow emulation (0x22): draw -> rupture -> rearm
    std::array<std::uint8_t, 11> bow{};
    bow[0] = 0x22;
    bow[1] = (1u << 1) | (1u << 7); // zones 1..7 (span 6 >= 4, last < 9)
    bow[3] = (5u) | (7u << 3);      // draw=6, snap=8 (>=7)
    auto draw = eng.apply_effect(0, bow, 200);
    CHECK(draw.has_value() && draw->mode == bsb::TriggerMode::Race);
    auto rup = eng.step(0, 220, 210);
    CHECK(rup.has_value() && rup->mode == bsb::TriggerMode::SniperBreak);
    auto rearm = eng.step(0, 5, 220);
    CHECK(rearm.has_value() && rearm->mode == bsb::TriggerMode::Race);

    // Dynamic Galloping periodic emulation (0x23)
    // Side 1 is already Normal from `off`, so initial unpressed gallop deduplicates the HID write.
    std::array<std::uint8_t, 11> gallop{};
    gallop[0] = 0x23;
    gallop[1] = (1u << 2) | (1u << 7);
    gallop[3] = (1u << 3) | 5u; // first_foot=1, second_foot=5
    gallop[4] = 2;              // 2 Hz
    auto g0 = eng.apply_effect(1, gallop, 1000);
    CHECK(!g0.has_value());
    // Press into active range at foot 1 time (slot 1 of 8 in 0.5s cycle = 62.5ms)
    auto g1 = eng.step(1, 130, 1070);
    CHECK(g1.has_value() && g1->mode == bsb::TriggerMode::RecoilRattle);
    // Release trigger -> returns to Normal
    auto g2 = eng.step(1, 0, 1100);
    CHECK(g2.has_value() && g2->mode == bsb::TriggerMode::Normal);

    // Dynamic graded Zone emulation (0x21)
    std::array<std::uint8_t, 11> graded{};
    graded[0] = 0x21;
    graded[1] = 0xFF; // zones 0..7
    graded[2] = 0x03; // zones 8..9
    // zone 0..4 strength 1 (encoded 0), zone 5..9 strength 8 (encoded 7)
    std::uint32_t packed = 0;
    for (unsigned z = 5; z < 10; ++z) packed |= (7u << (z * 3u));
    graded[3] = static_cast<std::uint8_t>(packed & 0xFFu);
    graded[4] = static_cast<std::uint8_t>((packed >> 8) & 0xFFu);
    graded[5] = static_cast<std::uint8_t>((packed >> 16) & 0xFFu);
    graded[6] = static_cast<std::uint8_t>((packed >> 24) & 0xFFu);
    auto z0 = eng.apply_effect(1, graded, 2000);
    CHECK(z0.has_value() && z0->mode == bsb::TriggerMode::Race && z0->params[1] == 1);
    auto z1 = eng.step(1, 200, 2020);
    CHECK(z1.has_value() && z1->mode == bsb::TriggerMode::Race && z1->params[1] == 192);
}

void test_haptics() {
    std::array<std::array<float, 2>, 8> quiet{};
    const auto q = bsb::map_haptics_8(quiet, true, 1.0f, true, 1.0f);
    CHECK(q.grips[0] == 0 && q.grips[1] == 0);
    CHECK(q.shoulders[0] == 0 && q.shoulders[1] == 0);

    std::array<std::array<float, 2>, 8> loud{};
    loud.fill({0.5f, 0.25f});
    const auto l = bsb::map_haptics_8(loud, true, 1.0f, true, 1.0f);
    CHECK(l.grips[0] > 0);
    CHECK(l.shoulders[0] > l.shoulders[1]);
    CHECK(bsb::shape_grip_drive(l.grips[0], 1.0) > l.grips[0]); // cbrt lifts low-mid signals
    CHECK(bsb::shape_grip_drive(l.grips[0], 0.0) == 0);
}

} // namespace

int main() {
    test_xinput_mapping();
    test_dualsense_descriptors_and_reports();
    test_adaptive_triggers();
    test_haptics();
    if (g_failures == 0) {
        std::printf("All BeitongSenseBridge unit tests PASSED.\n");
        return 0;
    }
    std::fprintf(stderr, "%d test(s) FAILED.\n", g_failures);
    return 1;
}
