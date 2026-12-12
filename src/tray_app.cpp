#include "tray_app.h"
#include "bridge_session.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#include <dbt.h>

#include <cstdio>
#include <cstring>

namespace bsb {
namespace {

constexpr UINT WM_TRAY_ICON   = WM_APP + 1;
constexpr UINT WM_BRIDGE_STAT = WM_APP + 2;

enum MenuId : UINT {
    kMenuStatus = 1000,
    kMenuRetry,
    kMenuAutoBridge,
    kMenuTriggers,
    kMenuGrips,
    kMenuShoulders,
    kMenuAudioHaptics,
    kMenuGrip50,
    kMenuGrip65,
    kMenuGrip80,
    kMenuGrip100,
    kMenuGrip130,
    kMenuShoulder50,
    kMenuShoulder65,
    kMenuShoulder80,
    kMenuShoulder100,
    kMenuAutostart,
    kMenuOpenLog,
    kMenuExit
};

constexpr GUID kHidInterfaceGuid = {
    0x4D1E55B2u, 0xF16Fu, 0x11CFu,
    {0x88, 0xCB, 0x00, 0x11, 0x11, 0x00, 0x00, 0x30}
};

// Creates a tiny crisp 32x32 ARGB gamepad-badge tray icon in memory (zero external files).
HICON create_status_icon(COLORREF accent_rgb) noexcept {
    constexpr int kSize = 32;
    BITMAPV5HEADER bi{};
    bi.bV5Size = sizeof(bi);
    bi.bV5Width = kSize;
    bi.bV5Height = -kSize; // top-down
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask   = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask  = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;

    void* bits = nullptr;
    HDC screen = GetDC(nullptr);
    HBITMAP color_bmp = CreateDIBSection(screen, reinterpret_cast<BITMAPINFO*>(&bi),
                                         DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, screen);
    if (!color_bmp || !bits) return LoadIconW(nullptr, MAKEINTRESOURCEW(32512));

    auto* px = static_cast<std::uint32_t*>(bits);
    const std::uint32_t r = GetRValue(accent_rgb);
    const std::uint32_t g = GetGValue(accent_rgb);
    const std::uint32_t b = GetBValue(accent_rgb);
    const std::uint32_t fill = 0xFF000000u | (r << 16) | (g << 8) | b;
    const std::uint32_t rim  = 0xFFFFFFFFu;
    const std::uint32_t dark = 0xFF141820u;

    for (int y = 0; y < kSize; ++y) {
        for (int x = 0; x < kSize; ++x) {
            const float fx = static_cast<float>(x) - 15.5f;
            const float fy = static_cast<float>(y) - 15.5f;
            const float d2 = fx * fx + fy * fy;
            std::uint32_t col = 0;

            if (d2 <= 14.5f * 14.5f) {
                col = (d2 >= 12.2f * 12.2f) ? rim : fill;
                // Minimalist adaptive-trigger "T" / DualSense chevron glyph inside
                const bool bar_top = (y >= 9 && y <= 12 && x >= 8 && x <= 23);
                const bool stem    = (x >= 14 && x <= 17 && y >= 12 && y <= 23);
                const bool l_grip  = (x >= 8 && x <= 11 && y >= 15 && y <= 21);
                const bool r_grip  = (x >= 20 && x <= 23 && y >= 15 && y <= 21);
                if (bar_top || stem || l_grip || r_grip) {
                    col = dark;
                }
            }
            px[y * kSize + x] = col;
        }
    }

    HBITMAP mask_bmp = CreateBitmap(kSize, kSize, 1, 1, nullptr);
    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.hbmColor = color_bmp;
    ii.hbmMask = mask_bmp;
    HICON icon = CreateIconIndirect(&ii);
    DeleteObject(color_bmp);
    DeleteObject(mask_bmp);
    return icon ? icon : LoadIconW(nullptr, MAKEINTRESOURCEW(32512));
}

std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

struct TrayContext {
    HWND hwnd = nullptr;
    HDEVNOTIFY dev_notify = nullptr;
    NOTIFYICONDATAW nid{};
    HICON icon_idle = nullptr;
    HICON icon_active = nullptr;
    HICON icon_warn = nullptr;
    HICON icon_paused = nullptr;
    UINT taskbar_created_msg = 0;

    AppConfig cfg{};
    BridgeSession bridge;

    void update_tray_visual() noexcept {
        const auto st = bridge.current_status();
        HICON chosen = icon_idle;
        switch (st.state) {
        case BridgeState::Connected:        chosen = icon_active; break;
        case BridgeState::Connecting:       chosen = icon_idle;   break;
        case BridgeState::WaitingForDevice: chosen = icon_idle;   break;
        case BridgeState::Paused:           chosen = icon_paused; break;
        case BridgeState::Error:            chosen = icon_warn;   break;
        case BridgeState::Idle:
        default:                            chosen = icon_paused; break;
        }
        nid.hIcon = chosen;
        std::wstring tip = L"BeitongSenseBridge - ";
        tip += utf8_to_wide(st.detail.empty() ? "Ready" : st.detail);
        if (tip.size() >= std::size(nid.szTip)) {
            tip.resize(std::size(nid.szTip) - 1);
        }
        std::wcsncpy(nid.szTip, tip.c_str(), std::size(nid.szTip) - 1);
        nid.szTip[std::size(nid.szTip) - 1] = L'\0';
        Shell_NotifyIconW(NIM_MODIFY, &nid);
    }

    void show_context_menu() noexcept {
        const auto st = bridge.current_status();
        HMENU menu = CreatePopupMenu();
        if (!menu) return;

        std::wstring status_label = utf8_to_wide(st.detail.empty() ? "Idle" : st.detail);
        AppendMenuW(menu, MF_STRING | MF_DISABLED | MF_GRAYED, kMenuStatus, status_label.c_str());
        if (st.state == BridgeState::Error || st.state == BridgeState::Paused) {
            AppendMenuW(menu, MF_STRING, kMenuRetry, L"Retry / Reconnect Now");
        }
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

        AppendMenuW(menu, MF_STRING | (cfg.auto_bridge ? MF_CHECKED : 0),
                    kMenuAutoBridge, L"Enable Auto-Bridge");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

        AppendMenuW(menu, MF_STRING | (cfg.enable_triggers ? MF_CHECKED : 0),
                    kMenuTriggers, L"Adaptive Triggers");
        AppendMenuW(menu, MF_STRING | (cfg.enable_grips ? MF_CHECKED : 0),
                    kMenuGrips, L"Grip Rumble");
        AppendMenuW(menu, MF_STRING | (cfg.enable_shoulders ? MF_CHECKED : 0),
                    kMenuShoulders, L"Shoulder Haptics (KP70C)");
        AppendMenuW(menu, MF_STRING | (cfg.enable_audio_haptics ? MF_CHECKED : 0),
                    kMenuAudioHaptics, L"USB Audio Haptics (restarts bridge)");

        HMENU grip_sub = CreatePopupMenu();
        AppendMenuW(grip_sub, MF_STRING | (cfg.grip_gain_pct == 50  ? MF_CHECKED : 0), kMenuGrip50,  L"50%");
        AppendMenuW(grip_sub, MF_STRING | (cfg.grip_gain_pct == 65  ? MF_CHECKED : 0), kMenuGrip65,  L"65%");
        AppendMenuW(grip_sub, MF_STRING | (cfg.grip_gain_pct == 80  ? MF_CHECKED : 0), kMenuGrip80,  L"80% (Default)");
        AppendMenuW(grip_sub, MF_STRING | (cfg.grip_gain_pct == 100 ? MF_CHECKED : 0), kMenuGrip100, L"100%");
        AppendMenuW(grip_sub, MF_STRING | (cfg.grip_gain_pct == 130 ? MF_CHECKED : 0), kMenuGrip130, L"130%");
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(grip_sub), L"Grip Strength");

        HMENU sh_sub = CreatePopupMenu();
        AppendMenuW(sh_sub, MF_STRING | (cfg.shoulder_gain_pct == 50  ? MF_CHECKED : 0), kMenuShoulder50,  L"50%");
        AppendMenuW(sh_sub, MF_STRING | (cfg.shoulder_gain_pct == 65  ? MF_CHECKED : 0), kMenuShoulder65,  L"65% (Default)");
        AppendMenuW(sh_sub, MF_STRING | (cfg.shoulder_gain_pct == 80  ? MF_CHECKED : 0), kMenuShoulder80,  L"80%");
        AppendMenuW(sh_sub, MF_STRING | (cfg.shoulder_gain_pct == 100 ? MF_CHECKED : 0), kMenuShoulder100, L"100%");
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(sh_sub), L"Shoulder Strength");

        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING | (is_autostart_enabled() ? MF_CHECKED : 0),
                    kMenuAutostart, L"Start with Windows");
        AppendMenuW(menu, MF_STRING, kMenuOpenLog, L"Open Log");
        AppendMenuW(menu, MF_STRING, kMenuExit, L"Exit");

        POINT pt{};
        GetCursorPos(&pt);
        SetForegroundWindow(hwnd);
        TrackPopupMenuEx(menu, TPM_RIGHTALIGN | TPM_BOTTOMALIGN | TPM_LEFTBUTTON,
                         pt.x, pt.y, hwnd, nullptr);
        PostMessageW(hwnd, WM_NULL, 0, 0);
        DestroyMenu(menu);
    }

    void handle_command(UINT id) noexcept {
        bool restart_bridge = false;
        switch (id) {
        case kMenuRetry:
            cfg.auto_bridge = true;
            save_config(cfg);
            bridge.retry_now();
            update_tray_visual();
            return;
        case kMenuAutoBridge:   cfg.auto_bridge = !cfg.auto_bridge; break;
        case kMenuTriggers:     cfg.enable_triggers = !cfg.enable_triggers; break;
        case kMenuGrips:        cfg.enable_grips = !cfg.enable_grips; break;
        case kMenuShoulders:    cfg.enable_shoulders = !cfg.enable_shoulders; break;
        case kMenuAudioHaptics:
            cfg.enable_audio_haptics = !cfg.enable_audio_haptics;
            restart_bridge = true;
            break;
        case kMenuGrip50:       cfg.grip_gain_pct = 50; break;
        case kMenuGrip65:       cfg.grip_gain_pct = 65; break;
        case kMenuGrip80:       cfg.grip_gain_pct = 80; break;
        case kMenuGrip100:      cfg.grip_gain_pct = 100; break;
        case kMenuGrip130:      cfg.grip_gain_pct = 130; break;
        case kMenuShoulder50:   cfg.shoulder_gain_pct = 50; break;
        case kMenuShoulder65:   cfg.shoulder_gain_pct = 65; break;
        case kMenuShoulder80:   cfg.shoulder_gain_pct = 80; break;
        case kMenuShoulder100:  cfg.shoulder_gain_pct = 100; break;
        case kMenuAutostart:
            set_autostart_enabled(!is_autostart_enabled());
            return;
        case kMenuOpenLog: {
            auto path = get_config_ini_path();
            const auto slash = path.find_last_of(L"\\/");
            if (slash != std::wstring::npos) path.resize(slash + 1);
            path += L"bridge.log";
            ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            return;
        }
        case kMenuExit:
            DestroyWindow(hwnd);
            return;
        default:
            return;
        }
        save_config(cfg);
        if (restart_bridge) {
            bridge.stop();
            bridge.start(cfg, [this](const BridgeStatus&) {
                PostMessageW(hwnd, WM_BRIDGE_STAT, 0, 0);
            });
        } else {
            bridge.update_config(cfg);
        }
        update_tray_visual();
    }
};

LRESULT CALLBACK tray_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* ctx = reinterpret_cast<TrayContext*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    if (!ctx) return DefWindowProcW(hwnd, msg, wp, lp);

    if (msg == ctx->taskbar_created_msg && ctx->taskbar_created_msg != 0) {
        Shell_NotifyIconW(NIM_ADD, &ctx->nid);
        ctx->update_tray_visual();
        return 0;
    }

    switch (msg) {
    case WM_TRAY_ICON:
        if (lp == WM_RBUTTONUP || lp == WM_CONTEXTMENU || lp == WM_LBUTTONUP) {
            ctx->show_context_menu();
        }
        return 0;
    case WM_COMMAND:
        ctx->handle_command(LOWORD(wp));
        return 0;
    case WM_BRIDGE_STAT: {
        const auto st = ctx->bridge.current_status();
        if (st.uac_cancelled) {
            ctx->cfg.auto_bridge = false;
        }
        ctx->update_tray_visual();
        return 0;
    }
    case WM_DEVICECHANGE:
        if (wp == DBT_DEVICEARRIVAL || wp == DBT_DEVNODES_CHANGED) {
            ctx->bridge.notify_device_change();
        }
        return TRUE;
    case WM_QUERYENDSESSION:
        return TRUE;
    case WM_ENDSESSION:
        if (wp) ctx->bridge.stop();
        return 0;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        ctx->bridge.stop();
        if (ctx->dev_notify) {
            UnregisterDeviceNotification(ctx->dev_notify);
            ctx->dev_notify = nullptr;
        }
        Shell_NotifyIconW(NIM_DELETE, &ctx->nid);
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

} // namespace

int run_tray_app(AppConfig initial_config) {
    HANDLE single_mutex = CreateMutexW(nullptr, FALSE, L"Local\\BeitongSenseBridge.SingleInstance");
    if (single_mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(single_mutex);
        return 0;
    }

    TrayContext ctx;
    ctx.cfg = initial_config;
    ctx.taskbar_created_msg = RegisterWindowMessageW(L"TaskbarCreated");
    ctx.icon_idle   = create_status_icon(RGB(56, 132, 244));  // Blue: waiting/connecting
    ctx.icon_active = create_status_icon(RGB(46, 204, 113));  // Green: DualSense active
    ctx.icon_warn   = create_status_icon(RGB(243, 156, 18));  // Amber: driver/device error
    ctx.icon_paused = create_status_icon(RGB(130, 140, 155)); // Gray: paused

    HINSTANCE hinst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = tray_wnd_proc;
    wc.hInstance = hinst;
    wc.lpszClassName = L"BeitongSenseBridgeTrayWnd";
    RegisterClassExW(&wc);

    ctx.hwnd = CreateWindowExW(0, wc.lpszClassName, L"BeitongSenseBridge",
                               0, 0, 0, 0, 0, nullptr, nullptr, hinst, &ctx);
    if (!ctx.hwnd) {
        if (single_mutex) CloseHandle(single_mutex);
        return 1;
    }

    DEV_BROADCAST_DEVICEINTERFACE_W filter{};
    filter.dbcc_size = sizeof(filter);
    filter.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
    filter.dbcc_classguid = kHidInterfaceGuid;
    ctx.dev_notify = RegisterDeviceNotificationW(ctx.hwnd, &filter, DEVICE_NOTIFY_WINDOW_HANDLE);

    ctx.nid.cbSize = sizeof(ctx.nid);
    ctx.nid.hWnd = ctx.hwnd;
    ctx.nid.uID = 1;
    ctx.nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    ctx.nid.uCallbackMessage = WM_TRAY_ICON;
    ctx.nid.hIcon = ctx.icon_idle;
    std::wcsncpy(ctx.nid.szTip, L"BeitongSenseBridge - Starting...", std::size(ctx.nid.szTip) - 1);
    Shell_NotifyIconW(NIM_ADD, &ctx.nid);

    ctx.bridge.start(ctx.cfg, [&ctx](const BridgeStatus&) {
        PostMessageW(ctx.hwnd, WM_BRIDGE_STAT, 0, 0);
    });

    // Trim working set right after startup to keep footprint minimal.
    SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    DestroyIcon(ctx.icon_idle);
    DestroyIcon(ctx.icon_active);
    DestroyIcon(ctx.icon_warn);
    DestroyIcon(ctx.icon_paused);
    UnregisterClassW(wc.lpszClassName, hinst);
    if (single_mutex) CloseHandle(single_mutex);
    return 0;
}

} // namespace bsb
