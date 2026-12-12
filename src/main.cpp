#include "bridge_session.h"
#include "config.h"
#include "hidhide.h"
#include "kunpeng_device.h"
#include "tray_app.h"
#include "usb_reconnect.h"
#include "usbip_dualsense.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {

std::atomic_bool g_cli_stop{false};

BOOL WINAPI cli_ctrl_handler(DWORD) noexcept {
    g_cli_stop.store(true, std::memory_order_release);
    return TRUE;
}

void ensure_console_attached() noexcept {
    const HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (out != nullptr && out != INVALID_HANDLE_VALUE && GetFileType(out) != FILE_TYPE_UNKNOWN) {
        return; // already redirected or attached to a pipe/file/console
    }
    if (!AttachConsole(ATTACH_PARENT_PROCESS)) {
        AllocConsole();
    }
    FILE* dummy = nullptr;
    freopen_s(&dummy, "CONOUT$", "w", stdout);
    freopen_s(&dummy, "CONOUT$", "w", stderr);
}

void print_help() noexcept {
    std::printf(
        "BeitongSenseBridge - Ultra-lightweight Beitong Kunpeng 70 -> DualSense Bridge\n\n"
        "Usage:\n"
        "  BeitongSenseBridge.exe              Start in Windows system tray (default)\n"
        "  BeitongSenseBridge.exe --cli        Run in console/headless mode (Ctrl+C to stop)\n"
        "  BeitongSenseBridge.exe --devices    List detected Kunpeng 70 devices & driver status\n\n"
        "Options:\n"
        "  --no-triggers          Disable adaptive triggers\n"
        "  --no-grips             Disable grip rumble forwarding\n"
        "  --no-shoulders         Disable KP70C shoulder haptics\n"
        "  --no-audio-haptics     HID-only DualSense (skip 4-ch USB audio haptics)\n"
        "  --grip-gain <0..200>   Grip rumble strength percent (default 80)\n"
        "  --shoulder-gain <0..100> Shoulder haptics percent (default 65)\n"
        "  -h, --help             Show this help\n");
}

int cmd_devices() {
    ensure_console_attached();
    std::printf("Drivers:\n");
    std::printf("  HidHide    : %s\n", bsb::is_hidhide_installed() ? "installed" : "MISSING");
    std::printf("  usbip-win2 : %s\n", bsb::is_usbip_driver_installed() ? "installed" : "MISSING");
    std::printf("  Virtual DS : %s\n\n", bsb::is_virtual_dualsense_present() ? "active" : "none");

    const auto devs = bsb::enumerate_kunpeng_devices();
    if (devs.empty()) {
        std::printf("No supported Beitong Kunpeng 70 devices found.\n");
        return 0;
    }
    std::printf("Detected Kunpeng 70 devices (%zu):\n", devs.size());
    for (const auto& d : devs) {
        std::printf("  PID=%04X  model=%-17s  transport=%-8s  access=%-8s  shoulders=%s\n",
                    static_cast<unsigned>(d.product),
                    bsb::kunpeng_model_name(d.product),
                    d.transport, d.access,
                    d.has_shoulders ? "yes" : "no");
    }
    return 0;
}

int run_cli(const bsb::AppConfig& cfg) {
    ensure_console_attached();
    SetConsoleCtrlHandler(cli_ctrl_handler, TRUE);
    std::printf("BeitongSenseBridge CLI mode (Ctrl+C to stop)\n");
    std::printf("  Triggers=%s  Grips=%s(%d%%)  Shoulders=%s(%d%%)  AudioHaptics=%s\n",
                cfg.enable_triggers ? "on" : "off",
                cfg.enable_grips ? "on" : "off", cfg.grip_gain_pct,
                cfg.enable_shoulders ? "on" : "off", cfg.shoulder_gain_pct,
                cfg.enable_audio_haptics ? "on" : "off");
    std::fflush(stdout);

    bsb::BridgeSession session;
    session.start(cfg, [](const bsb::BridgeStatus& st) {
        const char* tag = "INFO";
        switch (st.state) {
        case bsb::BridgeState::Connected:        tag = "READY"; break;
        case bsb::BridgeState::Connecting:       tag = "CONN";  break;
        case bsb::BridgeState::WaitingForDevice: tag = "WAIT";  break;
        case bsb::BridgeState::Paused:           tag = "PAUSE"; break;
        case bsb::BridgeState::Error:            tag = "ERROR"; break;
        case bsb::BridgeState::Idle:             tag = "STOP";  break;
        }
        std::printf("[%s] %s\n", tag, st.detail.c_str());
        std::fflush(stdout);
        if (st.uac_cancelled) {
            g_cli_stop.store(true, std::memory_order_release);
        }
    });

    while (!g_cli_stop.load(std::memory_order_acquire)) {
        Sleep(100);
    }

    std::printf("Shutting down and restoring HidHide...\n");
    std::fflush(stdout);
    session.stop();
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    // Internal elevated USB port cycle helper
    if (argc == 4 && std::strcmp(argv[1], "--cycle-usb") == 0) {
        const auto pid = static_cast<std::uint16_t>(std::strtoul(argv[2], nullptr, 10));
        const std::string raw(argv[3]);
        const std::wstring winst(raw.begin(), raw.end());
        return static_cast<int>(bsb::cycle_kunpeng_usb_port(winst, pid));
    }

    bsb::AppConfig cfg = bsb::load_config();
    bool cli_mode = false;

    for (int i = 1; i < argc; ++i) {
        const char* a = argv[i];
        if (std::strcmp(a, "-h") == 0 || std::strcmp(a, "--help") == 0) {
            ensure_console_attached();
            print_help();
            return 0;
        } else if (std::strcmp(a, "--devices") == 0) {
            return cmd_devices();
        } else if (std::strcmp(a, "--cli") == 0) {
            cli_mode = true;
            cfg.auto_bridge = true;
        } else if (std::strcmp(a, "--no-triggers") == 0) {
            cfg.enable_triggers = false;
        } else if (std::strcmp(a, "--no-grips") == 0) {
            cfg.enable_grips = false;
        } else if (std::strcmp(a, "--no-shoulders") == 0) {
            cfg.enable_shoulders = false;
        } else if (std::strcmp(a, "--no-audio-haptics") == 0) {
            cfg.enable_audio_haptics = false;
        } else if (std::strcmp(a, "--grip-gain") == 0 && i + 1 < argc) {
            cfg.grip_gain_pct = std::clamp(std::atoi(argv[++i]), 0, 200);
        } else if (std::strcmp(a, "--shoulder-gain") == 0 && i + 1 < argc) {
            cfg.shoulder_gain_pct = std::clamp(std::atoi(argv[++i]), 0, 100);
        }
    }

    if (cli_mode) {
        return run_cli(cfg);
    }
    return bsb::run_tray_app(cfg);
}
